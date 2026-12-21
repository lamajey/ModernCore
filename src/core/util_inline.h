// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <new>
#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace mc {

inline int64_t QpcNow() noexcept
{
	LARGE_INTEGER li{};
	QueryPerformanceCounter(&li);
	return li.QuadPart;
}

inline uint32_t FloatBits(float f) noexcept
{
	uint32_t u = 0u;
	memcpy(&u, &f, sizeof(u));
	return u;
}

namespace detail {
struct PinnedThreadArgs {
	LPTHREAD_START_ROUTINE fn;
	LPVOID                 param;
	HMODULE                selfMod;
};

inline DWORD WINAPI PinnedThreadTrampoline(LPVOID raw)
{
	auto *a = static_cast<PinnedThreadArgs *>(raw);
	const LPTHREAD_START_ROUTINE fn = a->fn;
	LPVOID param = a->param;
	HMODULE mod = a->selfMod;
	delete a;
	const DWORD rc = fn ? fn(param) : 0u;
	if (mod) FreeLibraryAndExitThread(mod, rc);
	return rc;
}
} // namespace detail

// Spawns a worker thread with a self-module refcount pin so DLL unload never unmaps code under a live worker.
inline bool SpawnPinnedThread(LPTHREAD_START_ROUTINE fn, LPVOID param, SIZE_T stackSize = 0,
                              int priority = THREAD_PRIORITY_NORMAL, HANDLE *outHandle = nullptr)
{
	if (outHandle) *outHandle = nullptr;
	if (!fn) return false;
	HMODULE selfMod = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
	                   reinterpret_cast<LPCWSTR>(&detail::PinnedThreadTrampoline), &selfMod);
	auto *a = new (std::nothrow) detail::PinnedThreadArgs();
	if (!a) {
		if (selfMod) FreeLibrary(selfMod);
		return false;
	}
	a->fn = fn;
	a->param = param;
	a->selfMod = selfMod;
	HANDLE th = CreateThread(nullptr, stackSize, &detail::PinnedThreadTrampoline, a, 0, nullptr);
	if (!th) {
		if (selfMod) FreeLibrary(selfMod);
		delete a;
		return false;
	}
	if (priority != THREAD_PRIORITY_NORMAL)
		SetThreadPriority(th, priority);
	if (outHandle) *outHandle = th;
	else           CloseHandle(th);
	return true;
}

} // namespace mc
