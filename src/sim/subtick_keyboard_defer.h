// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string.h>

namespace mc::sim {

// Full 312-key CKeyboardState rising-edge deferral across renderless PedTick subticks (#153).
// CPad::OldKeyState (0x00B72F20) .. CPad::NewKeyState (0x00B73190) = 624 bytes = 312 int16_t entries
// (FKeys[12], standardKeys[256], and 44 special/navigation/modifier keys).
struct SubtickKeyboardDeferState {
	static constexpr uint32_t kKeyCount  = 312u;
	static constexpr uint32_t kWordCount = (kKeyCount + 31u) / 32u; // 10

	uint32_t deferBits[kWordCount]{};
	bool     hasDefer = false;

	void Reset() {
		memset(deferBits, 0, sizeof(deferBits));
		hasDefer = false;
	}

	bool HasPending() const { return hasDefer; }

	bool IsDeferred(uint32_t k) const {
		return k < kKeyCount && ((deferBits[k >> 5u] & (1u << (k & 31u))) != 0u);
	}

	// Called after CPad::UpdatePads() during a renderless subtick: latches any rising edge
	// (newKeys[k] != 0 && oldKeys[k] == 0) so mod hooks on origIdle (0x53E981) never miss taps.
	// Optional callback receives F-key index (0..11) when an F1-F12 rising edge is latched.
	template <typename OnFKeyFn>
	void LatchSubtickEdges(const int16_t *newKeys, const int16_t *oldKeys, OnFKeyFn &&onFKey) {
		if (!newKeys || !oldKeys) return;
		for (uint32_t k = 0u; k < kKeyCount; ++k) {
			if (newKeys[k] != 0 && oldKeys[k] == 0) {
				deferBits[k >> 5u] |= (1u << (k & 31u));
				hasDefer = true;
				if (k < 12u) onFKey(k);
			}
		}
	}

	void LatchSubtickEdges(const int16_t *newKeys, const int16_t *oldKeys) {
		LatchSubtickEdges(newKeys, oldKeys, [](uint32_t) {});
	}

	// Called after CPad::UpdatePads() on full origIdle(): replays latched rising edges into
	// NewKeyState/OldKeyState. No artificial restore on the next tick — CPad::UpdatePads() naturally
	// copies New->Old and samples live keyboard state, so both rising and falling edges fire cleanly.
	uint32_t InjectOnFullIdle(int16_t *newKeys, int16_t *oldKeys) {
		if (!hasDefer || !newKeys || !oldKeys) return 0u;
		hasDefer = false;
		uint32_t injected = 0u;
		for (uint32_t w = 0u; w < kWordCount; ++w) {
			uint32_t bits = deferBits[w];
			if (!bits) continue;
			deferBits[w] = 0u;
			const uint32_t base = w << 5u;
			while (bits) {
				uint32_t b = 0u;
				uint32_t t = bits;
				while ((t & 1u) == 0u) { t >>= 1u; ++b; }
				bits &= ~(1u << b);
				const uint32_t k = base + b;
				if (k >= kKeyCount) break;
				if (!(newKeys[k] != 0 && oldKeys[k] == 0)) {
					newKeys[k] = 255;
					oldKeys[k] = 0;
					++injected;
				}
			}
		}
		return injected;
	}
};

} // namespace mc::sim
