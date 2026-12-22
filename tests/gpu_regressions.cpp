// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Headless D3D11 WARP GPU golden-frame regression suite using REAL ModernCore shaders:
//   Suite A: FfpShaders::Init + SelectFastFfpPs MSAA/CarEnv/Color dispatch contract
//   Suite B: RetainedShaders::Init + Day/Night prelight + Fog distance (30m/100m/160m) pixel proof
//   Suite C: MSAA 4x Alpha-Test cutout (PsRetainedSingleMsaa) resolve pixel proof
//   Suite D: Circular Radar Stencil Mask (VsFfpRHW + PsFfpColorNoAT) anti-square-radar proof
//   Suite E: Brightness / Gamma LUT pass (VsBlit + PsBlitGamma) monotonicity proof
//   Suite H: HBAO pass counts, replay constant uploads, contact shading and destination alpha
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
#include "gfx/retained_gpu.h"
#include "gfx/retained_shaders.h"
#include "retained/day_night_batch.h"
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

// Pull in REAL ModernCore FFP shader & D3D9 transpiler implementations (live compile).
#include "../src/gfx/d3d11_shaders.cpp"
#include "../src/gfx/d3d11_shader_transpile.cpp"
#include "../src/gfx/hbao_pass.cpp"
#include "core/math_consts.h"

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

struct Rgba8 { uint8_t r, g, b, a; };

bool ReadbackTex2D(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *src,
                   uint32_t w, uint32_t h, std::vector<Rgba8> &out, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM)
{
	D3D11_TEXTURE2D_DESC sd{};
	sd.Width = w; sd.Height = h; sd.MipLevels = 1; sd.ArraySize = 1;
	sd.Format = format;
	sd.SampleDesc.Count = 1;
	sd.Usage = D3D11_USAGE_STAGING;
	sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *stg = nullptr;
	if (FAILED(dev->CreateTexture2D(&sd, nullptr, &stg)) || !stg) return false;
	ctx->CopyResource(stg, src);
	D3D11_MAPPED_SUBRESOURCE map{};
	const HRESULT hr = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &map);
	if (FAILED(hr)) { stg->Release(); return false; }
	out.resize(static_cast<size_t>(w) * h);
	for (uint32_t y = 0; y < h; ++y) {
		memcpy(out.data() + static_cast<size_t>(y) * w,
		       static_cast<const uint8_t *>(map.pData) + static_cast<size_t>(y) * map.RowPitch,
		       static_cast<size_t>(w) * 4u);
	}
	ctx->Unmap(stg, 0);
	stg->Release();
	return true;
}

bool NearCol(Rgba8 p, int er, int eg, int eb, int tol = 8)
{
	return abs(static_cast<int>(p.r) - er) <= tol &&
	       abs(static_cast<int>(p.g) - eg) <= tol &&
	       abs(static_cast<int>(p.b) - eb) <= tol;
}

std::string ReadWholeFile(const char *path)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) return {};
	std::ostringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

std::string ExtractHlsl(const std::string &src, const char *marker)
{
	const size_t p = src.find(marker);
	if (p == std::string::npos) return {};
	size_t s = src.find("R\"HLSL(", p);
	if (s == std::string::npos) return {};
	s += 7u;
	const size_t e = src.find(")HLSL\"", s);
	if (e == std::string::npos) return {};
	return src.substr(s, e - s);
}

bool InitRetainedTestShaders(ID3D11Device *dev, mc::gfx::RetainedShaders &rsh)
{
	const std::string f = ReadWholeFile("src\\gfx\\retained_shaders.cpp");
	const std::string all = ExtractHlsl(f, "kRetainedHlslPart1A") + "\n" +
	                        ExtractHlsl(f, "kRetainedHlslPart1B") + "\n" +
	                        ExtractHlsl(f, "kRetainedHlslPart2");
	if (all.size() < 1000u) return false;
	std::vector<uint8_t> vsDxbc, vsMergedOpDxbc, vsSkinDxbc, psDxbc, psMsDxbc, psMergedOpDxbc;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "VsRetainedRigid", "vs_5_0", vsDxbc)) return false;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "VsRetainedMergedOpaque", "vs_5_0", vsMergedOpDxbc)) return false;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "VsRetainedSkinned", "vs_5_0", vsSkinDxbc)) return false;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "PsRetainedSingle", "ps_5_0", psDxbc)) return false;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "PsRetainedSingleMsaa", "ps_5_0", psMsDxbc)) return false;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "PsRetainedArrayMergedOpaque", "ps_5_0", psMergedOpDxbc)) return false;
	if (FAILED(dev->CreateVertexShader(vsDxbc.data(), vsDxbc.size(), nullptr, &rsh.vsRigid))) return false;
	if (FAILED(dev->CreateVertexShader(vsMergedOpDxbc.data(), vsMergedOpDxbc.size(), nullptr, &rsh.vsMergedOpaque))) return false;
	if (FAILED(dev->CreateVertexShader(vsSkinDxbc.data(), vsSkinDxbc.size(), nullptr, &rsh.vsSkinned))) return false;
	if (FAILED(dev->CreatePixelShader(psDxbc.data(), psDxbc.size(), nullptr, &rsh.psSingle))) return false;
	if (!mc::gfx::CompileHlsl(all.data(), all.size(), "PsRetainedSingleCar", "ps_5_0", psDxbc)) return false;
	if (FAILED(dev->CreatePixelShader(psDxbc.data(), psDxbc.size(), nullptr, &rsh.psSingleCar))) return false;
	if (FAILED(dev->CreatePixelShader(psMsDxbc.data(), psMsDxbc.size(), nullptr, &rsh.psSingleMsaa))) return false;
	if (FAILED(dev->CreatePixelShader(psMergedOpDxbc.data(), psMergedOpDxbc.size(), nullptr, &rsh.psArrayMergedOpaque))) return false;
	const D3D11_INPUT_ELEMENT_DESC il[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "NORMAL",   0, DXGI_FORMAT_R32_UINT,        0, 12, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "COLOR",    0, DXGI_FORMAT_R32_UINT,        0, 16, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "COLOR",    1, DXGI_FORMAT_R32_UINT,        0, 20, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 2, DXGI_FORMAT_R32_UINT,        1,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
	};
	const D3D11_INPUT_ELEMENT_DESC ilSk[] = {
		{ "POSITION",     0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "NORMAL",       0, DXGI_FORMAT_R32_UINT,        0, 12, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "COLOR",        0, DXGI_FORMAT_R32_UINT,        0, 16, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "COLOR",        1, DXGI_FORMAT_R32_UINT,        0, 20, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD",     0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "BLENDWEIGHT",  0, DXGI_FORMAT_R32_UINT,        0, 32, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "BLENDINDICES", 0, DXGI_FORMAT_R32_UINT,        0, 36, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD",     2, DXGI_FORMAT_R32_UINT,        1,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
	};
	const D3D11_INPUT_ELEMENT_DESC ilMerged[] = {
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	return SUCCEEDED(dev->CreateInputLayout(il, 6, vsDxbc.data(), vsDxbc.size(), &rsh.ilRigid)) &&
	       SUCCEEDED(dev->CreateInputLayout(ilMerged, 1, vsMergedOpDxbc.data(), vsMergedOpDxbc.size(), &rsh.ilMerged)) &&
	       SUCCEEDED(dev->CreateInputLayout(ilSk, 8, vsSkinDxbc.data(), vsSkinDxbc.size(), &rsh.ilSkinned));
}

void TestSuiteA_SelectFastFfpPs(const mc::gfx::FfpShaders &sh)
{
	Check(sh.vs3d && sh.vsRhw && sh.psFfp && sh.psFfpATMsaa && sh.psFfpTexModATMsaa &&
	      sh.psBlit && sh.psBlitGamma && sh.psHudComp, "FfpShaders::Init created all core shaders");

	uint32_t tss0[33]{}, tss1[33]{};
	tss0[D3DTSS_COLOROP]   = D3DTOP_MODULATE;
	tss0[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
	tss0[D3DTSS_COLORARG2] = D3DTA_DIFFUSE;
	tss0[D3DTSS_ALPHAOP]   = D3DTOP_MODULATE;
	tss0[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
	tss0[D3DTSS_ALPHAARG2] = D3DTA_DIFFUSE;

	// MSAA + AlphaTest + Tex*Diff MUST pick psFfpTexModATMsaa
	auto *p1 = mc::gfx::SelectFastFfpPs(sh, 1u, true, false, true, false, true, tss0, tss1);
	Check(p1 == sh.psFfpTexModATMsaa, "MSAA+AT Tex*Diff must select psFfpTexModATMsaa");

	// Non-MSAA + AlphaTest + Tex*Diff MUST pick psFfpTexModAT
	auto *p2 = mc::gfx::SelectFastFfpPs(sh, 1u, true, false, true, false, false, tss0, tss1);
	Check(p2 == sh.psFfpTexModAT, "Non-MSAA+AT Tex*Diff must select psFfpTexModAT");

	// No-AT Tex*Diff MUST pick psFfpTexModNoAT
	auto *p3 = mc::gfx::SelectFastFfpPs(sh, 1u, true, false, false, false, true, tss0, tss1);
	Check(p3 == sh.psFfpTexModNoAT, "NoAT Tex*Diff must select psFfpTexModNoAT");

	// Stage 1 Car EnvMap (MULTIPLYADD)
	tss1[D3DTSS_COLOROP]   = D3DTOP_MULTIPLYADD;
	tss1[D3DTSS_COLORARG0] = D3DTA_CURRENT;
	tss1[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
	tss1[D3DTSS_COLORARG2] = D3DTA_TFACTOR;
	tss1[D3DTSS_ALPHAOP]   = D3DTOP_SELECTARG1;
	tss1[D3DTSS_ALPHAARG1] = D3DTA_CURRENT;
	auto *p4 = mc::gfx::SelectFastFfpPs(sh, 2u, true, true, false, false, false, tss0, tss1);
	Check(p4 == sh.psFfpCarEnvNoAT, "2-stage CarEnv NoAT must select psFfpCarEnvNoAT");
	auto *p5 = mc::gfx::SelectFastFfpPs(sh, 2u, true, true, true, false, true, tss0, tss1);
	Check(p5 == sh.psFfpATMsaa, "2-stage CarEnv MSAA+AT must select psFfpATMsaa");

	// Untextured diffuse -> ColorNoAT / ColorAT
	auto *p6 = mc::gfx::SelectFastFfpPs(sh, 0u, false, false, false, false, false, tss0, tss1);
	Check(p6 == sh.psFfpColorNoAT, "StageCnt=0 NoAT must select psFfpColorNoAT");

	// Complex stage with MSAA+AT -> fallback MUST be psFfpATMsaa
	tss0[D3DTSS_COLOROP] = D3DTOP_ADDSIGNED;
	auto *p7 = mc::gfx::SelectFastFfpPs(sh, 1u, true, false, true, false, true, tss0, tss1);
	Check(p7 == sh.psFfpATMsaa, "Complex MSAA+AT fallback must select psFfpATMsaa");
}

struct RigidVert {
	float    x, y, z;
	uint32_t packNorm;
	uint32_t dayCol;
	uint32_t nightCol;
	float    u, v;
};
static_assert(sizeof(RigidVert) == 32u, "RigidVert must match 32B layout");

struct alignas(16) TestRetFrameCB {
	D3DMATRIX mViewProj;
	D3DMATRIX mView;
	float     frustumPlanes[6][4];
	float     camPosDn[4];
	float     sunDirFlags[4];
	float     sunColor[4];
	float     ambientColor[4];
	float     fogColor[4];
	float     fogParams[4];
	uint32_t  counts[4];
	float     motionParams[4];
	float     localAimRot[4];
};
static_assert(sizeof(TestRetFrameCB) == 368u, "TestRetFrameCB must be 368B");

struct alignas(16) TestGpuDrawItem {
	float    worldRow0[4];
	float    worldRow1[4];
	float    worldRow2[4];
	float    boundSphere[4];
	uint32_t groupId, groupBase, texSlice, matColor;
	uint32_t flags;
	float    alphaRef;
	uint32_t sortOrder, persistSlot;
	uint32_t indexStart, indexCount, baseVertex, motionId;
	uint32_t envPack[4];
};
static_assert(sizeof(TestGpuDrawItem) == 128u, "TestGpuDrawItem must be 128B");

D3DMATRIX IdentityMat()
{
	D3DMATRIX m{};
	m._11 = m._22 = m._33 = m._44 = 1.0f;
	return m;
}

D3DMATRIX MakePerspRevZ(float zn, float zf)
{
	D3DMATRIX p{};
	p._11 = 1.0f; p._22 = 1.0f;
	p._33 = zf / (zf - zn);
	p._34 = 1.0f;
	p._43 = -zn * zf / (zf - zn);
	return mc::gfx::BuildRevZProjDouble(p);
}

uint32_t PackRgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
	return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8u) |
	       (static_cast<uint32_t>(b) << 16u) | (static_cast<uint32_t>(a) << 24u);
}

void TestSuiteBC_RetainedPrelightFogAndMsaa(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                            const mc::gfx::RetainedShaders &rsh)
{
	Check(rsh.vsRigid && rsh.psSingle && rsh.psSingleMsaa && rsh.ilRigid, "RetainedShaders::Init created core shaders");
	if (!rsh.vsRigid || !rsh.psSingle || !rsh.psSingleMsaa || !rsh.ilRigid) return;

	constexpr uint32_t W = 64u, H = 64u;
	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rtTex)), "Create 64x64 RT");
	Check(SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)), "Create 64x64 RTV");

	// Fullscreen-covering quad in world space (x,y in [-500,500] at z=0, translated by draw worldRow2.w = depthZ)
	const uint32_t dayCol   = PackRgba8(220, 200, 180, 255);
	const uint32_t nightCol = PackRgba8(40, 50, 90, 255);
	constexpr uint32_t kNormalZ = 511u << 20u;
	const RigidVert verts[4] = {
		{ -500.0f,  500.0f, 0.0f, kNormalZ, dayCol, nightCol, 0.0f, 0.0f },
		{  500.0f,  500.0f, 0.0f, kNormalZ, dayCol, nightCol, 1.0f, 0.0f },
		{ -500.0f, -500.0f, 0.0f, kNormalZ, dayCol, nightCol, 0.0f, 1.0f },
		{  500.0f, -500.0f, 0.0f, kNormalZ, dayCol, nightCol, 1.0f, 1.0f },
	};
	const uint16_t idxs[6] = { 0, 1, 2, 2, 1, 3 };
	const uint32_t drawIds[1] = { 0u };

	auto makeBuf = [&](const void *data, UINT bytes, UINT bind, UINT misc = 0, UINT stride = 0) -> ID3D11Buffer * {
		D3D11_BUFFER_DESC bd{};
		bd.ByteWidth = bytes; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = bind;
		bd.MiscFlags = misc; bd.StructureByteStride = stride;
		D3D11_SUBRESOURCE_DATA sd{ data, 0, 0 };
		ID3D11Buffer *b = nullptr;
		dev->CreateBuffer(&bd, data ? &sd : nullptr, &b);
		return b;
	};

	ID3D11Buffer *vb = makeBuf(verts, sizeof(verts), D3D11_BIND_VERTEX_BUFFER);
	ID3D11Buffer *ib = makeBuf(idxs, sizeof(idxs), D3D11_BIND_INDEX_BUFFER);
	ID3D11Buffer *idVb = makeBuf(drawIds, sizeof(drawIds), D3D11_BIND_VERTEX_BUFFER);
	ID3D11Buffer *cbFrame = makeBuf(nullptr, sizeof(TestRetFrameCB), D3D11_BIND_CONSTANT_BUFFER);
	ID3D11Buffer *drawBuf = makeBuf(nullptr, sizeof(TestGpuDrawItem), D3D11_BIND_SHADER_RESOURCE,
	                                D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(TestGpuDrawItem));
	ID3D11ShaderResourceView *drawSrv = nullptr;
	dev->CreateShaderResourceView(drawBuf, nullptr, &drawSrv);

	// 2-pixel texture for MSAA cutout test: left = green opaque (a=255), right = red transparent (a=20)
	const uint32_t texPixels[2] = { PackRgba8(0, 240, 0, 255), PackRgba8(240, 0, 0, 20) };
	D3D11_TEXTURE2D_DESC t2d{};
	t2d.Width = 2; t2d.Height = 1; t2d.MipLevels = 1; t2d.ArraySize = 1;
	t2d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; t2d.SampleDesc.Count = 1;
	t2d.Usage = D3D11_USAGE_IMMUTABLE; t2d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA t2s{ texPixels, 8u, 0u };
	ID3D11Texture2D *cutTex = nullptr;
	ID3D11ShaderResourceView *cutSrv = nullptr;
	dev->CreateTexture2D(&t2d, &t2s, &cutTex);
	dev->CreateShaderResourceView(cutTex, nullptr, &cutSrv);

	D3D11_SAMPLER_DESC smpD{};
	smpD.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	smpD.AddressU = smpD.AddressV = smpD.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	ID3D11SamplerState *smp = nullptr;
	dev->CreateSamplerState(&smpD, &smp);

	D3D11_RASTERIZER_DESC rsD{};
	rsD.FillMode = D3D11_FILL_SOLID; rsD.CullMode = D3D11_CULL_NONE; rsD.DepthClipEnable = TRUE;
	ID3D11RasterizerState *rs = nullptr;
	dev->CreateRasterizerState(&rsD, &rs);

	const D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(W), static_cast<float>(H), 0.0f, 1.0f };
	const D3DMATRIX proj = MakePerspRevZ(0.5f, 1000.0f);

	auto renderOne = [&](float dnBalance, float zDepth, uint32_t drawFlags, ID3D11PixelShader *ps,
	                     ID3D11RenderTargetView *targetRtv, const float clearCol[4], uint32_t matColor = 0xFFFFFFFFu,
	                     float fogEnd = 150.0f, float invFogRange = 0.01f, bool tableFog = false, float zSlope = 0.0f,
	                     float ambient = 0.0f) {
		TestRetFrameCB fcb{};
		fcb.mViewProj = proj;
		fcb.mView = IdentityMat();
		fcb.camPosDn[3] = dnBalance;
		fcb.sunDirFlags[2] = -1.0f;
		fcb.ambientColor[0] = fcb.ambientColor[1] = fcb.ambientColor[2] = ambient;
		fcb.fogColor[0] = 0.4f; fcb.fogColor[1] = 0.6f; fcb.fogColor[2] = 0.9f; fcb.fogColor[3] = tableFog ? 1.0f : 0.0f;
		fcb.fogParams[0] = fogEnd;
		fcb.fogParams[1] = invFogRange;
		fcb.motionParams[1] = 1.0f; fcb.motionParams[2] = 1.0f; fcb.motionParams[3] = 1.0f; // ColourFilter mul = 1
		ctx->UpdateSubresource(cbFrame, 0, nullptr, &fcb, 0, 0);

		TestGpuDrawItem di{};
		di.worldRow0[0] = 1.0f; di.worldRow1[1] = 1.0f; di.worldRow2[2] = 1.0f; di.worldRow2[3] = zDepth;
		di.worldRow2[0] = zSlope;
		di.matColor = matColor;
		di.flags = drawFlags;
		di.alphaRef = 0.5f;
		ctx->UpdateSubresource(drawBuf, 0, nullptr, &di, 0, 0);

		ctx->ClearRenderTargetView(targetRtv, clearCol);
		ctx->OMSetRenderTargets(1, &targetRtv, nullptr);
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(rs);
		ctx->IASetInputLayout(rsh.ilRigid);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ID3D11Buffer *vbs[2] = { vb, idVb };
		UINT strides[2] = { sizeof(RigidVert), sizeof(uint32_t) };
		UINT offsets[2] = { 0u, 0u };
		ctx->IASetVertexBuffers(0, 2, vbs, strides, offsets);
		ctx->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
		ctx->VSSetShader(rsh.vsRigid, nullptr, 0);
		ctx->PSSetShader(ps, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &cbFrame);
		ctx->PSSetConstantBuffers(0, 1, &cbFrame);
		ctx->VSSetShaderResources(0, 1, &drawSrv);
		ctx->PSSetShaderResources(3, 1, &cutSrv);
		ctx->PSSetSamplers(0, 1, &smp);
		ctx->DrawIndexedInstanced(6, 1, 0, 0, 0);
	};

	const float kBlack[4] = { 0, 0, 0, 1 };
	std::vector<Rgba8> px;

	// White car paint uses the prelight as emissive. The extra light scales ambient, not emissive.
	renderOne(1.0f, 30.0f, 2u | 4u | 32u | 256u, rsh.psSingleCar, rtv, kBlack,
	          0xFFFFFFFFu, 150.0f, 0.01f, false, 0.0f, 0.1f);
	Check(ReadbackTex2D(dev, ctx, rtTex, W, H, px), "Readback white car prelight");
	const auto white = px[32 * W + 32];
	Check(NearCol(white, 148, 158, 198, 1), "White car emissive prelight expected (148,158,198), got (%u,%u,%u)", white.r, white.g, white.b);
	renderOne(1.0f, 30.0f, 2u | 4u | 32u | 256u, rsh.psSingleCar, rtv, kBlack,
	          PackRgba8(128, 64, 32, 255), 150.0f, 0.01f, false, 0.0f, 0.1f);
	Check(ReadbackTex2D(dev, ctx, rtTex, W, H, px), "Readback tinted car prelight");
	const auto tinted = px[32 * W + 32];
	Check(NearCol(tinted, 95, 72, 90, 1), "Tinted car ambient prelight expected (95,72,90), got (%u,%u,%u)", tinted.r, tinted.g, tinted.b);

	// B1: Day prelight (flags: bit1=hasDN | bit5=hasPrelit = 34u)
	renderOne(0.0f, 30.0f, 2u | 32u, rsh.psSingle, rtv, kBlack);
	Check(ReadbackTex2D(dev, ctx, rtTex, W, H, px), "Readback Day prelight");
	Check(NearCol(px[32 * W + 32], 220, 200, 180),
	      "Day prelight expected ~(220,200,180), got (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);

	// B2: Night prelight (dnBalance=1.0)
	renderOne(1.0f, 30.0f, 2u | 32u, rsh.psSingle, rtv, kBlack);
	Check(ReadbackTex2D(dev, ctx, rtTex, W, H, px), "Readback Night prelight");
	Check(NearCol(px[32 * W + 32], 40, 50, 90),
	      "Night prelight expected ~(40,50,90), got (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);

	// A later pass can change GTA's day/night balance before the first draw is flushed.
	mc::retained::DayNightBatch pending;
	pending.Capture(1.0f);
	Check(!pending.NeedsFlush(1.0f), "same night balance must stay batched");
	Check(pending.NeedsFlush(0.0f), "different light balances cannot share a frame constant");
	renderOne(pending.ForFlush(0.0f), 30.0f, 2u | 32u, rsh.psSingle, rtv, kBlack);
	Check(ReadbackTex2D(dev, ctx, rtTex, W, H, px), "Readback deferred night prelight");
	Check(NearCol(px[32 * W + 32], 40, 50, 90),
	      "Deferred night draw inherited another pass (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);
	pending = {};
	Check(!pending.NeedsFlush(0.0f) && pending.ForFlush(0.25f) == 0.25f, "stale day/night state across batches");
	pending.Capture(0.0f);
	Check(pending.ForFlush(1.0f) == 0.0f, "day captured as an empty batch");

	// B3: Fog at z=30m (before fogStart=50 -> 0% fog)
	renderOne(0.0f, 30.0f, 2u | 16u | 32u, rsh.psSingle, rtv, kBlack);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 220, 200, 180),
	      "Fog z=30m must have 0%% fog, got (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);

	// B4: Fog at z=100m (midpoint 50..150 -> ~50% blend with fog (102,153,230))
	renderOne(0.0f, 100.0f, 2u | 16u | 32u, rsh.psSingle, rtv, kBlack);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 161, 176, 205, 12),
	      "Fog z=100m must be ~50%% fog (161,176,205), got (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);

	// B5: Fog at z=160m (beyond fogEnd=150 -> 100% fog (102,153,230))
	renderOne(0.0f, 160.0f, 2u | 16u | 32u, rsh.psSingle, rtv, kBlack);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 102, 153, 230),
	      "Fog z=160m must be 100%% fog (102,153,230), got (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);

	// Native D3D9 makes 100..35 a reversed ramp. The sloped quad distinguishes table fog from interpolation of clamped vertex factors.
	constexpr float kInvFogdist35 = -1.0f / 65.0f;
	renderOne(0.0f, 60.0f, 2u | 16u | 32u, rsh.psSingle, rtv, kBlack, 0xFFFFFFFFu, 35.0f, kInvFogdist35, true, 0.10f);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 148, 171, 211), "Retained fogdist 35 must use the reversed per-pixel table ramp");
	renderOne(0.0f, 20.0f, 2u | 32u, rsh.psSingle, rtv, kBlack, 0xFFFFFFFFu, 35.0f, kInvFogdist35, true);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 220, 200, 180), "Retained objects with fog disabled must remain visible at fogdist 35");
	// The local timecycle uses both 10m and -30m starts with different weather.
	renderOne(0.0f, 20.0f, 2u | 16u | 32u, rsh.psSingle, rtv, kBlack, 0xFFFFFFFFu, 35.0f, 1.0f / 25.0f, true);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 173, 181, 200), "Retained fogdist 35 preserves the sunny daytime ramp");
	renderOne(0.0f, 20.0f, 2u | 16u | 32u, rsh.psSingle, rtv, kBlack, 0xFFFFFFFFu, 35.0f, 1.0f / 65.0f, true);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 129, 164, 218), "Retained fogdist 35 preserves the negative fog start");

	// Suite C: MSAA 4x Alpha-Test Cutout with PsRetainedSingleMsaa
	D3D11_TEXTURE2D_DESC msD = td;
	msD.SampleDesc.Count = 4;
	ID3D11Texture2D *msTex = nullptr;
	ID3D11RenderTargetView *msRtv = nullptr;
	Check(SUCCEEDED(dev->CreateTexture2D(&msD, nullptr, &msTex)), "Create 64x64 4xMSAA RT");
	Check(SUCCEEDED(dev->CreateRenderTargetView(msTex, nullptr, &msRtv)), "Create 4xMSAA RTV");
	const float kBlue[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	// flags: bit0=textured(1) | bit3=alphaTest(8) = 9u (no prelit -> white vertex color)
	// Use a small quad at z=10m filling [-10..10] so U spans 0..1 cleanly across viewport
	const RigidVert cutVerts[4] = {
		{ -10.0f,  10.0f, 0.0f, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f, 0.0f },
		{  10.0f,  10.0f, 0.0f, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 0.0f },
		{ -10.0f, -10.0f, 0.0f, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f, 1.0f },
		{  10.0f, -10.0f, 0.0f, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 1.0f },
	};
	ctx->UpdateSubresource(vb, 0, nullptr, cutVerts, 0, 0);
	renderOne(0.0f, 10.0f, 1u | 8u, rsh.psSingleMsaa, msRtv, kBlue);
	ctx->ResolveSubresource(rtTex, 0, msTex, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	const Rgba8 leftPx  = px[32 * W + 16]; // u=0.25 -> opaque green
	const Rgba8 rightPx = px[32 * W + 48]; // u=0.75 -> discarded -> blue background
	Check(NearCol(leftPx, 0, 240, 0),
	      "MSAA4x cutout opaque half expected green (0,240,0), got (%u,%u,%u)", leftPx.r, leftPx.g, leftPx.b);
	Check(NearCol(rightPx, 0, 0, 255),
	      "MSAA4x cutout transparent half expected blue (0,0,255), got (%u,%u,%u)", rightPx.r, rightPx.g, rightPx.b);

	RigidVert alphaVerts[4];
	memcpy(alphaVerts, cutVerts, sizeof(alphaVerts));
	for (uint32_t i = 0; i < 4; ++i) {
		alphaVerts[i].dayCol = PackRgba8(255, 0, 0, (i & 1u) ? 255 : 0);
		alphaVerts[i].nightCol = PackRgba8(255, 0, 0, 255);
	}
	ctx->UpdateSubresource(vb, 0, nullptr, alphaVerts, 0, 0);
	D3D11_BLEND_DESC alphaBlend{};
	auto &target = alphaBlend.RenderTarget[0];
	target.BlendEnable = TRUE;
	target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
	target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	target.SrcBlendAlpha = D3D11_BLEND_ONE;
	target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	ID3D11BlendState *blend = nullptr;
	Check(SUCCEEDED(dev->CreateBlendState(&alphaBlend, &blend)), "Create retained vertex alpha blend state");
	if (blend) {
		ctx->OMSetBlendState(blend, nullptr, 0xFFFFFFFFu);
		for (const bool msaa : {false, true}) {
			renderOne(1.0f, 10.0f, 2u | 4u | 32u, msaa ? rsh.psSingleMsaa : rsh.psSingle,
			          msaa ? msRtv : rtv, kBlue, PackRgba8(255, 255, 255, 128));
			if (msaa) ctx->ResolveSubresource(rtTex, 0, msTex, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
			if (!ReadbackTex2D(dev, ctx, rtTex, W, H, px)) {
				Check(false, "Readback lit vertex alpha ramp");
				continue;
			}
			const auto left = px[32 * W + 16], right = px[32 * W + 48];
			Check(NearCol(left, 33, 0, 222) && NearCol(right, 97, 0, 158),
			      "Lit vertex alpha gradient %ux expected red ~33/~97, got %u/%u", msaa ? 4u : 1u, left.r, right.r);
		}
		ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
		blend->Release();
	}

	msRtv->Release(); msTex->Release();
	rs->Release(); smp->Release(); cutSrv->Release(); cutTex->Release();
	drawSrv->Release(); drawBuf->Release(); cbFrame->Release();
	idVb->Release(); ib->Release(); vb->Release();
	rtv->Release(); rtTex->Release();
}

void TestSuiteDE_RadarStencilAndGamma(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                      const mc::gfx::FfpShaders &sh)
{
	constexpr uint32_t W = 64u, H = 64u;
	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &rtTex);
	dev->CreateRenderTargetView(rtTex, nullptr, &rtv);

	D3D11_TEXTURE2D_DESC dsd = td;
	dsd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
	dsd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	ID3D11Texture2D *dsTex = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;
	dev->CreateTexture2D(&dsd, nullptr, &dsTex);
	dev->CreateDepthStencilView(dsTex, nullptr, &dsv);

	// Suite D: Circular Radar Stencil Mask (render circle mask to stencil=1, then full quad with StencilFunc=EQUAL)
	D3D11_DEPTH_STENCIL_DESC dsWrite{};
	dsWrite.DepthEnable = FALSE; dsWrite.StencilEnable = TRUE;
	dsWrite.StencilReadMask = 0xFF; dsWrite.StencilWriteMask = 0xFF;
	dsWrite.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
	dsWrite.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
	dsWrite.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
	dsWrite.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
	dsWrite.BackFace = dsWrite.FrontFace;
	ID3D11DepthStencilState *dssWrite = nullptr;
	dev->CreateDepthStencilState(&dsWrite, &dssWrite);

	D3D11_DEPTH_STENCIL_DESC dsTest = dsWrite;
	dsTest.StencilWriteMask = 0x00;
	dsTest.FrontFace.StencilFunc = D3D11_COMPARISON_EQUAL;
	dsTest.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
	dsTest.BackFace = dsTest.FrontFace;
	ID3D11DepthStencilState *dssTest = nullptr;
	dev->CreateDepthStencilState(&dsTest, &dssTest);

	D3D11_BLEND_DESC bdNoCol{};
	bdNoCol.RenderTarget[0].RenderTargetWriteMask = 0u;
	ID3D11BlendState *bsNoCol = nullptr;
	dev->CreateBlendState(&bdNoCol, &bsNoCol);

	D3D11_RASTERIZER_DESC rsD{};
	rsD.FillMode = D3D11_FILL_SOLID; rsD.CullMode = D3D11_CULL_NONE;
	ID3D11RasterizerState *rs = nullptr;
	dev->CreateRasterizerState(&rsD, &rs);

	// Build 32-segment circle in NDC (radius 0.7 -> covers center, leaves all 4 corners outside!)
	std::vector<mc::gfx::HudTileVert> disc;
	for (int i = 0; i < 32; ++i) {
		const float a0 = static_cast<float>(i) * (mc::math::kTwoPi / 32.0f);
		const float a1 = static_cast<float>(i + 1) * (mc::math::kTwoPi / 32.0f);
		disc.push_back({ 0.0f, 0.0f, 0.5f, 0.5f });
		disc.push_back({ cosf(a0) * 0.7f, sinf(a0) * 0.7f, 0.5f, 0.5f });
		disc.push_back({ cosf(a1) * 0.7f, sinf(a1) * 0.7f, 0.5f, 0.5f });
	}
	D3D11_BUFFER_DESC vbd{};
	vbd.ByteWidth = static_cast<UINT>(disc.size() * sizeof(mc::gfx::HudTileVert));
	vbd.Usage = D3D11_USAGE_IMMUTABLE; vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	D3D11_SUBRESOURCE_DATA vsd{ disc.data(), 0, 0 };
	ID3D11Buffer *discVb = nullptr;
	dev->CreateBuffer(&vbd, &vsd, &discVb);

	struct alignas(16) BlitCb { float col[4]; float params[4]; };
	BlitCb redCb{ { 1.0f, 0.0f, 0.0f, 1.0f }, { 0, 0, 0, 0 } };
	D3D11_BUFFER_DESC cbd{};
	cbd.ByteWidth = sizeof(BlitCb); cbd.Usage = D3D11_USAGE_IMMUTABLE; cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	D3D11_SUBRESOURCE_DATA csd{ &redCb, 0, 0 };
	ID3D11Buffer *cbSolid = nullptr;
	dev->CreateBuffer(&cbd, &csd, &cbSolid);

	const float kBlack[4] = { 0, 0, 0, 1 };
	const D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
	ctx->ClearRenderTargetView(rtv, kBlack);
	ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0u);
	ctx->OMSetRenderTargets(1, &rtv, dsv);
	ctx->RSSetViewports(1, &vp);
	ctx->RSSetState(rs);

	// Pass 1: write circular stencil mask (ref=1, color write off)
	ctx->OMSetBlendState(bsNoCol, nullptr, 0xFFFFFFFFu);
	ctx->OMSetDepthStencilState(dssWrite, 1u);
	ctx->IASetInputLayout(sh.ilHudTile);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	UINT stride = sizeof(mc::gfx::HudTileVert), offset = 0;
	ctx->IASetVertexBuffers(0, 1, &discVb, &stride, &offset);
	ctx->VSSetShader(sh.vsHudTile, nullptr, 0);
	ctx->PSSetShader(sh.psSolid, nullptr, 0);
	ctx->PSSetConstantBuffers(0, 1, &cbSolid);
	ctx->Draw(static_cast<UINT>(disc.size()), 0);

	// Pass 2: draw full-screen red map quad gated by stencil == 1
	ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
	ctx->OMSetDepthStencilState(dssTest, 1u);
	ctx->IASetInputLayout(nullptr);
	ctx->VSSetShader(sh.vsBlit, nullptr, 0);
	ctx->PSSetShader(sh.psSolid, nullptr, 0);
	ctx->Draw(3, 0);

	std::vector<Rgba8> px;
	ReadbackTex2D(dev, ctx, rtTex, W, H, px);
	Check(NearCol(px[32 * W + 32], 255, 0, 0),
	      "Radar stencil center must be red, got (%u,%u,%u)", px[32 * W + 32].r, px[32 * W + 32].g, px[32 * W + 32].b);
	const uint32_t corners[4] = { 2 * W + 2, 2 * W + 61, 61 * W + 2, 61 * W + 61 };
	for (uint32_t idx : corners) {
		Check(NearCol(px[idx], 0, 0, 0),
		      "Radar stencil corner must stay masked (0,0,0), got (%u,%u,%u) - SQUARE RADAR!",
		      px[idx].r, px[idx].g, px[idx].b);
	}

	// Suite E: PsBlitGamma brightness LUT monotonicity proof
	const uint32_t grayPx = PackRgba8(128, 128, 128, 255);
	D3D11_TEXTURE2D_DESC g1d{};
	g1d.Width = 1; g1d.Height = 1; g1d.MipLevels = 1; g1d.ArraySize = 1;
	g1d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; g1d.SampleDesc.Count = 1;
	g1d.Usage = D3D11_USAGE_IMMUTABLE; g1d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA g1s{ &grayPx, 4u, 0u };
	ID3D11Texture2D *grayTex = nullptr;
	ID3D11ShaderResourceView *graySrv = nullptr;
	dev->CreateTexture2D(&g1d, &g1s, &grayTex);
	dev->CreateShaderResourceView(grayTex, nullptr, &graySrv);

	D3D11_SAMPLER_DESC smpD{};
	smpD.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	smpD.AddressU = smpD.AddressV = smpD.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	ID3D11SamplerState *smp = nullptr;
	dev->CreateSamplerState(&smpD, &smp);

	auto evalGamma = [&](float gammaPow) -> uint8_t {
		uint32_t lut[256];
		for (int i = 0; i < 256; ++i) {
			const float v = powf(static_cast<float>(i) / 255.0f, gammaPow);
			const uint8_t u = static_cast<uint8_t>((v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)) * 255.0f + 0.5f);
			lut[i] = PackRgba8(u, u, u, 255);
		}
		D3D11_TEXTURE2D_DESC ld = g1d;
		ld.Width = 256;
		D3D11_SUBRESOURCE_DATA ls{ lut, 256u * 4u, 0u };
		ID3D11Texture2D *lutTex = nullptr;
		ID3D11ShaderResourceView *lutSrv = nullptr;
		dev->CreateTexture2D(&ld, &ls, &lutTex);
		dev->CreateShaderResourceView(lutTex, nullptr, &lutSrv);

		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->OMSetDepthStencilState(nullptr, 0);
		ctx->VSSetShader(sh.vsBlit, nullptr, 0);
		ctx->PSSetShader(sh.psBlitGamma, nullptr, 0);
		ID3D11ShaderResourceView *srvs[2] = { graySrv, lutSrv };
		ID3D11SamplerState *smps[2] = { smp, smp };
		ctx->PSSetShaderResources(0, 2, srvs);
		ctx->PSSetSamplers(0, 2, smps);
		ctx->Draw(3, 0);

		ReadbackTex2D(dev, ctx, rtTex, W, H, px);
		lutSrv->Release(); lutTex->Release();
		return px[32 * W + 32].r;
	};

	const uint8_t darkLum   = evalGamma(1.8f); // darker
	const uint8_t identLum  = evalGamma(1.0f); // ~128
	const uint8_t brightLum = evalGamma(0.5f); // brighter
	Check(darkLum < identLum - 30 && identLum + 30 < brightLum,
	      "PsBlitGamma monotonicity failed: dark=%u ident=%u bright=%u", darkLum, identLum, brightLum);

	smp->Release(); graySrv->Release(); grayTex->Release();
	cbSolid->Release(); discVb->Release(); rs->Release(); bsNoCol->Release();
	dssTest->Release(); dssWrite->Release(); dsv->Release(); dsTex->Release();
	rtv->Release(); rtTex->Release();
}

// SM3 can store a material's opacity in a color channel and select it on the sampler operand.
void TestSamplerChannels(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *rt, ID3D11RenderTargetView *rtv)
{
	const Rgba8 sample{ 212, 91, 74, 20 };
	D3D11_TEXTURE2D_DESC td{};
	td.Width = td.Height = td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA data{ &sample, sizeof(sample), 0 };
	ID3D11Texture2D *tex = nullptr;
	ID3D11ShaderResourceView *srv = nullptr;
	dev->CreateTexture2D(&td, &data, &tex);
	if (tex) dev->CreateShaderResourceView(tex, nullptr, &srv);
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = 16;
	bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	const uint32_t meta[] = { 0, D3DCMP_GREATER, 100, 0 };
	D3D11_SUBRESOURCE_DATA md{ meta, 0, 0 };
	ID3D11Buffer *cb = nullptr;
	dev->CreateBuffer(&bd, &md, &cb);
	Check(srv && cb, "Material channel resources");
	ctx->PSSetConstantBuffers(1, 1, &cb);
	ctx->PSSetShaderResources(0, 1, &srv);
	ID3D11SamplerState *defaultSampler = nullptr;
	ctx->PSSetSamplers(0, 1, &defaultSampler);
	D3D11_TEXTURE2D_DESC target{};
	rt->GetDesc(&target);
	auto draw = [&](DWORD op, DWORD swizzle, bool alphaTest, Rgba8 expected) {
		// ps_3_0, dcl_texcoord v0, dcl_2d s0, texld* oC0, v0, s0.<swizzle> [, v0, v0.zwzw]
		DWORD bc[] = { D3DPS_VERSION(3, 0), 0x0200001f, 0x80000005, 0x900f0000,
		               0x0200001f, 0x90000000, 0xa00f0800, op, 0x800f0800, 0x90e40000,
		               0xa0000800 | swizzle, 0x90e40000, 0x90ee0000, D3DSIO_END };
		const size_t count = (op & 0xffffu) == D3DSIO_TEXLDD ? 14u : 12u;
		bc[count - 1] = D3DSIO_END;
		mc::gfx::TranspiledShader shader{};
		Check(mc::gfx::TranspileD3D9Shader(dev, bc, count, shader) && shader.ps && shader.psAlphaTest,
		      "Transpile sampler op %08lX", op);
		const float clear[4]{};
		ctx->ClearRenderTargetView(rtv, clear);
		ctx->PSSetShader(alphaTest ? shader.psAlphaTest : shader.ps, nullptr, 0);
		ctx->Draw(3, 0);
		std::vector<Rgba8> px;
		if (ReadbackTex2D(dev, ctx, rt, target.Width, target.Height, px)) {
			const auto &p = px[px.size() / 2];
			Check(memcmp(&p, &expected, sizeof(p)) == 0, "Sampler %08lX AT=%d got RGBA %u,%u,%u,%u",
			      op, alphaTest, p.r, p.g, p.b, p.a);
		} else Check(false, "Read back material channels");
		if (shader.ps) shader.ps->Release();
		if (shader.psAlphaTest) shader.psAlphaTest->Release();
	};
	draw(0x03000042, D3DSP_NOSWIZZLE, false, sample);
	draw(0x03000042, D3DSP_NOSWIZZLE, true, {});
	draw(0x03000042, 0, true, { 212, 212, 212, 212 });
	constexpr DWORD wzyx = 0x001b0000;
	for (DWORD op : { 0x03000042ul, 0x03020042ul, 0x0300005ful, 0x0500005dul }) {
		draw(op, wzyx, false, { 20, 74, 91, 212 });
		draw(op, wzyx, true, { 20, 74, 91, 212 });
	}
	ID3D11ShaderResourceView *none = nullptr;
	ctx->PSSetShaderResources(0, 1, &none);
	if (cb) cb->Release();
	if (srv) srv->Release();
	if (tex) tex->Release();
}

bool HasConditionalFogExponential(const std::vector<uint8_t> &dxbc)
{
	ID3DBlob *listing = nullptr;
	if (dxbc.empty() || FAILED(D3DDisassemble(dxbc.data(), dxbc.size(), 0u, nullptr, &listing))) return false;
	std::istringstream lines(std::string(static_cast<const char *>(listing->GetBufferPointer()), listing->GetBufferSize()));
	listing->Release();
	unsigned depth = 0u, exponentials = 0u;
	for (std::string line; std::getline(lines, line);) {
		const auto at = line.find_first_not_of(" \t");
		if (at == std::string::npos) continue;
		if (line.compare(at, 3u, "if_") == 0) ++depth;
		else if (line.compare(at, 5u, "endif") == 0 && depth > 0u) --depth;
		else if (line.compare(at, 4u, "exp ") == 0) {
			if (depth == 0u) return false;
			++exponentials;
		}
	}
	return exponentials == 1u;
}

// Suite F: Regression proof for perspective pixel/table W-fog (D3D11 SV_POSITION.w == clip.w, NOT 1/clip.w!)
// Covers both FFP (PsFfp::EvalFfpFog) and D3D9 SM 2.0 custom PS (Amazing Online #55245/#57314).
void TestSuiteF_PerspectiveTableWFog(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                     const mc::gfx::FfpShaders &sh)
{
	constexpr uint32_t W = 32u, H = 32u;
	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &rtTex);
	dev->CreateRenderTargetView(rtTex, nullptr, &rtv);

	// Minimal perspective VS matching VsToPs layout: emits clip.w = depthZ, col0 = green (0,220/255,0,1), fog = 1.0
	static const char kPerspVs[] = R"(
		cbuffer DepthCB : register(b0) { float4 depthZ; };
		struct VsToPs {
			float4 pos  : SV_POSITION;
			float4 col0 : COLOR0;
			float4 col1 : COLOR1;
			float4 tex0 : TEXCOORD0;
			float4 tex1 : TEXCOORD1;
			float4 tex2 : TEXCOORD2;
			float4 tex3 : TEXCOORD3;
			float  fog  : TEXCOORD8;
		};
		VsToPs main(uint id : SV_VertexID) {
			float2 uv = float2((id << 1) & 2, id & 2);
			float2 xy = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
			float w = depthZ.x;
			VsToPs o;
			o.pos  = float4(xy * w, 0.5f * w, w);
			o.col0 = float4(0.0f, 220.0f / 255.0f, 0.0f, 1.0f);
			o.col1 = float4(0, 0, 0, 1);
			o.tex0 = o.tex1 = o.tex2 = o.tex3 = float4(0, 0, 0, 0);
			o.fog  = 1.0f;
			return o;
		}
	)";
	std::vector<uint8_t> vsDxbc;
	Check(mc::gfx::CompileHlsl(kPerspVs, sizeof(kPerspVs) - 1, "main", "vs_5_0", vsDxbc), "Compile SuiteF persp VS");
	ID3D11VertexShader *perspVs = nullptr;
	dev->CreateVertexShader(vsDxbc.data(), vsDxbc.size(), nullptr, &perspVs);

	// Transpile a real D3D9 SM 2.0 PS (outputs green diffuse color, identical to Amazing world PS path)
	static const char kD3d9Ps20[] = R"(
		float4 main(float4 col : COLOR0) : COLOR0 { return col; }
	)";
	ID3DBlob *d9Blob = nullptr, *d9Err = nullptr;
	const HRESULT hr9 = D3DCompile(kD3d9Ps20, sizeof(kD3d9Ps20) - 1, "ps20_fog", nullptr, nullptr, "main", "ps_2_0", 0, 0, &d9Blob, &d9Err);
	Check(SUCCEEDED(hr9) && d9Blob, "Compile D3D9 ps_2_0 for SuiteF");
	mc::gfx::TranspiledShader ts{};
	if (d9Blob) {
		const size_t dw = d9Blob->GetBufferSize() / sizeof(DWORD);
		Check(mc::gfx::TranspileD3D9Shader(dev, static_cast<const DWORD *>(d9Blob->GetBufferPointer()), dw, ts),
		      "Transpile D3D9 ps_2_0 for SuiteF");
		d9Blob->Release();
	}
	if (d9Err) d9Err->Release();

	struct alignas(16) DepthCb { float z[4]; };
	struct alignas(16) FfpPsCb {
		float fogColor[4]; float texFactor[4]; uint32_t flags[4];
		uint32_t stageColorOp[4]; uint32_t stageAlphaOp[4]; uint32_t stageConst[4];
		float fogParams[4];
	};
	struct alignas(16) CfCb { float mul[4]; };
	struct alignas(16) TranspFogCb { float fogColor[4]; float fogParams[4]; };

	auto makeCb = [&](UINT bytes) -> ID3D11Buffer * {
		D3D11_BUFFER_DESC bd{}; bd.ByteWidth = bytes; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		ID3D11Buffer *b = nullptr; dev->CreateBuffer(&bd, nullptr, &b); return b;
	};
	ID3D11Buffer *cbDepth = makeCb(sizeof(DepthCb));
	ID3D11Buffer *cbFfpPs = makeCb(sizeof(FfpPsCb));
	ID3D11Buffer *cbCf    = makeCb(sizeof(CfCb));
	ID3D11Buffer *cbTrFog = makeCb(sizeof(TranspFogCb));

	const CfCb cfIdent{ { 1.0f, 1.0f, 1.0f, 1.0f } };
	ctx->UpdateSubresource(cbCf, 0, nullptr, &cfIdent, 0, 0);

	const D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
	const float kBlack[4] = { 0, 0, 0, 1 };
	std::vector<Rgba8> px;

	auto runFfpFogAt = [&](float depthZ, float start = 50.0f, float end = 150.0f,
	                       ID3D11PixelShader *ps = nullptr, float mode = 1.0f) -> Rgba8 {
		const DepthCb dc{ { depthZ, 0, 0, 0 } };
		ctx->UpdateSubresource(cbDepth, 0, nullptr, &dc, 0, 0);
		FfpPsCb pcb{};
		pcb.fogColor[0] = 0.4f; pcb.fogColor[1] = 0.6f; pcb.fogColor[2] = 0.9f; pcb.fogColor[3] = 1.0f;
		pcb.flags[0] = (1u << 5u); // fogEnable=1, stageCnt=0 (uses diffCol)
		pcb.fogParams[0] = end;
		pcb.fogParams[1] = mc::gfx::LinearFogInvSpan(start, end);
		pcb.fogParams[2] = 1.0f; pcb.fogParams[3] = mode;
		ctx->UpdateSubresource(cbFfpPs, 0, nullptr, &pcb, 0, 0);
		ctx->ClearRenderTargetView(rtv, kBlack);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->OMSetDepthStencilState(nullptr, 0);
		ctx->RSSetViewports(1, &vp);
		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(perspVs, nullptr, 0);
		ctx->PSSetShader(ps ? ps : sh.psFfp, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &cbDepth);
		ctx->PSSetConstantBuffers(0, 1, &cbFfpPs);
		ctx->PSSetConstantBuffers(2, 1, &cbCf);
		ctx->Draw(3, 0);
		ReadbackTex2D(dev, ctx, rtTex, W, H, px);
		return px[16 * W + 16];
	};

	const Rgba8 ffpNear = runFfpFogAt(30.0f);
	const Rgba8 ffpFar  = runFfpFogAt(160.0f);
	Check(NearCol(ffpNear, 0, 220, 0),
	      "FFP table W-fog z=30m expected green (0,220,0), got (%u,%u,%u)", ffpNear.r, ffpNear.g, ffpNear.b);
	Check(NearCol(ffpFar, 102, 153, 230),
	      "FFP table W-fog z=160m expected 100%% fog (102,153,230), got (%u,%u,%u)", ffpFar.r, ffpFar.g, ffpFar.b);
	for (auto *ps : { sh.psFfp, sh.psFfpColorNoAT }) {
		Check(NearCol(runFfpFogAt(40, -50, 130, ps), 51, 186, 115), "#38 Arizona negative start stays linear");
		Check(NearCol(runFfpFogAt(30, 100, 35, ps), 102, 153, 230), "Native D3D9 reversed range fogs nearby geometry");
		Check(NearCol(runFfpFogAt(120, 100, 35, ps), 0, 220, 0), "Native D3D9 reversed range reveals distant geometry");
		Check(NearCol(runFfpFogAt(15, 10, 35, ps), 20, 207, 46), "Native D3D9 sunny daytime fog retains near texture color");
		Check(NearCol(runFfpFogAt(15, -30, 35, ps), 71, 174, 159), "Native D3D9 negative fog start keeps the partial blend");
		Check(NearCol(runFfpFogAt(130, 130, 130, ps), 102, 153, 230), "#38 collapsed range clips at fogEnd");
		Check(NearCol(runFfpFogAt(30, 0, 0, ps), 0, 220, 0), "#38 inactive zero range fogged the whole scene");
		Check(NearCol(runFfpFogAt(30, 0, 1, ps, 5), 51, 186, 115), "#38 normalized orthographic depth");
	}

	if (ts.ps) {
		Check(HasConditionalFogExponential(ts.dxbc), "Custom PS2.0 must branch around exponential fog work and evaluate exp once");
		Check(HasConditionalFogExponential(ts.dxbcAlphaTest), "Custom PS2.0 alpha-test variant must also branch around exponential fog work");
		auto runCustomPsFogAt = [&](float depthZ, float mode = 1.0f, float start = 50.0f, float end = 150.0f) -> Rgba8 {
			const DepthCb dc{ { depthZ, 0, 0, 0 } };
			ctx->UpdateSubresource(cbDepth, 0, nullptr, &dc, 0, 0);
			TranspFogCb tf{};
			tf.fogColor[0] = 0.4f; tf.fogColor[1] = 0.6f; tf.fogColor[2] = 0.9f; tf.fogColor[3] = 1.0f;
			tf.fogParams[0] = end; tf.fogParams[1] = mc::gfx::LinearFogInvSpan(start, end);
			tf.fogParams[2] = 0.01f; tf.fogParams[3] = mode;
			ctx->UpdateSubresource(cbTrFog, 0, nullptr, &tf, 0, 0);
			ctx->ClearRenderTargetView(rtv, kBlack);
			ctx->OMSetRenderTargets(1, &rtv, nullptr);
			ctx->RSSetViewports(1, &vp);
			ctx->VSSetShader(perspVs, nullptr, 0);
			ctx->PSSetShader(ts.ps, nullptr, 0);
			ctx->VSSetConstantBuffers(0, 1, &cbDepth);
			ctx->PSSetConstantBuffers(3, 1, &cbTrFog);
			ctx->Draw(3, 0);
			ReadbackTex2D(dev, ctx, rtTex, W, H, px);
			return px[16 * W + 16];
		};
		const Rgba8 custNear = runCustomPsFogAt(30.0f);
		const Rgba8 custMid  = runCustomPsFogAt(100.0f);
		const Rgba8 custFar  = runCustomPsFogAt(160.0f);
		Check(NearCol(custNear, 0, 220, 0),
		      "Custom PS2.0 W-fog z=30m expected green (0,220,0), got (%u,%u,%u)", custNear.r, custNear.g, custNear.b);
		Check(NearCol(custMid, 51, 186, 115, 12),
		      "Custom PS2.0 W-fog z=100m expected ~50%% fog (51,186,115), got (%u,%u,%u)", custMid.r, custMid.g, custMid.b);
		Check(NearCol(custFar, 102, 153, 230),
		      "Custom PS2.0 W-fog z=160m expected 100%% fog (102,153,230), got (%u,%u,%u)", custFar.r, custFar.g, custFar.b);
		Check(NearCol(runCustomPsFogAt(100.0f, 0.0f), 0, 220, 0), "Custom PS2.0 fog disabled preserves source RGB");
		Check(NearCol(runCustomPsFogAt(50.0f, 2.0f), 40, 194, 91), "Custom PS2.0 exponential fog keeps its falloff");
		Check(NearCol(runCustomPsFogAt(50.0f, 3.0f), 23, 205, 51), "Custom PS2.0 squared-exponential fog keeps its falloff");
		Check(NearCol(runCustomPsFogAt(100.0f, 4.0f), 0, 220, 0), "Custom PS2.0 vertex fog uses the vertex factor of one");
		Check(NearCol(runCustomPsFogAt(15.0f, 1.0f, 10.0f, 35.0f), 20, 207, 46), "Custom PS2.0 preserves the sunny daytime ramp");
		Check(NearCol(runCustomPsFogAt(15.0f, 1.0f, -30.0f, 35.0f), 71, 174, 159), "Custom PS2.0 preserves the negative fog start");
		Check(NearCol(runCustomPsFogAt(15.0f, 1.0f, 100.0f, 35.0f), 102, 153, 230), "Custom PS2.0 fogs nearby geometry with a reversed range");
		Check(NearCol(runCustomPsFogAt(34.0f, 1.0f, 35.0f, 35.0f), 0, 220, 0), "Equal table endpoints preserve geometry below the cutoff");
		Check(NearCol(runCustomPsFogAt(36.0f, 1.0f, 35.0f, 35.0f), 102, 153, 230), "Equal table endpoints fog geometry beyond the cutoff");
		Check(NearCol(runCustomPsFogAt(36.0f, 1.0f, 35.00005f, 35.0f), 0, 220, 0), "A short reversed weather transition must not become a cutoff");
	}

	TestSamplerChannels(dev, ctx, rtTex, rtv);
	if (ts.ps) ts.ps->Release();
	if (ts.psAlphaTest) ts.psAlphaTest->Release();
	cbTrFog->Release(); cbCf->Release(); cbFfpPs->Release(); cbDepth->Release();
	if (perspVs) perspVs->Release();
	rtv->Release(); rtTex->Release();
}

// Suite G: Retained Skinned Point-Light packing & VsRetainedSkinned GPU readback (PR #23).
// Verifies worldRow0..2.w packed 7:7:7 color + 11:11 dir.xy + dir.z lights skinned peds accurately
// from the front, stays dark when absent or behind, and preserves exact IEEE-754 integer packing.
void TestSuiteG_SkinnedPointLights(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                   const mc::gfx::RetainedShaders &rsh)
{
	struct SkinnedVert {
		float    x, y, z;
		uint32_t packNorm;
		uint32_t dayCol;
		uint32_t nightCol;
		float    u, v;
		uint32_t weightsPack;
		uint32_t bonesPack;
	};
	static_assert(sizeof(SkinnedVert) == 40u, "SkinnedVert must match 40B layout");

	constexpr uint32_t W = 32u, H = 32u;
	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rtTex)), "SuiteG: Create RT");
	Check(SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)), "SuiteG: Create RTV");

	// Pack normal (0, 0, -1) into snorm10x3: z = -511 in bits [29:20]
	const uint32_t normNegZ = (static_cast<uint32_t>(-511) & 0x3FFu) << 20u;
	const SkinnedVert verts[4] = {
		{ -50.0f,  50.0f, 0.0f, normNegZ, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f, 0.0f, 0x000000FFu, 0u },
		{  50.0f,  50.0f, 0.0f, normNegZ, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 0.0f, 0x000000FFu, 0u },
		{ -50.0f, -50.0f, 0.0f, normNegZ, 0xFFFFFFFFu, 0xFFFFFFFFu, 0.0f, 1.0f, 0x000000FFu, 0u },
		{  50.0f, -50.0f, 0.0f, normNegZ, 0xFFFFFFFFu, 0xFFFFFFFFu, 1.0f, 1.0f, 0x000000FFu, 0u },
	};
	const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const uint32_t drawId0 = 0u;

	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = sizeof(verts); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	D3D11_SUBRESOURCE_DATA sd{ verts, 0, 0 };
	ID3D11Buffer *vb = nullptr; dev->CreateBuffer(&bd, &sd, &vb);

	bd.ByteWidth = sizeof(idx); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; sd.pSysMem = idx;
	ID3D11Buffer *ib = nullptr; dev->CreateBuffer(&bd, &sd, &ib);

	bd.ByteWidth = sizeof(drawId0); bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; sd.pSysMem = &drawId0;
	ID3D11Buffer *idVb = nullptr; dev->CreateBuffer(&bd, &sd, &idVb);

	// 1 identity bone translating ped quad to z=10m
	const float boneRows[3][4] = {
		{ 1.0f, 0.0f, 0.0f,  0.0f },
		{ 0.0f, 1.0f, 0.0f,  0.0f },
		{ 0.0f, 0.0f, 1.0f, 10.0f },
	};
	D3D11_BUFFER_DESC bpd{};
	bpd.ByteWidth = sizeof(boneRows); bpd.Usage = D3D11_USAGE_IMMUTABLE;
	bpd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	bpd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	bpd.StructureByteStride = 16u;
	D3D11_SUBRESOURCE_DATA bpsd{ boneRows, 0, 0 };
	ID3D11Buffer *boneBuf = nullptr; dev->CreateBuffer(&bpd, &bpsd, &boneBuf);
	D3D11_SHADER_RESOURCE_VIEW_DESC srvD{};
	srvD.Format = DXGI_FORMAT_UNKNOWN; srvD.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	srvD.Buffer.NumElements = 3u;
	ID3D11ShaderResourceView *boneSrv = nullptr; dev->CreateShaderResourceView(boneBuf, &srvD, &boneSrv);

	D3D11_BUFFER_DESC cbd{};
	cbd.ByteWidth = sizeof(TestRetFrameCB); cbd.Usage = D3D11_USAGE_DEFAULT; cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	ID3D11Buffer *cbFrame = nullptr; dev->CreateBuffer(&cbd, nullptr, &cbFrame);

	D3D11_BUFFER_DESC sbd{};
	sbd.ByteWidth = sizeof(TestGpuDrawItem); sbd.Usage = D3D11_USAGE_DEFAULT;
	sbd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	sbd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	sbd.StructureByteStride = sizeof(TestGpuDrawItem);
	ID3D11Buffer *drawBuf = nullptr; dev->CreateBuffer(&sbd, nullptr, &drawBuf);
	srvD.Buffer.NumElements = 1u;
	ID3D11ShaderResourceView *drawSrv = nullptr; dev->CreateShaderResourceView(drawBuf, &srvD, &drawSrv);

	D3D11_RASTERIZER_DESC rsD{};
	rsD.FillMode = D3D11_FILL_SOLID; rsD.CullMode = D3D11_CULL_NONE;
	ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rsD, &rs);

	auto packQ = [](float v, float range, uint32_t maxQ) -> uint32_t {
		const float t = (v / range < 0.0f) ? 0.0f : ((v / range > 1.0f) ? 1.0f : (v / range));
		return static_cast<uint32_t>(t * static_cast<float>(maxQ) + 0.5f);
	};

	auto renderPed = [&](float r, float g, float b, float dx, float dy, float dz) -> Rgba8 {
		TestRetFrameCB fcb{};
		fcb.mViewProj = MakePerspRevZ(0.5f, 500.0f);
		fcb.mView._11 = fcb.mView._22 = fcb.mView._33 = fcb.mView._44 = 1.0f;
		fcb.motionParams[1] = 1.0f; fcb.motionParams[2] = 1.0f; fcb.motionParams[3] = 1.0f; // ColourFilter mul = 1
		ctx->UpdateSubresource(cbFrame, 0, nullptr, &fcb, 0, 0);

		TestGpuDrawItem item{};
		const uint32_t pc = (packQ(r, 2.0f, 127u) << 14u) | (packQ(g, 2.0f, 127u) << 7u) | packQ(b, 2.0f, 127u);
		if (pc != 0u) {
			item.worldRow0[3] = static_cast<float>(pc);
			item.worldRow1[3] = static_cast<float>((packQ(dx + 1.0f, 2.0f, 2047u) << 11u) | packQ(dy + 1.0f, 2.0f, 2047u));
			item.worldRow2[3] = dz;
		}
		item.matColor = 0xFFFFFFFFu;
		item.flags    = 4u; // lit, untextured, no fog, no prelit
		ctx->UpdateSubresource(drawBuf, 0, nullptr, &item, 0, 0);

		const float kClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		const D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
		ctx->ClearRenderTargetView(rtv, kClear);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(rs);
		ctx->IASetInputLayout(rsh.ilSkinned);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ID3D11Buffer *vbs[2] = { vb, idVb };
		UINT strides[2] = { sizeof(SkinnedVert), sizeof(uint32_t) };
		UINT offs[2] = { 0, 0 };
		ctx->IASetVertexBuffers(0, 2, vbs, strides, offs);
		ctx->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
		ctx->VSSetShader(rsh.vsSkinned, nullptr, 0);
		ctx->PSSetShader(rsh.psSingle, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &cbFrame);
		ctx->PSSetConstantBuffers(0, 1, &cbFrame);
		ID3D11ShaderResourceView *vsSrvs[2] = { drawSrv, boneSrv };
		ctx->VSSetShaderResources(0, 2, vsSrvs);
		ctx->DrawIndexedInstanced(6, 1, 0, 0, 0);

		std::vector<Rgba8> px;
		ReadbackTex2D(dev, ctx, rtTex, W, H, px);
		return px[16 * W + 16];
	};

	// 1) No point light -> stays dark (0,0,0)
	const Rgba8 darkPx = renderPed(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
	Check(NearCol(darkPx, 0, 0, 0),
	      "SuiteG: unlit ped with no point light expected (0,0,0), got (%u,%u,%u)", darkPx.r, darkPx.g, darkPx.b);

	// 2) Purple Ocean Docks point light facing ped normal (-Z): dir=(0,0,+1) -> dot(nW, -xd) = +1.0
	const Rgba8 purplePx = renderPed(0.8f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f);
	Check(NearCol(purplePx, 204, 0, 255, 8),
	      "SuiteG: ped facing purple point light expected ~(204,0,255), got (%u,%u,%u)",
	      purplePx.r, purplePx.g, purplePx.b);

	// 3) Purple lamp behind ped: dir=(0,0,-1) -> dot(nW, -xd) = -1.0 -> clamped to 0
	const Rgba8 backPx = renderPed(0.8f, 0.0f, 1.0f, 0.0f, 0.0f, -1.0f);
	Check(NearCol(backPx, 0, 0, 0),
	      "SuiteG: ped facing away from point light expected (0,0,0), got (%u,%u,%u)",
	      backPx.r, backPx.g, backPx.b);

	rs->Release(); drawSrv->Release(); drawBuf->Release(); cbFrame->Release();
	boneSrv->Release(); boneBuf->Release(); idVb->Release(); ib->Release(); vb->Release();
	rtv->Release(); rtTex->Release();
}

bool CheckNv13DriverConstants()
{
	D3DMATRIX projection{};
	projection._11 = projection._22 = projection._33 = 1.25f;
	projection._43 = -0.875f;
	const auto constants = mc::gfx::nv13::MakeConstants(projection, 1.0f, 1920, 1080, 1920, 1080);
	uint32_t actual{};
	std::memcpy(&actual, &constants[7][1], sizeof(actual));
	// NVIDIA 32.0.16.2140, 0x100442A1–0x100442C2: divide by near Z before scaling.
	constexpr uint32_t expected = 0x3FAFB502u;
	if (actual != expected) {
		std::fprintf(stderr, "NV13 packed-depth scale differs from NVIDIA: %08x != %08x\n", actual, expected);
		return false;
	}
	// NVIDIA 32.0.16.2140, 0x11EFE4A0: the eighth phase copies its second jitter value unchanged.
	std::memcpy(&actual, &constants[16 + 7][2], sizeof(actual));
	constexpr uint32_t expectedJitter = 0x3F247981u;
	if (actual == expectedJitter) return true;
	std::fprintf(stderr, "NV13 jitter in phase 7 differs from NVIDIA: %08x != %08x\n", actual, expectedJitter);
	return false;
}

void TestSuiteH_AmbientOcclusion(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	constexpr UINT w = 193, h = 141;
	constexpr float p33 = 500.0f / 499.0f;
	const auto reverseZ = [](float z) { return 1.0f - (p33 - p33 / z); };
	std::vector<float> z(w * h, reverseZ(8.0f));
	for (UINT y = h / 5; y < h * 3 / 5; ++y) {
		for (UINT x = w / 3; x < w * 2 / 3; ++x)
			z[y * w + x] = reverseZ(6.0f);
	}
	D3D11_TEXTURE2D_DESC td{};
	td.Width = w; td.Height = h; td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
	td.Format = DXGI_FORMAT_R32_FLOAT;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA init{z.data(), w * sizeof(float), 0};
	ID3D11Texture2D *depth = nullptr, *color = nullptr;
	ID3D11ShaderResourceView *srv = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&td, &init, &depth);
	if (depth) dev->CreateShaderResourceView(depth, nullptr, &srv);
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.BindFlags = D3D11_BIND_RENDER_TARGET;
	dev->CreateTexture2D(&td, nullptr, &color);
	if (color) dev->CreateRenderTargetView(color, nullptr, &rtv);
	ID3D11Query *stats = nullptr;
	D3D11_QUERY_DESC query{D3D11_QUERY_PIPELINE_STATISTICS, 0};
	dev->CreateQuery(&query, &stats);
	ID3D11DeviceContext *deferred = nullptr;
	dev->CreateDeferredContext(0, &deferred);
	mc::gfx::HbaoPass pass{};
	Check(pass.Init(dev) && srv && rtv && stats && deferred, "HBAO WARP resources");
	D3DMATRIX proj{};
	proj._11 = 1.2f; proj._22 = 1.5f; proj._33 = p33; proj._34 = 1.0f; proj._43 = -p33;
	const D3DVIEWPORT9 vp{0, 0, w, h, 0.0f, 1.0f};
	const float white[] = {1, 1, 1, 0.4f};
	for (UINT quality = 1; quality <= 2 && srv && rtv && stats && deferred; ++quality) {
		std::vector<Rgba8> ref, actual;
		ctx->ClearState();
		ctx->ClearRenderTargetView(rtv, white);
		pass.Apply(ctx, rtv, nullptr, srv, vp, w, h, proj, 1, quality);
		Check(ReadbackTex2D(dev, ctx, color, w, h, ref), "HBAO reference");
		int darkest = 255;
		for (const auto &px : ref) darkest = (std::min)(darkest, int(px.r));
		Check(darkest < 245 && !ref.empty() && ref[0].r >= 249,
		      "HBAO q%u contact shadow and unobscured sky (min=%d sky=%d)", quality, darkest, ref.empty() ? -1 : ref[0].r);
		for (int replay = 0; replay <= 1; ++replay) {
			ctx->ClearRenderTargetView(rtv, white);
			ctx->Begin(stats);
			bool used = false, abort = false;
			pass.Apply(replay ? deferred : ctx, rtv, nullptr, srv, vp, w, h, proj, 1, quality,
			           replay != 0, &used, &abort);
			if (replay) {
				ID3D11CommandList *cl = nullptr;
				deferred->FinishCommandList(FALSE, &cl);
				Check(used && !abort && cl, "HBAO q%u replay recorded", quality);
				uint32_t maps = 0;
				pass.UpdateReplayClCbs(ctx, 1.0f, true, &maps);
				Check(maps == 0, "NV13 q%u reuploaded unchanged constants %u times", quality, maps);
				if (cl) { ctx->ExecuteCommandList(cl, FALSE); cl->Release(); }
			}
			ctx->End(stats);
			Check(ReadbackTex2D(dev, ctx, color, w, h, actual), "HBAO output");
			D3D11_QUERY_DATA_PIPELINE_STATISTICS result{};
			const HRESULT resultHr = ctx->GetData(stats, &result, sizeof(result), 0);
			Check(resultHr == S_OK &&
			      result.IAPrimitives >= (quality == 1 ? 3u : 5u) &&
			      result.IAPrimitives <= (quality == 1 ? 4u : 7u),
			      "HBAO q%u replay=%d redundant passes, got %llu", quality, replay, result.IAPrimitives);
			bool ok = !actual.empty() && actual.size() == ref.size();
			for (size_t i = 0; ok && i < actual.size(); ++i)
				ok = NearCol(actual[i], ref[i].r, ref[i].g, ref[i].b, 1) && actual[i].a == 102;
			Check(ok, "HBAO q%u replay=%d RGB within one UNORM step and alpha intact", quality, replay);
		}
	}
	ctx->ClearState();
	ID3D11Texture2D *msColor = nullptr, *msDepth = nullptr;
	ID3D11RenderTargetView *msRtv = nullptr;
	ID3D11DepthStencilView *msDsv = nullptr;
	ID3D11ShaderResourceView *msSrv = nullptr;
	td.SampleDesc.Count = 4;
	dev->CreateTexture2D(&td, nullptr, &msColor);
	if (msColor) dev->CreateRenderTargetView(msColor, nullptr, &msRtv);
	td.Format = DXGI_FORMAT_R32_TYPELESS;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL;
	dev->CreateTexture2D(&td, nullptr, &msDepth);
	if (msDepth) {
		D3D11_DEPTH_STENCIL_VIEW_DESC ds{};
		ds.Format = DXGI_FORMAT_D32_FLOAT;
		ds.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
		dev->CreateDepthStencilView(msDepth, &ds, &msDsv);
		D3D11_SHADER_RESOURCE_VIEW_DESC view{};
		view.Format = DXGI_FORMAT_R32_FLOAT;
		view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		dev->CreateShaderResourceView(msDepth, &view, &msSrv);
	}
	Check(msRtv && msDsv && msSrv, "HBAO MSAA4x resources");
	if (msRtv && msDsv && msSrv && color) {
		ctx->ClearDepthStencilView(msDsv, D3D11_CLEAR_DEPTH, 0.025f, 0);
		std::vector<Rgba8> ref, actual;
		for (int i = 0; i < 2; ++i) {
			ctx->ClearRenderTargetView(msRtv, white);
			pass.Apply(ctx, msRtv, msDsv, msSrv, vp, w, h, proj, 1, 2);
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
			ctx->ResolveSubresource(color, 0, msColor, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
			Check(ReadbackTex2D(dev, ctx, color, w, h, i ? actual : ref), "HBAO MSAA readback");
		}
		bool ok = !actual.empty() && actual.size() == ref.size();
		for (size_t i = 0; ok && i < actual.size(); ++i)
			ok = NearCol(actual[i], ref[i].r, ref[i].g, ref[i].b, 1) && actual[i].a == 102;
		Check(ok, "HBAO high MSAA4x blend and alpha");
	}
	ctx->ClearState();
	if (msSrv) msSrv->Release();
	if (msDsv) msDsv->Release();
	if (msDepth) msDepth->Release();
	if (msRtv) msRtv->Release();
	if (msColor) msColor->Release();
	pass.Shutdown();
	if (deferred) deferred->Release();
	if (stats) stats->Release();
	if (rtv) rtv->Release();
	if (color) color->Release();
	if (srv) srv->Release();
	if (depth) depth->Release();
}

// Suite I: Real WARP pixel-readback proof that BOTH VsRetainedMergedOpaque and VsRetainedRigid
// preserve vCol.a * mCol.a in lit + prelit mode (replacing brittle HLSL text greps in retained_pass_select.cpp).
void TestSuiteI_MergedOpaqueVertexAlpha(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                        const mc::gfx::RetainedShaders &rsh)
{
	constexpr uint32_t W = 16u, H = 16u;
	D3D11_TEXTURE2D_DESC td{};
	td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rtTex)), "SuiteI: Create RT");
	Check(SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)), "SuiteI: Create RTV");

	// 1x1 white Texture2DArray (slice 0) for PsRetainedArrayMergedOpaque.
	const uint32_t whitePx = 0xFFFFFFFFu;
	D3D11_TEXTURE2D_DESC atd{};
	atd.Width = 1; atd.Height = 1; atd.MipLevels = 1; atd.ArraySize = 1;
	atd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; atd.SampleDesc.Count = 1;
	atd.Usage = D3D11_USAGE_IMMUTABLE; atd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA asd{ &whitePx, 4u, 0u };
	ID3D11Texture2D *arrTex = nullptr;
	ID3D11ShaderResourceView *arrSrv = nullptr;
	dev->CreateTexture2D(&atd, &asd, &arrTex);
	if (arrTex) {
		D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
		sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
		sd.Texture2DArray.MipLevels = 1;
		sd.Texture2DArray.ArraySize = 1;
		dev->CreateShaderResourceView(arrTex, &sd, &arrSrv);
	}

	D3D11_SAMPLER_DESC smpd{};
	smpd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	smpd.AddressU = smpd.AddressV = smpd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	ID3D11SamplerState *smp = nullptr;
	dev->CreateSamplerState(&smpd, &smp);

	// Quad at z=10m with dayCol.a = 128 (0x80) and RGB=(200,100,50).
	const uint32_t normNegZ = (static_cast<uint32_t>(-511) & 0x3FFu) << 20u;
	const uint32_t dayCol   = 0x803264C8u; // RGBA = (200, 100, 50, 128)
	const RigidVert verts[4] = {
		{ -50.0f,  50.0f, 10.0f, normNegZ, dayCol, dayCol, 0.0f, 0.0f },
		{  50.0f,  50.0f, 10.0f, normNegZ, dayCol, dayCol, 1.0f, 0.0f },
		{ -50.0f, -50.0f, 10.0f, normNegZ, dayCol, dayCol, 0.0f, 1.0f },
		{  50.0f, -50.0f, 10.0f, normNegZ, dayCol, dayCol, 1.0f, 1.0f },
	};
	const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const uint32_t mergedRefs[6][2] = { {0,0}, {1,0}, {2,0}, {2,0}, {1,0}, {3,0} };
	const uint32_t drawId0 = 0u;

	// Raw ByteAddressBuffer for g_megaVbRaw (t4) AND regular VB for VsRetainedRigid.
	D3D11_BUFFER_DESC rawBd{};
	rawBd.ByteWidth = sizeof(verts); rawBd.Usage = D3D11_USAGE_IMMUTABLE;
	rawBd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	rawBd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
	D3D11_SUBRESOURCE_DATA vsd{ verts, 0, 0 };
	ID3D11Buffer *megaVbRaw = nullptr; dev->CreateBuffer(&rawBd, &vsd, &megaVbRaw);
	ID3D11ShaderResourceView *megaVbSrv = nullptr;
	if (megaVbRaw) {
		D3D11_SHADER_RESOURCE_VIEW_DESC rsd{};
		rsd.Format = DXGI_FORMAT_R32_TYPELESS;
		rsd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
		rsd.BufferEx.NumElements = sizeof(verts) / 4u;
		rsd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
		dev->CreateShaderResourceView(megaVbRaw, &rsd, &megaVbSrv);
	}

	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = sizeof(verts); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	ID3D11Buffer *rigidVb = nullptr; dev->CreateBuffer(&bd, &vsd, &rigidVb);
	bd.ByteWidth = sizeof(idx); bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
	D3D11_SUBRESOURCE_DATA isd{ idx, 0, 0 };
	ID3D11Buffer *rigidIb = nullptr; dev->CreateBuffer(&bd, &isd, &rigidIb);
	bd.ByteWidth = sizeof(drawId0); bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	D3D11_SUBRESOURCE_DATA idsd{ &drawId0, 0, 0 };
	ID3D11Buffer *idVb = nullptr; dev->CreateBuffer(&bd, &idsd, &idVb);
	bd.ByteWidth = sizeof(mergedRefs); bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	D3D11_SUBRESOURCE_DATA msd{ mergedRefs, 0, 0 };
	ID3D11Buffer *mergedVb = nullptr; dev->CreateBuffer(&bd, &msd, &mergedVb);

	D3D11_BUFFER_DESC cbd{ sizeof(TestRetFrameCB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	ID3D11Buffer *cbFrame = nullptr; dev->CreateBuffer(&cbd, nullptr, &cbFrame);

	D3D11_BUFFER_DESC sbd{};
	sbd.ByteWidth = sizeof(TestGpuDrawItem); sbd.Usage = D3D11_USAGE_DEFAULT;
	sbd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	sbd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	sbd.StructureByteStride = sizeof(TestGpuDrawItem);
	ID3D11Buffer *drawBuf = nullptr; dev->CreateBuffer(&sbd, nullptr, &drawBuf);
	D3D11_SHADER_RESOURCE_VIEW_DESC dsrvd{};
	dsrvd.Format = DXGI_FORMAT_UNKNOWN; dsrvd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; dsrvd.Buffer.NumElements = 1u;
	ID3D11ShaderResourceView *drawSrv = nullptr; dev->CreateShaderResourceView(drawBuf, &dsrvd, &drawSrv);

	D3D11_RASTERIZER_DESC rsD{}; rsD.FillMode = D3D11_FILL_SOLID; rsD.CullMode = D3D11_CULL_NONE;
	ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rsD, &rs);

	TestRetFrameCB fcb{};
	fcb.mViewProj = MakePerspRevZ(0.5f, 500.0f);
	fcb.mView._11 = fcb.mView._22 = fcb.mView._33 = fcb.mView._44 = 1.0f;
	fcb.ambientColor[0] = 0.2f; fcb.ambientColor[1] = 0.2f; fcb.ambientColor[2] = 0.2f; fcb.ambientColor[3] = 1.0f;
	fcb.motionParams[1] = 1.0f; fcb.motionParams[2] = 1.0f; fcb.motionParams[3] = 1.0f;
	ctx->UpdateSubresource(cbFrame, 0, nullptr, &fcb, 0, 0);

	auto renderAndReadAlpha = [&](bool mergedOpaque, uint32_t flags, uint32_t matColor) -> uint8_t {
		TestGpuDrawItem item{};
		item.worldRow0[0] = 1.0f; item.worldRow1[1] = 1.0f; item.worldRow2[2] = 1.0f;
		item.texSlice = 0u;
		item.matColor = matColor;
		item.flags    = flags;
		ctx->UpdateSubresource(drawBuf, 0, nullptr, &item, 0, 0);

		const float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
		ctx->ClearState();
		ctx->ClearRenderTargetView(rtv, clear);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(rs);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetConstantBuffers(0, 1, &cbFrame);
		ctx->PSSetConstantBuffers(0, 1, &cbFrame);
		if (mergedOpaque) {
			ctx->IASetInputLayout(rsh.ilMerged);
			UINT str = 8u, off = 0u;
			ctx->IASetVertexBuffers(0, 1, &mergedVb, &str, &off);
			ctx->VSSetShader(rsh.vsMergedOpaque, nullptr, 0);
			ctx->PSSetShader(rsh.psArrayMergedOpaque, nullptr, 0);
			ctx->VSSetShaderResources(0, 1, &drawSrv);
			ctx->VSSetShaderResources(4, 1, &megaVbSrv);
			ctx->PSSetShaderResources(2, 1, &arrSrv);
			ctx->PSSetSamplers(0, 1, &smp);
			ctx->Draw(6, 0);
		} else {
			ctx->IASetInputLayout(rsh.ilRigid);
			ID3D11Buffer *vbs[2] = { rigidVb, idVb };
			UINT strs[2] = { sizeof(RigidVert), sizeof(uint32_t) };
			UINT offs[2] = { 0u, 0u };
			ctx->IASetVertexBuffers(0, 2, vbs, strs, offs);
			ctx->IASetIndexBuffer(rigidIb, DXGI_FORMAT_R16_UINT, 0);
			ctx->VSSetShader(rsh.vsRigid, nullptr, 0);
			ctx->PSSetShader(rsh.psSingle, nullptr, 0);
			ctx->VSSetShaderResources(0, 1, &drawSrv);
			ctx->DrawIndexedInstanced(6, 1, 0, 0, 0);
		}
		std::vector<Rgba8> px;
		Check(ReadbackTex2D(dev, ctx, rtTex, W, H, px) && !px.empty(), "SuiteI: ReadbackTex2D failed");
		return px.empty() ? 0u : px[8u * W + 8u].a;
	};

	// lit + prelit (flags = 4 | 32): vCol.a=128 * mCol.a=192 -> expected ~96
	const uint8_t mergedLitPrelitA = renderAndReadAlpha(true,  4u | 32u, 0xC0FFFFFFu);
	const uint8_t rigidLitPrelitA  = renderAndReadAlpha(false, 4u | 32u, 0xC0FFFFFFu);
	Check(abs(static_cast<int>(mergedLitPrelitA) - 96) <= 2,
	      "SuiteI: VsRetainedMergedOpaque lit+prelit must preserve vCol.a*mCol.a (~96, got %u)", mergedLitPrelitA);
	Check(abs(static_cast<int>(rigidLitPrelitA) - 96) <= 2,
	      "SuiteI: VsRetainedRigid lit+prelit must preserve vCol.a*mCol.a (~96, got %u)", rigidLitPrelitA);

	// lit WITHOUT prelit (flags = 4): vCol defaults to 1.0 -> expected mCol.a = 192
	const uint8_t mergedLitNoPrelitA = renderAndReadAlpha(true,  4u, 0xC0FFFFFFu);
	const uint8_t rigidLitNoPrelitA  = renderAndReadAlpha(false, 4u, 0xC0FFFFFFu);
	Check(abs(static_cast<int>(mergedLitNoPrelitA) - 192) <= 2,
	      "SuiteI: VsRetainedMergedOpaque lit without prelit must use mCol.a (~192, got %u)", mergedLitNoPrelitA);
	Check(abs(static_cast<int>(rigidLitNoPrelitA) - 192) <= 2,
	      "SuiteI: VsRetainedRigid lit without prelit must use mCol.a (~192, got %u)", rigidLitNoPrelitA);

	ctx->ClearState();
	auto rel = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
	rel(rs); rel(drawSrv); rel(drawBuf); rel(cbFrame);
	rel(mergedVb); rel(idVb); rel(rigidIb); rel(rigidVb);
	rel(megaVbSrv); rel(megaVbRaw); rel(smp); rel(arrSrv); rel(arrTex);
	rel(rtv); rel(rtTex);
}

} // namespace

int main()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	const D3D_FEATURE_LEVEL reqFl = D3D_FEATURE_LEVEL_11_0;
	D3D_FEATURE_LEVEL gotFl = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                                     &reqFl, 1, D3D11_SDK_VERSION, &dev, &gotFl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "Create D3D11 WARP device (hr=0x%08X)", static_cast<unsigned>(hr));
	if (!dev) return 1;

	mc::gfx::FfpShaders ffpSh{};
	mc::gfx::RetainedShaders retSh{};
	Check(ffpSh.Init(dev), "FfpShaders::Init(WARP)");
	Check(InitRetainedTestShaders(dev, retSh), "InitRetainedTestShaders(WARP)");

	if (g_fails == 0) {
		TestSuiteA_SelectFastFfpPs(ffpSh);
		TestSuiteBC_RetainedPrelightFogAndMsaa(dev, ctx, retSh);
		TestSuiteDE_RadarStencilAndGamma(dev, ctx, ffpSh);
		TestSuiteF_PerspectiveTableWFog(dev, ctx, ffpSh);
		TestSuiteG_SkinnedPointLights(dev, ctx, retSh);
		Check(CheckNv13DriverConstants(), "NV13 driver constants");
		TestSuiteH_AmbientOcclusion(dev, ctx);
		TestSuiteI_MergedOpaqueVertexAlpha(dev, ctx, retSh);
	}

	if (retSh.ilMerged) retSh.ilMerged->Release();
	if (retSh.psArrayMergedOpaque) retSh.psArrayMergedOpaque->Release();
	if (retSh.vsMergedOpaque) retSh.vsMergedOpaque->Release();
	if (retSh.ilSkinned) retSh.ilSkinned->Release();
	if (retSh.vsSkinned) retSh.vsSkinned->Release();
	if (retSh.ilRigid) retSh.ilRigid->Release();
	if (retSh.psSingleMsaa) retSh.psSingleMsaa->Release();
	if (retSh.psSingle) retSh.psSingle->Release();
	if (retSh.vsRigid) retSh.vsRigid->Release();
	ffpSh.Shutdown();
	ctx->Release();
	dev->Release();

	if (g_fails != 0) {
		fprintf(stderr, "gpu_regressions: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("gpu_regressions: PASS (FfpDispatch + Prelight Day/Night + Fog 30/100/160m + MSAA4x Cutout + Radar Stencil + Gamma LUT + Persp W-Fog + Skinned PointLights + HBAO)\n");
	return 0;
}
