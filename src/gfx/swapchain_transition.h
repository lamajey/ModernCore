// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <dxgi.h>
#include <stdint.h>

namespace mc::gfx {

struct ResetDisplayState {
	bool displayChanged;
	bool exclusiveActive;
	bool exclusiveRequested;
	bool windowModeChanged;

	bool ForceResize(uint64_t frameId, bool displayChangedAfterReset) const
	{
		// Only the initial, unchanged flip chain has no submitted frames or mode transition to flush.
		return frameId != 1u || displayChanged || displayChangedAfterReset || exclusiveActive ||
		       exclusiveRequested || windowModeChanged;
	}
};

inline bool NeedsSwapResize(bool force, UINT w, UINT h, UINT swapW, UINT swapH)
{
	return force || w != swapW || h != swapH;
}

inline bool IsSwapChainDeviceLoss(HRESULT hr)
{
	return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
	       hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

struct FseEntryResult {
	HRESULT mode;
	HRESULT resize;

	bool Active() const { return mode == S_OK && resize == S_OK; }
	bool DeviceLost() const { return IsSwapChainDeviceLoss(mode) || IsSwapChainDeviceLoss(resize); }
	HRESULT LossHr() const { return IsSwapChainDeviceLoss(mode) ? mode : resize; }
	bool NeedsRecreate() const
	{
		return (mode == S_OK && resize != S_OK) || IsSwapChainDeviceLoss(mode);
	}
};

inline FseEntryResult EnterExclusive(auto &swapChain, IDXGIOutput *output, UINT count, UINT width, UINT height, UINT flags)
{
	// MODE_CHANGE_IN_PROGRESS passes SUCCEEDED but the transition is incomplete.
	// Flip-model Present also requires a successful resize after entry (#33).
	const HRESULT mode = swapChain.SetFullscreenState(TRUE, output);
	if (mode != S_OK) return {mode, S_FALSE};
	return {mode, swapChain.ResizeBuffers(count, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, flags)};
}

struct FseExitResult {
	HRESULT mode;
	HRESULT resize;
	UINT    flags;

	bool Succeeded() const { return mode == S_OK && SUCCEEDED(resize); }
	bool ModeInProgress() const { return mode == DXGI_STATUS_MODE_CHANGE_IN_PROGRESS; }
	bool DeviceLost() const { return IsSwapChainDeviceLoss(mode) || IsSwapChainDeviceLoss(resize); }
	HRESULT LossHr() const { return IsSwapChainDeviceLoss(mode) ? mode : resize; }
	bool NeedsRecreate() const { return !DeviceLost() && !ModeInProgress() && !Succeeded(); }
};

template <typename ResolveSizeFn>
inline FseExitResult ExitExclusive(auto &swapChain, bool callSetFullscreen, UINT count, UINT &width, UINT &height,
                                   UINT curFlags, UINT desiredFlags, ResolveSizeFn &&resolveSize)
{
	HRESULT mode = S_OK;
	if (callSetFullscreen) {
		mode = swapChain.SetFullscreenState(FALSE, nullptr);
		if (mode != S_OK)
			return {mode, S_FALSE, curFlags};
		resolveSize(width, height);
	}
	const HRESULT hr1 = swapChain.ResizeBuffers(count, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, desiredFlags);
	if (SUCCEEDED(hr1) || IsSwapChainDeviceLoss(hr1) || desiredFlags == curFlags)
		return {mode, hr1, SUCCEEDED(hr1) ? desiredFlags : curFlags};
	const HRESULT hr2 = swapChain.ResizeBuffers(count, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, curFlags);
	return {mode, hr2, curFlags};
}

} // namespace mc::gfx
