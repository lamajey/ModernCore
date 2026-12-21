// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

struct HitchFrameSample {
	uint64_t frameId  = 0;
	float    dtMs     = 0.0f;
	float    execMs   = 0.0f;
	float    presMs   = 0.0f;
	float    simMs    = 0.0f;
	uint32_t cmdBytes = 0;
	uint32_t dRb      = 0;
	uint32_t dFull    = 0;
	uint32_t dNoow    = 0;
	uint32_t dFnt     = 0;
};

// Records DXGI adapter info once at D3D11Presenter::Init for /debug reports (POD-only; DXGI stays in src/gfx/).
void IssueReportRecordGpuInfo(const char *adapterNameUtf8, uint32_t vendorId, uint32_t deviceId, uint32_t vramMB);

// Records per-frame timing into a lock-free ring and triggers a silent auto-hitch report on real spikes.
void IssueReportRecordFrameTiming(const HitchFrameSample &sample, bool focused);

// Suppresses false hitch triggers right after a D3D9/DXGI device reset.
void IssueReportNotifyDeviceReset();

// Uploads a completed debug session file (customDumpPath) + text logs to the report server.
void IssueReportSubmitWithDumpAsync(const char *descriptionAnsi, const char *customDumpPath, bool silent = false);

// Called on main/Sim thread (UiTick) to flush completed report status message to SA-MP chat safely.
void IssueReportPollChatStatus();

// Called from PassiveCrashVeh on unhandled crash: spawns a fresh OS thread (safe even on stack overflow)
// to upload ModernCore_crash.log + ModernCore.log + modules.txt and waits briefly for completion.
void IssueReportNotifyCrashImmediate(const char *summary);

// Called at startup after LogInit: if a previous crash left ModernCore_crash.pending behind,
// uploads it asynchronously in the background (100% Loader-Lock safe).
void IssueReportUploadPendingCrashAsync();

// Uploads boot failure / L1 passive fallback / runtime degrade logs automatically (1-shot per session).
void IssueReportNotifyBootOrDegradeAsync(const char *tag, const char *reason);

} // namespace mc
