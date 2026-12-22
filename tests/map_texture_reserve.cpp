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
#include "core/debug_cpu_profiler.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"
#include "gfx/world2d_reproj.h"
#include <algorithm>
#include <new>
#include <cstdio>
#include <thread>
#include "gfx/d3d11_device9.h"
using namespace mc::gfx;

// Inspect private CPU state using an explicit instantiation, without changing production headers.
template<class Tag, auto member> struct Access {
	Access() { Tag::value=member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag,member> Access<Tag,member>::inst{};
#include "core/debug_diag.h"
struct Pres { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct Gpu { inline static ID3D11Device *D3D11Presenter::*value{}; };
template struct Access<Pres, &ProxyD3D11Device9::m_presenter>;
template struct Access<Gpu, &D3D11Presenter::m_dev>;

struct Reserve { inline static MapTextureReserve ProxyD3D11Device9::*value{}; };
struct Work { inline static PTP_WORK MapTextureReserve::*value{}; };
template struct Access<Reserve, &ProxyD3D11Device9::m_mapReserve>;
template struct Access<Work, &MapTextureReserve::m_work>;

int main()
{
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                              D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 1;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto &presenter = dev->*Pres::value;
	presenter.*Gpu::value = warp;
	IDirect3DTexture9 *a[24]{}, *b[24]{};
	const auto burst = [&](auto &list) {
		for (unsigned i = 0; i < 24; ++i) {
			const UINT levels = (i & 1u) ? 10 : 1;
			if (FAILED(dev->CreateTexture(512, 512, levels, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &list[i], nullptr)) ||
			    !list[i] || list[i]->GetLevelCount() != levels) return false;
			auto *item = static_cast<D11Texture9 *>(list[i]);
			if (!item->FullSrv() || !item->D3DTex() || item->HasSrvMip0() != (levels > 1)) return false;
			D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
			item->FullSrv()->GetDesc(&sd);
			if (sd.Format != DXGI_FORMAT_BC1_UNORM || sd.Texture2D.MipLevels != levels) return false;
			for (unsigned j = 0; j < i; ++j)
				if (item->D3DTex() == static_cast<D11Texture9 *>(list[j])->D3DTex()) return false;
		}
		return true;
	};
	auto &reserve = dev->*Reserve::value;
	bool ok = !MapTextureReserve::Supported(warp, true, true, 8192) &&
	          !MapTextureReserve::Supported(warp, false, false, 8192) &&
	          !MapTextureReserve::Supported(warp, true, false, 1536) &&
	          MapTextureReserve::Supported(warp, true, false, 1967);
	// #173: OBS d3d9_shtex_init calls CreateTexture(..., &nullHandle); non-Ex D3D9 must reject it.
	{
		HANDLE nullShared = nullptr;
		IDirect3DTexture9 *sharedOut = nullptr;
		ok &= (dev->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sharedOut, &nullShared) == D3DERR_INVALIDCALL) &&
		      (sharedOut == nullptr);
	}
	if (!reserve.Start(warp)) return 1;
	ok &= burst(a);
	reserve.EndFrame(false);
	WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	const auto before = mc::Diag().simTexCrCnt;
	ok &= burst(b);
	const auto sync = mc::Diag().simTexCrCnt - before;
	std::printf("Arizona DXT1 repeated burst, game thread creations = %u / 24\n", sync);
	ok &= reserve.Hits() == 24;
	for (auto *left : a)
		for (auto *right : b)
			ok &= left && right && static_cast<D11Texture9 *>(left)->D3DTex() != static_cast<D11Texture9 *>(right)->D3DTex();
	reserve.EndFrame(false);
	reserve.EndFrame(true);
	WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	IDirect3DTexture9 *extra = nullptr;
	ok &= SUCCEEDED(dev->CreateTexture(512, 512, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &extra, nullptr));
	ok &= mc::Diag().simTexCrCnt == before + 1;
	if (extra) extra->Release();
	for (auto *t : a) if (t) t->Release();
	for (auto *t : b) if (t) t->Release();
	presenter.*Gpu::value = nullptr;
	dev->Release();
	warp->Release();
	return ok && before == 24 && sync == 0 ? 0 : 1;
}
