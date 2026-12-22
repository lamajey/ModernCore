// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "hbao_pass.h"
#include "../core/log.h"

#include <cmath>

namespace mc::gfx {

bool HbaoPass::Init(ID3D11Device *dev)
{
	m_dev = dev;
	return dev != nullptr;
}

void HbaoPass::ReleaseTargets()
{
	m_nv13.ReleaseTargets();
	m_clRtW = m_clRtH = 0;
}

void HbaoPass::Shutdown()
{
	ReleaseTargets();
	m_nv13 = {};
	m_nv13Reported = false;
	const auto release = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
	release(m_rsNoCull); release(m_dsOff); release(m_blendMul); release(m_blendOff); release(m_smpPoint);
	m_shadersOk = m_shaderErr = false;
	m_dev = nullptr;
}

bool HbaoPass::EnsureShaders()
{
	if (m_shadersOk) return true;
	if (m_shaderErr || !m_dev) return false;

	D3D11_SAMPLER_DESC sd{};
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sd.MaxLOD = D3D11_FLOAT32_MAX;
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	m_dev->CreateSamplerState(&sd, &m_smpPoint);

	D3D11_BLEND_DESC bd{};
	bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	m_dev->CreateBlendState(&bd, &m_blendOff);

	bd.RenderTarget[0].BlendEnable           = TRUE;
	bd.RenderTarget[0].SrcBlend              = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].DestBlend             = D3D11_BLEND_SRC_COLOR;
	bd.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_ONE;
	bd.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
	m_dev->CreateBlendState(&bd, &m_blendMul);

	D3D11_DEPTH_STENCIL_DESC dsd{};
	dsd.DepthEnable    = FALSE;
	dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	m_dev->CreateDepthStencilState(&dsd, &m_dsOff);

	D3D11_RASTERIZER_DESC rd{};
	rd.FillMode = D3D11_FILL_SOLID;
	rd.CullMode = D3D11_CULL_NONE;
	m_dev->CreateRasterizerState(&rd, &m_rsNoCull);

	m_shadersOk = m_smpPoint && m_blendOff && m_blendMul && m_dsOff && m_rsNoCull;
	if (!m_shadersOk) {
		m_shaderErr = true;
		LogError("HbaoPass: initialization failed");
		return false;
	}
	return true;
}

void HbaoPass::UpdateReplayClCbs(ID3D11DeviceContext *immCtx, float projScale, bool firstUpload,
                                 uint32_t *outMaps)
{
	if (!immCtx || !m_shadersOk || m_clRtW < 128u || m_clRtH < 128u)
		return;
	if (!firstUpload && fabsf(projScale - m_clLastProjScale) < 1e-5f)
		return;

	const float effScale = (fabsf(projScale - 1.0f) > 1e-4f) ? projScale : 1.0f;
	const float p11 = m_clProj._11 * effScale, p22 = m_clProj._22 * effScale;
	if (!std::isfinite(p11) || !std::isfinite(p22) || fabsf(p11) < 0.1f || fabsf(p22) < 0.1f)
		return;

	const bool uploaded = m_nv13.Upload(immCtx, m_clProj, effScale, m_clRtW, m_clRtH);
	m_clLastProjScale = projScale;
	if (uploaded && outMaps) ++(*outMaps);
}

void HbaoPass::Apply(ID3D11DeviceContext *ctx, ID3D11RenderTargetView *colorRtv,
                     ID3D11DepthStencilView *curDsv, ID3D11ShaderResourceView *depthSrv,
                     const D3DVIEWPORT9 &vp, uint32_t rtW, uint32_t rtH,
                     const D3DMATRIX &proj, float projScale, uint32_t quality,
                     bool recordingCl, bool *outClUsed, bool *outClAbort)
{
	if (!ctx || !colorRtv || !depthSrv || !m_dev || quality == 0u || rtW < 128u || rtH < 128u)
		return;
	// Skip letterboxed cutscenes / sub-viewports / compressed-Z so full-screen AO never shifts or squashes.
	if (vp.X != 0u || vp.Y != 0u || vp.Width != rtW || vp.Height != rtH ||
	    fabsf(vp.MinZ) > 1e-4f || fabsf(vp.MaxZ - 1.0f) > 1e-4f)
		return;
	const float p11 = proj._11 * ((fabsf(projScale - 1.0f) > 1e-4f) ? projScale : 1.0f);
	const float p22 = proj._22 * ((fabsf(projScale - 1.0f) > 1e-4f) ? projScale : 1.0f);
	if (fabsf(p11) < 0.1f || fabsf(p22) < 0.1f || fabsf(proj._43) < 1e-4f)
		return;

	// An unusable frustum skips AO without invalidating the scene's replay command list.
	if (!(proj._33 > 1.0f && proj._43 < 0.0f) || !std::isfinite(proj._33) || !std::isfinite(proj._43) ||
	    !std::isfinite(p11) || !std::isfinite(p22) || !std::isfinite(proj._31) || !std::isfinite(proj._32))
		return;

	const bool highQ = (quality >= 2u);

	D3D11_SHADER_RESOURCE_VIEW_DESC dSrvDesc{};
	depthSrv->GetDesc(&dSrvDesc);
	const bool isMsaa = (dSrvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS);

	if ((recordingCl ? m_shadersOk : EnsureShaders()) &&
	    m_nv13.Apply(m_dev, ctx, colorRtv, curDsv, depthSrv, rtW, rtH, proj, fabsf(p22 / proj._22),
	                 highQ, isMsaa, m_smpPoint, m_blendOff, m_blendMul, m_rsNoCull, m_dsOff, recordingCl)) {
		if (recordingCl) {
			m_clRtW = rtW;
			m_clRtH = rtH;
			m_clProj = proj;
			m_clLastProjScale = -1.0f;
			if (outClUsed) *outClUsed = true;
		} else if (!m_nv13Reported) {
			LogInfo("HbaoPass: NVIDIA 0x13 AO active");
			m_nv13Reported = true;
		}
	} else if (recordingCl) {
		if (outClAbort) *outClAbort = true;
	} else if (!m_nv13Reported) {
		LogError("HbaoPass: NVIDIA 0x13 AO failed (q=%u, %ux%u, p33=%.7f, p43=%.7f)", quality, rtW, rtH, proj._33, proj._43);
		m_nv13Reported = true;
	}
}

} // namespace mc::gfx
