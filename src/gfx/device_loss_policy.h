// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <stdint.h>

namespace mc::gfx {

enum class DeviceLossPhase : uint8_t {
	kHealthy = 0,
	kLostCooldown,   // WDDM TDR cooldown: TestCooperativeLevel returns D3DERR_DEVICELOST
	kNotReset,       // Cooldown elapsed: TestCooperativeLevel returns D3DERR_DEVICENOTRESET so RW calls Reset()
	kPermanentFail,  // Repeated TDR recovery failures within window: stay D3DERR_DEVICELOST
};

// Pure D3D9 device-loss recovery state machine (Layer-1 policy, zero D3D11 dependency):
// Healthy -> LostCooldown (250 ms) -> NotReset -> Reset() -> Healthy (or PermanentFail after >2 failures in 60s).
struct DeviceLossRecoveryState {
	static constexpr uint64_t kCooldownMs       = 250ull;
	static constexpr uint64_t kFailureWindowMs  = 60000ull;
	static constexpr uint32_t kMaxRecoveries    = 2u;

	DeviceLossPhase phase           = DeviceLossPhase::kHealthy;
	uint64_t        lostAtMs        = 0ull;
	uint64_t        windowStartMs   = 0ull;
	uint32_t        lossesInWindow  = 0u;
	uint32_t        recoveryGen     = 0u;

	// Records a confirmed GPU TDR / device removal. Returns true if recovery is still permitted.
	bool OnDeviceLost(uint64_t nowMs) noexcept
	{
		if (phase == DeviceLossPhase::kPermanentFail)
			return false;
		if (windowStartMs == 0ull || nowMs < windowStartMs || (nowMs - windowStartMs) >= kFailureWindowMs) {
			windowStartMs  = nowMs;
			lossesInWindow = 0u;
		}
		++lossesInWindow;
		lostAtMs = nowMs;
		if (lossesInWindow > kMaxRecoveries) {
			phase = DeviceLossPhase::kPermanentFail;
			return false;
		}
		phase = DeviceLossPhase::kLostCooldown;
		return true;
	}

	HRESULT EvaluateCooperativeLevel(uint64_t nowMs) noexcept
	{
		switch (phase) {
		case DeviceLossPhase::kHealthy:
			return D3D_OK;
		case DeviceLossPhase::kLostCooldown:
			if (nowMs >= lostAtMs && (nowMs - lostAtMs) >= kCooldownMs) {
				phase = DeviceLossPhase::kNotReset;
				return D3DERR_DEVICENOTRESET;
			}
			return D3DERR_DEVICELOST;
		case DeviceLossPhase::kNotReset:
			return D3DERR_DEVICENOTRESET;
		case DeviceLossPhase::kPermanentFail:
		default:
			return D3DERR_DEVICELOST;
		}
	}

	bool CanAttemptReset(uint64_t nowMs) const noexcept
	{
		if (phase == DeviceLossPhase::kNotReset)
			return true;
		if (phase == DeviceLossPhase::kLostCooldown)
			return nowMs >= lostAtMs && (nowMs - lostAtMs) >= kCooldownMs;
		return false;
	}

	void OnResetSucceeded() noexcept
	{
		phase = DeviceLossPhase::kHealthy;
		++recoveryGen;
	}

	bool OnResetFailed(uint64_t nowMs) noexcept
	{
		return OnDeviceLost(nowMs);
	}
};

} // namespace mc::gfx
