// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {

// Priority-budgeted CWorld::Process + hardened settled-vehicle sleep:
// - Priority 0 (local ped, local vehicle, nearby entities < 24m, active drivers/burning cars): ALWAYS 100% every tick.
// - Priority 1 (settled STATUS_ABANDONED/STATUS_WRECKED cars): sets bIsInSafePosition=true after SkipPhysics to skip
//   7x O(N^2) collision/shift passes while remaining in ms_listMovingEntityPtrs (preserves damage/explosions/SA-MP sync).
// - Priority 2 (world overload > 3.5 ms, e.g. 2,000 falling /zveh cars): round-robin time-slices non-local distant
//   entities so CWorld::Process always finishes in <= 4-5 ms and SimHz stays locked at >= 100 Hz.
void InstallWorldPriorityBudget();
void ShutdownWorldPriorityBudget();

// Returns true if the last CWorld::Process hit the overload budget (signals SubtickEngine to hold 100 Hz floor).
bool WasWorldBudgetClampedRecently();

// Pure policy helpers (shared with regression tests):
// During renderless subticks, NEVER skip remote player CPed::ProcessControl() unconditionally — skipping on
// 90% of ticks at PedTick=1000 runs remote peds at 1/10th speed and causes severe SA-MP desync (#224).
// Only skip distant (> 25 m) crowd peds when CWorld::Process has actually exceeded its CPU budget (#206).
constexpr float kSubtickPedKeepDistSq     = 25.0f * 25.0f;
constexpr float kSubtickEntityKeepDistSq  = 10.0f * 10.0f;

inline bool ShouldSkipRemotePedControlPolicy(bool inSubtick, bool ctrlOverBudget, float distSq)
{
	return inSubtick && ctrlOverBudget && (distSq > kSubtickPedKeepDistSq);
}

inline float SubtickPriority0DistSq(bool isPed)
{
	return isPed ? kSubtickPedKeepDistSq : kSubtickEntityKeepDistSq;
}

} // namespace mc::sim
