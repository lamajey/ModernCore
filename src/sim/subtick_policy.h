// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>
#include <stdint.h>

namespace mc::sim {

// GTA:SA CAudioEngine::Service() (0x507750) updates all DirectSound/WASAPI buffers & mixer locks.
// Rate-limit renderless subtick audio servicing to ~100 Hz (9.0 ms floor so 100 Hz ticks with tiny
// QPC jitter still service every tick, while 500-1000 Hz PedTick never hammers DirectSound at 5-10x).
constexpr int64_t kSubtickAudioMinIntervalUs = 9000LL;

// Pacer sleep/spin split (single source of truth shared between PacerWaitUntil() and regression tests):
// Keeps spinGuard=600/1400 us and minSleep=1000/2000 us so kernel timer overshoots never drop SimHz.
struct PacerWaitPlan {
	int64_t spinGuardQpc = 0;
	int64_t minSleepQpc  = 0;
	int64_t sleep100ns   = 0;
	bool    shouldSleep  = false;
};

inline PacerWaitPlan ComputePacerWaitPlan(int64_t remQpc, int64_t qpcFreq, bool fineWake)
{
	PacerWaitPlan p{};
	if (qpcFreq <= 0 || remQpc <= 0) return p;
	p.spinGuardQpc = (qpcFreq * (fineWake ? 600LL : 1400LL)) / 1000000LL;
	p.minSleepQpc  = (qpcFreq * (fineWake ? 1000LL : 2000LL)) / 1000000LL;
	if (remQpc > p.minSleepQpc) {
		const int64_t sleepTicks = remQpc - p.spinGuardQpc;
		const int64_t s100 = (qpcFreq == 10000000LL)
			? sleepTicks
			: ((sleepTicks / qpcFreq) * 10000000LL + ((sleepTicks % qpcFreq) * 10000000LL) / qpcFreq);
		if (s100 >= 1000LL) {
			p.sleep100ns  = s100;
			p.shouldSleep = true;
		}
	}
	return p;
}

inline bool ShouldRunSubtickAudioService(int64_t nowQpc, int64_t lastAudioQpc, int64_t qpcFreq)
{
	if (qpcFreq <= 0 || lastAudioQpc <= 0)
		return true;
	const int64_t minInterval = (qpcFreq * kSubtickAudioMinIntervalUs) / 1000000LL;
	return (nowQpc - lastAudioQpc) >= minInterval;
}

// Clamp single-tick OS/AV spikes before feeding the subtick duration EMA so one hitch
// never poisons subtick scheduling for dozens of frames.
inline int64_t UpdateSubtickEmaDur(int64_t prevEmaQpc, int64_t rawSubDurQpc, int64_t renderIntervalQpc, int64_t qpcFreq)
{
	if (rawSubDurQpc < 0)
		rawSubDurQpc = 0;
	const int64_t minCap    = (qpcFreq > 0) ? ((qpcFreq * 20LL) / 1000LL) : renderIntervalQpc;
	const int64_t maxSample = (std::max)(renderIntervalQpc, minCap);
	const int64_t clamped   = (std::min)(rawSubDurQpc, maxSample);
	return (prevEmaQpc > 0) ? ((prevEmaQpc * 3LL + clamped) / 4LL) : clamped;
}

inline int64_t SubtickReserve(int64_t gridInterval, int64_t renderInterval,
                               int64_t emaSubDurQpc, int64_t renderHeadroom)
{
	if (emaSubDurQpc > 0)
		return (std::min)(emaSubDurQpc + renderHeadroom, renderInterval);
	return (std::min)(gridInterval / 2LL, renderInterval / 4LL);
}

struct SubtickStepDecision {
	bool    dueForRender  = false;
	int64_t waitTargetQpc = 0;
};

// Decides whether the next tick should be a full origIdle() render frame or a renderless subtick,
// reserving emaSubDurQpc + renderHeadroom so high-PedTick (e.g. 500 Hz) subticks never overrun
// nextRenderQpc and waiting cleanly until nextRenderQpc (enabling OS kernel sleep instead of busy-spin).
inline SubtickStepDecision DecideSubtickStep(int64_t nowQpc, int64_t nextSimQpc, int64_t nextRenderQpc,
                                             int64_t lastTimerQpc, int64_t minSafeTicks,
                                             int64_t gridInterval, int64_t renderInterval,
                                             int64_t emaSubDurQpc, int64_t renderHeadroom,
                                             int simTicksSinceRender, int maxSubticks)
{
	int64_t nextSimAt = nextSimQpc;
	if (lastTimerQpc > 0 && nextSimAt < lastTimerQpc + minSafeTicks)
		nextSimAt = lastTimerQpc + minSafeTicks;
	if (nextSimAt < nowQpc)
		nextSimAt = nowQpc;

	const int64_t subReserve = SubtickReserve(gridInterval, renderInterval, emaSubDurQpc, renderHeadroom);

	SubtickStepDecision d{};
	// With no faster player grid, a renderless step can only be the single overdue recovery step.
	// Its reservation is consumed as soon as it finishes, even if it beat the estimated duration.
	const bool recovered = gridInterval == renderInterval && simTicksSinceRender > 0;
	d.dueForRender = recovered || (nextSimAt + subReserve >= nextRenderQpc) || (simTicksSinceRender >= maxSubticks);
	if (d.dueForRender) {
		int64_t minRenderAt = nowQpc;
		if (lastTimerQpc > 0 && minRenderAt < lastTimerQpc + minSafeTicks)
			minRenderAt = lastTimerQpc + minSafeTicks;
		d.waitTargetQpc = (!recovered && nextRenderQpc > minRenderAt) ? nextRenderQpc : minRenderAt;
	} else {
		d.waitTargetQpc = nextSimAt;
	}
	return d;
}

// True when renderless subticks are too expensive relative to the frame budget to stack on top
// of an already CPU-bound full origIdle() frame (prevents SimHz/FPS collapse at both PedTick=100
// [#31220] and PedTick=500 [#75248] while keeping 1-in-32 probing for automatic recovery).
inline bool IsSubtickTooHeavyForCpuBound(uint32_t targetSimHz, uint32_t effBaseHz,
                                         int64_t simInterval, int64_t renderInterval,
                                         int64_t lastFullIdleDurQpc, int64_t emaSubDurQpc,
                                         uint8_t &heavySubProbe)
{
	if (emaSubDurQpc <= 0)
		return false;
	bool heavy = false;
	if (targetSimHz <= effBaseHz) {
		heavy = (emaSubDurQpc >= (simInterval * 7LL) / 10LL);
	} else if (lastFullIdleDurQpc > renderInterval) {
		const int64_t renderCap = (renderInterval * 4LL) / 10LL;
		const int64_t idleCap   = (lastFullIdleDurQpc * 55LL) / 100LL;
		heavy = (emaSubDurQpc >= renderCap) || (emaSubDurQpc >= idleCap);
	}
	return heavy && ((++heavySubProbe & 31u) != 0u);
}

// Advances (nextRenderQpc, nextSimQpc) after a full origIdle() frame completes.
inline void AdvanceSubtickAfterFullIdle(bool modePedTick, uint32_t targetSimHz, uint32_t effBaseHz,
                                        uint32_t renderSubmitHz, int64_t qpcFreq,
                                        int64_t tStart, int64_t tEnd, int64_t lastFullIdleDurQpc,
                                        int64_t simInterval, int64_t renderInterval, int64_t gridInterval,
                                        int64_t minSafeTicks, int64_t renderHeadroom, int64_t emaSubDurQpc,
                                        uint8_t &heavySubProbe, int64_t &nextRenderQpc, int64_t &nextSimQpc)
{
	const bool heavySubTick = IsSubtickTooHeavyForCpuBound(
		targetSimHz, effBaseHz, simInterval, renderInterval, lastFullIdleDurQpc, emaSubDurQpc, heavySubProbe);
	if (!heavySubTick && modePedTick && lastFullIdleDurQpc > renderInterval &&
	    (targetSimHz > renderSubmitHz || lastFullIdleDurQpc >= (renderInterval * 3LL) / 2LL)) {
		const int64_t cpuCapWin = (qpcFreq * ((targetSimHz > 100u) ? 12LL : 22LL)) / 1000LL;
		const int64_t oneSubWin = minSafeTicks + ((emaSubDurQpc > 0) ? emaSubDurQpc : (simInterval / 4LL)) + renderHeadroom * 2LL;
		const int64_t wantWin = (targetSimHz <= renderSubmitHz)
			? (std::min)(renderInterval, oneSubWin)
			: ((lastFullIdleDurQpc < renderInterval * 2LL)
				? (std::min)(renderInterval / 2LL, (std::max)(simInterval + minSafeTicks + renderHeadroom, emaSubDurQpc + renderHeadroom))
				: ((renderInterval >= cpuCapWin) ? renderInterval
					: (std::min)(cpuCapWin, (std::max)(renderInterval, simInterval * 3LL + minSafeTicks + renderHeadroom))));
		// An overdue frame only needs a window if DecideSubtickStep can actually fit a tick.
		// The independent minimum interval from the last timer update still applies.
		const int64_t reserve = SubtickReserve(gridInterval, renderInterval, emaSubDurQpc, renderHeadroom);
		nextRenderQpc = minSafeTicks + reserve < wantWin ? tEnd + wantWin : tEnd;
		// The full step already consumed time since CTimer ran. DecideSubtickStep guards the actual timestamp.
		nextSimQpc = (targetSimHz <= renderSubmitHz) ? tEnd : tEnd + minSafeTicks;
	} else if (heavySubTick) {
		nextRenderQpc = tEnd;
		nextSimQpc    = tEnd + minSafeTicks;
	} else {
		// A recovered frame can start before the former reservation expires.
		if (tStart < nextRenderQpc || tStart - nextRenderQpc > renderInterval) nextRenderQpc = tStart;
		nextRenderQpc += renderInterval;
		nextSimQpc    = (tStart - nextSimQpc > gridInterval / 2LL) ? (tStart + gridInterval) : (nextSimQpc + gridInterval);
	}
}

// Single hysteretic state machine deciding when CPU-bound scenes engage PedTick subticking
// (targetSimHz <= effBaseHz). Prevents every-second HUD/mode flapping and mid-stall aborts
// from lagged 500 ms MeasuredSimHz windows by combining per-frame full-idle duration with a
// minimum dwell hold after each slow observation.
struct CpuBoundPedLatch {
	bool    active       = false;
	uint8_t slowStreak   = 0u;
	uint8_t fastStreak   = 0u;
	int64_t holdUntilQpc = 0;

	void Reset()
	{
		active       = false;
		slowStreak   = 0u;
		fastStreak   = 0u;
		holdUntilQpc = 0;
	}

	bool Update(int64_t nowQpc, int64_t qpcFreq, int64_t lastFullIdleDurQpc,
	            uint32_t effBaseHz, uint32_t effPedHz, float measHz, bool budgetClamped)
	{
		if (effPedHz == 0u || effBaseHz == 0u || qpcFreq <= 0) {
			Reset();
			return false;
		}
		const int64_t basePer = qpcFreq / static_cast<int64_t>(effBaseHz);
		const int64_t slowThr = (basePer * 6LL) / 5LL;   // 1.20 * basePeriod (12.0 ms @ 100 Hz)
		const int64_t fastThr = (basePer * 19LL) / 20LL; // 0.95 * basePeriod (9.5 ms @ 100 Hz)
		const float   refHz   = static_cast<float>((std::min)(effPedHz, effBaseHz));
		const bool    durSlow = (lastFullIdleDurQpc > slowThr);
		const bool    durFast = (lastFullIdleDurQpc > 0 && lastFullIdleDurQpc < fastThr);
		const bool    hzSlow  = (measHz > 1.0f && measHz < refHz * 0.85f);
		const bool    hzOk    = (measHz <= 1.0f || measHz >= refHz * 0.95f);

		if (durSlow) {
			fastStreak = 0u;
			if (slowStreak < 255u) ++slowStreak;
		} else if (durFast) {
			slowStreak = 0u;
			if (fastStreak < 255u) ++fastStreak;
		}

		const bool slowSignal = (slowStreak >= 3u) || hzSlow || budgetClamped;
		if (slowSignal || (active && durSlow)) {
			active       = true;
			fastStreak   = 0u;
			holdUntilQpc = nowQpc + (qpcFreq * 2500LL) / 1000LL; // 2.5 s hold prevents periodic lap flapping
		} else if (active && nowQpc >= holdUntilQpc && fastStreak >= 30u && hzOk) {
			active     = false;
			slowStreak = 0u;
		}
		return active;
	}
};

} // namespace mc::sim
