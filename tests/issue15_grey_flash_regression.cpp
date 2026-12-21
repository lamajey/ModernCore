// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for GitHub Issue #15 (grey screen, ms grey flashes & OSD/chat flicker):
//   Suite 1: Windows Volume OSD FSE thrashing & false VSync-lock escalation
//   Suite 2: Chat/UI hover OS cursor flicker hysteresis
//   Suite 3: Real D3D11Executor WARP proof of MSAA 4x -> 32x32 -> 16x16 StretchRect, 1x -> MSAA 4x blit,
//            and ExecuteFoldedColourFilter with MSAA 4x DSV bound (zero source-text greps)
//   Suite 4: Real D3D11Executor CmdOp::ResetState + ClearBoundTargets + HbaoPass MSAA/res transitions
//            + ProxyD3D11Device9::ResetInternal scratch DSV pool cleanup on WARP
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

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "core/config.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_device9.h"
#include "gfx/hbao_pass.h"
#include "gfx/presenter_pace_policy.h"
#include "gfx/stretch_liveness_policy.h"
#include "gfx/window_focus_policy.h"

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

struct Bgra8 { uint8_t b, g, r, a; };

bool ReadbackBgra(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *src,
                  uint32_t w, uint32_t h, std::vector<Bgra8> &out)
{
	D3D11_TEXTURE2D_DESC td{};
	src->GetDesc(&td);
	ID3D11Texture2D *copySrc = src;
	ID3D11Texture2D *resolved = nullptr;
	if (td.SampleDesc.Count > 1u) {
		D3D11_TEXTURE2D_DESC rd{ w, h, 1u, 1u, td.Format, { 1u, 0u }, D3D11_USAGE_DEFAULT, 0u, 0u, 0u };
		if (FAILED(dev->CreateTexture2D(&rd, nullptr, &resolved)) || !resolved) return false;
		ctx->ResolveSubresource(resolved, 0u, src, 0u, td.Format);
		copySrc = resolved;
	}
	D3D11_TEXTURE2D_DESC sd{ w, h, 1u, 1u, td.Format, { 1u, 0u }, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u };
	ID3D11Texture2D *stg = nullptr;
	if (FAILED(dev->CreateTexture2D(&sd, nullptr, &stg)) || !stg) {
		if (resolved) resolved->Release();
		return false;
	}
	ctx->CopyResource(stg, copySrc);
	D3D11_MAPPED_SUBRESOURCE ms{};
	const HRESULT hr = ctx->Map(stg, 0u, D3D11_MAP_READ, 0u, &ms);
	bool ok = false;
	if (SUCCEEDED(hr) && ms.pData) {
		out.resize(static_cast<size_t>(w) * h);
		for (uint32_t y = 0; y < h; ++y) {
			memcpy(out.data() + static_cast<size_t>(y) * w,
			       static_cast<const uint8_t *>(ms.pData) + static_cast<size_t>(y) * ms.RowPitch,
			       static_cast<size_t>(w) * 4u);
		}
		ctx->Unmap(stg, 0u);
		ok = true;
	}
	stg->Release();
	if (resolved) resolved->Release();
	return ok;
}

using Exec = mc::gfx::D3D11Executor;
struct ExecTag {
	friend void RunFoldedCf(ExecTag, Exec &, ID3D11RenderTargetView *, UINT, UINT, float, float, float);
	friend void PopulateRuntimeTargets(ExecTag, Exec &, ID3D11Resource *, UINT, UINT);
	friend bool HasAnyRuntimeTargets(ExecTag, Exec &);
	friend bool HasBoundTargets(ExecTag, Exec &);
};

template<auto FoldFn, auto CurFrameSeq, auto EnsureSimSnaps, auto EnsureHud, auto RecordSmallOff,
         auto SimStart, auto HudLayers, auto SmallSnaps, auto CurRtv, auto CurDsv>
struct ExecAccess {
	friend void RunFoldedCf(ExecTag, Exec &e, ID3D11RenderTargetView *rtv, UINT w, UINT h, float kr, float kg, float kb)
	{
		typename std::remove_reference<decltype(e.*CurFrameSeq)>::type seq = 42u;
		e.*CurFrameSeq = seq;
		// Construct ColourFilterFold via parameter deduction on FoldFn.
		auto callFold = [&]<typename CfT>(void (Exec::*fn)(const CfT &, ID3D11RenderTargetView *, UINT, UINT)) {
			CfT cf{};
			cf.valid = true;
			cf.rtW = w;
			cf.rtH = h;
			cf.kRgb[0] = kr;
			cf.kRgb[1] = kg;
			cf.kRgb[2] = kb;
			(e.*fn)(cf, rtv, w, h);
		};
		callFold(FoldFn);
	}
	friend void PopulateRuntimeTargets(ExecTag, Exec &e, ID3D11Resource *res, UINT w, UINT h)
	{
		(e.*EnsureSimSnaps)(res);
		(e.*EnsureHud)(0u, w, h);
		(e.*RecordSmallOff)(0u, res);
	}
	friend bool HasAnyRuntimeTargets(ExecTag, Exec &e)
	{
		return (e.*SimStart) != nullptr || (e.*HudLayers)[0].tex != nullptr || (e.*SmallSnaps)[0].tex != nullptr;
	}
	friend bool HasBoundTargets(ExecTag, Exec &e)
	{
		return (e.*CurRtv) != nullptr || (e.*CurDsv) != nullptr;
	}
};

template struct ExecAccess<
	&Exec::ExecuteFoldedColourFilter, &Exec::m_curFrameSeq,
	&Exec::EnsureSimColorSnapshots, &Exec::EnsureHudLayer, &Exec::RecordSmallOffSnap,
	&Exec::m_simStartColor, &Exec::m_hudLayers, &Exec::m_smallOffSnaps,
	&Exec::m_curRtv, &Exec::m_curDsv>;

struct StubSwapChain final : IDXGISwapChain {
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
	ULONG   STDMETHODCALLTYPE AddRef() override { return 2; }
	ULONG   STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetParent(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Present(UINT, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetBuffer(UINT, REFIID, void **) override { return DXGI_ERROR_INVALID_CALL; }
	HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL, IDXGIOutput *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL *fs, IDXGIOutput **out) override { if (fs) *fs = FALSE; if (out) *out = nullptr; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT, UINT, UINT, DXGI_FORMAT, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT *) override { return E_NOTIMPL; }
};

using Pres = mc::gfx::D3D11Presenter;
using Dev9 = mc::gfx::ProxyD3D11Device9;

struct PresTag {
	friend bool WirePresenter(PresTag, Pres &, ID3D11Device *, ID3D11DeviceContext *, HWND, IDXGISwapChain *, UINT, UINT);
	friend void DetachStubSwapChain(PresTag, Pres &);
};

template<auto Dev, auto Ctx, auto ExecMem, auto Hwnd, auto Tid, auto Swap, auto SwapW, auto SwapH,
         auto EvWake, auto EvSync, auto EvPaused, auto EvResume, auto Stop, auto QLock,
         auto SyncFn, auto SyncUser, auto SlotEvents, auto SlotFree, auto Thread>
struct PresAccess {
	static DWORD WINAPI SyncThread(void *user)
	{
		auto &p = *static_cast<Pres *>(user);
		for (;;) {
			if (WaitForSingleObject(p.*EvWake, INFINITE) != WAIT_OBJECT_0) return 1;
			if ((p.*Stop).load(std::memory_order_acquire)) return 0;
			AcquireSRWLockExclusive(&(p.*QLock));
			const auto fn = p.*SyncFn;
			void *ctx = p.*SyncUser;
			p.*SyncFn = nullptr;
			p.*SyncUser = nullptr;
			ReleaseSRWLockExclusive(&(p.*QLock));
			if (fn) fn(ctx, p.*Dev, p.*Ctx);
			SetEvent(p.*EvSync);
		}
	}
	friend bool WirePresenter(PresTag, Pres &p, ID3D11Device *dev, ID3D11DeviceContext *ctx, HWND hwnd,
	                          IDXGISwapChain *sc, UINT w, UINT h)
	{
		dev->AddRef(); ctx->AddRef();
		p.*Dev = dev; p.*Ctx = ctx;
		p.*Hwnd = hwnd; p.*Tid = GetCurrentThreadId();
		p.*Swap = sc; p.*SwapW = w; p.*SwapH = h;
		if (!(p.*ExecMem).Init(dev, ctx) || !(p.*SlotEvents).Init()) return false;
		for (auto &s : p.*SlotFree) s.store(true);
		p.*EvWake   = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		p.*EvSync   = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		p.*EvPaused = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		p.*EvResume = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!(p.*EvWake) || !(p.*EvSync) || !(p.*EvPaused) || !(p.*EvResume)) return false;
		p.*Thread = CreateThread(nullptr, 0, SyncThread, &p, 0, nullptr);
		return (p.*Thread) != nullptr;
	}
	friend void DetachStubSwapChain(PresTag, Pres &p)
	{
		p.*Swap = nullptr;
	}
};

template struct PresAccess<
	&Pres::m_dev, &Pres::m_ctx, &Pres::m_exec, &Pres::m_hwnd, &Pres::m_hwndThreadId,
	&Pres::m_swapChain, &Pres::m_swapW, &Pres::m_swapH,
	&Pres::m_evWake, &Pres::m_evSyncDone, &Pres::m_evMainPaused, &Pres::m_evMainResume,
	&Pres::m_stop, &Pres::m_queueLock, &Pres::m_syncFn, &Pres::m_syncUser,
	&Pres::m_slotEvents, &Pres::m_slotFree, &Pres::m_thread>;

struct DevTag {
	friend Pres &GetPres(DevTag, Dev9 &);
	friend bool AllocScratchDsv(DevTag, Dev9 &, UINT, UINT, UINT);
	friend size_t ScratchDsvCount(DevTag, Dev9 &);
};

template<auto PresMem, auto GetScratch, auto ScratchCnt>
struct DevAccess {
	friend Pres &GetPres(DevTag, Dev9 &d) { return d.*PresMem; }
	friend bool AllocScratchDsv(DevTag, Dev9 &d, UINT w, UINT h, UINT samples)
	{
		return (d.*GetScratch)(w, h, samples) != nullptr;
	}
	friend size_t ScratchDsvCount(DevTag, Dev9 &d) { return d.*ScratchCnt; }
};

template struct DevAccess<&Dev9::m_presenter, &Dev9::GetOrCreateScratchDsv, &Dev9::m_scratchDsvCount>;

void TestSuite1_VolumeOsdFseAndVsyncLock()
{
	using namespace mc::gfx;

	const FseSyncAction osdAct = WindowFocusState::DecideFseAction(true, true, false);
	Check(osdAct == FseSyncAction::kYieldExternalOverlay,
	      "Suite 1A: external OSD drop must return kYieldExternalOverlay (got=%u)", static_cast<unsigned>(osdAct));
	Check(WindowFocusState::DecideFseAction(false, true, false) == FseSyncAction::kCleanupImplicitExit,
	      "Suite 1A: #25 implicit exit while unfocused must remain kCleanupImplicitExit");
	Check(WindowFocusState::DecideFseAction(true, false, false) == FseSyncAction::kEnterFse,
	      "Suite 1A: fresh FSE entry after cooldown/restore must remain kEnterFse");
	Check(WindowFocusState::DecideFseAction(false, true, true) == FseSyncAction::kExitFse,
	      "Suite 1A: explicit FSE exit must remain kExitFse");
	Check(WindowFocusState::DecideFseAction(true, true, true) == FseSyncAction::kNone,
	      "Suite 1A: steady FSE must remain kNone");

	FseExternalDropState drop{};
	const uint64_t t0 = 100000ull;
	Check(drop.OnExternalDrop(t0) == 6000ull, "Suite 1B: 1st OSD drop backoff must be 6000 ms");
	Check(drop.IsCoolingDown(t0 + 3000ull), "Suite 1B: must remain in cooldown during 3s Volume OSD");
	Check(!drop.IsCoolingDown(t0 + 6000ull), "Suite 1B: cooldown must expire at +6000 ms");
	Check(drop.OnReentryFailed(t0 + 6000ull) == 12000ull, "Suite 1B: 2nd consecutive failure must double to 12000 ms");
	Check(drop.OnReentryFailed(t0 + 18000ull) == 24000ull, "Suite 1B: 3rd consecutive failure must double to 24000 ms");
	Check(drop.OnReentryFailed(t0 + 42000ull) == 30000ull, "Suite 1B: 4th consecutive failure must clamp at 30000 ms");
	drop.OnFseEntered(t0 + 80000ull);
	Check(!drop.overlayActive, "Suite 1B: entering FSE clears overlayActive");
	drop.OnStableTick(t0 + 95000ull, true);
	Check(drop.consecutiveDrops == 0u, "Suite 1B: 15s stable FSE must reset consecutive drop streak");
	Check(drop.OnExternalDrop(t0 + 100000ull) == 6000ull, "Suite 1B: post-stable drop starts fresh at 6000 ms");

	VsyncLockRecoveryState vrec{};
	VsyncLockSample s{};
	s.monHz = 60u; s.renderFps = 60.0f; s.emaPresMs = 14.0f; s.lastGpuMs = 2.0f;
	s.focused = true; s.allowTearing = true; s.swapHasTearing = true; s.cameraInterp = true;
	s.externalOverlayActive = true;
	for (uint32_t i = 0; i < 12u; ++i) {
		s.nowMs = 20000ull + i * 500ull;
		Check(vrec.Evaluate(s) == VsyncRecoverAction::kNone,
		      "Suite 1C: externalOverlayActive must suppress false VSync-lock recovery (window %u)", i);
	}
	Check(vrec.lockedWindows == 0u && vrec.stage == 0u,
	      "Suite 1C: externalOverlayActive must keep lockedWindows=0 and stage=0");

	s.externalOverlayActive = false;
	VsyncRecoverAction trig = VsyncRecoverAction::kNone;
	for (uint32_t i = 0; i < 6u; ++i) {
		s.nowMs = 40000ull + i * 500ull;
		trig = vrec.Evaluate(s);
	}
	Check(trig == VsyncRecoverAction::kRefreshSwapChain,
	      "Suite 1C: #6 real VSync lock without overlay must still trigger Stage 1 refresh");
}

void TestSuite2_ChatHoverCursorHysteresis()
{
	using mc::gfx::OsCursorOverlayState;

	OsCursorOverlayState cur{};
	Check(!cur.Update(true, true, 0x1001u), "Suite 2: active OS arrow cursor must skip software blit");
	Check(cur.PollIntervalMs() == OsCursorOverlayState::kSteadyPollMs,
	      "Suite 2: active OS cursor should use 32ms steady poll interval");
	Check(!cur.Update(true, true, 0x1002u), "Suite 2: Arrow -> IBeam swap must skip blit");
	Check(!cur.Update(true, true, 0u),      "Suite 2: transient null hCursor poll #1 must not flicker blit");
	Check(!cur.Update(true, true, 0u),      "Suite 2: transient null hCursor poll #2 must not flicker blit");
	Check(!cur.Update(true, true, 0u),      "Suite 2: transient null hCursor poll #3 must not flicker blit");
	Check(!cur.Update(true, true, 0x1003u), "Suite 2: Hand cursor restores streak");
	Check(!cur.Update(true, false, 0u),     "Suite 2: transient !CURSOR_SHOWING poll #1 must not flicker blit");
	Check(!cur.Update(true, false, 0u),     "Suite 2: transient !CURSOR_SHOWING poll #2 must not flicker blit");
	Check(!cur.Update(true, false, 0u),     "Suite 2: transient !CURSOR_SHOWING poll #3 must not flicker blit");
	Check(!cur.Update(true, true, 0x1001u), "Suite 2: returning to Arrow keeps software blit disabled");
	for (uint32_t i = 0; i < 3u; ++i)
		Check(!cur.Update(true, false, 0u), "Suite 2: hidden poll %u still within debounce window", i + 1u);
	Check(cur.Update(true, false, 0u), "Suite 2: 4th consecutive hidden poll must enable software blit fallback");
	Check(cur.PollIntervalMs() == OsCursorOverlayState::kFallbackPollMs,
	      "Suite 2: fallback mode must use 16ms fast recovery poll interval");
	Check(!cur.Update(true, true, 0x1004u), "Suite 2: OS cursor return must immediately disable software blit");
	cur.OnCursorHidden();
	Check(cur.Update(true, false, 0u), "Suite 2: frame-0 D3D9-only software cursor must blit without delay");
}

void TestSuite3_ExecutorMsaaStretchAndColourFilter(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	using namespace mc::gfx;

	// 3A: Pure StretchTransferMode classification invariants.
	Check(ClassifyStretchTransfer(4, 1, 1920, 1080, 1920, 1080, 1920, 1080, 1920, 1080, false, false, true, false, true)
	      == StretchTransferMode::kResolveDirect,
	      "Suite 3A: MSAA 4x -> 1x exact 1:1 must use kResolveDirect");
	Check(ClassifyStretchTransfer(2, 1, 1920, 1080, 960, 540, 1920, 1080, 960, 540, false, false, true, true, true)
	      == StretchTransferMode::kResolveThenBlit,
	      "Suite 3A: MSAA 2x -> 1x downscale must use kResolveThenBlit");
	Check(ClassifyStretchTransfer(2, 1, 1920, 1080, 2048, 2048, 1920, 1080, 1920, 1080, false, true, true, false, false)
	      == StretchTransferMode::kResolveThenCopy,
	      "Suite 3A: MSAA 2x -> 1x sub-rect without dstRtv must use kResolveThenCopy");
	Check(ClassifyStretchTransfer(1, 4, 1920, 1080, 1920, 1080, 1920, 1080, 1920, 1080, false, false, true, false, true)
	      == StretchTransferMode::kShaderBlit,
	      "Suite 3A: 1x -> MSAA 4x must use kShaderBlit (never illegal CopySubresourceRegion)");

	// 3B: Chained progressive downscale liveness propagation (MAIN -> T1 960x540 -> T2 480x270).
	const void *mainTex = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x1000u));
	const void *t1Tex   = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x2000u));
	const void *t2Tex   = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x3000u));
	const void *deadTex = reinterpret_cast<const void *>(static_cast<uintptr_t>(0x4000u));
	StretchLivenessNode nodes[3]{
		{ 100u, mainTex, t1Tex,   true, false, false },
		{ 200u, t1Tex,   t2Tex,   true, true,  true  },
		{ 300u, mainTex, deadTex, true, false, false },
	};
	uint32_t liveOffs[16]{}, deadOffs[16]{};
	uint32_t liveCnt = 0u, deadCnt = 0u;
	bool repBindsMain = false, simBindsMain = false;
	PropagateStretchLiveness(nodes, 3u, mainTex, liveOffs, 16u, liveCnt, deadOffs, 16u, deadCnt, repBindsMain, simBindsMain);
	Check(liveCnt == 2u && liveOffs[0] == 100u && liveOffs[1] == 200u,
	      "Suite 3B: chained progressive downscale must mark BOTH upstream MAIN->T1 and T1->T2 live (cnt=%u, offs=%u,%u)",
	      liveCnt, liveOffs[0], liveOffs[1]);
	Check(repBindsMain && simBindsMain,
	      "Suite 3B: chained scaled stretch from MAIN must set replayBindsMainAsSrv & bindsMainAsSrv");
	Check(deadCnt == 1u && deadOffs[0] == 300u,
	      "Suite 3B: unreferenced MAIN->DeadTex must remain dead");

	// 3C: Real D3D11Executor WARP execution of CmdOp::StretchRect (MSAA 4x -> 32x32 -> 16x16 & 1x -> MSAA 4x)
	// and ExecuteFoldedColourFilter onto a 1x target while MSAA 4x DSV is bound.
	auto exec = std::make_unique<D3D11Executor>();
	Check(exec->Init(dev, ctx), "Suite 3C: D3D11Executor::Init must succeed on WARP");

	auto createTex = [&](UINT w, UINT h, UINT samples, UINT bind, ID3D11Texture2D **tex,
	                     ID3D11RenderTargetView **rtv, ID3D11ShaderResourceView **srv) {
		D3D11_TEXTURE2D_DESC td{ w, h, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { samples, 0u }, D3D11_USAGE_DEFAULT, bind, 0u, 0u };
		dev->CreateTexture2D(&td, nullptr, tex);
		if (rtv && *tex) dev->CreateRenderTargetView(*tex, nullptr, rtv);
		if (srv && *tex) dev->CreateShaderResourceView(*tex, nullptr, srv);
	};

	ID3D11Texture2D *msaaTex = nullptr, *resTex = nullptr, *halfTex = nullptr, *qtrTex = nullptr, *msaaDepth = nullptr;
	ID3D11RenderTargetView *msaaRtv = nullptr, *resRtv = nullptr, *halfRtv = nullptr, *qtrRtv = nullptr;
	ID3D11ShaderResourceView *resSrv = nullptr, *halfSrv = nullptr, *qtrSrv = nullptr;
	ID3D11DepthStencilView *msaaDsv = nullptr;
	createTex(64, 64, 4, D3D11_BIND_RENDER_TARGET, &msaaTex, &msaaRtv, nullptr);
	createTex(64, 64, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, &resTex, &resRtv, &resSrv);
	createTex(32, 32, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, &halfTex, &halfRtv, &halfSrv);
	createTex(16, 16, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, &qtrTex, &qtrRtv, &qtrSrv);
	{
		D3D11_TEXTURE2D_DESC dd{ 64u, 64u, 1u, 1u, DXGI_FORMAT_D32_FLOAT, { 4u, 0u },
		                         D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0u, 0u };
		dev->CreateTexture2D(&dd, nullptr, &msaaDepth);
		if (msaaDepth) dev->CreateDepthStencilView(msaaDepth, nullptr, &msaaDsv);
	}
	Check(msaaRtv && msaaDsv && resRtv && halfRtv && halfSrv && qtrRtv, "Suite 3C: WARP test textures created");

	// Progressive downscale through real D3D11Executor::Execute(): MSAA 4x (64x64) -> 32x32 -> 16x16.
	{
		FrameCmdBuffer cmd;
		cmd.Reset(1u);
		cmd.Emit(CmdOp::SetTargets, CmdSetTargets{ msaaRtv, msaaDsv, nullptr, nullptr, 64u, 64u });
		// D3DCOLOR_ARGB(255, 51, 204, 76) == (0.20, 0.80, 0.30, 1.0)
		cmd.Emit(CmdOp::Clear, CmdClear{ msaaRtv, msaaDsv, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF33CC4Cu, 1.0f, 0u, 0u, {} });
		CmdStretchRect sr1{};
		sr1.srcTex = msaaTex; sr1.srcW = 64u; sr1.srcH = 64u;
		sr1.dstTex = halfTex; sr1.dstRtv = halfRtv; sr1.dstW = 32u; sr1.dstH = 32u;
		sr1.linearFilter = 1u; sr1.forceBlit = 1u;
		cmd.Emit(CmdOp::StretchRect, sr1);
		CmdStretchRect sr2{};
		sr2.srcTex = halfTex; sr2.srcSrv = halfSrv; sr2.srcW = 32u; sr2.srcH = 32u;
		sr2.dstTex = qtrTex;  sr2.dstRtv = qtrRtv;  sr2.dstW = 16u; sr2.dstH = 16u;
		sr2.linearFilter = 1u; sr2.forceBlit = 1u;
		cmd.Emit(CmdOp::StretchRect, sr2);
		exec->Execute(cmd, false, nullptr, msaaRtv);

		std::vector<Bgra8> qtrPx;
		Check(ReadbackBgra(dev, ctx, qtrTex, 16u, 16u, qtrPx) && !qtrPx.empty(),
		      "Suite 3C: readback of D3D11Executor 16x16 progressive downscale must succeed");
		if (!qtrPx.empty()) {
			const Bgra8 p = qtrPx[8u * 16u + 8u];
			Check(p.r >= 45 && p.r <= 58 && p.g >= 198 && p.g <= 210 && p.b >= 70 && p.b <= 84,
			      "Suite 3C: D3D11Executor MSAA 4x -> 32x32 -> 16x16 must preserve green (got RGB=%u,%u,%u)", p.r, p.g, p.b);
		}
	}

	// 1x -> MSAA 4x shader blit through real D3D11Executor::Execute().
	{
		FrameCmdBuffer cmd;
		cmd.Reset(2u);
		cmd.Emit(CmdOp::SetTargets, CmdSetTargets{ halfRtv, nullptr, nullptr, nullptr, 32u, 32u });
		// D3DCOLOR_ARGB(255, 204, 102, 26) == (0.80, 0.40, 0.10, 1.0)
		cmd.Emit(CmdOp::Clear, CmdClear{ halfRtv, nullptr, D3DCLEAR_TARGET, 0xFFCC661Au, 1.0f, 0u, 0u, {} });
		CmdStretchRect sr{};
		sr.srcTex = halfTex; sr.srcSrv = halfSrv; sr.srcW = 32u; sr.srcH = 32u;
		sr.dstTex = msaaTex; sr.dstRtv = msaaRtv; sr.dstW = 64u; sr.dstH = 64u;
		sr.linearFilter = 1u; sr.forceBlit = 1u;
		cmd.Emit(CmdOp::StretchRect, sr);
		exec->Execute(cmd, false, nullptr, msaaRtv);

		std::vector<Bgra8> msPx;
		Check(ReadbackBgra(dev, ctx, msaaTex, 64u, 64u, msPx) && !msPx.empty(),
		      "Suite 3C: readback of D3D11Executor 1x -> MSAA 4x blit must succeed");
		if (!msPx.empty()) {
			const Bgra8 p = msPx[32u * 64u + 32u];
			Check(p.r >= 198 && p.r <= 210 && p.g >= 96 && p.g <= 108 && p.b >= 20 && p.b <= 32,
			      "Suite 3C: D3D11Executor 1x -> MSAA 4x blit must preserve orange (got RGB=%u,%u,%u)", p.r, p.g, p.b);
		}
	}

	// Real D3D11Executor::ExecuteFoldedColourFilter onto 1x resRtv while MSAA 4x msaaDsv is bound:
	// if ExecuteFoldedColourFilter passed m_curDsv (4x MSAA), D3D11 drops the draw and leaves RGB=(102,102,102).
	{
		FrameCmdBuffer cmd;
		cmd.Reset(3u);
		cmd.Emit(CmdOp::SetTargets, CmdSetTargets{ msaaRtv, msaaDsv, nullptr, nullptr, 64u, 64u });
		exec->Execute(cmd, false, nullptr, msaaRtv);
		const float baseCol[4] = { 0.40f, 0.40f, 0.40f, 1.0f };
		ctx->ClearRenderTargetView(resRtv, baseCol);
		RunFoldedCf(ExecTag{}, *exec, resRtv, 64u, 64u, 0.50f, 0.25f, 0.0f);

		std::vector<Bgra8> cfPx;
		Check(ReadbackBgra(dev, ctx, resTex, 64u, 64u, cfPx) && !cfPx.empty(),
		      "Suite 3C: readback of D3D11Executor::ExecuteFoldedColourFilter must succeed");
		if (!cfPx.empty()) {
			const Bgra8 p = cfPx[32u * 64u + 32u];
			// R: 0.4*(1+0.5)=0.6 (~153), G: 0.4*(1+0.25)=0.5 (~128), B: 0.4 (~102)
			Check(p.r >= 148 && p.r <= 158 && p.g >= 122 && p.g <= 133 && p.b >= 97 && p.b <= 107,
			      "Suite 3C: real ExecuteFoldedColourFilter with 4x DSV active must yield RGB~(153,128,102) (got=%u,%u,%u)",
			      p.r, p.g, p.b);
		}
	}

	exec->Shutdown();
	auto rel = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
	rel(msaaDsv); rel(msaaDepth);
	rel(qtrSrv); rel(qtrRtv); rel(qtrTex);
	rel(halfSrv); rel(halfRtv); rel(halfTex);
	rel(resSrv); rel(resRtv); rel(resTex);
	rel(msaaRtv); rel(msaaTex);
}

void TestSuite4_ResetStaleViewsAndHbao(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	using namespace mc::gfx;

	// 4A: HbaoPass WARP transitions across MSAA 4x -> 1x -> MSAA 2x resolutions.
	HbaoPass hbao{};
	Check(hbao.Init(dev), "Suite 4A: HbaoPass::Init must succeed on WARP");

	D3DMATRIX proj{};
	proj._11 = 1.5f; proj._22 = 2.0f; proj._33 = 1.0002f; proj._34 = 1.0f; proj._43 = -0.2f;

	auto runHbaoPass = [&](UINT w, UINT h, UINT samples, uint32_t quality, const char *tag) {
		const bool isMs = (samples > 1u);
		D3D11_TEXTURE2D_DESC cd{ w, h, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { samples, 0u },
		                         D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u };
		D3D11_TEXTURE2D_DESC dd{ w, h, 1u, 1u, DXGI_FORMAT_R32_TYPELESS, { samples, 0u },
		                         D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
		ID3D11Texture2D *cTex = nullptr, *dTex = nullptr;
		ID3D11RenderTargetView *cRtv = nullptr;
		ID3D11DepthStencilView *dDsv = nullptr;
		ID3D11ShaderResourceView *dSrv = nullptr;
		dev->CreateTexture2D(&cd, nullptr, &cTex);
		dev->CreateTexture2D(&dd, nullptr, &dTex);
		if (cTex) dev->CreateRenderTargetView(cTex, nullptr, &cRtv);
		if (dTex) {
			D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{ DXGI_FORMAT_D32_FLOAT, isMs ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D, 0u, {} };
			dev->CreateDepthStencilView(dTex, &dsvd, &dDsv);
			D3D11_SHADER_RESOURCE_VIEW_DESC dsrvd{ DXGI_FORMAT_R32_FLOAT, isMs ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D, {} };
			if (!isMs) dsrvd.Texture2D.MipLevels = 1u;
			dev->CreateShaderResourceView(dTex, &dsrvd, &dSrv);
		}
		Check(cRtv && dDsv && dSrv, "Suite 4A[%s]: failed to create test targets (%ux%u MSAA %ux)", tag, w, h, samples);
		if (cRtv && dDsv && dSrv) {
			const float skyBlue[4] = { 0.40f, 0.60f, 0.80f, 1.0f };
			ctx->ClearRenderTargetView(cRtv, skyBlue);
			ctx->ClearDepthStencilView(dDsv, D3D11_CLEAR_DEPTH, 0.02f, 0u);
			const D3DVIEWPORT9 vp{ 0u, 0u, w, h, 0.0f, 1.0f };
			hbao.Apply(ctx, cRtv, dDsv, dSrv, vp, w, h, proj, 1.0f, quality, 200.0f, false);
			std::vector<Bgra8> px;
			Check(ReadbackBgra(dev, ctx, cTex, w, h, px) && !px.empty(),
			      "Suite 4A[%s]: HBAO output readback must succeed", tag);
			if (!px.empty()) {
				const Bgra8 p = px[(h / 2u) * w + (w / 2u)];
				Check(p.r >= 70 && p.g >= 110 && p.b >= 150 && p.b > p.r + 40,
				      "Suite 4A[%s]: HBAO after MSAA/res reset must keep clean skyBlue (got RGB=%u,%u,%u)", tag, p.r, p.g, p.b);
			}
		}
		if (dSrv) dSrv->Release();
		if (dDsv) dDsv->Release();
		if (cRtv) cRtv->Release();
		if (dTex) dTex->Release();
		if (cTex) cTex->Release();
	};

	runHbaoPass(256u, 256u, 4u, 2u, "256_MSAA4x_Hi");
	hbao.ReleaseRuntimeTargets();
	runHbaoPass(192u, 192u, 1u, 1u, "192_1x_Med");
	hbao.ReleaseRuntimeTargets();
	runHbaoPass(256u, 256u, 2u, 2u, "256_MSAA2x_Hi");
	hbao.Shutdown();

	// 4B: Behavioral proof of CmdOp::ResetState -> ResetOnDeviceReset, ClearBoundTargets,
	// and ProxyD3D11Device9::ResetInternal -> ClearScratchDsvPool on WARP.
	{
		auto exec = std::make_unique<D3D11Executor>();
		Check(exec->Init(dev, ctx), "Suite 4B: D3D11Executor::Init must succeed");
		D3D11_TEXTURE2D_DESC td{ 64u, 64u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u },
		                         D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
		ID3D11Texture2D *rtTex = nullptr;
		ID3D11RenderTargetView *rtv = nullptr;
		dev->CreateTexture2D(&td, nullptr, &rtTex);
		if (rtTex) dev->CreateRenderTargetView(rtTex, nullptr, &rtv);
		Check(rtTex && rtv, "Suite 4B: created 64x64 RT");

		PopulateRuntimeTargets(ExecTag{}, *exec, rtTex, 64u, 64u);
		Check(HasAnyRuntimeTargets(ExecTag{}, *exec), "Suite 4B: runtime snapshot/HUD/smallOff targets must be populated before ResetState");

		FrameCmdBuffer cmd;
		cmd.Reset(10u);
		cmd.Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, nullptr, nullptr, nullptr, 64u, 64u });
		cmd.Emit(CmdOp::ResetState, CmdSetU32{ 0u, 0u });
		exec->Execute(cmd, false, nullptr, rtv);
		Check(!HasAnyRuntimeTargets(ExecTag{}, *exec),
		      "Suite 4B: CmdOp::ResetState must release sim snapshots, HUD layers, and smallOff snaps");

		FrameCmdBuffer bindCmd;
		bindCmd.Reset(11u);
		bindCmd.Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, nullptr, nullptr, nullptr, 64u, 64u });
		exec->Execute(bindCmd, false, nullptr, rtv);
		Check(HasBoundTargets(ExecTag{}, *exec), "Suite 4B: target must be bound before ClearBoundTargets");
		exec->ClearBoundTargets();
		Check(!HasBoundTargets(ExecTag{}, *exec), "Suite 4B: ClearBoundTargets must clear m_curRtv/m_curDsv");
		ID3D11RenderTargetView *curOmRtv = nullptr;
		ID3D11DepthStencilView *curOmDsv = nullptr;
		ctx->OMGetRenderTargets(1u, &curOmRtv, &curOmDsv);
		Check(curOmRtv == nullptr && curOmDsv == nullptr, "Suite 4B: ClearBoundTargets must unbind OM targets on context");
		if (curOmRtv) curOmRtv->Release();
		if (curOmDsv) curOmDsv->Release();

		exec->Shutdown();
		if (rtv) rtv->Release();
		if (rtTex) rtTex->Release();
	}

	// Behavioral ProxyD3D11Device9::ResetInternal check: scratch DSV pool MUST be drained on ResetInternal.
	{
		mc::g_cfg.borderless = false;
		mc::g_cfg.exclusiveFullscreen = false;
		HWND hwnd = CreateWindowExA(0, "STATIC", "mc_issue15_reset", WS_POPUP, 0, 0, 320, 240,
		                            nullptr, nullptr, nullptr, nullptr);
		Check(hwnd != nullptr, "Suite 4B: hidden test HWND creation must succeed");
		if (hwnd) {
			D3DPRESENT_PARAMETERS pp{};
			pp.BackBufferWidth = 320u;
			pp.BackBufferHeight = 240u;
			pp.BackBufferFormat = D3DFMT_X8R8G8B8;
			pp.BackBufferCount = 1u;
			pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
			pp.hDeviceWindow = hwnd;
			pp.Windowed = TRUE;
			pp.EnableAutoDepthStencil = TRUE;
			pp.AutoDepthStencilFormat = D3DFMT_D24S8;

			StubSwapChain chain{};
			auto *proxy = new ProxyD3D11Device9(nullptr, hwnd, pp, 0u, D3DDEVTYPE_HAL, 0u);
			Check(WirePresenter(PresTag{}, GetPres(DevTag{}, *proxy), dev, ctx, hwnd, &chain, 320u, 240u),
			      "Suite 4B: WirePresenter for ProxyD3D11Device9 must succeed");
			Check(AllocScratchDsv(DevTag{}, *proxy, 128u, 128u, 1u) && ScratchDsvCount(DevTag{}, *proxy) == 1u,
			      "Suite 4B: scratch DSV pool must hold 1 entry before ResetInternal");
			const HRESULT rhr = proxy->ResetInternal(&pp);
			Check(SUCCEEDED(rhr), "Suite 4B: ProxyD3D11Device9::ResetInternal must succeed (hr=0x%08X)", static_cast<unsigned>(rhr));
			Check(ScratchDsvCount(DevTag{}, *proxy) == 0u,
			      "Suite 4B: ProxyD3D11Device9::ResetInternal must drain scratch DSV pool (got=%zu)", ScratchDsvCount(DevTag{}, *proxy));
			DetachStubSwapChain(PresTag{}, GetPres(DevTag{}, *proxy));
			proxy->Release();
			DestroyWindow(hwnd);
		}
	}
}

} // namespace

int main()
{
	TestSuite1_VolumeOsdFseAndVsyncLock();
	TestSuite2_ChatHoverCursorHysteresis();

	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0u, nullptr, 0u,
	                                     D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11 device creation must succeed (hr=0x%08X)", static_cast<unsigned>(hr));
	if (dev && ctx) {
		TestSuite3_ExecutorMsaaStretchAndColourFilter(dev, ctx);
		TestSuite4_ResetStaleViewsAndHbao(dev, ctx);
		ctx->Release();
		dev->Release();
	}

	if (g_fails == 0) {
		printf("PASS: issue15_grey_flash_regression (all 4 suites GREEN)\n");
		return 0;
	}
	fprintf(stderr, "FAIL: %d check(s) failed\n", g_fails);
	return 1;
}
