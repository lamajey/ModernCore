// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for GitHub Issue #20:
//   Suite A: Real D3D11Executor execution of transpiled D3D9 SM3.0 PostFX:Blit at TWO resolutions
//            (2560x1440 & 1920x1080 on WARP, plus 2560x1440 on HW when present). Proves D3D11Executor
//            itself computes and binds vsMeta.zw = (+1/W, -1/H) via GetImmutableMetaCb with zero
//            hash collision across resolutions and exact 1:1 texel alignment (0 duplicated/dropped cols/rows).
//   Suite B: Direct behavioral testing of D3D11Executor::UpdateAdaptiveAniso, SetAnisoTier, and
//            GetImmutableMetaCb across two independent executor instances (64-sample EMA/hysteresis,
//            dirty sampler invalidation, zero cross-instance static-local bleed, and all GPU-class rules).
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
#include <memory>
#include <vector>

#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_resources.h"
#include "gfx/d3d11_shaders.h"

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

using Exec = mc::gfx::D3D11Executor;
struct ExecTag {
	friend void ConfigureGpu(ExecTag, Exec &, bool isVirtual, bool isDiscrete, uint32_t vramMb);
	friend uint8_t GetAnisoTier(ExecTag, Exec &);
	friend uint16_t GetDirtySmpMask(ExecTag, Exec &);
	friend void ClearDirtySmpMask(ExecTag, Exec &);
	friend ID3D11Buffer *CallMetaCb(ExecTag, Exec &, uint32_t, uint32_t, uint32_t, uint32_t);
};

template<auto IsVirt, auto IsDisc, auto VramMb, auto AnisoTier, auto DirtySmp, auto MetaCbFn>
struct ExecAccess {
	friend void ConfigureGpu(ExecTag, Exec &e, bool isVirtual, bool isDiscrete, uint32_t vramMb)
	{
		e.*IsVirt = isVirtual;
		e.*IsDisc = isDiscrete;
		e.*VramMb = vramMb;
	}
	friend uint8_t GetAnisoTier(ExecTag, Exec &e) { return e.*AnisoTier; }
	friend uint16_t GetDirtySmpMask(ExecTag, Exec &e) { return e.*DirtySmp; }
	friend void ClearDirtySmpMask(ExecTag, Exec &e) { e.*DirtySmp = 0u; }
	friend ID3D11Buffer *CallMetaCb(ExecTag, Exec &e, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
	{
		return (e.*MetaCbFn)(a, b, c, d);
	}
};

template struct ExecAccess<
	&Exec::m_isVirtualGpu, &Exec::m_isDiscreteGpu, &Exec::m_adapterVramMb,
	&Exec::m_anisoTier, &Exec::m_dirtySmpMask, &Exec::GetImmutableMetaCb>;

void RunPostFxHalfPxViaExecutor(Exec &exec, ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                mc::gfx::D11VertexShader9 *vs9, mc::gfx::D11PixelShader9 *ps9,
                                mc::gfx::D11VertexDecl9 *decl9,
                                const char *drvName, uint32_t W, uint32_t H, uint32_t frameSeq)
{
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

	// Drive the REAL D3D11Executor command stream so D3D11Executor itself computes vsMeta.zw (+1/W, -1/H)
	// and binds it via GetImmutableMetaCb!
	using namespace mc::gfx;
	FrameCmdBuffer cmd;
	cmd.Reset(frameSeq);
	cmd.Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, nullptr, nullptr, nullptr, W, H });
	cmd.Emit(CmdOp::SetViewport, CmdSetViewport{ D3DVIEWPORT9{ 0u, 0u, W, H, 0.0f, 1.0f } });
	cmd.Emit(CmdOp::Clear, CmdClear{ rtv, nullptr, D3DCLEAR_TARGET, 0x00000000u, 1.0f, 0u, 0u, {} });
	cmd.Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(D3DRS_ZENABLE), 0u });
	cmd.Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(D3DRS_ZWRITEENABLE), 0u });
	cmd.Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(D3DRS_CULLMODE), static_cast<uint32_t>(D3DCULL_NONE) });
	cmd.Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(D3DRS_ALPHABLENDENABLE), 0u });
	cmd.Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(D3DRS_ALPHATESTENABLE), 0u });
	cmd.Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(D3DRS_SCISSORTESTENABLE), 0u });
	cmd.Emit(CmdOp::SetTexture, CmdSetTexture{ 0u, srv, srcTex, 0u });
	cmd.Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, static_cast<uint32_t>(D3DSAMP_MINFILTER), static_cast<uint32_t>(D3DTEXF_POINT) });
	cmd.Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, static_cast<uint32_t>(D3DSAMP_MAGFILTER), static_cast<uint32_t>(D3DTEXF_POINT) });
	cmd.Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, static_cast<uint32_t>(D3DSAMP_MIPFILTER), static_cast<uint32_t>(D3DTEXF_NONE) });
	cmd.Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, static_cast<uint32_t>(D3DSAMP_ADDRESSU), static_cast<uint32_t>(D3DTADDRESS_CLAMP) });
	cmd.Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, static_cast<uint32_t>(D3DSAMP_ADDRESSV), static_cast<uint32_t>(D3DTADDRESS_CLAMP) });
	cmd.Emit(CmdOp::SetVDecl, CmdSetVDecl{ decl9 });
	cmd.Emit(CmdOp::SetVS, CmdSetVS{ vs9 });
	cmd.Emit(CmdOp::SetPS, CmdSetPS{ ps9 });
	const uint32_t vOff = cmd.AllocArena(verts, sizeof(verts));
	cmd.Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLESTRIP, 2u, vOff, sizeof(verts), sizeof(V) });

	exec.Execute(cmd, false, nullptr, rtv);
	ctx->CopyResource(stgTex, dstTex);

	D3D11_MAPPED_SUBRESOURCE ms{};
	Check(SUCCEEDED(ctx->Map(stgTex, 0, D3D11_MAP_READ, 0, &ms)), "[%s %ux%u] staging Map failed", drvName, W, H);
	if (ms.pData) {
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
	}

	stgTex->Release(); rtv->Release(); dstTex->Release(); srv->Release(); srcTex->Release();
}

void RunDriverPostFxSuite(ID3D11Device *dev, ID3D11DeviceContext *ctx, const char *drvName, bool runSecondRes)
{
	const char *d3d9VsHlsl =
		"struct VsIn  { float2 pos : POSITION0; float2 uv0 : TEXCOORD0; float2 uv1 : TEXCOORD1; };\n"
		"struct VsOut { float4 pos : POSITION0; float2 uv0 : TEXCOORD0; float2 uv1 : TEXCOORD1; };\n"
		"VsOut main(VsIn i) {\n"
		"  VsOut o; o.pos = float4(i.pos.xy, 0.0f, 1.0f); o.uv0 = i.uv0; o.uv1 = i.uv1; return o;\n"
		"}\n";
	const char *d3d9PsHlsl =
		"sampler2D tex0 : register(s0);\n"
		"float4 main(float2 uv1 : TEXCOORD1) : COLOR0 { return tex2D(tex0, uv1); }\n";

	ID3DBlob *vs9Blob = nullptr, *ps9Blob = nullptr, *err = nullptr;
	HRESULT hr = D3DCompile(d3d9VsHlsl, strlen(d3d9VsHlsl), nullptr, nullptr, nullptr, "main", "vs_3_0", 0, 0, &vs9Blob, &err);
	Check(SUCCEEDED(hr) && vs9Blob != nullptr, "[%s] D3DCompile vs_3_0 failed: %s", drvName, err ? static_cast<const char *>(err->GetBufferPointer()) : "");
	if (err) { err->Release(); err = nullptr; }
	hr = D3DCompile(d3d9PsHlsl, strlen(d3d9PsHlsl), nullptr, nullptr, nullptr, "main", "ps_3_0", 0, 0, &ps9Blob, &err);
	Check(SUCCEEDED(hr) && ps9Blob != nullptr, "[%s] D3DCompile ps_3_0 failed: %s", drvName, err ? static_cast<const char *>(err->GetBufferPointer()) : "");
	if (err) { err->Release(); err = nullptr; }
	if (!vs9Blob || !ps9Blob) { if (vs9Blob) vs9Blob->Release(); if (ps9Blob) ps9Blob->Release(); return; }

	const auto *vsDw = static_cast<const DWORD *>(vs9Blob->GetBufferPointer());
	const size_t vsCnt = vs9Blob->GetBufferSize() / 4u;
	const auto *psDw = static_cast<const DWORD *>(ps9Blob->GetBufferPointer());
	const size_t psCnt = ps9Blob->GetBufferSize() / 4u;

	mc::gfx::TranspiledShader tvs{}, tps{};
	const bool okVs = mc::gfx::TranspileD3D9Shader(dev, vsDw, vsCnt, tvs);
	const bool okPs = mc::gfx::TranspileD3D9Shader(dev, psDw, psCnt, tps);
	Check(okVs && tvs.vs != nullptr, "[%s] TranspileD3D9Shader VS failed", drvName);
	Check(okPs && tps.ps != nullptr, "[%s] TranspileD3D9Shader PS failed", drvName);
	if (!okVs || !okPs || !tvs.vs || !tps.ps) {
		vs9Blob->Release(); ps9Blob->Release();
		if (tvs.vs) tvs.vs->Release();
		if (tps.ps) tps.ps->Release();
		if (tps.psAlphaTest) tps.psAlphaTest->Release();
		return;
	}

	const D3DVERTEXELEMENT9 elems[] = {
		{ 0,  0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		{ 0,  8, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		{ 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1 },
		D3DDECL_END()
	};
	auto *decl9 = new mc::gfx::D11VertexDecl9(nullptr, elems, 0u);
	auto *vs9   = new mc::gfx::D11VertexShader9(nullptr, vsDw, vsCnt, std::move(tvs));
	auto *ps9   = new mc::gfx::D11PixelShader9(nullptr, psDw, psCnt, std::move(tps));
	vs9Blob->Release(); ps9Blob->Release();

	auto exec = std::make_unique<Exec>();
	Check(exec->Init(dev, ctx), "[%s] D3D11Executor::Init failed", drvName);
	RunPostFxHalfPxViaExecutor(*exec, dev, ctx, vs9, ps9, decl9, drvName, 2560u, 1440u, 1u);
	if (runSecondRes)
		RunPostFxHalfPxViaExecutor(*exec, dev, ctx, vs9, ps9, decl9, drvName, 1920u, 1080u, 2u);

	exec->Shutdown();
	ps9->Release();
	vs9->Release();
	decl9->Release();
}

void SuiteA_PostFxHalfPixelAlignment()
{
	printf("[Suite A] Real D3D11Executor PostFX Half-Pixel Alignment (2560x1440 & 1920x1080)\n");
	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr; D3D_FEATURE_LEVEL fl{};
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11CreateDevice failed");
	if (dev && ctx) {
		RunDriverPostFxSuite(dev, ctx, "WARP", true);
		ctx->Release(); dev->Release();
	}
	dev = nullptr; ctx = nullptr;
	if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx)) && dev && ctx) {
		RunDriverPostFxSuite(dev, ctx, "HW", false);
		ctx->Release(); dev->Release();
	}
}

void SuiteB_AdaptiveAnisoAndExecutorBehavior()
{
	printf("[Suite B] Real D3D11Executor Adaptive Aniso, SetAnisoTier & GetImmutableMetaCb\n");

	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr; D3D_FEATURE_LEVEL fl{};
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "Suite B: WARP D3D11CreateDevice failed");
	if (dev && ctx) {
		auto execRx580 = std::make_unique<Exec>();
		auto execIgpu  = std::make_unique<Exec>();
		Check(execRx580->Init(dev, ctx) && execIgpu->Init(dev, ctx), "Suite B: D3D11Executor::Init failed");

		// 1. GetImmutableMetaCb must NOT collide on 1/2560 vs 1/1280 float bit patterns (full 32-bit key).
		ID3D11Buffer *cb2560 = CallMetaCb(ExecTag{}, *execRx580, 0u, 0u, FloatToBits(1.0f / 2560.0f), FloatToBits(-1.0f / 1440.0f));
		ID3D11Buffer *cb1280 = CallMetaCb(ExecTag{}, *execRx580, 0u, 0u, FloatToBits(1.0f / 1280.0f), FloatToBits(-1.0f / 720.0f));
		ID3D11Buffer *cbSame = CallMetaCb(ExecTag{}, *execRx580, 0u, 0u, FloatToBits(1.0f / 2560.0f), FloatToBits(-1.0f / 1440.0f));
		Check(cb2560 != nullptr && cb1280 != nullptr && cb2560 != cb1280,
		      "GetImmutableMetaCb collided between 2560x1440 and 1280x720 half-pixel offsets");
		Check(cbSame == cb2560, "GetImmutableMetaCb must return cached buffer for identical key");

		// 2. Two independent D3D11Executor instances: proves zero static-local EMA/streak bleed,
		//    exact 64-sample hysteresis, and immediate sampler dirtying on SetAnisoTier.
		ConfigureGpu(ExecTag{}, *execRx580, false, true, 3072u);
		ConfigureGpu(ExecTag{}, *execIgpu,  false, false, 128u);
		execRx580->SetAnisoTier(2u);
		execIgpu->SetAnisoTier(2u);
		ClearDirtySmpMask(ExecTag{}, *execRx580);
		ClearDirtySmpMask(ExecTag{}, *execIgpu);

		// Drive iGPU @ 19.52 ms for 63 samples -> must hold tier 2 until sample #64!
		for (int i = 0; i < 63; ++i) execIgpu->UpdateAdaptiveAniso(19.52f);
		Check(GetAnisoTier(ExecTag{}, *execIgpu) == 2u, "iGPU must hold tier 2 through sample 63 (64-sample hysteresis)");
		Check(GetDirtySmpMask(ExecTag{}, *execIgpu) == 0u, "iGPU must not dirty samplers before tier actually changes");
		// Sample #64 triggers tier 2 -> 0 AND dirties all pixel samplers!
		execIgpu->UpdateAdaptiveAniso(19.52f);
		Check(GetAnisoTier(ExecTag{}, *execIgpu) == 0u, "iGPU must drop to tier 0 on sample 64 @ 19.52ms");
		Check(GetDirtySmpMask(ExecTag{}, *execIgpu) == mc::gfx::kPixelSamplerMask,
		      "SetAnisoTier must dirty m_dirtySmpMask on tier change (got=0x%X)", GetDirtySmpMask(ExecTag{}, *execIgpu));

		// RX 580 executor must be completely unaffected by execIgpu's samples!
		Check(GetAnisoTier(ExecTag{}, *execRx580) == 2u, "Independent RX 580 executor must stay at tier 2");
		for (int i = 0; i < 128; ++i) execRx580->UpdateAdaptiveAniso(8.62f);
		Check(GetAnisoTier(ExecTag{}, *execRx580) == 2u, "RX 580 @ 8.62ms must stay tier 2 (16x AF)");
		for (int i = 0; i < 200; ++i) execRx580->UpdateAdaptiveAniso(15.0f);
		Check(GetAnisoTier(ExecTag{}, *execRx580) == 1u, "RX 580 @ 15.0ms must step 2->1 (4x AF), NEVER tier 0");
		Check(GetDirtySmpMask(ExecTag{}, *execRx580) == mc::gfx::kPixelSamplerMask,
		      "RX 580 tier 2->1 transition must dirty m_dirtySmpMask");
		ClearDirtySmpMask(ExecTag{}, *execRx580);
		for (int i = 0; i < 200; ++i) execRx580->UpdateAdaptiveAniso(25.0f);
		Check(GetAnisoTier(ExecTag{}, *execRx580) == 1u, "RX 580 @ 25.0ms must NEVER drop to tier 0 (1x mush)");
		Check(GetDirtySmpMask(ExecTag{}, *execRx580) == 0u, "No-op tier must not dirty samplers");
		for (int i = 0; i < 200; ++i) execRx580->UpdateAdaptiveAniso(5.0f);
		Check(GetAnisoTier(ExecTag{}, *execRx580) == 2u, "RX 580 @ 5.0ms must recover 1->2 (16x AF)");
		Check(GetDirtySmpMask(ExecTag{}, *execRx580) == mc::gfx::kPixelSamplerMask,
		      "RX 580 recovery 1->2 must dirty m_dirtySmpMask");

		execIgpu->Shutdown();
		execRx580->Shutdown();
		ctx->Release(); dev->Release();
	}

	// 3. Direct runtime verification of ComputeAdaptiveAnisoTarget across all GPU classes & hysteresis bands:
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 8.62f, true, 3072u) == 2u, "RX 580 @ 8.62ms must stay tier 2 (16x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 11.5f, true, 3072u) == 1u, "RX 580 @ 11.5ms should step 2->1 (4x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 25.0f, true, 3072u) == 1u, "RX 580 @ 25.0ms must NEVER drop to tier 0 (1x)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 8.5f,  true, 3072u) == 1u, "RX 580 hysteresis band [7..10ms] holds tier 1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 6.5f,  true, 3072u) == 2u, "RX 580 @ 6.5ms must recover 1->2 (16x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 5.0f,  true, 2048u) == 1u, "GT 1030 2GB @ 5.0ms steps 2->1 (4x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 5.0f,  true, 1967u) == 1u, "GT 1030 1967MB @ 5.0ms steps 2->1 (4x AF)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 9.47f, true, 1967u) == 0u, "GT 1030 1967MB @ 9.47ms steps 1->0 (1x)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 9.47f, true, 2048u) == 0u, "GT 1030 2GB @ 9.47ms steps 1->0 (1x)");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(0u, 5.5f,  true, 2048u) == 1u, "GT 1030 2GB @ 5.5ms recovers 0->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 2.5f,  true, 2048u) == 2u, "GT 1030 2GB @ 2.5ms recovers 1->2");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 6.0f,  true, 1024u) == 1u, "1GB discrete @ 6.0ms steps 2->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 11.0f, true, 1024u) == 0u, "1GB discrete @ 11.0ms steps 1->0");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(0u, 6.5f,  true, 1024u) == 1u, "1GB discrete @ 6.5ms recovers 0->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 3.0f,  true, 1024u) == 2u, "1GB discrete @ 3.0ms recovers 1->2");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(2u, 19.52f, false, 128u) == 0u, "UHD 600 iGPU @ 19.52ms must drop to tier 0");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(0u, 3.0f,   false, 128u) == 1u, "iGPU @ 3.0ms recovers 0->1");
	Check(mc::gfx::ComputeAdaptiveAnisoTarget(1u, 1.5f,   false, 128u) == 2u, "iGPU @ 1.5ms recovers 1->2");
}

} // namespace

int main()
{
	SuiteA_PostFxHalfPixelAlignment();
	SuiteB_AdaptiveAnisoAndExecutorBehavior();
	if (g_fails != 0) {
		fprintf(stderr, "FAILED: %d check(s) failed\n", g_fails);
		return 1;
	}
	printf("ALL POSTFX HALF-PIXEL & ANISO REGRESSION TESTS PASSED!\n");
	return 0;
}
