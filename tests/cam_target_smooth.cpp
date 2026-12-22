// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "input/cam_target_smooth_patch.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

// Models GTA:SA CCam::Process (0x005273EB..0x005274AE) aiming target smoother.
double SimulateAimMaxLagJumpCm(double threshold)
{
	double pedX = 0.0, camX = 0.0, maxJump = 0.0;
	bool hasPrev = false;
	double prevLag = 0.0;
	constexpr double kVel = 0.05; // 2.5 m/s in 1/50s CTimer::ms_fTimeStep units
	for (int f = 0; f < 100; ++f) {
		const double dts[2] = { (f == 50) ? 0.44 : 0.50, (f == 50) ? 0.06 : 0.0 };
		const int n = (f == 50) ? 2 : 1;
		for (int i = 0; i < n; ++i) {
			const double dt = dts[i];
			pedX += kVel * dt;
			if (dt < threshold) {
				camX = pedX;
			} else {
				const double k = std::pow(0.9, dt);
				camX = k * camX + (1.0 - k) * pedX;
			}
		}
		const double lag = pedX - camX;
		if (f >= 40 && hasPrev) {
			const double jump = std::fabs(lag - prevLag);
			if (jump > maxJump) maxJump = jump;
		}
		prevLag = lag;
		hasPrev = true;
	}
	return maxJump * 100.0;
}

bool TestPatchAndRestoreBytes()
{
	// Synthetic fcomp dword ptr [0x00858CC4] site in writable memory.
	uint8_t code[6] = { 0xD8u, 0x1Du, 0xC4u, 0x8Cu, 0x85u, 0x00u };
	const float *thrPtr = mc::input::CamTargetSmoothMinTimeStepPtr();
	if (!thrPtr || *thrPtr <= 0.0f || *thrPtr >= 0.01f) {
		std::printf("FAIL: invalid threshold %.6f\n", thrPtr ? *thrPtr : -1.0f);
		return false;
	}
	// Mismatched bytes must be rejected cleanly.
	uint8_t bad[6] = { 0x90u, 0x90u, 0xC4u, 0x8Cu, 0x85u, 0x00u };
	if (mc::input::PatchCamTargetSmoothAt(reinterpret_cast<uintptr_t>(bad), thrPtr, 0x00858CC4u)) {
		std::puts("FAIL: patched mismatched bytes");
		return false;
	}
	// Matching bytes must patch operand to thrPtr and restore cleanly.
	if (!mc::input::PatchCamTargetSmoothAt(reinterpret_cast<uintptr_t>(code), thrPtr, 0x00858CC4u)) {
		std::puts("FAIL: failed to patch valid fcomp site");
		return false;
	}
	uint32_t patchedAddr = 0u;
	std::memcpy(&patchedAddr, code + 2, 4);
	if (code[0] != 0xD8u || code[1] != 0x1Du ||
	    patchedAddr != static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thrPtr))) {
		std::puts("FAIL: patched operand mismatch");
		return false;
	}
	if (!mc::input::RestoreCamTargetSmoothAt(reinterpret_cast<uintptr_t>(code), thrPtr, 0x00858CC4u)) {
		std::puts("FAIL: restore failed");
		return false;
	}
	uint32_t restoredAddr = 0u;
	std::memcpy(&restoredAddr, code + 2, 4);
	if (restoredAddr != 0x00858CC4u) {
		std::puts("FAIL: restored operand mismatch");
		return false;
	}
	return true;
}

} // namespace

int main()
{
	const double stockJumpCm = SimulateAimMaxLagJumpCm(0.2);
	const double fixedJumpCm = SimulateAimMaxLagJumpCm(*mc::input::CamTargetSmoothMinTimeStepPtr());
	if (stockJumpCm < 30.0) {
		std::printf("FAIL: expected large stock snap, got %.3f cm\n", stockJumpCm);
		return 1;
	}
	if (fixedJumpCm > 1.0) {
		std::printf("FAIL: expected smooth aiming with 0.001f threshold, got %.3f cm\n", fixedJumpCm);
		return 1;
	}
	if (!TestPatchAndRestoreBytes()) return 1;
	std::printf("CamTargetSmooth: stockSnap=%.2fcm -> fixed=%.3fcm, byte patch+restore OK\n",
	            stockJumpCm, fixedJumpCm);
	return 0;
}
