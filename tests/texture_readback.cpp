// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/readback_staging.h"

#include <d3d11.h>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <wrl/client.h>

#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;
using namespace mc::gfx;

static bool CheckMipCopies(ID3D11Device *dev, ID3D11DeviceContext *ctx, DXGI_FORMAT format, UINT blockBytes, UINT mips)
{
	constexpr UINT kMips = 4u;
	const D3D11_TEXTURE2D_DESC desc{ 8u, 8u, mips, 1u, format, { 1u, 0u }, D3D11_USAGE_DEFAULT, 0, 0, 0 };
	D3D11_SUBRESOURCE_DATA data[kMips]{};
	uint8_t pixels[kMips][256]{};
	for (UINT level = 0; level < mips; ++level) {
		const UINT side = 8u >> level;
		const UINT width = blockBytes ? (side + 3u) / 4u : side;
		const UINT pitch = width * (blockBytes ? blockBytes : 4u);
		memset(pixels[level], static_cast<int>(17u + level), sizeof(pixels[level]));
		data[level] = { pixels[level], pitch, 0u };
	}
	ComPtr<ID3D11Texture2D> texture;
	if (FAILED(dev->CreateTexture2D(&desc, data, &texture))) return false;
	const auto full = GetReadbackFootprint(format, 8u, 8u);
	const auto tiny = GetReadbackFootprint(format, 1u, 1u);
	if (tiny.width != (blockBytes ? 4u : 1u) || tiny.height != tiny.width || tiny.rows != 1u || tiny.Fits(full))
		return false;
	for (UINT start : { 0u, mips - 1u }) {
		const auto size = start == 0u ? full : tiny;
		const D3D11_TEXTURE2D_DESC stagingDesc{ size.width, size.height, 1u, 1u, format, { 1u, 0u },
		                                       D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
		ComPtr<ID3D11Texture2D> staging;
		if (FAILED(dev->CreateTexture2D(&stagingDesc, nullptr, &staging))) return false;
		for (UINT level = start; level < mips; ++level) {
			const UINT side = 8u >> level;
			const auto mip = GetReadbackFootprint(format, side, side);
			if (!size.Fits(mip)) return false;
			ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), level, nullptr);
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
			bool same = true;
			for (UINT y = 0; y < mip.rows; ++y) {
				const auto *row = static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch;
				same &= memcmp(row, pixels[level] + y * data[level].SysMemPitch, data[level].SysMemPitch) == 0;
			}
			ctx->Unmap(staging.Get(), 0);
			if (!same) return false;
		}
	}
	return true;
}

static bool CheckOddMip(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	constexpr auto fmt = DXGI_FORMAT_BC1_UNORM;
	const D3D11_TEXTURE2D_DESC desc{ 12u, 20u, 3u, 1u, fmt, { 1u, 0u }, D3D11_USAGE_DEFAULT, 0, 0, 0 };
	ComPtr<ID3D11Texture2D> texture;
	if (FAILED(dev->CreateTexture2D(&desc, nullptr, &texture))) return false;
	const uint8_t pixels[2][16] = {{ 1, 2, 3, 4, 5, 6, 7, 8 }, { 8, 7, 6, 5, 4, 3, 2, 1 }};
	ctx->UpdateSubresource(texture.Get(), 2, nullptr, pixels, 16, 0);
	ReadbackStaging staging;
	const auto mip = GetReadbackFootprint(fmt, 3u, 5u);
	if (!staging.Ensure(dev, fmt, GetReadbackFootprint(fmt, 12u, 20u)) ||
	    !staging.Ensure(dev, fmt, mip)) return false;
	ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), 2, nullptr);
	D3D11_MAPPED_SUBRESOURCE ms{};
	if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
	const auto *data = static_cast<const uint8_t *>(ms.pData);
	const bool ok = ms.RowPitch >= 8 && !memcmp(data, pixels[0], 8) && !memcmp(data + ms.RowPitch, pixels[1], 8);
	ctx->Unmap(staging.Get(), 0);
	return ok;
}

static bool CheckStagingLifetime(ID3D11Device *dev)
{
	ReadbackStaging staging;
	const auto tiny = GetReadbackFootprint(DXGI_FORMAT_BC1_UNORM, 3u, 5u);
	if (tiny.width != 4u || tiny.height != 8u || tiny.rows != 2u) return false;
	if (!staging.Ensure(dev, DXGI_FORMAT_BC1_UNORM, { 16u, 16u, 4u })) return false;
	ComPtr<ID3D11Texture2D> first = staging.Get();
	if (!staging.Ensure(dev, DXGI_FORMAT_BC1_UNORM, tiny) || staging.Get() != first.Get()) return false;
	if (!staging.Ensure(dev, DXGI_FORMAT_BC3_UNORM, tiny) || staging.Get() == first.Get()) return false;
	D3D11_TEXTURE2D_DESC td{};
	staging.Get()->GetDesc(&td);
	if (td.Format != DXGI_FORMAT_BC3_UNORM || td.Width != 4 || td.Height != 8) return false;
	staging.Clear();
	if (staging.Get() != nullptr || !staging.Ensure(dev, DXGI_FORMAT_BC3_UNORM, tiny)) return false;
	staging.Get()->GetDesc(&td);
	return td.Width == 4 && td.Height == 8;
}

static bool CheckMsaaReadback(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	constexpr UINT w = 8u, h = 6u;
	constexpr auto format = DXGI_FORMAT_B8G8R8A8_UNORM;
	ReadbackStaging staging;
	if (!staging.Ensure(dev, format, GetReadbackFootprint(format, w, h))) return false;
	ComPtr<ID3D11Texture2D> first = staging.AcquireResolveTarget(dev, format, w, h);
	if (!first) return false;
	for (const UINT samples : {2u, 4u, 8u}) {
		UINT levels = 0;
		if (FAILED(dev->CheckMultisampleQualityLevels(format, samples, &levels)) || levels == 0u) {
			if (samples == 4u) return false;
			continue;
		}
		const D3D11_TEXTURE2D_DESC desc{w, h, 1, 1, format, {samples, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
		ComPtr<ID3D11Texture2D> source;
		ComPtr<ID3D11RenderTargetView> rtv;
		if (FAILED(dev->CreateTexture2D(&desc, nullptr, &source)) ||
		    FAILED(dev->CreateRenderTargetView(source.Get(), nullptr, &rtv))) return false;
		for (const UINT red : {0u, 1u}) {
			auto *resolved = staging.AcquireResolveTarget(dev, format, w, h);
			if (resolved != first.Get()) return false;
			const float color[]{static_cast<float>(red), 0.0f, static_cast<float>(1u - red), 1.0f};
			ctx->ClearRenderTargetView(rtv.Get(), color);
			ctx->ResolveSubresource(resolved, 0, source.Get(), 0, format);
			ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, resolved, 0, nullptr);
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
			const uint32_t expected = red ? 0xffff0000u : 0xff0000ffu;
			bool same = true;
			for (UINT y = 0; y < h; ++y) {
				const auto *row = static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch;
				for (UINT x = 0; x < w; ++x)
					same &= memcmp(row + x * 4u, &expected, sizeof(expected)) == 0;
			}
			ctx->Unmap(staging.Get(), 0);
			if (!same) return false;
		}
		std::printf("MSAA %ux: resolve reuse and pixels PASS\n", samples);
	}

	if (!staging.Ensure(dev, DXGI_FORMAT_R8G8B8A8_UNORM, GetReadbackFootprint(DXGI_FORMAT_R8G8B8A8_UNORM, w, h)) ||
	    staging.AcquireResolveTarget(dev, format, w, h) != first.Get()) return false;
	ComPtr<ID3D11Texture2D> resized = staging.AcquireResolveTarget(dev, format, w / 2u, h);
	ComPtr<ID3D11Texture2D> changed = staging.AcquireResolveTarget(dev, DXGI_FORMAT_R8G8B8A8_UNORM, w / 2u, h);
	if (!resized || resized.Get() == first.Get() || !changed || changed.Get() == resized.Get()) return false;
	D3D11_TEXTURE2D_DESC resolvedDesc{};
	changed->GetDesc(&resolvedDesc);
	if (resolvedDesc.Width != w / 2u || resolvedDesc.Height != h || resolvedDesc.SampleDesc.Count != 1u ||
	    resolvedDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return false;
	staging.Clear();
	auto *fresh = staging.AcquireResolveTarget(dev, DXGI_FORMAT_R8G8B8A8_UNORM, w / 2u, h);
	return fresh && fresh != changed.Get();
}

int main()
{
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return 1;
	if (!CheckStagingLifetime(dev.Get()) || !CheckOddMip(dev.Get(), ctx.Get())) return 1;
	if (!CheckMsaaReadback(dev.Get(), ctx.Get())) {
		std::puts("MSAA readback resolve allocation or pixel mismatch");
		return 1;
	}
	struct Format { DXGI_FORMAT id; UINT blockBytes; };
	const Format formats[] = {
		{ DXGI_FORMAT_B8G8R8A8_UNORM, 0 }, { DXGI_FORMAT_R16G16_FLOAT, 0 },
		{ DXGI_FORMAT_BC1_UNORM, 8 }, { DXGI_FORMAT_BC2_UNORM, 16 }, { DXGI_FORMAT_BC3_UNORM, 16 },
		{ DXGI_FORMAT_BC4_UNORM, 8 }, { DXGI_FORMAT_BC5_UNORM, 16 },
	};
	for (const auto &format : formats) {
		if (CheckMipCopies(dev.Get(), ctx.Get(), format.id, format.blockBytes, 1u) &&
		    CheckMipCopies(dev.Get(), ctx.Get(), format.id, format.blockBytes, 4u)) continue;
		std::printf("Readback mip pixels mismatch, DXGI format %u\n", static_cast<unsigned>(format.id));
		return 1;
	}
	std::puts("texture_readback: mip staging reuse, BC block sizes and MSAA resolve reuse PASS");
	return 0;
}
