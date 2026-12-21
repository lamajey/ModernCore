// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>

namespace mc::gfx {

// Floors every command slot falls back to. The constructor reserves exactly these amounts.
inline constexpr size_t kCmdArenaFloorCap  = 4u << 20;
inline constexpr size_t kCmdDataFloorCap   = 512u << 10;
// Under VA pressure a shrink has to repay its own realloc, or the slot keeps what it already owns.
inline constexpr size_t kCmdArenaMinRelease = 8u << 20;
inline constexpr size_t kCmdDataMinRelease  = 2u << 20;

struct SlotTrimPlan {
	size_t arenaFloor       = 0u;
	size_t cmdFloor         = 0u;
	size_t estimatedRelease = 0u;
	bool   freeTail         = false;
	bool   shrinkArena      = false;
	bool   shrinkCmd        = false;

	bool Any() const { return freeTail || shrinkArena || shrinkCmd; }
};

// A slot the presenter handed back and that holds no commands for the current frame owns nothing the
// render thread can still read, so its storage is releasable. tailReserved covers the extra arena
// blocks a fragmented address space forced us to append.
constexpr SlotTrimPlan PlanSlotTrim(bool slotFree, size_t arenaBytes, size_t cmdBytes,
                                    size_t arenaCap, size_t cmdCap, size_t tailReserved)
{
	SlotTrimPlan plan{};
	if (!slotFree || arenaBytes != 0u || cmdBytes != 0u) return plan;
	plan.freeTail     = tailReserved != 0u;
	plan.shrinkArena  = arenaCap > kCmdArenaFloorCap && arenaCap - kCmdArenaFloorCap >= kCmdArenaMinRelease;
	plan.shrinkCmd    = cmdCap > kCmdDataFloorCap && cmdCap - kCmdDataFloorCap >= kCmdDataMinRelease;
	plan.arenaFloor   = plan.shrinkArena ? kCmdArenaFloorCap : arenaCap;
	plan.cmdFloor     = plan.shrinkCmd ? kCmdDataFloorCap : cmdCap;
	plan.estimatedRelease = (plan.shrinkArena ? arenaCap - kCmdArenaFloorCap : 0u) +
	                        (plan.shrinkCmd ? cmdCap - kCmdDataFloorCap : 0u) +
	                        (plan.freeTail ? tailReserved : 0u);
	return plan;
}

} // namespace mc::gfx
