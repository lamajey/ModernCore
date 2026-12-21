// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

struct TelemetrySnapshot {
	float    renderFps      = 0.0f;
	float    fps1PctLow     = 0.0f;
	float    fps01PctLow    = 0.0f;
	float    renderMs       = 0.0f;
	float    gpuMs          = 0.0f;
	float    simHz          = 0.0f;
	float    simMs          = 0.0f;
	float    hiZCullPct     = 0.0f;
	uint32_t level          = 1u;
	uint32_t freeVaMB       = 0u;
	uint32_t drawsRigid     = 0u;
	uint32_t drawsSkin      = 0u;
	uint32_t drawsIm3D      = 0u;
	uint32_t drawsPass      = 0u;
	uint32_t drawsWorldText = 0u;
};

struct UiOverlayState {
	bool    hudVisible   = false;
	bool    menuOpen     = false;
};

void TelemetrySetRenderMetrics(float fps, float low1, float low01, float renderMs, float gpuMs);
void TelemetrySetSimMetrics(float simHz, float simMs);
void TelemetrySetHiZCullPct(float cullPct);
void TelemetryRecordHiZBuild(bool msaa);
uint32_t TelemetryTakeHiZBuilds(bool msaa);
void TelemetryRecordHiZOcclusionPct(float pct);
float TelemetryTakeHiZOcclusionPct();
void TelemetrySetDrawsAndVa(uint32_t rigid, uint32_t skin, uint32_t im3d, uint32_t pass,
                            uint32_t worldText, uint32_t level, uint32_t freeVaMB);
void TelemetryRead(TelemetrySnapshot &out);
float TelemetryGetSimMs();

void UiSetHudVisible(bool vis);
bool UiIsHudVisible();
void UiSetMenuOpen(bool open);
bool UiIsMenuOpen();
void UiReadState(UiOverlayState &out);
void SetDisplayRefreshHz(uint32_t hz);
uint32_t GetDisplayRefreshHz();

} // namespace mc
