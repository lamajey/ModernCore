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
#include "gfx/d3d11_presenter.h"
#include "core/config.h"
#include <cstdio>
#include <wrl/client.h>

namespace {
using namespace mc::gfx;
using Microsoft::WRL::ComPtr;
using P = D3D11Presenter;
struct Fixture {
	friend bool Start(Fixture, P &, ID3D11Device *, ID3D11DeviceContext *);
	friend bool Free(Fixture, P &, int);
	friend void QueueUpload(Fixture, P &, ID3D11Texture2D *);
};

template<auto Entry, auto Thread, auto Dev, auto Ctx, auto Exec, auto Wake, auto Sync, auto Events,
         auto Slots, auto Uploads, auto Bytes, auto Pending, auto Lock>
struct Access {
	friend bool Start(Fixture, P &p, ID3D11Device *dev, ID3D11DeviceContext *ctx)
	{
		dev->AddRef();
		ctx->AddRef();
		p.*Dev = dev;
		p.*Ctx = ctx;
		if (!(p.*Exec).Init(dev, ctx) || !(p.*Events).Init()) return false;
		for (auto &slot : p.*Slots) slot.store(true);
		p.*Wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		p.*Sync = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!(p.*Wake) || !(p.*Sync)) return false;
		p.*Thread = CreateThread(nullptr, 0, Entry, &p, 0, nullptr);
		return (p.*Thread) != nullptr;
	}
	friend bool Free(Fixture, P &p, int slot)
	{
		return (p.*Slots)[slot].load() && WaitForSingleObject((p.*Events).free[slot], 0) == WAIT_OBJECT_0;
	}
	friend void QueueUpload(Fixture, P &p, ID3D11Texture2D *tex)
	{
		auto *data = new uint8_t[4]{255, 255, 255, 255};
		AcquireSRWLockExclusive(&(p.*Lock));
		(p.*Uploads)({nullptr, tex, data, nullptr, 0, 0, 0, 1, 1, 4, 4, false, true});
		(p.*Bytes).fetch_add(4);
		(p.*Pending).store(true);
		ReleaseSRWLockExclusive(&(p.*Lock));
	}
};
template struct Access<&P::ThreadEntry, &P::m_thread, &P::m_dev, &P::m_ctx, &P::m_exec, &P::m_evWake,
                       &P::m_evSyncDone, &P::m_slotEvents, &P::m_slotFree, &P::PushStaticUploadLocked,
                       &P::m_staticUpBytes, &P::m_hasStaticUploads, &P::m_staticUpLock>;

struct Removed {
	HRESULT GetDeviceRemovedReason() { return DXGI_ERROR_DRIVER_INTERNAL_ERROR; }
};

void Clear(FrameCmdBuffer &buf, ID3D11RenderTargetView *rtv)
{
	CmdClear clear{};
	clear.rtv = rtv;
	clear.flags = D3DCLEAR_TARGET;
	clear.color = 0xFFFFFFFFu;
	buf.Emit(CmdOp::Clear, clear);
}
}

template<bool DuringView>
int TestLoss()
{
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return 1;
	static P p;
	if (!Start(Fixture{}, p, dev.Get(), ctx.Get())) return 2;
	ComPtr<ID3D11Texture2D> tex, staging;
	ComPtr<ID3D11RenderTargetView> rtv;
	D3D11_TEXTURE2D_DESC td{1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
	                       D3D11_BIND_RENDER_TARGET, 0, 0};
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex)) ||
	    FAILED(dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv))) return 3;
	td.Usage = D3D11_USAGE_STAGING;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	td.BindFlags = 0;
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return 4;

	int failures = 0;
	auto check = [&](bool ok, const char *message) {
		if (!ok) { puts(message); ++failures; }
	};
	const float black[4]{};
	// Keep WARP functional as an independent witness to any command submitted after logical device loss.
	for (int lost = 0; lost <= 1; ++lost) {
		printf("queue test: device lost = %d\n", lost);
		unsigned released = 0;
		auto release = [](void *user) { ++*static_cast<unsigned *>(user); };
		auto verify = [&](const char *message) {
			p.Drain();
			ctx->CopyResource(staging.Get(), tex.Get());
			D3D11_MAPPED_SUBRESOURCE map{};
			if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) { ++failures; return; }
			check(*static_cast<const uint32_t *>(map.pData) == (lost ? 0u : 0xFFFFFFFFu), message);
			ctx->Unmap(staging.Get(), 0);
		};
		for (int mode = 0; mode < 2; ++mode) {
			ctx->ClearRenderTargetView(rtv.Get(), black);
			int slot = -1;
			auto &cmd = p.AcquireWriteSlot(slot);
			cmd.RetainCustom(&released, release);
			Clear(cmd, rtv.Get());
			if (lost && !mode) {
				if constexpr (DuringView) {
					// A texture on the simulation thread reports removal while a regular frame is being prepared.
					mc::g_cfg.cameraInterp = mc::g_cfg.decoupledTick = true;
					mc::g_cfg.simHz = 100;
					mc::SetMaxFps(0, false);
					p.SetLiveViewProvider([](D3DMATRIX &, float &, float &, float &, int64_t, uint64_t) {
						Removed removed;
						p.TextureLoss().Observe(&removed, DXGI_ERROR_DEVICE_REMOVED);
						return false;
					});
				} else {
					Removed removed;
					p.TextureLoss().Observe(&removed, DXGI_ERROR_DEVICE_REMOVED);
				}
			}
			mc::g_cfg.asyncPresent = mode != 0;
			p.SubmitSlot(slot, nullptr, rtv.Get(), true, nullptr, 1, DuringView && lost && !mode, mode != 0);
			verify(mode ? "FAIL: preserved slot execution" : "FAIL: normal slot execution");
			if (lost) check(p.IsDeviceRemoved(), "FAIL: missing device loss");
			check(Free(Fixture{}, p, slot), "FAIL: submitted slot stranded");
			check(released == static_cast<unsigned>(mode + 1), "FAIL: slot resources not released once");
		}
		ctx->ClearRenderTargetView(rtv.Get(), black);
		FrameCmdBuffer off;
		off.RetainCustom(&released, release);
		Clear(off, rtv.Get());
		p.ExecuteOffscreenCmdSync(off, nullptr);
		verify("FAIL: isolated offscreen execution");
		check(released == 3, "FAIL: offscreen resources not released once");
		ctx->ClearRenderTargetView(rtv.Get(), black);
		QueueUpload(Fixture{}, p, tex.Get());
		verify("FAIL: static upload execution");
		uint32_t pixel = 0x12345678;
		const bool read = p.ReadbackTexToCpu(tex.Get(), 0, 1, 1, reinterpret_cast<uint8_t *>(&pixel), 4);
		check(lost ? (!read && pixel == 0x12345678) : (read && pixel == 0xFFFFFFFF), "FAIL: readback result");
		pixel = 0x12345678;
		const bool front = p.ReadbackFrontBufferToCpu(tex.Get(), 0, 1, 1, reinterpret_cast<uint8_t *>(&pixel), 4);
		check(lost ? (!front && pixel == 0x12345678) : (front && pixel == 0xFFFFFFFF), "FAIL: front readback result");
	}
	p.Shutdown();
	printf("Removed device queue: %d failures\n", failures);
	return failures != 0;
}

int main()
{
	return TestLoss<false>() | TestLoss<true>();
}
