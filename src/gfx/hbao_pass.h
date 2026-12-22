// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <d3d11.h>
#include <stdint.h>

#include "nv13_pass.h"

namespace mc::gfx {

// NVIDIA 0x13-compatible AO. Allocates GPU resources on first use.
class HbaoPass {
public:
	bool Init(ID3D11Device *dev);
	void Shutdown();
	void ReleaseRuntimeTargets() { ReleaseTargets(); }

	void Apply(ID3D11DeviceContext *ctx, ID3D11RenderTargetView *colorRtv,
	           ID3D11DepthStencilView *curDsv, ID3D11ShaderResourceView *depthSrv,
	           const D3DVIEWPORT9 &vp, uint32_t rtW, uint32_t rtH,
	           const D3DMATRIX &proj, float projScale, uint32_t quality,
	           bool recordingCl = false, bool *outClUsed = nullptr, bool *outClAbort = nullptr);

	void UpdateReplayClCbs(ID3D11DeviceContext *immCtx, float projScale, bool firstUpload,
	                       uint32_t *outMaps = nullptr);

private:
	bool EnsureShaders();
	void ReleaseTargets();

	nv13::Pass m_nv13;
	bool m_nv13Reported = false;

	ID3D11Device *m_dev = nullptr;
	bool m_shadersOk = false;
	bool m_shaderErr = false;
	ID3D11SamplerState *m_smpPoint = nullptr;
	ID3D11BlendState *m_blendOff = nullptr;
	ID3D11BlendState *m_blendMul = nullptr;
	ID3D11DepthStencilState *m_dsOff = nullptr;
	ID3D11RasterizerState *m_rsNoCull = nullptr;

	uint32_t m_clRtW = 0, m_clRtH = 0;
	D3DMATRIX m_clProj{};
	float m_clLastProjScale = -1.0f;
};

} // namespace mc::gfx
