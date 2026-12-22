// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// A distant wall with a fine single-level texture has to keep its look while it moves by parts of a pixel.
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "core/config.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_resources.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace mc::gfx;

namespace {

constexpr uint32_t kRt = 128u, kTex = 256u;
struct Vert { float x, y, z, u, v; };

struct Scene {
	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr;
	ID3D11Texture2D *rt = nullptr, *ds = nullptr, *cpu = nullptr, *src = nullptr;
	ID3D11RenderTargetView *rtv = nullptr; ID3D11DepthStencilView *dsv = nullptr; ID3D11ShaderResourceView *srv = nullptr;
	std::unique_ptr<D3D11Executor> exec = std::make_unique<D3D11Executor>();
	std::unique_ptr<FrameCmdBuffer> cmd = std::make_unique<FrameCmdBuffer>();
	D11Texture9 *tex = nullptr; D11VertexDecl9 *decl = nullptr;
	uint32_t seq = 0;

	// Returns the green channel of the middle row.
	std::vector<int> Draw(float shiftPx, bool world, bool replay, bool alphaTest = false)
	{
		cmd->Reset(++seq);
		auto rs = [&](D3DRENDERSTATETYPE s, uint32_t v) { cmd->Emit(CmdOp::SetRS, CmdSetU32{ uint32_t(s), v }); };
		cmd->Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, dsv, nullptr, nullptr, kRt, kRt });
		cmd->Emit(CmdOp::SetViewport, CmdSetViewport{ D3DVIEWPORT9{ 0, 0, kRt, kRt, 0, 1 } });
		cmd->Emit(CmdOp::Clear, CmdClear{ rtv, dsv, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0, 0, {} });
		for (auto s : { D3DRS_ALPHABLENDENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE, D3DRS_LIGHTING }) rs(s, 0);
		rs(D3DRS_ALPHATESTENABLE, alphaTest); rs(D3DRS_ALPHAFUNC, D3DCMP_GREATER); rs(D3DRS_ALPHAREF, 2);
		rs(D3DRS_ZENABLE, world); rs(D3DRS_ZWRITEENABLE, world); rs(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		rs(D3DRS_CULLMODE, D3DCULL_NONE); rs(D3DRS_COLORWRITEENABLE, 15);
		for (auto kv : { std::pair{ D3DSAMP_ADDRESSU, 1u }, { D3DSAMP_ADDRESSV, 1u }, { D3DSAMP_MINFILTER, 2u }, { D3DSAMP_MAGFILTER, 2u }, { D3DSAMP_MIPFILTER, 0u } })
			cmd->Emit(CmdOp::SetSampler, CmdSetStageU32{ 0, uint32_t(kv.first), kv.second });
		const D3DMATRIX id{ { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } } };
		for (auto t : { D3DTS_VIEW, D3DTS_PROJECTION, D3DTS_WORLD }) cmd->Emit(CmdOp::SetTransform, CmdSetTransform{ uint32_t(t), id });
		cmd->Emit(CmdOp::SetVDecl, CmdSetVDecl{ decl }); cmd->Emit(CmdOp::SetVS, CmdSetVS{ nullptr }); cmd->Emit(CmdOp::SetPS, CmdSetPS{ nullptr });
		CmdSetTexture st{ 0, srv, src, 0 };
		st.mipFlags = tex->MipFlags(); st.mipRev = tex->ContentRevision(); st.mipOwner = tex->WantsWorldMips() ? tex : nullptr;
		cmd->Emit(CmdOp::SetTexture, st);
		const float du = shiftPx * 4.0f / kTex, n = kRt * 4.0f / kTex; // 4 texels per pixel
		const Vert v[4] = { { -1, 1, 0.5f, du, 0 }, { 1, 1, 0.5f, du + n, 0 }, { -1, -1, 0.5f, du, n }, { 1, -1, 0.5f, du + n, n } };
		cmd->Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLESTRIP, 2, cmd->AllocArena(v, sizeof(v)), sizeof(v), sizeof(Vert) });
		exec->Execute(*cmd, false, nullptr, rtv);
		if (replay) exec->Execute(*cmd, true, nullptr, rtv);
		ctx->CopyResource(cpu, rt);
		std::vector<int> row(kRt);
		D3D11_MAPPED_SUBRESOURCE m{};
		if (SUCCEEDED(ctx->Map(cpu, 0, D3D11_MAP_READ, 0, &m))) {
			for (uint32_t x = 0; x < kRt; ++x) row[x] = static_cast<const uint8_t *>(m.pData)[kRt / 2 * m.RowPitch + x * 4 + 1];
			ctx->Unmap(cpu, 0);
		}
		return row;
	}

	// Lines may move, but four of them always carry the same light: how much 16 px of wall change while it slides.
	double Shimmer(bool world, bool replay, double *mean = nullptr)
	{
		constexpr uint32_t kWin = 16u;
		int lo[kRt / kWin], hi[kRt / kWin]; double avg = 0.0, sum = 0.0;
		for (uint32_t w = 0; w < kRt / kWin; ++w) { lo[w] = INT_MAX; hi[w] = 0; }
		for (int i = 0; i < 20; ++i) {
			const std::vector<int> row = Draw(i * 0.1f, world, replay);
			for (uint32_t w = 0; w < kRt / kWin; ++w) {
				int light = 0;
				for (uint32_t x = 0; x < kWin; ++x) light += row[w * kWin + x];
				lo[w] = (std::min)(lo[w], light); hi[w] = (std::max)(hi[w], light); avg += light;
			}
		}
		for (uint32_t w = 0; w < kRt / kWin; ++w) sum += hi[w] - lo[w];
		if (mean) *mean = avg / (20.0 * kRt);
		return sum / kRt;
	}
};

} // namespace

int main()
{
	Scene s;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &s.dev, nullptr, &s.ctx))) {
		puts("world_mips: SKIPPED (no hardware device)"); return 0;
	}
	std::vector<uint32_t> px(kTex * kTex);
	for (uint32_t y = 0; y < kTex; ++y) for (uint32_t x = 0; x < kTex; ++x) px[y * kTex + x] = (x % 16u < 2u) ? 0xFFFFFFFFu : 0xFF202020u;
	const D3D11_SUBRESOURCE_DATA init{ px.data(), kTex * 4u, 0u };
	const CD3D11_TEXTURE2D_DESC sd(DXGI_FORMAT_B8G8R8A8_UNORM, kTex, kTex, 1, 1), rd(DXGI_FORMAT_B8G8R8A8_UNORM, kRt, kRt, 1, 1, D3D11_BIND_RENDER_TARGET),
		dd(DXGI_FORMAT_D24_UNORM_S8_UINT, kRt, kRt, 1, 1, D3D11_BIND_DEPTH_STENCIL), cd(DXGI_FORMAT_B8G8R8A8_UNORM, kRt, kRt, 1, 1, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
	s.dev->CreateTexture2D(&sd, &init, &s.src); s.dev->CreateShaderResourceView(s.src, nullptr, &s.srv);
	s.dev->CreateTexture2D(&rd, nullptr, &s.rt); s.dev->CreateRenderTargetView(s.rt, nullptr, &s.rtv);
	s.dev->CreateTexture2D(&dd, nullptr, &s.ds); s.dev->CreateDepthStencilView(s.ds, nullptr, &s.dsv);
	s.dev->CreateTexture2D(&cd, nullptr, &s.cpu);
	const D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 }, { 0, 12, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 }, D3DDECL_END() };
	s.decl = new D11VertexDecl9(nullptr, el, 0);
	s.src->AddRef(); s.srv->AddRef();
	s.tex = new D11Texture9(nullptr, s.src, s.srv, kTex, kTex, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, false);
	if (!s.exec->Init(s.dev, s.ctx)) { puts("world_mips: SKIPPED (executor)"); return 0; }

	int failures = 0;
	const auto check = [&](bool ok, const char *what) { if (!ok) { printf("FAIL %s\n", what); ++failures; } };
	check(D11Texture9::IsColorWorldMipFormat(D3DFMT_DXT1) && D11Texture9::IsColorWorldMipFormat(D3DFMT_X8R8G8B8), "color formats accepted");
	check(!D11Texture9::IsColorWorldMipFormat(D3DFMT_V8U8) && !D11Texture9::IsColorWorldMipFormat(D3DFMT_A16B16G16R16F) &&
	      !D11Texture9::IsColorWorldMipFormat(D3DFMT_L8) && !D11Texture9::IsColorWorldMipFormat(D3DFMT_A8), "non-color formats rejected");
	if (!s.exec->CanBuildWorldMips()) {
		mc::g_cfg.worldMips = true;
		s.Draw(0.0f, true, false);
		Sleep(150);
		s.Draw(0.0f, true, false);
		check(!s.tex->m_worldMips.srv && D11Texture9::s_worldMipBytes.load() == 0u, "compact/virtual GPU must not build world mips");
		s.exec->Shutdown();
		printf("world_mips: %s (compact/virtual GPU, %d)\n", failures ? "FAILED" : "PASSED", failures);
		return failures != 0;
	}
	double bareMean = 0.0, mipMean = 0.0;
	mc::g_cfg.worldMips = false;
	const double bare = s.Shimmer(true, false, &bareMean), flat = s.Shimmer(false, false);
	check(!s.tex->m_worldMips.srv, "built while switched off");
	mc::g_cfg.worldMips = true;
	s.Shimmer(false, false);
	check(!s.tex->m_worldMips.srv, "built for a 2D draw");
	s.Draw(0.0f, true, false);
	check(!s.tex->m_worldMips.srv, "built before the content settled");
	Sleep(150);
	s.Draw(0.0f, true, false);
	check(s.tex->m_worldMips.srv != nullptr, "not built for the wall");
	check(D11Texture9::s_worldMipBytes.load() == s.tex->WorldMipBytes(), "byte count");
	const double mip = s.Shimmer(true, false, &mipMean), replayed = s.Shimmer(true, true), flatAfter = s.Shimmer(false, false);
	printf("shimmer: bare %.2f, mips %.2f, replayed %.2f; 2D %.2f -> %.2f; brightness %.1f -> %.1f\n", bare, mip, replayed, flat, flatAfter, bareMean, mipMean);
	check(bare > 5.0, "scene does not shimmer without mips");
	check(mip < bare * 0.25 && replayed < bare * 0.25, "still shimmers");
	check(fabs(flat - flatAfter) < 0.01, "2D draw changed");
	check(fabs(bareMean - mipMean) < 6.0, "brightness changed");
	s.tex->BumpContentRev();
	s.Draw(0.0f, true, false);
	check(!s.tex->m_worldMips.srv, "stale copy kept after new content");
	Sleep(150);
	s.Draw(0.0f, true, false);
	check(s.tex->m_worldMips.srv != nullptr, "not rebuilt for new content");
	s.tex->DropWorldMips(true);
	check(D11Texture9::s_worldMipBytes.load() == 0u, "bytes left after release");
	s.exec->Shutdown();
	printf("world_mips: %s (%d)\n", failures ? "FAILED" : "PASSED", failures);
	return failures != 0;
}
