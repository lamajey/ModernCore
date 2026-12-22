// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc::sim {

// Caches empty CShadows::StoreStaticShadow (0x70BA00) results (up to -60% CPU in heavy mapping).
bool InstallStaticShadowCache();

// Disables GTA:SA 2004 PS2 CPU software occlusion (0x7201C0) + early-outs CEntity::IsEntityOccluded (0x71FAE0).
bool InstallOcclusionOff();

// Synchronizes day/night colors for retained and native building draws (0x5D6850).
using BuildingDnRetainedActiveFn = bool (*)();
bool InstallBuildingDnVertColOpt(bool retainedGpuActive = true, BuildingDnRetainedActiveFn retainedActiveFn = nullptr);
// True when an external lighting/color mod patched 0x5D6850 (UpdateAtomicVertCols).
bool IsBuildingDnExternalMod();
void RefreshBuildingDnExternalMod();

// Replaces GTA:SA's O(N) CModelInfo::GetModelInfo linear scans (0x4C5A20, 0x4C59B0) with an O(1) FLA-safe hash index.
bool InstallModelInfoHashOpt();

// Caches Windows DSOUND.dll's uncached HKLM\SOFTWARE\Microsoft\APL RegOpenKeyExA check (~0.70ms/tick saved in crowds).
bool InstallDsoundAplCache();

// Caches unchanged CVehicleModelInfo::SetEnvMapCoeff (0x4C9800) calls to skip per-frame clump/material callback walks.
bool InstallVehEnvMapCoeffCache();

// Caches CAETrackLoader::GetBeatInfo (0x4E0A70) to eliminate Rockstar's per-frame CreateFileA/ReadFile/CloseHandle spam
// when FrameLimiter=0 (~2.6%+ SimThread + Defender AV hitches), and skips empty FxPrimBP_c::Render (0x4A2C40) emitters.
bool InstallBeatInfoAndFxOpt();

// Preserve stock contact lighting outside rail surfaces with a missing night channel.
bool InstallPedNoColLightFix();

// 32-entry 4 KB page cache for redundant VirtualProtect(PAGE_EXECUTE_READWRITE) calls from azmp.dll/samp.dll (#206).
struct RwxPageCache {
	static constexpr uint32_t kCap = 32u;
	uintptr_t pages[kCap]{};
	uint32_t  nextVictim = 0u;

	void Clear() {
		for (uint32_t i = 0u; i < kCap; ++i) pages[i] = 0u;
		nextVictim = 0u;
	}

	static bool IsSinglePage(uintptr_t addr, size_t size, uintptr_t &outPage) {
		if (!addr || size == 0u || size > 4096u) return false;
		const uintptr_t p0 = addr & ~static_cast<uintptr_t>(0xFFFu);
		const uintptr_t p1 = (addr + size - 1u) & ~static_cast<uintptr_t>(0xFFFu);
		if (p0 != p1) return false;
		outPage = p0;
		return true;
	}

	bool Contains(uintptr_t page) const {
		if (!page) return false;
		for (uint32_t i = 0u; i < kCap; ++i)
			if (pages[i] == page) return true;
		return false;
	}

	void Insert(uintptr_t page) {
		if (!page || Contains(page)) return;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (pages[i] == 0u) { pages[i] = page; return; }
		}
		pages[nextVictim] = page;
		nextVictim = (nextVictim + 1u) % kCap;
	}

	void EvictRange(uintptr_t addr, size_t size) {
		if (!addr || size == 0u) return;
		const uintptr_t first = addr & ~static_cast<uintptr_t>(0xFFFu);
		const uintptr_t end   = addr + size - 1u;
		const uintptr_t last  = (end >= addr) ? (end & ~static_cast<uintptr_t>(0xFFFu)) : first;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (pages[i] >= first && pages[i] <= last) pages[i] = 0u;
		}
	}
};

// IAT-only (0 .text bytes touched) cache for KERNEL32!VirtualProtect in azmp.dll/samp.dll to eliminate
// per-ped NtProtectVirtualMemory TLB-shootdown storms in 50-80 player crowds (#206).
bool InstallVirtualProtectRwxCache();
void InvalidateVirtualProtectRwxCache(uintptr_t addr, size_t size);

} // namespace mc::sim
