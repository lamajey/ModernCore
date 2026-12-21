// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>

#include <atomic>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace mc::gfx {

inline D3DGAMMARAMP MakeIdentityGammaRamp() noexcept
{
	D3DGAMMARAMP id{};
	for (uint32_t i = 0u; i < 256u; ++i) {
		const WORD v = static_cast<WORD>((i << 8u) | i);
		id.red[i] = id.green[i] = id.blue[i] = v;
	}
	return id;
}

inline bool IsIdentityGammaRamp(const D3DGAMMARAMP &ramp) noexcept
{
	// Accept both canonical D3D9 identity encodings: ((i << 8) | i) [0..65535] and (i << 8) [0..65280]
	// (used by GTA:SA CGamma::Init / crashes.asi default brightness) so default ramps keep DirectBb=true.
	auto isIdentCh = [](WORD v, uint32_t i) noexcept -> bool {
		const int iv    = static_cast<int>(v);
		const int eFull = static_cast<int>((i << 8u) | i);
		const int eHi   = static_cast<int>(i << 8u);
		return abs(iv - eFull) <= 128 || abs(iv - eHi) <= 128;
	};
	for (uint32_t i = 0u; i < 256u; ++i) {
		if (!isIdentCh(ramp.red[i], i) || !isIdentCh(ramp.green[i], i) || !isIdentCh(ramp.blue[i], i)) {
			return false;
		}
	}
	return true;
}

inline void PackGammaLutRgba16(const D3DGAMMARAMP &ramp, uint16_t outRgba[256 * 4]) noexcept
{
	for (uint32_t i = 0u; i < 256u; ++i) {
		outRgba[i * 4u + 0u] = ramp.red[i];
		outRgba[i * 4u + 1u] = ramp.green[i];
		outRgba[i * 4u + 2u] = ramp.blue[i];
		outRgba[i * 4u + 3u] = 65535u;
	}
}

// Per-swapchain gamma LUT state shared between [SimThread] (SetRamp) and [RenderThread] (ConsumePendingUpload).
// PsBlitGamma shades only this swapchain (never the OS desktop LUT), so gamma applies in every display mode.
struct SwapchainGammaState {
	SRWLOCK               lock        = SRWLOCK_INIT;
	D3DGAMMARAMP          ramp        = MakeIdentityGammaRamp();
	bool                  hasRamp     = false;
	std::atomic<bool>     active{ false };      // [Atomic: SimThread->RenderThread]
	std::atomic<uint32_t> gen{ 0u };            // [Atomic: SimThread->RenderThread]
	uint32_t              uploadedGen = 0u;     // [RenderThread]

	void SetRamp(const D3DGAMMARAMP &r) noexcept
	{
		const bool isIdent = IsIdentityGammaRamp(r);
		AcquireSRWLockExclusive(&lock);
		if (!hasRamp || memcmp(&ramp, &r, sizeof(r)) != 0) {
			ramp    = r;
			hasRamp = true;
			// Publish gen BEFORE active so RenderThread never observes active==true with stale gen on 1st upload.
			gen.fetch_add(1u, std::memory_order_release);
			active.store(!isIdent, std::memory_order_release);
		}
		ReleaseSRWLockExclusive(&lock);
	}

	bool IsActive() const noexcept { return active.load(std::memory_order_acquire); }

	uint8_t MidRed8Relaxed() const noexcept
	{
		return active.load(std::memory_order_relaxed) ? static_cast<uint8_t>(ramp.red[128] >> 8u) : 128u;
	}

	bool ConsumePendingUpload(D3DGAMMARAMP &outRamp) noexcept
	{
		const uint32_t g = gen.load(std::memory_order_acquire);
		if (g == uploadedGen) return false;
		AcquireSRWLockShared(&lock);
		outRamp = ramp;
		ReleaseSRWLockShared(&lock);
		uploadedGen = g;
		return true;
	}
};

} // namespace mc::gfx
