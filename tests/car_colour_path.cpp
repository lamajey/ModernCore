// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#ifdef MC_NV13_TEST
#pragma comment(lib, "build/nv13/obj/moderncore_test.lib")
#else
#pragma comment(lib, "build/obj/moderncore_test.lib")
#endif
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
#include <cstdio>

int main()
{
#ifdef MC_NV13_TEST
	const bool expected = true;
#else
	const bool expected = false;
#endif
	if (mc::retained::ShouldRouteCurCarToPassthrough(0u, 0u) != expected) {
		std::fprintf(stderr, "Unexpected vehicle lighting route for this build\n");
		return 1;
	}
	return 0;
}
