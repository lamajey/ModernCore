// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0.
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
#include "core/sentinel.h"
#include "gfx/d3d11_device9.h"
#include <cstdio>

#include "gfx/d3d9_bridge.cpp"
#include <cstring>

int main()
{
	char name[160]{};
	const auto code = reinterpret_cast<uintptr_t>(&mc::gfx::DescribeModuleAt);
	mc::gfx::DescribeModuleAt(code, name, sizeof(name));
	if (!std::strstr(name, ".exe+0x") || std::strchr(name, '\\') || std::strchr(name, '/')) return 1;
	alignas(4) uint8_t thunk[8] = {0xe9, 7, 0, 0, 0};
	const auto address = reinterpret_cast<uintptr_t>(thunk);
	if (mc::gfx::InlineJumpTarget(address) != address + 12) return 2;
	thunk[0] = 0x90;
	if (mc::gfx::InlineJumpTarget(address) != 0) return 3;
	mc::gfx::DescribeModuleAt(address, name, sizeof(name));
	if (std::strcmp(name, "unknown module") != 0) return 4;
	// #173: ResolveExternalPluginDetour must return nullptr for self-module functions and accept valid external targets.
	if (mc::gfx::ResolveExternalPluginDetour(reinterpret_cast<void *>(&mc::gfx::DescribeModuleAt)) != nullptr) return 5;
	if (mc::gfx::ResolveExternalPluginDetour(reinterpret_cast<void *>(&GetTickCount)) != reinterpret_cast<void *>(&GetTickCount)) return 6;
	return 0;
}
