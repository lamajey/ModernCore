// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdint.h>

namespace mc {

struct StallSnapshot {
	bool started;
	int32_t renderAge, attemptAge, acceptedAge;
	uint32_t acceptedFrame;
	bool replay;
};

class HangWatchdogWindow {
public:
	static constexpr uint64_t kActiveStallMs = 8000ull;
	static constexpr uint64_t kBgStallMs     = 20000ull;
	static constexpr uint64_t kBootStallMs   = 25000ull;

	uint64_t Observe(uint64_t now, uint64_t beat, bool minimized, bool started = true, bool foreground = true)
	{
		if (minimized) {
			m_wasMinimized = true;
			return 0;
		}
		if (m_wasMinimized) {
			// The last heartbeat may predate a normal pause in fullscreen rendering.
			m_restoredAt = now;
			m_wasMinimized = false;
		}
		const uint64_t threshold = !started ? kBootStallMs : (!foreground ? kBgStallMs : kActiveStallMs);
		const uint64_t activeSince = beat > m_restoredAt ? beat : m_restoredAt;
		if (!beat || beat == m_lastReportedBeat || now <= activeSince || now - activeSince < threshold)
			return 0;
		m_lastReportedBeat = beat;
		return now - activeSince;
	}

private:
	uint64_t m_lastReportedBeat = 0;
	uint64_t m_restoredAt = 0;
	bool m_wasMinimized = false;
};

class StallProgress {
public:
	void Reset()
	{
		m_started.store(false, std::memory_order_relaxed);
		m_simBeatMs.store(0, std::memory_order_release);
		m_render.store(0, std::memory_order_relaxed);
		m_attempt.store(0, std::memory_order_relaxed);
		m_accepted.store(0, std::memory_order_relaxed);
	}

	void TouchSimBeat(uint64_t nowMs)
	{
		m_simBeatMs.store(nowMs, std::memory_order_release);
	}

	uint64_t SimBeatMs() const
	{
		return m_simBeatMs.load(std::memory_order_acquire);
	}

	void SimBeat()
	{
		if (!m_started.load(std::memory_order_relaxed)) m_started.store(true, std::memory_order_release);
	}

	void RenderBeat(uint32_t now)
	{
		m_render.store(kValid | now, std::memory_order_release);
	}

	void Present(uint32_t now, uint32_t frame, bool replay, bool accepted)
	{
		m_attempt.store(kValid | now, std::memory_order_release);
		if (!accepted) return;
		// Keep the accepted frame, replay flag and timestamp coherent even on x86.
		const uint64_t id = static_cast<uint64_t>(frame & kFrameMask) << 32u;
		m_accepted.store(id | (replay ? kReplay : 0ull) | now, std::memory_order_release);
	}

	StallSnapshot Sample(uint32_t now) const
	{
		const auto age = [now](uint64_t stamp) -> int32_t {
			if (!stamp) return -1;
			const uint32_t diff = now - static_cast<uint32_t>(stamp);
			// The renderer can advance between sampling the clock and reading its stamp.
			return diff > INT32_MAX ? 0 : static_cast<int32_t>(diff);
		};
		const uint64_t last = m_accepted.load(std::memory_order_acquire);
		return { m_started.load(std::memory_order_acquire), age(m_render.load(std::memory_order_acquire)),
		         age(m_attempt.load(std::memory_order_acquire)), age(last),
		         static_cast<uint32_t>(last >> 32u) & kFrameMask, (last & kReplay) != 0 };
	}

private:
	static constexpr uint64_t kValid = 1ull << 32u;
	static constexpr uint64_t kReplay = 1ull << 63u;
	static constexpr uint32_t kFrameMask = 0x7fffffffu;
	std::atomic<bool> m_started{false}; // [Atomic: SimThread->Watchdog]
	std::atomic<uint64_t> m_simBeatMs{0}; // [Atomic: SimThread->Watchdog]
	std::atomic<uint64_t> m_render{0}; // [Atomic: RenderThread->Watchdog]
	std::atomic<uint64_t> m_attempt{0}, m_accepted{0}; // [Atomic: RenderThread->Watchdog]
};

alignas(64) inline StallProgress g_stallProgress{};

} // namespace mc
