// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "arizona_api_cache.h"

#include "../core/config.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/sentinel.h"

#include <atomic>
#include <intrin.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace mc::sim {

namespace {

using GetModuleHandleAFn   = HMODULE(WINAPI *)(LPCSTR);
using GetModuleHandleWFn   = HMODULE(WINAPI *)(LPCWSTR);
using GetFileAttributesAFn = DWORD(WINAPI *)(LPCSTR);
using GetFileAttributesWFn = DWORD(WINAPI *)(LPCWSTR);

using LdrDllNotifyFn               = VOID(CALLBACK *)(ULONG reason, const void *data, PVOID ctx);
using LdrRegisterDllNotificationFn = LONG(NTAPI *)(ULONG flags, LdrDllNotifyFn fn, PVOID ctx, PVOID *cookie);

constexpr DWORD kCacheTtlMs = 500u;
constexpr int   kModSlots   = 256;
constexpr int   kMaxModLen  = 128;
constexpr int   kFileSlots  = 1024;
constexpr int   kMaxPathLen = 260;

GetModuleHandleAFn   g_origGetModHandle  = nullptr;
GetModuleHandleWFn   g_origGetModHandleW = nullptr;
GetFileAttributesAFn g_origGetFileAttr   = nullptr;
GetFileAttributesWFn g_origGetFileAttrW  = nullptr;
DWORD                g_mainThreadId      = 0;
PVOID                g_ldrCookie         = nullptr;
std::atomic<LONG>    g_dllEpoch{ 1 };
bool                 g_ldrNotifyOk       = false;
bool                 g_installed         = false;

template <typename CharT>
inline uint32_t LowerChar(CharT ch)
{
	if constexpr (sizeof(CharT) == 1) {
		unsigned char c = static_cast<unsigned char>(ch);
		return (c >= 'A' && c <= 'Z') ? static_cast<uint32_t>(c | 0x20u) : static_cast<uint32_t>(c);
	} else {
		uint16_t c = static_cast<uint16_t>(ch);
		return (c >= L'A' && c <= L'Z') ? static_cast<uint32_t>(c | 0x20u) : static_cast<uint32_t>(c);
	}
}

template <typename CharT, int MaxLen>
inline bool HashCi(const CharT *p, uint32_t &outHash, uint16_t &outLen)
{
	uint32_t h = 2166136261u;
	for (uint16_t n = 0; n < static_cast<uint16_t>(MaxLen); ++n) {
		const CharT raw = p[n];
		if (raw == 0) {
			if (n == 0u) return false;
			outHash = h;
			outLen  = n;
			return true;
		}
		h = (h ^ LowerChar(raw)) * 16777619u;
	}
	return false;
}

template <typename CharT>
inline bool EqualCi(const CharT *a, const CharT *b, uint16_t len)
{
	for (uint16_t i = 0; i < len; ++i) {
		if (LowerChar(a[i]) != LowerChar(b[i]))
			return false;
	}
	return true;
}

template <typename CharT, typename RetT, int Slots, int MaxLen, bool UseEpoch>
struct WinApiTwoWayCache {
	static constexpr int kMask = Slots - 1;
	struct Slot {
		uint32_t hash      = 0;
		uint16_t len       = 0;
		bool     used      = false;
		bool     confirmed = false;
		LONG     epoch     = 0;
		DWORD    time      = 0;
		RetT     value{};
		DWORD    lastErr   = 0;
		CharT    key[MaxLen]{};
	};
	Slot slots[Slots]{};

	template <typename CallOrigFn, typename IsFailFn>
	RetT Query(const CharT *key, CallOrigFn callOrig, IsFailFn isFail)
	{
		uint32_t hash = 0;
		uint16_t len  = 0;
		if (!HashCi<CharT, MaxLen>(key, hash, len))
			return callOrig(key);

		const DWORD now   = GetTickCount();
		const LONG  epoch = UseEpoch ? g_dllEpoch.load(std::memory_order_acquire) : 0;
		const int   idx0  = static_cast<int>(hash & kMask);
		const int   idx1  = (idx0 + 1) & kMask;

		Slot *match = nullptr;
		if (slots[idx0].used && slots[idx0].hash == hash && slots[idx0].len == len &&
		    EqualCi(slots[idx0].key, key, len)) {
			match = &slots[idx0];
		} else if (slots[idx1].used && slots[idx1].hash == hash && slots[idx1].len == len &&
		           EqualCi(slots[idx1].key, key, len)) {
			match = &slots[idx1];
		}

		const bool matchFresh = match && (!UseEpoch || match->epoch == epoch) && (now - match->time) < kCacheTtlMs;
		if (matchFresh) {
			if (match->confirmed) {
				if (isFail(match->value))
					__writefsdword(0x34u, match->lastErr);
				return match->value;
			}
			const RetT  val = callOrig(key);
			const DWORD err = isFail(val) ? __readfsdword(0x34u) : 0u;
			if (val == match->value) {
				match->confirmed = true;
			} else {
				match->value     = val;
				match->lastErr   = err;
				match->confirmed = false;
			}
			if constexpr (UseEpoch) match->epoch = g_dllEpoch.load(std::memory_order_acquire);
			match->time = now;
			return val;
		}

		const RetT  val = callOrig(key);
		const DWORD err = isFail(val) ? __readfsdword(0x34u) : 0u;

		Slot *dst = match;
		if (!dst) {
			auto stale = [&](const Slot &s) {
				return !s.used || (UseEpoch && s.epoch != epoch) || (now - s.time) >= kCacheTtlMs;
			};
			if (stale(slots[idx0]))      dst = &slots[idx0];
			else if (stale(slots[idx1])) dst = &slots[idx1];
			else dst = (static_cast<int32_t>(slots[idx0].time - slots[idx1].time) <= 0) ? &slots[idx0] : &slots[idx1];
		}

		dst->hash      = hash;
		dst->len       = len;
		dst->used      = true;
		dst->confirmed = false;
		if constexpr (UseEpoch) dst->epoch = g_dllEpoch.load(std::memory_order_acquire);
		dst->time      = now;
		dst->value     = val;
		dst->lastErr   = err;
		memcpy(dst->key, key, static_cast<size_t>(len) * sizeof(CharT));
		dst->key[len] = 0;
		return val;
	}
};

WinApiTwoWayCache<char,    HMODULE, kModSlots,  kMaxModLen,  true>  g_modCacheA;
WinApiTwoWayCache<wchar_t, HMODULE, kModSlots,  kMaxModLen,  true>  g_modCacheW;
WinApiTwoWayCache<char,    DWORD,   kFileSlots, kMaxPathLen, false> g_fileCacheA;
WinApiTwoWayCache<wchar_t, DWORD,   kFileSlots, kMaxPathLen, false> g_fileCacheW;

bool IsArizonaLauncherOnly()
{
	if (GetModuleHandleA("aggmain.asi") != nullptr || GetModuleHandleA("azmp.dll") != nullptr)
		return false;
	if (GetModuleHandleA("ModernFpsBoost.asi") != nullptr)
		return false;
	return SentinelEnv().hasArizona ||
	       GetModuleHandleA("arizona.asi") != nullptr ||
	       GetModuleHandleA("_chat.asi") != nullptr ||
	       GetModuleHandleA("AZVoice.asi") != nullptr;
}

inline int32_t Rel32(const void *from, const void *to)
{
	return static_cast<int32_t>(reinterpret_cast<intptr_t>(to) - (reinterpret_cast<intptr_t>(from) + 5));
}

VOID CALLBACK OnDllNotify(ULONG, const void *, PVOID)
{
	g_dllEpoch.fetch_add(1, std::memory_order_release);
}

HMODULE WINAPI HkGetModuleHandleA(LPCSTR name)
{
	if (!name) {
		const auto *peb = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(__readfsdword(0x30u)));
		return *reinterpret_cast<HMODULE const *>(peb + 8);
	}
	if (!g_ldrNotifyOk || GetCurrentThreadId() != g_mainThreadId)
		return g_origGetModHandle(name);
	return g_modCacheA.Query(name, g_origGetModHandle, [](HMODULE h) { return h == nullptr; });
}

HMODULE WINAPI HkGetModuleHandleW(LPCWSTR name)
{
	if (!name) {
		const auto *peb = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(__readfsdword(0x30u)));
		return *reinterpret_cast<HMODULE const *>(peb + 8);
	}
	if (!g_ldrNotifyOk || GetCurrentThreadId() != g_mainThreadId)
		return g_origGetModHandleW(name);
	return g_modCacheW.Query(name, g_origGetModHandleW, [](HMODULE h) { return h == nullptr; });
}

DWORD WINAPI HkGetFileAttributesA(LPCSTR path)
{
	if (!path || GetCurrentThreadId() != g_mainThreadId)
		return g_origGetFileAttr(path);
	return g_fileCacheA.Query(path, g_origGetFileAttr, [](DWORD a) { return a == INVALID_FILE_ATTRIBUTES; });
}

DWORD WINAPI HkGetFileAttributesW(LPCWSTR path)
{
	if (!path || GetCurrentThreadId() != g_mainThreadId)
		return g_origGetFileAttrW(path);
	return g_fileCacheW.Query(path, g_origGetFileAttrW, [](DWORD a) { return a == INVALID_FILE_ATTRIBUTES; });
}

bool InstallHotpatch(uint8_t *fn, const void *hookFn, void **outOrig)
{
	if (!fn || !hookFn || !outOrig || !IsReadableRange(fn - 5, 10))
		return false;
	if (fn[0] != 0x8Bu || fn[1] != 0xFFu || fn[2] != 0x55u || fn[3] != 0x8Bu || fn[4] != 0xECu)
		return false;

	bool hasPad = true;
	for (int i = -5; i < 0; ++i) {
		if (fn[i] != 0xCCu && fn[i] != 0x90u) {
			hasPad = false;
			break;
		}
	}

	__try {
		if (hasPad) {
			*outOrig = fn + 2;
			DWORD oldProt = 0;
			if (!VirtualProtect(fn - 5, 7, PAGE_EXECUTE_READWRITE, &oldProt))
				return false;
			uint8_t jmp5[5] = { 0xE9u, 0, 0, 0, 0 };
			const int32_t rel = Rel32(fn - 5, hookFn);
			memcpy(jmp5 + 1, &rel, 4);
			memcpy(fn - 5, jmp5, 5);
			FlushInstructionCache(GetCurrentProcess(), fn - 5, 5);
			const short prev = _InterlockedCompareExchange16(
				reinterpret_cast<volatile short *>(fn), static_cast<short>(0xF9EB), static_cast<short>(0xFF8B));
			VirtualProtect(fn - 5, 7, oldProt, &oldProt);
			FlushInstructionCache(GetCurrentProcess(), fn - 5, 7);
			return prev == static_cast<short>(0xFF8B);
		}

		auto *tramp = static_cast<uint8_t *>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!tramp)
			return false;
		memcpy(tramp, fn, 5);
		tramp[5] = 0xE9u;
		const int32_t back = Rel32(tramp + 5, fn + 5);
		memcpy(tramp + 6, &back, 4);
		FlushInstructionCache(GetCurrentProcess(), tramp, 10);
		*outOrig = tramp;

		DWORD oldProt = 0;
		if (!VirtualProtect(fn, 8, PAGE_EXECUTE_READWRITE, &oldProt))
			return false;
		long long curQ = 0;
		long long newQ = 0;
		memcpy(&curQ, fn, 8);
		newQ = curQ;
		uint8_t jmp5[5] = { 0xE9u, 0, 0, 0, 0 };
		const int32_t rel = Rel32(fn, hookFn);
		memcpy(jmp5 + 1, &rel, 4);
		memcpy(&newQ, jmp5, 5);
		const long long prevQ = _InterlockedCompareExchange64(reinterpret_cast<volatile long long *>(fn), newQ, curQ);
		VirtualProtect(fn, 8, oldProt, &oldProt);
		FlushInstructionCache(GetCurrentProcess(), fn, 8);
		return prevQ == curQ;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

uint8_t *ResolveKernelApi(const char *exportName)
{
	if (HMODULE kb = GetModuleHandleA("kernelbase.dll")) {
		if (auto *p = reinterpret_cast<uint8_t *>(GetProcAddress(kb, exportName)))
			return p;
	}
	if (HMODULE k32 = GetModuleHandleA("kernel32.dll")) {
		if (auto *p = reinterpret_cast<uint8_t *>(GetProcAddress(k32, exportName)))
			return p;
	}
	return nullptr;
}

} // namespace

void InstallArizonaApiCaches()
{
	if (g_installed)
		return;
	if (!g_cfg.arizonaCpuOpt) {
		LogInfo("ArizonaApiCaches: disabled in ModernCore.ini");
		return;
	}
	if (!IsArizonaLauncherOnly())
		return;

	g_installed    = true;
	g_mainThreadId = GetCurrentThreadId();

	if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
		auto regFn = reinterpret_cast<LdrRegisterDllNotificationFn>(GetProcAddress(ntdll, "LdrRegisterDllNotification"));
		if (regFn && regFn(0, &OnDllNotify, nullptr, &g_ldrCookie) == 0)
			g_ldrNotifyOk = true;
	}

	bool modOk = false, modWOk = false;
	if (g_ldrNotifyOk) {
		uint8_t *fnMod = ResolveKernelApi("GetModuleHandleA");
		modOk = fnMod && InstallHotpatch(fnMod, reinterpret_cast<const void *>(&HkGetModuleHandleA),
		                                 reinterpret_cast<void **>(&g_origGetModHandle));
		if (!modOk) g_origGetModHandle = nullptr;

		uint8_t *fnModW = ResolveKernelApi("GetModuleHandleW");
		modWOk = fnModW && InstallHotpatch(fnModW, reinterpret_cast<const void *>(&HkGetModuleHandleW),
		                                   reinterpret_cast<void **>(&g_origGetModHandleW));
		if (!modWOk) g_origGetModHandleW = nullptr;
	}

	uint8_t *fnAttr = ResolveKernelApi("GetFileAttributesA");
	const bool attrOk = fnAttr && InstallHotpatch(fnAttr, reinterpret_cast<const void *>(&HkGetFileAttributesA),
	                                              reinterpret_cast<void **>(&g_origGetFileAttr));
	if (!attrOk) g_origGetFileAttr = nullptr;

	uint8_t *fnAttrW = ResolveKernelApi("GetFileAttributesW");
	const bool attrWOk = fnAttrW && InstallHotpatch(fnAttrW, reinterpret_cast<const void *>(&HkGetFileAttributesW),
	                                                reinterpret_cast<void **>(&g_origGetFileAttrW));
	if (!attrWOk) g_origGetFileAttrW = nullptr;

	// Never globally inline-hook user32!GetKeyboardLayout (MSCTF.dll recursion) or user32!GetAsyncKeyState
	// (bit 0x0001 read-and-clear edge starvation breaks CEF/inventory ESC close across callers in the same frame).
	LogInfo("ArizonaApiCaches: ModA=%d ModW=%d AttrA=%d AttrW=%d (ldrNotify=%d)",
	        modOk ? 1 : 0, modWOk ? 1 : 0, attrOk ? 1 : 0, attrWOk ? 1 : 0, g_ldrNotifyOk ? 1 : 0);
}

} // namespace mc::sim
