// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "vertex_alpha.h"
#include <stdint.h>

namespace mc::retained {

// Native building and car callbacks set alpha per mesh, after the capture point.
// A prelit stream is also required by the vertex shader to consume that alpha.
struct DrawPassInputs {
	bool    texHasAlpha;    // base texture carries an alpha channel
	bool    hasVertexAlpha; // some prelit vertex colour in this submesh has alpha < 255
	bool    hasPrelit;   // same prelit input as the vertex shader
	bool    zWrite;
	bool    alphaRefZero;   // D3DRS_ALPHAREF == 0
	bool    carPipe;        // CVehiclePipe / CCarPipe: GTA keeps material alpha opaque there
	uint8_t matAlpha;
};

enum class DrawPassKind : uint8_t {
	Solid       = 0, // no blending, ZWrite
	Cutout      = 1, // blend ON, ZWrite ON, optional alpha test
	Transparent = 2, // blend ON, back-to-front
};

inline bool BlendsVertexAlpha(const DrawPassInputs &in)
{
	return VertAlphaBlends(in.hasVertexAlpha, in.hasPrelit);
}

inline bool IsTranslucentDraw(const DrawPassInputs &in)
{
	return in.texHasAlpha || BlendsVertexAlpha(in) || in.matAlpha < 255u;
}

inline DrawPassKind SelectDrawPass(const DrawPassInputs &in)
{
	if (!in.zWrite || (!in.carPipe && in.matAlpha < 255u && in.alphaRefZero))
		return DrawPassKind::Transparent;
	if (IsTranslucentDraw(in)) return DrawPassKind::Cutout;
	return DrawPassKind::Solid;
}

inline constexpr float kDualPassAlphaThreshold = 128.0f / 255.0f;

inline bool WantsRetainedAlphaTest(bool isTranslucent, bool alphaFuncActive)
{
	return isTranslucent && alphaFuncActive;
}

// PS2 / SkyGFX / Arizona core.asi Dual-Pass Transparency (0x005DA6A5):
// Pass 1 writes Z for pixels with alpha >= 128/255; Pass 2 blends alpha < 128/255 without ZWrite (#169).
inline bool NeedsDualPassAlpha(const DrawPassInputs &in, bool dualPassModActive, uint32_t alphaRef)
{
	if (!dualPassModActive || in.carPipe || !in.zWrite)
		return false;
	if (SelectDrawPass(in) != DrawPassKind::Cutout)
		return false;
	return BlendsVertexAlpha(in) || (in.texHasAlpha && alphaRef < 128u);
}

} // namespace mc::retained
