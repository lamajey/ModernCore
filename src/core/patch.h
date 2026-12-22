// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdint.h>
#include <windows.h>

namespace mc {

struct ModelInfoTable {
	void   **ptrs  = nullptr;
	int32_t  count = 0;
	bool     uint16Index = false;
};

struct GtaPoolLayout {
	uintptr_t poolPtrAddr = 0u;
	int32_t   stride      = 0;
	bool      verified    = false;
};

GtaPoolLayout ProbePedPoolLayout();
GtaPoolLayout ProbeObjectPoolLayout();
GtaPoolLayout ProbeVehiclePoolLayout();

bool IsReadableRange(const void *addr, size_t size);
bool IsExecutableCodeAddr(uintptr_t addr);
bool ValidateJumpChainExecutable(void *entry, uintptr_t *outBadAddr = nullptr);
bool SafeReadBytes(const void *src, void *dst, size_t size);
bool PatchBytes(uintptr_t addr, const void *expect, const void *data, size_t n);
using PatchProtRestoreCallbackFn = void (*)(uintptr_t addr, size_t size);
inline std::atomic<PatchProtRestoreCallbackFn> g_patchProtRestoreCb{ nullptr };
inline void SetPatchProtRestoreCallback(PatchProtRestoreCallbackFn fn)
{
	g_patchProtRestoreCb.store(fn, std::memory_order_release);
}
bool PatchIat(HMODULE mod, const char *dll, const char *fn, void *hook, void **orig);
bool PatchInlineJump5(void *target, void *hook, void **origTrampoline);
bool PatchBottomInlineJump(void *target, void *hook, void **origTrampoline);
bool PatchTrampoline(uintptr_t addr, size_t copyLen, const uint8_t *expect, void *hook, void **origTrampoline);
bool PatchExportJump5(HMODULE mod, const char *exportName, void *hook, void **origTrampoline);
void *ResolveExportRaw(HMODULE mod, const char *exportName);
bool GetModuleImageRange(HMODULE mod, uintptr_t &startOut, uintptr_t &endOut);

bool IsGta10US();
bool IsProcessLAA();
bool HasLocalD3D9Dll();
bool IsSystemModulePath(HMODULE mod);
HMODULE FindLoadedSystemModule(const wchar_t *dllName);
ModelInfoTable ProbeModelInfoTable();

// Prevents modloader.asi VEH from misclassifying D3D11/DXGI worker SetThreadName (0x406D1388) as fatal.
void InstallModloaderExceptionGuard();

// Guards RxPipelineCreate (0x008057B0) against early third-party thread calls before RwEngineInit.
void InstallRxPipelineInitGuard();
void ShutdownRxPipelineInitGuard();

// Cleanly skips superseded standalone plugins (ModernFpsBoost, ModernDisplay, ModernTick) already built into ModernCore.
void InstallSupersededPluginGuard();
void ShutdownSupersededPluginGuard();

// Invalidates RenderWare's CPU-side LastVertexDeclaration (and optionally LastFVF) cache on GTA:SA 1.0 US.
void InvalidateRwVertexCache(bool includeFvf, uintptr_t boundDecl = UINTPTR_MAX, uint32_t boundFvf = UINT32_MAX);

// Returns true when Radmir clientside.dll's broken JMP patch at 0x00747FAA is present on GTA:SA 1.0 US.
bool HasRadmirBadActivatePatch();

inline void UpdateRwVertexCacheValues(uint32_t &lastDecl, uint32_t &lastFvf, bool includeFvf,
                                     uintptr_t boundDecl, uint32_t boundFvf)
{
	// Native RenderWare paths can publish their new value before calling the device.
	if (lastDecl != boundDecl) lastDecl = UINT32_MAX;
	if (includeFvf && lastFvf != boundFvf) lastFvf = UINT32_MAX;
}

} // namespace mc
