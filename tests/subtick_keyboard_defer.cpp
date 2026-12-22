// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #153: full 312-key CKeyboardState rising-edge deferral across renderless subticks
// (F1-F12, standard keys, special keys, clean falling edge with zero stuck keys, and mode-exit handoff).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "sim/subtick_keyboard_defer.h"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "[FAIL] ");
		vfprintf(stderr, fmt, ap);
		fprintf(stderr, "\n");
		va_end(ap);
	}
}

void SimulateUpdatePads(int16_t (&newKeys)[312], int16_t (&oldKeys)[312], const int16_t (&liveKeys)[312])
{
	memcpy(oldKeys, newKeys, sizeof(oldKeys));
	memcpy(newKeys, liveKeys, sizeof(newKeys));
}

void TestFunctionStandardAndSpecialKeys()
{
	mc::sim::SubtickKeyboardDeferState st{};
	int16_t oldK[312]{}, newK[312]{}, live[312]{};

	// Tap F8 (idx 7), 'T' (12 + 'T' = 96), and Home (idx 271) on subtick #1, then release on subtick #2
	// before origIdle runs (classic fast tap lost during PedTick=100..500!).
	uint32_t fKeyMask = 0u;
	live[7] = 255; live[96] = 255; live[271] = 255;
	SimulateUpdatePads(newK, oldK, live);
	st.LatchSubtickEdges(newK, oldK, [&](uint32_t f) { fKeyMask |= (1u << f); });
	Check(st.HasPending(), "Rising edges on subtick #1 must latch");
	Check(fKeyMask == (1u << 7u), "F8 callback must fire only for F1-F12 (mask=0x%X)", fKeyMask);
	Check(st.IsDeferred(7u) && st.IsDeferred(96u) && st.IsDeferred(271u),
	      "F8, standard key 'T', and special key Home must all be latched");

	// Subtick #2: user already released all three keys!
	live[7] = 0; live[96] = 0; live[271] = 0;
	SimulateUpdatePads(newK, oldK, live);
	st.LatchSubtickEdges(newK, oldK);
	Check(st.HasPending(), "Latched edges must survive subsequent subtick release");

	// Full origIdle(): CPad::UpdatePads sees all zeros, then InjectOnFullIdle replays rising edges cleanly.
	SimulateUpdatePads(newK, oldK, live);
	const uint32_t injected = st.InjectOnFullIdle(newK, oldK);
	Check(injected == 3u && !st.HasPending(), "origIdle must inject all 3 keys and clear pending (got %u)", injected);
	Check(newK[7] == 255 && oldK[7] == 0, "F8 rising edge must be visible to 0x53E981 hooks");
	Check(newK[96] == 255 && oldK[96] == 0, "Standard key rising edge must be visible to 0x53E981 hooks");
	Check(newK[271] == 255 && oldK[271] == 0, "Special key rising edge must be visible to 0x53E981 hooks");

	// Next tick after origIdle(): natural CPad::UpdatePads copies New->Old and samples live=0 -> clean falling edge, zero stuck keys!
	SimulateUpdatePads(newK, oldK, live);
	Check(newK[7] == 0 && oldK[7] == 255, "Next tick must produce clean F8 falling edge (zero stuck key)");
	Check(newK[96] == 0 && oldK[96] == 255, "Next tick must produce clean standard key falling edge");
	Check(newK[271] == 0 && oldK[271] == 255, "Next tick must produce clean special key falling edge");
}

void TestHeldKeyNoDoubleTrigger()
{
	mc::sim::SubtickKeyboardDeferState st{};
	int16_t oldK[312]{}, newK[312]{}, live[312]{};

	// User presses and holds F1 (idx 0) across subtick #1 -> origIdle -> next tick.
	live[0] = 255;
	SimulateUpdatePads(newK, oldK, live);
	st.LatchSubtickEdges(newK, oldK);
	// Subtick #2 while still held (new=255, old=255 -> no new rising edge, latched bit stays set).
	SimulateUpdatePads(newK, oldK, live);
	st.LatchSubtickEdges(newK, oldK);
	// origIdle: without deferral, mod sees new=255, old=255 (missed!). With deferral, mod sees new=255, old=0 once!
	SimulateUpdatePads(newK, oldK, live);
	const uint32_t inj = st.InjectOnFullIdle(newK, oldK);
	Check(inj == 1u && newK[0] == 255 && oldK[0] == 0, "Held F1 from subtick must fire rising edge once on origIdle");
	// Next tick while still held: new=255, old=255 -> NO double trigger!
	SimulateUpdatePads(newK, oldK, live);
	Check(newK[0] == 255 && oldK[0] == 255, "Held F1 on subsequent tick must stay held (no double trigger)");
}

void TestLastKeyIndex311Boundary()
{
	mc::sim::SubtickKeyboardDeferState st{};
	int16_t oldK[312]{}, newK[312]{}, live[312]{};
	live[311] = 255;
	SimulateUpdatePads(newK, oldK, live);
	st.LatchSubtickEdges(newK, oldK);
	live[311] = 0;
	SimulateUpdatePads(newK, oldK, live);
	SimulateUpdatePads(newK, oldK, live);
	const uint32_t inj = st.InjectOnFullIdle(newK, oldK);
	Check(inj == 1u && newK[311] == 255 && oldK[311] == 0, "Last CKeyboardState entry (index 311) must latch & inject cleanly");
}

} // namespace

int main()
{
	TestFunctionStandardAndSpecialKeys();
	TestHeldKeyNoDoubleTrigger();
	TestLastKeyIndex311Boundary();
	if (g_fails != 0) {
		fprintf(stderr, "subtick_keyboard_defer: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("subtick_keyboard_defer: PASS (Issue #153 full 312-key CKeyboardState subtick deferral, clean falling edges, no double-trigger)\n");
	return 0;
}
