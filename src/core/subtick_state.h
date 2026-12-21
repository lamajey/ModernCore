// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>

namespace mc {

// Layer-0 lock-free SubtickEngine status flags shared with Layer-1 (input/gfx) without cyclic includes.
struct SubtickSharedFlags {
	std::atomic<bool> active{ false };
	std::atomic<bool> downsample{ false };
	std::atomic<bool> exiting{ false };
};

inline SubtickSharedFlags &SubtickFlags() noexcept
{
	static SubtickSharedFlags s_flags;
	return s_flags;
}

inline bool IsSubtickEngineActiveFlag() noexcept     { return SubtickFlags().active.load(std::memory_order_acquire); }
inline bool IsSubtickDownsampleActiveFlag() noexcept { return SubtickFlags().downsample.load(std::memory_order_acquire); }
inline bool IsSubtickExitingFlag() noexcept          { return SubtickFlags().exiting.load(std::memory_order_acquire); }

} // namespace mc
