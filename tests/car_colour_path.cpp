// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "retained/car_envmap.h"
#include "core/config.h"
#include <cstdio>
#include <initializer_list>

int main()
{
	for (const auto mode : {0u, 1u, 2u}) {
		mc::g_cfg.ambientOcclusion = mode;
		if (mc::retained::ShouldRouteCurCarToPassthrough(0u, 0u)) {
			std::fprintf(stderr, "AO mode %u bypassed ModernCore vehicle capture without an external hook\n", mode);
			return 1;
		}
	}
	return 0;
}
