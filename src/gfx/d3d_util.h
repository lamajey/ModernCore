// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d11.h>
#include <d3d9.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace mc::gfx {

inline void ColorToFloat4(D3DCOLOR c, float out[4]) noexcept
{
	out[0] = ((c >> 16) & 0xFFu) / 255.0f;
	out[1] = ((c >> 8) & 0xFFu) / 255.0f;
	out[2] = (c & 0xFFu) / 255.0f;
	out[3] = ((c >> 24) & 0xFFu) / 255.0f;
}

inline D3D11_PRIMITIVE_TOPOLOGY MapTopology(D3DPRIMITIVETYPE pt) noexcept
{
	switch (pt) {
	case D3DPT_POINTLIST:     return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
	case D3DPT_LINELIST:      return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
	case D3DPT_LINESTRIP:     return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
	case D3DPT_TRIANGLELIST:  return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
	case D3DPT_TRIANGLESTRIP: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
	default:                  return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
	}
}

inline uint32_t PrimToVertCount(D3DPRIMITIVETYPE pt, uint32_t primCount) noexcept
{
	switch (pt) {
	case D3DPT_POINTLIST:     return primCount;
	case D3DPT_LINELIST:      return primCount * 2u;
	case D3DPT_LINESTRIP:     return primCount ? (primCount + 1u) : 0u;
	case D3DPT_TRIANGLELIST:  return primCount * 3u;
	case D3DPT_TRIANGLESTRIP: return primCount ? (primCount + 2u) : 0u;
	case D3DPT_TRIANGLEFAN:   return primCount ? (primCount + 2u) : 0u;
	default:                  return 0u;
	}
}

inline D3DMATRIX MulMat4(const D3DMATRIX &a, const D3DMATRIX &b) noexcept
{
	D3DMATRIX r{};
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] +
			            a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
	return r;
}

inline void MergeBoundSpheres(float dst[4], const float src[4]) noexcept
{
	if (src[3] <= 0.0f) return;
	if (dst[3] <= 0.0f) {
		memcpy(dst, src, 16);
		return;
	}
	const float dx = src[0] - dst[0];
	const float dy = src[1] - dst[1];
	const float dz = src[2] - dst[2];
	const float d  = sqrtf(dx * dx + dy * dy + dz * dz);
	if (d + src[3] <= dst[3]) return;
	if (d + dst[3] <= src[3]) {
		memcpy(dst, src, 16);
		return;
	}
	const float newR = 0.5f * (d + dst[3] + src[3]);
	const float t    = (d > 1e-5f) ? ((newR - dst[3]) / d) : 0.0f;
	dst[0] += dx * t;
	dst[1] += dy * t;
	dst[2] += dz * t;
	dst[3]  = newR;
}

} // namespace mc::gfx
