// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc {

enum class LifecycleEvent : uint8_t {
	Boot = 1,
	CreateDevice,
	Reset,
	PresentFirst,
	AltTabOut,
	AltTabIn,
	Resize,
	TdrDetected,
	TdrRecovered,
	Degrade,
	VaTrim,
	F8Readback,
	CpuReadback,
	Shutdown,
};

void LogInit();
void LogMarkShutdown() noexcept;
bool StartupDiagnosticsEnabled() noexcept;
void LogDiagnosticProcessExit() noexcept;
void LogShutdown();
void LogInfo(const char *fmt, ...);
void LogWarn(const char *fmt, ...);
void LogError(const char *fmt, ...);

// "0x1234ABCD (d3d9.dll+0x1ABCD)" - names the module that owns an address, "?" when it has none.
void AppendModForAddr(char *buf, size_t cap, uintptr_t addr);

// Lock-free 64-entry lifecycle ring flushed on unhandled exceptions without blocking CrashInfo.
void RecordLifecycle(LifecycleEvent ev, uint32_t data0 = 0, uint32_t data1 = 0);
void InstallPassiveCrashObserver();
void SehProbeEnter() noexcept;
void SehProbeLeave() noexcept;
struct ScopedSehProbe {
	ScopedSehProbe() noexcept { SehProbeEnter(); }
	~ScopedSehProbe() noexcept { SehProbeLeave(); }
};

// Lightweight background hang watchdog: if SimThread stops ticking for >= 8s while not minimized,
// captures SimThread + RenderThread stacks and auto-uploads [AUTO-HANG] report.
void HangWatchdogStart(void *hwnd, void *renderThread);
void HangWatchdogBeat();
void HangWatchdogStop();

} // namespace mc
