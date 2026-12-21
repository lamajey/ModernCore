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

#include "gfx/d3d11_device9.h"
#include <cstdio>

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;
struct Fixture {
	friend bool TestFormats(Fixture, Device &);
};

int g_failures = 0;

void Check(bool ok, const char *message)
{
	if (ok) return;
	std::printf("FAIL: %s\n", message);
	++g_failures;
}

template<auto Presenter, auto Device11>
struct Access {
	friend bool TestFormats(Fixture, Device &dev)
	{
		auto &warp = (dev.*Presenter).*Device11;
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
		                             D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return false;

		IDirect3DTexture9 *texture = nullptr;
		HRESULT hr = dev.CreateTexture(4, 4, 1, 0, D3DFMT_P8, D3DPOOL_MANAGED, &texture, nullptr);
		Check(hr == D3DERR_INVALIDCALL && !texture, "palette indices would be treated as BGRA texels");
		if (texture) texture->Release();

		auto *const invalidCube = reinterpret_cast<IDirect3DCubeTexture9 *>(1);
		IDirect3DCubeTexture9 *cube = invalidCube;
		hr = dev.CreateCubeTexture(4, 1, 0, D3DFMT_YUY2, D3DPOOL_DEFAULT, &cube, nullptr);
		Check(hr == D3DERR_INVALIDCALL && !cube, "unsupported cube should clear its output");
		if (cube && cube != invalidCube) cube->Release();

		// 2 and 8 bytes per texel against the 4-byte compatibility storage: sampling these would read
		// half the data (L6V5U5) or run past the texture (Q16W16V16U16).
		for (const D3DFORMAT packed : {D3DFMT_L6V5U5, D3DFMT_Q16W16V16U16}) {
			texture = reinterpret_cast<IDirect3DTexture9 *>(1);
			hr = dev.CreateTexture(4, 4, 1, 0, packed, D3DPOOL_MANAGED, &texture, nullptr);
			Check(hr == D3DERR_INVALIDCALL && !texture, "packed normals are refused as sampled textures");
			if (texture && texture != reinterpret_cast<IDirect3DTexture9 *>(1)) texture->Release();
		}

		const auto nullFmt = static_cast<D3DFORMAT>(MAKEFOURCC('N','U','L','L'));
		const auto depthFmt = static_cast<D3DFORMAT>(MAKEFOURCC('D','F','2','4'));
		IDirect3DSurface9 *surface = nullptr;
		hr = dev.CreateRenderTarget(4, 4, nullFmt, D3DMULTISAMPLE_NONE, 0, FALSE, &surface, nullptr);
		Check(SUCCEEDED(hr) && surface && static_cast<D11Surface9 *>(surface)->Rtv(), "dummy color target remains usable");
		if (surface) surface->Release();

		surface = nullptr;
		hr = dev.CreateDepthStencilSurface(4, 4, depthFmt, D3DMULTISAMPLE_NONE, 0, FALSE, &surface, nullptr);
		Check(SUCCEEDED(hr) && surface && static_cast<D11Surface9 *>(surface)->Dsv(), "legacy depth-stencil stays usable");
		if (surface) surface->Release();

		surface = nullptr;
		hr = dev.CreateOffscreenPlainSurface(4, 4, D3DFMT_YUY2, D3DPOOL_SYSTEMMEM, &surface, nullptr);
		D3DLOCKED_RECT lock{};
		Check(SUCCEEDED(hr) && surface && SUCCEEDED(surface->LockRect(&lock, nullptr, 0)) && lock.pBits,
		      "CPU-only offscreen surface opens and locks");
		if (surface) {
			if (lock.pBits) surface->UnlockRect();
			surface->Release();
		}

		D3D11_TEXTURE2D_DESC desc{4, 4, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
		                        D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0u, D3D11_RESOURCE_MISC_SHARED};
		ID3D11Texture2D *owner = nullptr;
		if (FAILED(warp->CreateTexture2D(&desc, nullptr, &owner))) return false;
		IDXGIResource *shared = nullptr;
		HANDLE handle = nullptr;
		bool ready = SUCCEEDED(owner->QueryInterface(IID_PPV_ARGS(&shared))) &&
		             SUCCEEDED(shared->GetSharedHandle(&handle)) && handle;
		if (ready) {
			texture = nullptr;
			hr = dev.CreateTexture(1, 1, 1, 0, D3DFMT_P8, D3DPOOL_DEFAULT, &texture, &handle);
			D3DSURFACE_DESC textureDesc{};
			Check(SUCCEEDED(hr) && texture && SUCCEEDED(texture->GetLevelDesc(0, &textureDesc)) &&
			      textureDesc.Width == 4 && textureDesc.Height == 4, "shared texture uses imported dimensions and format");
			if (texture) texture->Release();
		}
		if (shared) shared->Release();
		owner->Release();
		return ready;
	}
};

template struct Access<&Device::m_presenter, &D3D11Presenter::m_dev>;
}

int main()
{
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	const bool ok = TestFormats(Fixture{}, *dev);
	dev->Release();
	if (ok && !g_failures) std::puts("PASS mapped texture descriptors, sampled-format refusal, and compatibility surfaces");
	return ok ? (g_failures ? 1 : 0) : 2;
}
