// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d11.h>
#include <stdint.h>

namespace mc::gfx {

struct ReadbackFootprint {
	uint32_t width;
	uint32_t height;
	uint32_t rows;

	bool Fits(const ReadbackFootprint &other) const
	{
		return width >= other.width && height >= other.height;
	}
};

inline ReadbackFootprint GetReadbackFootprint(DXGI_FORMAT format, uint32_t w, uint32_t h)
{
	const bool bc = (format >= DXGI_FORMAT_BC1_TYPELESS && format <= DXGI_FORMAT_BC5_SNORM) ||
	                (format >= DXGI_FORMAT_BC6H_TYPELESS && format <= DXGI_FORMAT_BC7_UNORM_SRGB);
	if (!bc) return { w, h, h };
	// BC mips below 4x4 still occupy one full block, and a standalone staging texture must be block aligned.
	return { (w + 3u) & ~3u, (h + 3u) & ~3u, (h + 3u) / 4u };
}

class ReadbackStaging {
public:
	ReadbackStaging() = default;
	~ReadbackStaging() { Clear(); }
	ReadbackStaging(const ReadbackStaging &) = delete;
	ReadbackStaging &operator=(const ReadbackStaging &) = delete;

	ID3D11Texture2D *Get() const { return m_texture; }

	void Clear()
	{
		ReleaseTexture(m_texture);
		ReleaseTexture(m_resolveTarget);
	}

	bool Ensure(ID3D11Device *dev, DXGI_FORMAT format, const ReadbackFootprint &mip)
	{
		if (m_texture && m_format == format && m_capacity.Fits(mip)) return true;
		ReleaseTexture(m_texture);
		const D3D11_TEXTURE2D_DESC sd{ mip.width, mip.height, 1, 1, format, { 1, 0 }, D3D11_USAGE_STAGING,
		                                0, D3D11_CPU_ACCESS_READ, 0 };
		if (FAILED(dev->CreateTexture2D(&sd, nullptr, &m_texture)) || !m_texture) return false;
		m_capacity = mip;
		m_format = format;
		return true;
	}

	ID3D11Texture2D *AcquireResolveTarget(ID3D11Device *dev, DXGI_FORMAT format, UINT width, UINT height)
	{
		if (m_resolveTarget) {
			D3D11_TEXTURE2D_DESC desc{};
			m_resolveTarget->GetDesc(&desc);
			// ResolveSubresource requires exact dimensions even when the staging texture can be larger.
			if (desc.Format == format && desc.Width == width && desc.Height == height) return m_resolveTarget;
			ReleaseTexture(m_resolveTarget);
		}
		const D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, 0, 0, 0};
		if (FAILED(dev->CreateTexture2D(&desc, nullptr, &m_resolveTarget))) return nullptr;
		return m_resolveTarget;
	}

private:
	static void ReleaseTexture(ID3D11Texture2D *&texture)
	{
		if (texture) texture->Release();
		texture = nullptr;
	}

	ID3D11Texture2D *m_texture = nullptr; // [RenderThread]
	ID3D11Texture2D *m_resolveTarget = nullptr; // [RenderThread]
	ReadbackFootprint m_capacity{}; // [RenderThread]
	DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN; // [RenderThread]
};

class BufferReadbackStaging {
public:
	BufferReadbackStaging() = default;
	~BufferReadbackStaging() { Clear(); }
	BufferReadbackStaging(const BufferReadbackStaging &) = delete;
	BufferReadbackStaging &operator=(const BufferReadbackStaging &) = delete;

	ID3D11Buffer *Get() const { return m_buffer; }

	void Clear()
	{
		if (m_buffer) m_buffer->Release();
		m_buffer = nullptr;
		m_capacity = 0u;
	}

	bool Ensure(ID3D11Device *dev, uint32_t bytes)
	{
		if (!dev || bytes == 0u) return false;
		const uint32_t aligned = (bytes + 15u) & ~15u;
		if (m_buffer && m_capacity >= aligned) return true;
		Clear();
		const uint32_t allocBytes = (aligned < 65536u) ? 65536u : aligned;
		D3D11_BUFFER_DESC bd{};
		bd.ByteWidth      = allocBytes;
		bd.Usage          = D3D11_USAGE_STAGING;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(dev->CreateBuffer(&bd, nullptr, &m_buffer)) || !m_buffer) return false;
		m_capacity = allocBytes;
		return true;
	}

private:
	ID3D11Buffer *m_buffer   = nullptr; // [RenderThread]
	uint32_t      m_capacity = 0u;      // [RenderThread]
};

} // namespace mc::gfx
