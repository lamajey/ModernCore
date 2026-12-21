// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for the VA-trim decision a 32-bit process makes about its command arenas.
#include "gfx/arena_trim_policy.h"

#include <cstdint>
#include <cstdio>

using namespace mc::gfx;

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

static constexpr size_t MB = 1024u * 1024u;
static constexpr size_t KB = 1024u;

int main()
{
	// A slot still queued for the render thread owns memory that thread walks through.
	{
		const auto plan = PlanSlotTrim(false, 0u, 0u, 128u * MB, 512u * KB, 0u);
		Check(!plan.Any(), "a queued slot is never trimmed even when empty");
		Check(plan.estimatedRelease == 0u, "and releases nothing");
	}

	// A free slot that recorded this frame is equally untouchable, whatever its capacity.
	{
		Check(!PlanSlotTrim(true, 64u * KB, 0u, 128u * MB, 512u * KB, 0u).Any(),
		      "arena bytes pin the slot");
		Check(!PlanSlotTrim(true, 0u, 32u * KB, 128u * MB, 512u * KB, 0u).Any(),
		      "command bytes pin the slot");
	}

	// The case that matters under VA pressure: an idle slot grown by a load-screen frame.
	{
		const auto plan = PlanSlotTrim(true, 0u, 0u, 128u * MB, 512u * KB, 0u);
		Check(plan.shrinkArena, "128 MB arena shrinks to the 4 MB floor");
		Check(plan.arenaFloor == kCmdArenaFloorCap, "and the floor is the constructor's size");
		Check(!plan.shrinkCmd, "a default 512 KB command buffer has nothing to repay");
		Check(plan.estimatedRelease == 124u * MB, "124 MB is handed back, not 128");
		Check(plan.Any(), "the plan is actionable");
	}

	// Realloc has to be worth its own cost.
	{
		Check(!PlanSlotTrim(true, 0u, 0u, 4u * MB, 512u * KB, 0u).shrinkArena,
		      "a slot already at the floor is left alone");
		Check(!PlanSlotTrim(true, 0u, 0u, 4u * MB + 2u * MB, 512u * KB, 0u).shrinkArena,
		      "a 2 MB saving does not repay a realloc");
		Check(PlanSlotTrim(true, 0u, 0u, 4u * MB + kCmdArenaMinRelease, 512u * KB, 0u).shrinkArena,
		      "exactly the 8 MB minimum does");
	}

	// Fragmented frames append extra arena blocks; those are separate mallocs.
	{
		const auto plan = PlanSlotTrim(true, 0u, 0u, 4u * MB, 512u * KB, 6u * MB);
		Check(plan.freeTail, "tail blocks are freed even when the arena is at the floor");
		Check(plan.estimatedRelease == 6u * MB, "and they are counted in the release");
		Check(!plan.shrinkArena, "without inventing a shrink that is not due");
	}

	// A command buffer that grew past the floor gives its excess back too.
	{
		const auto plan = PlanSlotTrim(true, 0u, 0u, 128u * MB, 8u * MB, 0u);
		Check(plan.shrinkCmd, "an 8 MB command buffer shrinks");
		Check(plan.cmdFloor == kCmdDataFloorCap, "back to 512 KB");
		Check(plan.estimatedRelease == 124u * MB + (8u * MB - 512u * KB), "both releases are summed");
	}

	// Floors must stay in step with the sizes the constructor reserves.
	Check(kCmdArenaFloorCap == 4u * MB, "arena floor matches the constructor");
	Check(kCmdDataFloorCap == 512u * KB, "command floor matches the constructor");
	Check(kCmdArenaMinRelease <= kCmdArenaFloorCap * 4u, "the minimum saving stays a small multiple of the floor");

	if (g_fails) {
		std::printf("VA arena trim: %d FAIL(s)\n", g_fails);
		return 1;
	}
	std::printf("VA arena trim policy: PASS\n");
	return 0;
}
