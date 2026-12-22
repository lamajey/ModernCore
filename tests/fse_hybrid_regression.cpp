// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #24:
//   FPS drop when enabling Exclusive Fullscreen (/mc fse 1) on cross-adapter Hybrid / Optimus / MSHybrid laptops
//   (#71159, #77337 arsumone RTX 5060 Laptop + AMD Radeon 780M; #78163, #76795, #75496, #76735).
//   (A) Cross-adapter display topology classification via VidPN active path LUIDs vs render adapter LUID,
//       fixing 0/1237 hybrid detection when DXGI EnumOutputs(0) succeeds on MSHybrid dGPUs.
//   (B) Exclusive Fullscreen policy keeping Borderless Flip + DXGI_PRESENT_ALLOW_TEARING (CASO DirectFlip)
//       on cross-adapter displays while preserving True Hardware FSE on direct-wired desktops / MUX / external HDMI.
//   (C) Hybrid Present pace delay decaying cleanly at fast CASO Present times (0.34-0.38 ms) without stalling.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <windows.h>
#include <dxgi.h>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "dxgi.lib")

#include "gfx/presenter_pace_policy.h"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "[FAIL] ");
		vfprintf(stderr, fmt, ap);
		fprintf(stderr, "\n");
		va_end(ap);
	}
}

void TestCrossAdapterTopologyClassification()
{
	using mc::gfx::DisplayLuid;
	using mc::gfx::DisplayPathLuid;
	using mc::gfx::IsCrossAdapterDisplayTopology;

	const DisplayLuid kNvDgpu { 0x000158D5u, 0 };
	const DisplayLuid kAmdIgpu{ 0x00014210u, 0 };

	// Case 1 (#71159 / #77337 arsumone): RTX 5060 Laptop dGPU renders, AMD Radeon 780M drives internal 1920x1200@165Hz.
	// DXGI EnumOutputs(0) succeeds on MSHybrid (adapterHasOutputs == true), yet active VidPN path belongs to iGPU!
	{
		const DisplayPathLuid paths[1] = { { kAmdIgpu, kAmdIgpu } };
		DisplayLuid dispOut{};
		const bool hybrid = IsCrossAdapterDisplayTopology(false, 3072u, true, kNvDgpu, paths, 1u, &dispOut);
		Check(hybrid, "#71159/#77337 Optimus/MSHybrid (dGPU hasOut=1, VidPN panel on iGPU) MUST classify as cross-adapter");
		Check(dispOut == kAmdIgpu, "Reported display LUID must match iGPU panel owner (got %08X:%08X)", dispOut.high, dispOut.low);
	}

	// Case 2: Desktop with discrete GPU wired to monitor + unused CPU iGPU (e.g. RTX 5060 Ti + unused AMD Radeon).
	// Active VidPN path belongs to NVIDIA dGPU -> MUST NOT false-positive as hybrid!
	{
		const DisplayPathLuid paths[1] = { { kNvDgpu, kNvDgpu } };
		DisplayLuid dispOut{};
		const bool hybrid = IsCrossAdapterDisplayTopology(false, 16384u, true, kNvDgpu, paths, 1u, &dispOut);
		Check(!hybrid, "Direct-wired desktop GPU (VidPN path LUID == renderLuid) must NOT classify as cross-adapter");
		Check(dispOut == kNvDgpu, "Direct-wired display LUID must match renderLuid");
	}

	// Case 3: Laptop with hardware MUX switched to dGPU OR external HDMI/DP monitor wired directly to NVIDIA dGPU.
	{
		const DisplayPathLuid paths[1] = { { kNvDgpu, kNvDgpu } };
		const bool hybrid = IsCrossAdapterDisplayTopology(false, 8192u, true, kNvDgpu, paths, 1u, nullptr);
		Check(!hybrid, "Laptop external/MUX direct-wired dGPU output must NOT classify as cross-adapter");
	}

	// Case 4: Cloned display (source on dGPU, one cloned target on iGPU panel) -> cross-adapter scanout present.
	{
		const DisplayPathLuid paths[2] = { { kNvDgpu, kNvDgpu }, { kNvDgpu, kAmdIgpu } };
		DisplayLuid dispOut{};
		const bool hybrid = IsCrossAdapterDisplayTopology(false, 8192u, true, kNvDgpu, paths, 2u, &dispOut);
		Check(hybrid && dispOut == kAmdIgpu, "Cloned output with cross-adapter target must classify as cross-adapter");
	}

	// Case 5: Virtual GPU (Parallels / VMware / WARP) -> never hybrid even with mismatched/missing paths.
	{
		const DisplayPathLuid paths[1] = { { kAmdIgpu, kAmdIgpu } };
		const bool hybrid = IsCrossAdapterDisplayTopology(true, 4096u, false, kNvDgpu, paths, 1u, nullptr);
		Check(!hybrid, "Virtual GPU must never classify as cross-adapter hybrid");
	}

	// Case 6: Fallback when QueryDisplayConfig returns 0 matched paths (e.g. Wine / RDP / legacy driver).
	{
		const bool noOutBigVram = IsCrossAdapterDisplayTopology(false, 4096u, false, kNvDgpu, nullptr, 0u, nullptr);
		const bool hasOutBigVram = IsCrossAdapterDisplayTopology(false, 4096u, true, kNvDgpu, nullptr, 0u, nullptr);
		const bool noOutLowVram = IsCrossAdapterDisplayTopology(false, 256u, false, kNvDgpu, nullptr, 0u, nullptr);
		Check(noOutBigVram, "Fallback with 0 paths + no outputs + >=512MB VRAM must classify as hybrid");
		Check(!hasOutBigVram, "Fallback with 0 paths + outputs present must not classify as hybrid");
		Check(!noOutLowVram, "Fallback with 0 paths + <512MB VRAM must not classify as hybrid");
	}
}

void TestExclusiveFullscreenPolicy()
{
	using mc::gfx::EvaluateExclusiveFullscreenPolicy;
	using mc::gfx::ExclusiveFullscreenPolicyInput;
	using mc::gfx::FseModeAction;

	// Case 1 (#71159 / #77337): Cross-adapter hybrid laptop with /mc fse 1 + AllowTearing=1 + tearing swapchain.
	// MUST keep Borderless Flip + ALLOW_TEARING (CASO) instead of entering emulated cross-adapter FSE!
	{
		ExclusiveFullscreenPolicyInput in{};
		in.wantConfigFse       = true;
		in.focused             = true;
		in.userWindowed        = false;
		in.crossAdapterDisplay = true;
		in.swapChainHasTearing = true;
		in.allowTearing        = true;
		const FseModeAction act = EvaluateExclusiveFullscreenPolicy(in);
		Check(act == FseModeAction::kKeepBorderlessFlipTearing,
		      "#71159/#77337 cross-adapter display with tearing MUST keep Borderless Flip + ALLOW_TEARING (got %u)",
		      static_cast<unsigned>(act));

		// #165: When Stage 2 VSync recovery proved cross-adapter Borderless Flip tearing stayed VSync-locked,
		// permit escalating to FSE while keeping default Win11 CASO (crossAdapterTearingBroken=false) untouched.
		in.crossAdapterTearingBroken = true;
		Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kEnterExclusiveFullscreen,
		      "#165 cross-adapter display with proven broken tearing must escalate to FSE");
		Check(mc::gfx::ExclusiveFullscreenOwnsDisplayMode(true, true, true, true, true),
		      "#165 display mode ownership must follow crossAdapterTearingBroken escalation");
	}

	// Case 2: Direct-wired desktop GPU or laptop MUX/external dGPU display with /mc fse 1 -> MUST enter True FSE!
	{
		ExclusiveFullscreenPolicyInput in{};
		in.wantConfigFse       = true;
		in.focused             = true;
		in.userWindowed        = false;
		in.crossAdapterDisplay = false;
		in.swapChainHasTearing = true;
		in.allowTearing        = true;
		const FseModeAction act = EvaluateExclusiveFullscreenPolicy(in);
		Check(act == FseModeAction::kEnterExclusiveFullscreen,
		      "Direct-wired GPU MUST enter True Hardware FSE when /mc fse 1 is enabled (got %u)",
		      static_cast<unsigned>(act));
	}

	// Case 3: Cross-adapter display with VSync requested (allowTearing=false) or legacy non-tearing swapchain -> allow FSE.
	{
		ExclusiveFullscreenPolicyInput in{};
		in.wantConfigFse       = true;
		in.focused             = true;
		in.userWindowed        = false;
		in.crossAdapterDisplay = true;
		in.swapChainHasTearing = true;
		in.allowTearing        = false;
		Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kEnterExclusiveFullscreen,
		      "Cross-adapter display with allowTearing=false should permit FSE");

		in.allowTearing        = true;
		in.swapChainHasTearing = false;
		Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kEnterExclusiveFullscreen,
		      "Cross-adapter display without tearing swapchain should permit FSE");
	}

	// Case 4: Unfocused / windowed / config disabled -> kBorderlessWindowed.
	{
		ExclusiveFullscreenPolicyInput in{};
		in.wantConfigFse       = true;
		in.focused             = false;
		in.crossAdapterDisplay = false;
		in.swapChainHasTearing = true;
		in.allowTearing        = true;
		Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kBorderlessWindowed, "Unfocused must exit FSE");

		in.focused      = true;
		in.userWindowed = true;
		Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kBorderlessWindowed, "User windowed must not enter FSE");

		in.userWindowed  = false;
		in.wantConfigFse = false;
		Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kBorderlessWindowed, "Config FSE=0 must stay Borderless");
	}
}

void TestDisplayModeOwnership()
{
	using namespace mc::gfx;

	// Hybrid laptop, FSE=1, 1280x720 on a 1920x1200 panel: FSE is never entered, so DXGI switches nothing
	// and the 720p window stayed in the top-left corner unless the emulated path changes the mode.
	Check(!ExclusiveFullscreenOwnsDisplayMode(true, true, true, true),
	      "Hybrid Borderless Flip must leave the display mode to the emulated fullscreen path");
	Check(ExclusiveFullscreenOwnsDisplayMode(true, false, true, true),
	      "Direct-wired FSE must keep the display mode under DXGI control");

	// Exactly one path owns the mode: ownership must match whether a focused game enters real FSE.
	for (unsigned m = 0u; m < 16u; ++m) {
		const bool cfg = (m & 1u) != 0u, cross = (m & 2u) != 0u, tear = (m & 4u) != 0u, allow = (m & 8u) != 0u;
		const bool enters = EvaluateExclusiveFullscreenPolicy({ cfg, true, false, cross, tear, allow }) ==
		                    FseModeAction::kEnterExclusiveFullscreen;
		Check(ExclusiveFullscreenOwnsDisplayMode(cfg, cross, tear, allow) == enters,
		      "Display mode ownership differs from FSE entry (mask=%u)", m);
	}
}

void TestHybridPresentPaceDecayForCaso()
{
	using mc::gfx::UpdateHybridPresentPaceDelayMs;

	// Case 1 (#77337 CASO steady state: Pres = 0.35 ms): after a single transient 1.8 ms spike raises delay > 0.30 ms,
	// steady-state 0.35 ms Presents MUST decay delay back to 0.0 ms instead of trapping Replay pacing forever!
	float delay = 0.0f;
	delay = UpdateHybridPresentPaceDelayMs(delay, 1.80f);
	Check(delay >= 0.30f, "Transient 1.8ms Present stall should raise pace delay (got %.3f)", delay);
	for (int i = 0; i < 32; ++i)
		delay = UpdateHybridPresentPaceDelayMs(delay, 0.35f);
	Check(delay == 0.0f, "#77337 CASO steady-state 0.35ms Present MUST decay pace delay back to 0.0ms (stuck at %.3f)", delay);

	// Case 2 (#50260 Optimus stall protection invariant): sustained 2.5 ms Present stalls must climb & cap at 4.0 ms.
	delay = 0.0f;
	for (int i = 0; i < 20; ++i)
		delay = UpdateHybridPresentPaceDelayMs(delay, 2.50f);
	Check(delay >= 3.99f && delay <= 4.01f, "#50260 sustained 2.5ms Present stalls must ramp pace delay to 4.0ms (got %.3f)", delay);
}

void TestLiveWin32CcdSmoke()
{
	// Read-only hardware sanity check: QueryDisplayConfig active paths can be matched against primary monitor GDI name.
	UINT32 np = 0u, nm = 0u;
	if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || np == 0u)
		return;
	std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
	std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS)
		return;
	HMONITOR hMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
	MONITORINFOEXW mi{};
	mi.cbSize = sizeof(mi);
	if (!hMon || !GetMonitorInfoW(hMon, &mi))
		return;
	std::vector<mc::gfx::DisplayPathLuid> matched;
	for (UINT32 i = 0u; i < np; ++i) {
		DISPLAYCONFIG_SOURCE_DEVICE_NAME sdn{};
		sdn.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
		sdn.header.size      = sizeof(sdn);
		sdn.header.adapterId = paths[i].sourceInfo.adapterId;
		sdn.header.id        = paths[i].sourceInfo.id;
		if (DisplayConfigGetDeviceInfo(&sdn.header) == ERROR_SUCCESS &&
		    wcscmp(sdn.viewGdiDeviceName, mi.szDevice) == 0) {
			mc::gfx::DisplayPathLuid pl{};
			pl.sourceLuid = { static_cast<uint32_t>(paths[i].sourceInfo.adapterId.LowPart),
			                  static_cast<int32_t>(paths[i].sourceInfo.adapterId.HighPart) };
			pl.targetLuid = { static_cast<uint32_t>(paths[i].targetInfo.adapterId.LowPart),
			                  static_cast<int32_t>(paths[i].targetInfo.adapterId.HighPart) };
			matched.push_back(pl);
		}
	}
	Check(!matched.empty(), "Live CCD QueryDisplayConfig must match primary monitor %ls", mi.szDevice);
}

} // namespace

int main()
{
	TestCrossAdapterTopologyClassification();
	TestExclusiveFullscreenPolicy();
	TestDisplayModeOwnership();
	TestHybridPresentPaceDecayForCaso();
	TestLiveWin32CcdSmoke();
	if (g_fails != 0) {
		fprintf(stderr, "fse_hybrid_regression: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("fse_hybrid_regression: PASS (Issue #24 cross-adapter VidPN detection, FSE vs Borderless Flip+Tearing policy, CASO pace decay)\n");
	return 0;
}
