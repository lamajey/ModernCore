// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"

#include <atomic>
#include <stdint.h>
#include <string.h>

namespace mc::input {

// GTA:SA 1.0 US CCam::Process (0x005273EB):
//   fld   dword ptr [0x00B7CB5C]  ; CTimer::ms_fTimeStep (dt_ms / 20.0f)
//   fcomp dword ptr [0x00858CC4]  ; 0.2f (4.0 ms = 250 Hz!)
//   fnstsw ax / test ah, 5 / jnp 0x00527621 (hard-resets target smoother -> 40+ cm snap)
// Lowering the guard to 0.001f (0.02 ms = 50 kHz) keeps powf(0.9f, dt) & 1/max(1,dt) exact and
// eliminates 1-frame aiming/follow camera snaps on subtick-to-render handoffs & >250 Hz (#221).
inline const float *CamTargetSmoothMinTimeStepPtr() noexcept
{
	alignas(4) static constexpr float kMinTimeStep = 0.001f;
	return &kMinTimeStep;
}

inline bool PatchCamTargetSmoothAt(uintptr_t fcompSite, const float *thresholdPtr, uint32_t expectedStockAddr)
{
	if (!fcompSite || !thresholdPtr) return false;
	uint8_t expect[6]{ 0xD8u, 0x1Du, 0u, 0u, 0u, 0u };
	memcpy(expect + 2, &expectedStockAddr, 4);
	const uint32_t newAddr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thresholdPtr));
	uint8_t patch[6]{ 0xD8u, 0x1Du, 0u, 0u, 0u, 0u };
	memcpy(patch + 2, &newAddr, 4);
	return mc::PatchBytes(fcompSite, expect, patch, sizeof(patch));
}

inline bool RestoreCamTargetSmoothAt(uintptr_t fcompSite, const float *thresholdPtr, uint32_t stockAddr)
{
	if (!fcompSite || !thresholdPtr) return false;
	const uint32_t curAddr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thresholdPtr));
	uint8_t expect[6]{ 0xD8u, 0x1Du, 0u, 0u, 0u, 0u };
	memcpy(expect + 2, &curAddr, 4);
	uint8_t orig[6]{ 0xD8u, 0x1Du, 0u, 0u, 0u, 0u };
	memcpy(orig + 2, &stockAddr, 4);
	return mc::PatchBytes(fcompSite, expect, orig, sizeof(orig));
}

inline std::atomic<bool> &CamTargetSmoothPatchedFlag() noexcept
{
	static std::atomic<bool> s_patched{ false };
	return s_patched;
}

inline bool InstallCamTargetSmoothFix()
{
	auto &flag = CamTargetSmoothPatchedFlag();
	if (flag.load(std::memory_order_acquire)) return true;
	if (!PatchCamTargetSmoothAt(gta::kCamTargetSmoothFcompSite, CamTargetSmoothMinTimeStepPtr(),
	                            static_cast<uint32_t>(gta::kCamTargetSmoothStockThresh))) {
		return false;
	}
	flag.store(true, std::memory_order_release);
	LogInfo("CamTargetSmoothFix: patched CCam::Process 0x%08X threshold (0.200 -> 0.001)",
	        static_cast<unsigned>(gta::kCamTargetSmoothFcompSite));
	return true;
}

inline void RestoreCamTargetSmoothFix()
{
	auto &flag = CamTargetSmoothPatchedFlag();
	if (!flag.exchange(false, std::memory_order_acq_rel)) return;
	RestoreCamTargetSmoothAt(gta::kCamTargetSmoothFcompSite, CamTargetSmoothMinTimeStepPtr(),
	                         static_cast<uint32_t>(gta::kCamTargetSmoothStockThresh));
}

} // namespace mc::input
