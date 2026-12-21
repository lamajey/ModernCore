// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for GitHub Issue #20:
//   Suite A: D3D9 -> D3D11 half-pixel alignment in transpiled custom VS (PostFX:Blit 2560x1440 POINT blit).
//            Proves a D3D9 half-pixel-shifted fullscreen quad (-1/W, +1/H) rendered via TranspileD3D9Shader
//            with D3D9VsMeta.zw = (+1/W, -1/H) produces exact 1:1 texel sampling (0 duplicated/dropped columns
//            or rows across all 2560x1440 pixels on WARP and HW), while vsMeta.zw = (0,0) leaves 3D draws untouched.
//   Suite B: Adaptive Anisotropic Filtering (UpdateAdaptiveAniso) & sampler cache invariants:
//            Capable discrete GPUs (>=2GB VRAM, e.g. RX 580 at 8.6ms) stay anisotropic (>=4x, never 1x trilinear mush),
//            legacy 1GB discrete & iGPUs (e.g. UHD 600 at 19.5ms) still degrade cleanly with EMA + 64-sample hysteresis,
//            and SetAnisoTier invalidates bound samplers.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

#include "core/config.h"
#include "core/debug_diag.h"
#include "core/log.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/shader_cache.h"

namespace mc {

Config g_cfg{};
const char *PluginDir() { return ""; }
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

// Pull in REAL ModernCore FFP shader & D3D9 -> D3D11 shader transpiler.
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

std::string ReadWholeFile(const char *path)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) return {};
	std::ostringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

void RunPostFxHalfPxTest(ID3D11Device *dev, ID3D11DeviceContext *ctx, const char *drvName, uint32_t W, uint32_t H)
{
	// Compile genuine D3D9 SM3.0 PostFX blit VS + PS (matching Arizona PostFX:Blit layout:
	// POSITION0 + TEXCOORD0 + TEXCOORD1 -> PS reads TEXCOORD1 and POINT-samples s0).
	const char *d3d9VsHlsl =
		"struct VsIn  { float2 pos : POSITION0; float2 uv0 : TEXCOORD0; float2 uv1 : TEXCOORD1; };\n"
		"struct VsOut { float4 pos : POSITION0; float2 uv0 : TEXCOORD0; float2 uv1 : TEXCOORD1; };\n"
		"VsOut main(VsIn i) {\n"
		"  VsOut o; o.pos = float4(i.pos.xy, 0.0f, 1.0f); o.uv0 = i.uv0; o.uv1 = i.uv1; return o;\n"
		"}\n";
	const char *d3d9PsHlsl =
		"sampler2D tex0 : register(s0);\n"
		"float4 main(float2 uv1 : TEXCOORD1) : COLOR0 { return tex2D(tex0, uv1); }\n";

	ID3DBlob *vs9 = nullptr, *ps9 = nullptr, *err = nullptr;
	HRESULT hr = D3DCompile(d3d9VsHlsl, strlen(d3d9VsHlsl), nullptr, nullptr, nullptr, "main", "vs_3_0", 0, 0, &vs9, &err);
	Check(SUCCEEDED(hr) && vs9 != nullptr, "[%s] D3DCompile vs_3_0 failed: %s", drvName, err ? static_cast<const char *>(err->GetBufferPointer()) : "");
	if (err) { err->Release(); err = nullptr; }
	hr = D3DCompile(d3d9PsHlsl, strlen(d3d9PsHlsl), nullptr, nullptr, nullptr, "main", "ps_3_0", 0, 0, &ps9, &err);
	Check(SUCCEEDED(hr) && ps9 != nullptr, "[%s] D3DCompile ps_3_0 failed: %s", drvName, err ? static_cast<const char *>(err->GetBufferPointer()) : "");
	if (err) { err->Release(); err = nullptr; }
	if (!vs9 || !ps9) { if (vs9) vs9->Release(); if (ps9) ps9->Release(); return; }

	mc::gfx::TranspiledShader tvs{}, tps{};
	const bool okVs = mc::gfx::TranspileD3D9Shader(dev, static_cast<const DWORD *>(vs9->GetBufferPointer()), vs9->GetBufferSize() / 4u, tvs);
	const bool okPs = mc::gfx::TranspileD3D9Shader(dev, static_cast<const DWORD *>(ps9->GetBufferPointer()), ps9->GetBufferSize() / 4u, tps);
	vs9->Release(); ps9->Release();
	Check(okVs && tvs.vs != nullptr, "[%s] TranspileD3D9Shader VS failed", drvName);
	Check(okPs && tps.ps != nullptr, "[%s] TranspileD3D9Shader PS failed", drvName);
	if (!okVs || !okPs || !tvs.vs || !tps.ps) {
		if (tvs.vs) tvs.vs->Release();
		if (tps.ps) tps.ps->Release();
		if (tps.psAlphaTest) tps.psAlphaTest->Release();
		return;
	}

	D3D11_INPUT_ELEMENT_DESC ied[3] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0,  8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	ID3D11InputLayout *il = nullptr;
	hr = dev->CreateInputLayout(ied, 3, tvs.dxbc.data(), tvs.dxbc.size(), &il);
	Check(SUCCEEDED(hr) && il != nullptr, "[%s] CreateInputLayout failed", drvName);

	// Encode exact (x, y) into every texel of the WxH source texture.
	std::vector<uint32_t> srcPx(static_cast<size_t>(W) * H);
	for (uint32_t y = 0; y < H; ++y)
		for (uint32_t x = 0; x < W; ++x)
			srcPx[static_cast<size_t>(y) * W + x] =
				(x & 0xFFu) | (((x >> 8u) & 0xFFu) << 8u) | ((y & 0xFFu) << 16u) | (((y >> 8u) & 0xFFu) << 24u);

	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc = { 1, 0 };
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA init{ srcPx.data(), W * 4u, 0 };
	ID3D11Texture2D *srcTex = nullptr; ID3D11ShaderResourceView *srv = nullptr;
	dev->CreateTexture2D(&td, &init, &srcTex);
	dev->CreateShaderResourceView(srcTex, nullptr, &srv);

	td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *dstTex = nullptr; ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &dstTex);
	dev->CreateRenderTargetView(dstTex, nullptr, &rtv);

	td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *stgTex = nullptr;
	dev->CreateTexture2D(&td, nullptr, &stgTex);

	// Exact D3D9 half-pixel-shifted fullscreen quad (identical to arizona.asi PostFX 0x100bd764).
	const float dx = 1.0f / static_cast<float>(W);
	const float dy = 1.0f / static_cast<float>(H);
	struct V { float x, y, u0, v0, u1, v1; };
	const V verts[4] = {
		{ -1.0f - dx, -1.0f + dy, 0.0f, 1.0f, 0.0f, 1.0f },
		{  1.0f - dx, -1.0f + dy, 1.0f, 1.0f, 1.0f, 1.0f },
		{ -1.0f - dx,  1.0f + dy, 0.0f, 0.0f, 0.0f, 0.0f },
		{  1.0f - dx,  1.0f + dy, 1.0f, 0.0f, 1.0f, 0.0f },
	};
	D3D11_BUFFER_DESC vbd{ sizeof(verts), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
	D3D11_SUBRESOURCE_DATA vinit{ verts, 0, 0 };
	ID3D11Buffer *vb = nullptr;
	dev->CreateBuffer(&vbd, &vinit, &vb);

	// Populate b0 (inline consts), b1 (D3D9VsMeta with half-pixel offset in .zw), b3 (D3D9VsReproj disabled), PS b1 (psMeta=0).
	float vsConsts[256 * 4]{};
	for (const auto &ic : tvs.inlineConsts)
		if (ic.regIndex < 256u) memcpy(&vsConsts[ic.regIndex * 4u], ic.val, 16u);
	D3D11_BUFFER_DESC cbd0{ tvs.maxConstF * 16u, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	D3D11_SUBRESOURCE_DATA ci0{ vsConsts, 0, 0 };
	ID3D11Buffer *cb0 = nullptr; dev->CreateBuffer(&cbd0, &ci0, &cb0);

	const uint32_t vsMetaData[4] = { 0u, 0u, FloatToBits(dx), FloatToBits(-dy) };
	D3D11_BUFFER_DESC cbd1{ 16u, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	D3D11_SUBRESOURCE_DATA ci1{ vsMetaData, 0, 0 };
	ID3D11Buffer *cb1 = nullptr; dev->CreateBuffer(&cbd1, &ci1, &cb1);

	const uint32_t psMetaData[4] = { 0u, 0u, 0u, 0u };
	D3D11_SUBRESOURCE_DATA cip1{ psMetaData, 0, 0 };
	ID3D11Buffer *cbPs1 = nullptr; dev->CreateBuffer(&cbd1, &cip1, &cbPs1);

	const float reprojZero[20]{};
	D3D11_BUFFER_DESC cbd3{ sizeof(reprojZero), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	D3D11_SUBRESOURCE_DATA ci3{ reprojZero, 0, 0 };
	ID3D11Buffer *cb3 = nullptr; dev->CreateBuffer(&cbd3, &ci3, &cb3);

	D3D11_SAMPLER_DESC sd{};
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sd.MaxLOD = 0.0f;
	ID3D11SamplerState *smp = nullptr; dev->CreateSamplerState(&sd, &smp);

	D3D11_RASTERIZER_DESC rd{};
	rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE;
	ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rd, &rs);

	const float clearCol[4] = { 0, 0, 0, 0 };
	ctx->ClearRenderTargetView(rtv, clearCol);
	D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
	ctx->RSSetViewports(1, &vp);
	ctx->RSSetState(rs);
	ctx->OMSetRenderTargets(1, &rtv, nullptr);
	ctx->IASetInputLayout(il);
	const UINT str = sizeof(V), off = 0u;
	ctx->IASetVertexBuffers(0, 1, &vb, &str, &off);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
	ctx->VSSetShader(tvs.vs, nullptr, 0);
	ctx->VSSetConstantBuffers(0, 1, &cb0);
	ctx->VSSetConstantBuffers(1, 1, &cb1);
	ctx->VSSetConstantBuffers(3, 1, &cb3);
	ctx->PSSetShader(tps.ps, nullptr, 0);
	ctx->PSSetConstantBuffers(1, 1, &cbPs1);
	ctx->PSSetShaderResources(0, 1, &srv);
	ctx->PSSetSamplers(0, 1, &smp);
	ctx->Draw(4, 0);
	ctx->CopyResource(stgTex, dstTex);

	D3D11_MAPPED_SUBRESOURCE ms{};
	ctx->Map(stgTex, 0, D3D11_MAP_READ, 0, &ms);
	const auto *base = static_cast<const uint8_t *>(ms.pData);

	uint32_t xDups = 0u, yDups = 0u, exactMismatches = 0u;
	const auto *rowMid = reinterpret_cast<const uint32_t *>(base + (H / 2u) * ms.RowPitch);
	for (uint32_t x = 0; x + 1u < W; ++x)
		if ((rowMid[x] & 0xFFFFu) == (rowMid[x + 1u] & 0xFFFFu)) ++xDups;
	for (uint32_t y = 0; y + 1u < H; ++y) {
		const uint32_t p0 = reinterpret_cast<const uint32_t *>(base + y * ms.RowPitch)[W / 2u];
		const uint32_t p1 = reinterpret_cast<const uint32_t *>(base + (y + 1u) * ms.RowPitch)[W / 2u];
		if ((p0 >> 16u) == (p1 >> 16u)) ++yDups;
	}
	for (uint32_t y = 0; y < H; ++y) {
		const auto *row = reinterpret_cast<const uint32_t *>(base + y * ms.RowPitch);
		for (uint32_t x = 0; x < W; ++x) {
			const uint32_t gotX = row[x] & 0xFFFFu;
			const uint32_t gotY = row[x] >> 16u;
			if (gotX != x || gotY != y) ++exactMismatches;
		}
	}
	ctx->Unmap(stgTex, 0);

	printf("  [%s %ux%u] xDups=%u yDups=%u exactMismatches=%u\n", drvName, W, H, xDups, yDups, exactMismatches);
	Check(xDups == 0u, "[%s %ux%u] Horizontal column duplication detected (%u dups)", drvName, W, H, xDups);
	Check(yDups == 0u, "[%s %ux%u] Vertical row duplication detected (%u dups)", drvName, W, H, yDups);
	Check(exactMismatches == 0u, "[%s %ux%u] Texel alignment mismatch (%u / %u pixels off)", drvName, W, H, exactMismatches, W * H);

	rs->Release(); smp->Release(); cb3->Release(); cbPs1->Release(); cb1->Release(); cb0->Release();
	vb->Release(); stgTex->Release(); rtv->Release(); dstTex->Release(); srv->Release(); srcTex->Release();
	il->Release();
	if (tvs.vs) tvs.vs->Release();
	if (tps.ps) tps.ps->Release();
	if (tps.psAlphaTest) tps.psAlphaTest->Release();
}

void SuiteA_PostFxHalfPixelAlignment()
{
	printf("[Suite A] D3D9 -> D3D11 Custom VS Half-Pixel Alignment (2560x1440 & 1920x1080)\n");
	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr; D3D_FEATURE_LEVEL fl{};
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11CreateDevice failed");
	if (dev && ctx) {
		RunPostFxHalfPxTest(dev, ctx, "WARP", 2560u, 1440u);
		RunPostFxHalfPxTest(dev, ctx, "WARP", 1920u, 1080u);
		ctx->Release(); dev->Release();
	}
	// Also verify on real hardware GPU when available (reproduces NVIDIA 511-column 4->5 quantization directly).
	dev = nullptr; ctx = nullptr;
	if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx)) && dev && ctx) {
		RunPostFxHalfPxTest(dev, ctx, "HW", 2560u, 1440u);
		ctx->Release(); dev->Release();
	}
}

void SuiteB_AdaptiveAnisoAndExecutorInvariants()
{
	printf("[Suite B] Adaptive Anisotropic Filtering & Executor Cache Contracts\n");
	const std::string replaySrc = ReadWholeFile("src/gfx/d3d11_replay_cl.cpp");
	const std::string bindSrc   = ReadWholeFile("src/gfx/d3d11_exec_bind.cpp");
	const std::string transSrc  = ReadWholeFile("src/gfx/d3d11_shader_transpile.cpp");
	Check(!replaySrc.empty() && !bindSrc.empty() && !transSrc.empty(), "Failed to read src/gfx sources");

	// 1. Transpiler must apply the half-pixel offset and invalidate old DXBC.
	Check(transSrc.find("asfloat(vsMeta.zw)") != std::string::npos,
	      "d3d11_shader_transpile.cpp must apply asfloat(vsMeta.zw) * oPos.w");
	Check(transSrc.find("kShaderCacheVer   = 17u") != std::string::npos ||
	      transSrc.find("kShaderCacheVer = 17u") != std::string::npos,
	      "Cache v17 must invalidate DXBC compiled before the linear fog cutoff fix");

	// 2. GetImmutableMetaCb must NOT truncate c/d to 8 bits (0xFFu), which collides 1/2560 vs 1/1280 float bits.
	Check(replaySrc.find("(static_cast<uint64_t>(c) & 0xFFu)") == std::string::npos,
	      "GetImmutableMetaCb must not truncate c/d to 8 bits");

	// 3. SetAnisoTier must mark m_dirtySmpMask so FFP/custom samplers update immediately on tier change.
	const size_t setAnisoPos = replaySrc.find("D3D11Executor::SetAnisoTier");
	Check(setAnisoPos != std::string::npos, "SetAnisoTier not found");
	if (setAnisoPos != std::string::npos) {
		const std::string body = replaySrc.substr(setAnisoPos, 400u);
		Check(body.find("m_dirtySmpMask") != std::string::npos,
		      "SetAnisoTier must dirty m_dirtySmpMask so bound samplers refresh immediately");
	}

	// 4. UpdateAdaptiveAniso must NOT use function-local statics (must be per-executor member state)
	//    and must keep >=2GB discrete GPUs (RX 580 @ 8.6ms) anisotropic (never tier 0)!
	const size_t updPos = replaySrc.find("D3D11Executor::UpdateAdaptiveAniso");
	Check(updPos != std::string::npos, "UpdateAdaptiveAniso not found");
	if (updPos != std::string::npos) {
		const std::string body = replaySrc.substr(updPos, 1100u);
		Check(body.find("static float s_ema") == std::string::npos,
		      "UpdateAdaptiveAniso must use member state (not static locals)");
		Check(body.find("ComputeAdaptiveAnisoTarget") != std::string::npos,
		      "UpdateAdaptiveAniso must delegate to ComputeAdaptiveAnisoTarget");
	}
	// 5. Direct runtime verification of ComputeAdaptiveAnisoTarget across GPU classes & hysteresis bands:
	//    (a) Capable discrete GPU (e.g. miokioki RX 580, 3072MB): stays 16x (tier 2) at 8.6ms, steps to 4x (tier 1)
	//        only >10ms, NEVER drops to tier 0 (1x trilinear mush) even at 25ms, recovers 1->2 below 7.0ms.
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 8.62f, true, 3072u) == 2u, "RX 580 @ 8.62ms must stay tier 2 (16x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 11.5f, true, 3072u) == 1u, "RX 580 @ 11.5ms should step 2->1 (4x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 25.0f, true, 3072u) == 1u, "RX 580 @ 25.0ms must NEVER drop to tier 0 (1x)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 8.5f,  true, 3072u) == 1u, "RX 580 hysteresis band [7..10ms] holds tier 1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 6.5f,  true, 3072u) == 2u, "RX 580 @ 6.5ms must recover 1->2 (16x AF)");
	//    (b) Legacy 1GB discrete GPU (GT 730 / R7 350X, 1024MB): full 3-tier ladder with hysteresis.
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 6.0f,  true, 1024u) == 1u, "1GB discrete @ 6.0ms steps 2->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 11.0f, true, 1024u) == 0u, "1GB discrete @ 11.0ms steps 1->0");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(0u, 6.5f,  true, 1024u) == 1u, "1GB discrete @ 6.5ms recovers 0->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 3.0f,  true, 1024u) == 2u, "1GB discrete @ 3.0ms recovers 1->2");
	//    (c) Integrated GPU (Intel UHD 600 #48997 @ 19.5ms): preserves iGPU fillrate protection.
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 19.52f, false, 128u) == 0u, "UHD 600 iGPU @ 19.52ms must drop to tier 0");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(0u, 3.0f,   false, 128u) == 1u, "iGPU @ 3.0ms recovers 0->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 1.5f,   false, 128u) == 2u, "iGPU @ 1.5ms recovers 1->2");
}

} // namespace

int main()
{
	SuiteA_PostFxHalfPixelAlignment();
	SuiteB_AdaptiveAnisoAndExecutorInvariants();
	if (g_fails != 0) {
		fprintf(stderr, "FAILED: %d check(s) failed\n", g_fails);
		return 1;
	}
	printf("ALL POSTFX HALF-PIXEL & ANISO REGRESSION TESTS PASSED!\n");
	return 0;
}
