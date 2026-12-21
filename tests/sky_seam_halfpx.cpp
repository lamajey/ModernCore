// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// A shared sky edge must cover each pixel exactly once across shader and fixed-function draws.
// Half-pixel disagreement exposes the previous frame or draws translucent edges twice.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

#include "core/config.h"
#include "core/debug_diag.h"
#include "core/log.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/d3d9_halfpx.h"
#include "gfx/shader_cache.h"

namespace mc {

Config g_cfg{};
const char *PluginDir() { return ""; }
const wchar_t *PluginDirW() { return L""; }
void LogInfo(const char *, ...) {}
void LogWarn(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "  [LogWarn] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
	va_end(ap);
}
void LogError(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "  [LogError] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
	va_end(ap);
}
DiagCounters &Diag() { static DiagCounters d{}; return d; }

namespace gfx {
bool ShaderCacheLookup(const char *, size_t, const char *, const char *, std::vector<uint8_t> &) { return false; }
void ShaderCacheStore(const char *, size_t, const char *, const char *, const std::vector<uint8_t> &) {}
void ShaderCacheFlush() {}
} // namespace gfx
} // namespace mc

#include "../src/gfx/d3d11_shaders.cpp"
#include "../src/gfx/d3d11_shader_transpile.cpp"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap; va_start(ap, fmt);
		fprintf(stderr, "[FAIL] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
		va_end(ap);
	}
}

uint32_t FloatToBits(float f)
{
	uint32_t u = 0u;
	memcpy(&u, &f, 4u);
	return u;
}

ID3DBlob *Compile(const char *src, size_t len, const char *entry, const char *profile)
{
	ID3DBlob *code = nullptr, *err = nullptr;
	const HRESULT hr = D3DCompile(src, len, nullptr, nullptr, nullptr, entry, profile, 0, 0, &code, &err);
	Check(SUCCEEDED(hr) && code != nullptr, "D3DCompile %s/%s failed: %s", entry, profile,
	      err ? static_cast<const char *>(err->GetBufferPointer()) : "");
	if (err) err->Release();
	return SUCCEEDED(hr) ? code : nullptr;
}

ID3D11Buffer *MakeCb(ID3D11Device *dev, const void *data, UINT size)
{
	D3D11_BUFFER_DESC bd{ (size + 15u) & ~15u, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	std::vector<uint8_t> tmp(bd.ByteWidth, 0u);
	memcpy(tmp.data(), data, size);
	D3D11_SUBRESOURCE_DATA init{ tmp.data(), 0, 0 };
	ID3D11Buffer *cb = nullptr;
	Check(SUCCEEDED(dev->CreateBuffer(&bd, &init, &cb)), "CreateBuffer(constant) failed");
	return cb;
}

void SuiteA_HalfPxRule()
{
	printf("[Suite A] UsesD3D9HalfPxOffset truth table\n");
	using mc::gfx::UsesD3D9HalfPxOffset;
	Check(!UsesD3D9HalfPxOffset(true, 1u, D3DCMP_LESSEQUAL), "depth-tested 3D must stay unshifted");
	Check(!UsesD3D9HalfPxOffset(true, 1u, D3DCMP_LESS), "depth-tested 3D (LESS) must stay unshifted");
	Check(UsesD3D9HalfPxOffset(true, 0u, D3DCMP_LESSEQUAL), "Z-off draw (sky) must get the D3D9 half-pixel offset");
	Check(UsesD3D9HalfPxOffset(true, 1u, D3DCMP_ALWAYS), "ZFUNC ALWAYS counts as no depth test");
	Check(UsesD3D9HalfPxOffset(false, 1u, D3DCMP_LESSEQUAL), "no DSV bound counts as no depth test");
	Check(mc::gfx::kFfpFlagNoDepthHalfPx == (1u << 13), "kFfpFlagNoDepthHalfPx must match kStateNoDepthHalfPx in VsFfp3D");
}

void SuiteB_SkySeam(ID3D11Device *dev, ID3D11DeviceContext *ctx, const char *drv, bool depth, bool ortho)
{
	printf("[Suite B] %s: skygrad-style curtain (transpiled VS) + FFP sky cap share an edge\n", drv);
	const uint32_t W = 320u, H = 240u;

	ID3DBlob *ffpVs = Compile(mc::gfx::kFfpVsHlsl, sizeof(mc::gfx::kFfpVsHlsl) - 1u, "VsFfp3D", "vs_5_0");
	static const char kPs[] = "float4 main(float4 p : SV_POSITION) : SV_Target { return float4(0, 0.5, 0, 1); }";
	ID3DBlob *psBlob = Compile(kPs, sizeof(kPs) - 1u, "main", "ps_5_0");
	// skygrad.asi curtain VS shape: dp4 oPos.xyzw, v0, c0..c3.
	static const char kVs9[] =
		"float4 c[4] : register(c0);\n"
		"float4 main(float4 p : POSITION0) : POSITION0 { return float4(dot(p, c[0]), dot(p, c[1]), dot(p, c[2]), dot(p, c[3])); }\n";
	ID3DBlob *vs9 = Compile(kVs9, sizeof(kVs9) - 1u, "main", "vs_2_0");
	if (!ffpVs || !psBlob || !vs9) {
		if (ffpVs) ffpVs->Release();
		if (psBlob) psBlob->Release();
		if (vs9) vs9->Release();
		return;
	}
	mc::gfx::TranspiledShader tvs{};
	const bool okT = mc::gfx::TranspileD3D9Shader(dev, static_cast<const DWORD *>(vs9->GetBufferPointer()), vs9->GetBufferSize() / 4u, tvs);
	vs9->Release();
	Check(okT && tvs.vs != nullptr, "TranspileD3D9Shader (curtain VS) failed");

	ID3D11VertexShader *vsFfp = nullptr; ID3D11PixelShader *ps = nullptr;
	dev->CreateVertexShader(ffpVs->GetBufferPointer(), ffpVs->GetBufferSize(), nullptr, &vsFfp);
	dev->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);
	psBlob->Release();

	const D3D11_INPUT_ELEMENT_DESC iedFfp[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR",    1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 3, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 7, DXGI_FORMAT_R32_UINT,        1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	const D3D11_INPUT_ELEMENT_DESC ied9[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	ID3D11InputLayout *ilFfp = nullptr, *il9 = nullptr;
	dev->CreateInputLayout(iedFfp, ARRAYSIZE(iedFfp), ffpVs->GetBufferPointer(), ffpVs->GetBufferSize(), &ilFfp);
	if (okT && tvs.vs) dev->CreateInputLayout(ied9, 1u, tvs.dxbc.data(), tvs.dxbc.size(), &il9);
	ffpVs->Release();
	Check(vsFfp && ps && ilFfp && il9, "D3D11 shader/layout creation failed");

	// Both paths use the same projection and identity view.
	mc::gfx::FfpVsFrameCB fcb{};
	fcb.mView._11 = fcb.mView._22 = fcb.mView._33 = fcb.mView._44 = 1.0f;
	fcb.mProj._11 = 1.0f; fcb.mProj._22 = 1.0f; fcb.mProj._33 = 0.5f; fcb.mProj._34 = ortho ? 0.0f : 1.0f; fcb.mProj._44 = ortho ? 1.0f : 0.0f;
	fcb.viewport[2] = 1.0f / static_cast<float>(W); fcb.viewport[3] = 1.0f / static_cast<float>(H);
	fcb.viewportZ[1] = 1.0f; fcb.viewportZ[2] = ortho ? 1.0f : 0.0f;
	mc::gfx::FfpVsDrawCB dcb{};
	dcb.mWorld._11 = dcb.mWorld._22 = dcb.mWorld._33 = dcb.mWorld._44 = 1.0f;
	dcb.mWorldInvT0[0] = dcb.mWorldInvT1[1] = dcb.mWorldInvT2[2] = 1.0f;
	// The curtain is the reference. Depth-tested perspective has no offset, ortho must apply it once.
	dcb.flags[0] = mc::gfx::UsesD3D9HalfPxOffset(true, depth ? 1u : 0u, D3DCMP_LESSEQUAL) ? mc::gfx::kFfpFlagNoDepthHalfPx : 0u;
	const float c9[16] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 0.5f, 0,  0, 0, fcb.mProj._34, fcb.mProj._44 };
	const uint32_t vsMeta[4] = { 0u, 0u, depth && !ortho ? 0u : FloatToBits(fcb.viewport[2]), depth && !ortho ? 0u : FloatToBits(-fcb.viewport[3]) };
	const float reproj[20]{};
	ID3D11Buffer *cbFrame = MakeCb(dev, &fcb, sizeof(fcb)), *cbDraw = MakeCb(dev, &dcb, sizeof(dcb));
	std::vector<float> c9buf((std::max)(4u, tvs.maxConstF) * 4u, 0.0f);
	memcpy(c9buf.data(), c9, sizeof(c9));
	ID3D11Buffer *cb9 = MakeCb(dev, c9buf.data(), static_cast<UINT>(c9buf.size() * sizeof(float))), *cbMeta = MakeCb(dev, vsMeta, sizeof(vsMeta)), *cbRep = MakeCb(dev, reproj, sizeof(reproj));

	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc = { 1, 0 }; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rt = nullptr, *stg = nullptr; ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &rt);
	if (rt) dev->CreateRenderTargetView(rt, nullptr, &rtv);
	td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	dev->CreateTexture2D(&td, nullptr, &stg);
	D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
	ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rd, &rs);
	const uint32_t zero = 0u;
	D3D11_BUFFER_DESC zbd{ 4u * 4u, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
	const uint32_t zeros[4] = { zero, zero, zero, zero };
	D3D11_SUBRESOURCE_DATA zinit{ zeros, 0, 0 };
	ID3D11Buffer *vbAnchor = nullptr; dev->CreateBuffer(&zbd, &zinit, &vbAnchor);

	// Green accumulates to 0, 128 or 255 for missing, single or double coverage.
	D3D11_BLEND_DESC bd{};
	auto &target = bd.RenderTarget[0];
	target.BlendEnable = TRUE;
	target.SrcBlend = target.SrcBlendAlpha = target.DestBlend = target.DestBlendAlpha = D3D11_BLEND_ONE;
	target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	ID3D11BlendState *add = nullptr;
	dev->CreateBlendState(&bd, &add);
	const bool ready = vsFfp && tvs.vs && ps && rt && rtv && rs && stg && il9 && ilFfp && vbAnchor &&
	                   cbFrame && cbDraw && cb9 && cbMeta && cbRep && add;
	Check(ready, "[%s] incomplete WARP resources", drv);
	ctx->OMSetBlendState(add, nullptr, 0xFFFFFFFFu);
	const float D = ortho ? 1.0f : 10.0f;
	uint32_t badSteps = 0u, worstHoles = 0u, overlaps = 0u, frames = 0u;
	for (uint32_t k = 0; ready && k < 64u; ++k) {
		// Shared edge at NDC y = (k/64) px around screen centre (camera-anchored, like skygrad + RenderSkyPolys).
		const float eNdc = (static_cast<float>(k) / 64.0f) * (2.0f / static_cast<float>(H)) + 0.0021f;
		const float e = eNdc * D;
		const float curtain[12] = { -3 * D, e, D,  3 * D, e, D,  -3 * D, e - 2 * D, D,  3 * D, e - 2 * D, D };
		const float cap[12]     = { -3 * D, e + 2 * D, D,  3 * D, e + 2 * D, D,  -3 * D, e, D,  3 * D, e, D };
		D3D11_BUFFER_DESC vbd{ sizeof(curtain), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
		D3D11_SUBRESOURCE_DATA i0{ curtain, 0, 0 }, i1{ cap, 0, 0 };
		ID3D11Buffer *vbCurtain = nullptr, *vbCap = nullptr;
		dev->CreateBuffer(&vbd, &i0, &vbCurtain);
		dev->CreateBuffer(&vbd, &i1, &vbCap);
		if (!vbCap || !vbCurtain) {
			Check(false, "[%s] missing vertex buffer at step %u", drv, k);
			if (vbCap) vbCap->Release();
			if (vbCurtain) vbCurtain->Release();
			break;
		}

		const float stale[4] = { 1, 0, 0, 1 }; // stale main-RT content the seam must never expose
		ctx->ClearRenderTargetView(rtv, stale);
		D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
		ctx->RSSetViewports(1, &vp); ctx->RSSetState(rs);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		ctx->PSSetShader(ps, nullptr, 0);
		const UINT str = 12u, off = 0u;
		// Curtain: transpiled D3D9 VS (skygrad.asi), Z off.
		ctx->IASetInputLayout(il9);
		ctx->IASetVertexBuffers(0, 1, &vbCurtain, &str, &off);
		ctx->VSSetShader(tvs.vs, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &cb9); ctx->VSSetConstantBuffers(1, 1, &cbMeta); ctx->VSSetConstantBuffers(3, 1, &cbRep);
		ctx->Draw(4, 0);
		// Cap: FFP VsFfp3D (CClouds::RenderSkyPolys), Z off.
		ctx->IASetInputLayout(ilFfp);
		ID3D11Buffer *vbs[2] = { vbCap, vbAnchor };
		const UINT strs[2] = { str, 0u }, offs[2] = { 0u, 0u };
		ctx->IASetVertexBuffers(0, 2, vbs, strs, offs);
		ctx->VSSetShader(vsFfp, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &cbFrame); ctx->VSSetConstantBuffers(1, 1, &cbDraw);
		ctx->Draw(4, 0);
		ctx->CopyResource(stg, rt);

		D3D11_MAPPED_SUBRESOURCE ms{};
		uint32_t holes = 0u;
		const HRESULT mapped = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &ms);
		Check(SUCCEEDED(mapped), "[%s] readback failed at step %u (0x%08lX)", drv, k, mapped);
		if (SUCCEEDED(mapped)) {
			++frames;
			for (uint32_t y = 0; y < H; ++y) {
				const auto *row = reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(ms.pData) + y * ms.RowPitch);
				for (uint32_t x = 0; x < W; ++x) {
					const uint32_t green = (row[x] >> 8) & 255u;
					if (green < 128u) ++holes;
					else if (green > 128u) ++overlaps;
				}
			}
			ctx->Unmap(stg, 0);
		}
		if (holes != 0u) ++badSteps;
		if (holes > worstHoles) worstHoles = holes;
		vbCurtain->Release(); vbCap->Release();
	}
	printf("  [%s] sub-pixel edge positions with stale pixels: %u / 64 (worst %u px)\n", drv, badSteps, worstHoles);
	Check(badSteps == 0u, "[%s] sky seam leaves stale pixels at %u / 64 sub-pixel edge positions (worst %u px)", drv, badSteps, worstHoles);

	Check(frames == 64u, "[%s] only %u of 64 frames verified", drv, frames);
	Check(overlaps == 0u, "[%s] double coverage on %u pixels", drv, overlaps);
	ctx->ClearState();
	if (add) add->Release();
	if (vbAnchor) vbAnchor->Release();
	if (rs) rs->Release();
	if (stg) stg->Release();
	if (rtv) rtv->Release();
	if (rt) rt->Release();
	if (cbRep) cbRep->Release();
	if (cbMeta) cbMeta->Release();
	if (cb9) cb9->Release();
	if (cbDraw) cbDraw->Release();
	if (cbFrame) cbFrame->Release();
	if (il9) il9->Release();
	if (ilFfp) ilFfp->Release();
	if (ps) ps->Release();
	if (vsFfp) vsFfp->Release();
	if (tvs.vs) tvs.vs->Release();
	if (tvs.ps) tvs.ps->Release();
	if (tvs.psAlphaTest) tvs.psAlphaTest->Release();
}

} // namespace

int main()
{
	SuiteA_HalfPxRule();
	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr; D3D_FEATURE_LEVEL fl{};
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11CreateDevice failed");
	if (dev && ctx) {
		SuiteB_SkySeam(dev, ctx, "WARP sky", false, false);
		SuiteB_SkySeam(dev, ctx, "WARP depth-tested", true, false);
		SuiteB_SkySeam(dev, ctx, "WARP ortho", false, true);
		SuiteB_SkySeam(dev, ctx, "WARP ortho depth", true, true);
		ctx->Release(); dev->Release();
	}
	if (g_fails != 0) {
		fprintf(stderr, "FAILED: %d check(s) failed\n", g_fails);
		return 1;
	}
	printf("ALL SKY SEAM HALF-PIXEL REGRESSION TESTS PASSED!\n");
	return 0;
}
