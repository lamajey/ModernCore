// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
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
#include "core/telemetry.h"
#include "gfx/retained_gpu.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>

namespace {
using Microsoft::WRL::ComPtr;
using namespace mc::gfx;
using Renderer = RetainedGpuRenderer;
constexpr UINT kWidth = 256u;
constexpr UINT kHeight = 128u;

template<class Tag, auto Member> struct Access {
	Access() { Tag::value = Member; }
	static Access instance;
};
template<class Tag, auto Member> Access<Tag, Member> Access<Tag, Member>::instance{};
template<class Buffer> struct CsCbSize {
	friend UINT ConstantBufferSize() { return sizeof(Buffer); }
};
UINT ConstantBufferSize();
template struct CsCbSize<Renderer::RetainedCsCB>;
struct Dev { inline static ID3D11Device *Renderer::*value{}; };
struct Ctx { inline static ID3D11DeviceContext *Renderer::*value{}; };
struct Cb { inline static ID3D11Buffer *Renderer::*value{}; };
struct Shaders { inline static RetainedShaders Renderer::*value{}; };
struct Pyramid { inline static ID3D11Texture2D *Renderer::*value{}; };
struct FullPyramid { inline static ID3D11ShaderResourceView *Renderer::*value{}; };
struct Valid { inline static bool Renderer::*value{}; };
struct IsReplay { inline static bool Renderer::*value{}; };
struct CullStage { inline static ID3D11Buffer *(Renderer::*value)[2]{}; };
struct CullGroups { inline static uint32_t (Renderer::*value)[2]{}; };
struct CullPending { inline static bool Renderer::*value{}; };
struct CullSb { inline static bool Renderer::*value{}; };
struct CullSubmitted { inline static uint32_t Renderer::*value{}; };
struct CullPct { inline static float Renderer::*value{}; };
struct CullSamples { inline static uint32_t Renderer::*value{}; };
struct SkipRemaining { inline static uint32_t Renderer::*value{}; };
struct ProbePending { inline static bool Renderer::*value{}; };
struct FrameCounter { inline static uint32_t Renderer::*value{}; };
struct SkipLatched { inline static uint32_t Renderer::*value{}; };
struct RtMsaa { inline static bool Renderer::*value{}; };
struct LastProbeDr { inline static uint32_t Renderer::*value{}; };
struct Poll { inline static void (Renderer::*value)(){}; };
struct ShouldBuild { inline static bool (Renderer::*value)(uint32_t, bool &){}; };
struct Build {
	inline static void (Renderer::*value)(ID3D11ShaderResourceView *, uint32_t, uint32_t, const RetainedFrameEnv &){};
};
template struct Access<Dev, &Renderer::m_dev>;
template struct Access<Ctx, &Renderer::m_ctx>;
template struct Access<Cb, &Renderer::m_csCb>;
template struct Access<Shaders, &Renderer::m_shaders>;
template struct Access<Pyramid, &Renderer::m_hiZTex>;
template struct Access<FullPyramid, &Renderer::m_hiZFullSrv>;
template struct Access<Valid, &Renderer::m_hiZValid>;
template struct Access<IsReplay, &Renderer::m_curIsReplay>;
template struct Access<Build, &Renderer::BuildHiZ>;
template struct Access<CullStage, &Renderer::m_cullStage>;
template struct Access<CullGroups, &Renderer::m_cullGroups>;
template struct Access<CullPending, &Renderer::m_cullPending>;
template struct Access<CullSb, &Renderer::m_cullUsedSbStats>;
template struct Access<CullSubmitted, &Renderer::m_cullSubmitted>;
template struct Access<CullPct, &Renderer::m_hiZCullEmaPct>;
template struct Access<CullSamples, &Renderer::m_hiZCullSamples>;
template struct Access<SkipRemaining, &Renderer::m_hiZSkipRem>;
template struct Access<ProbePending, &Renderer::m_hiZProbePending>;
template struct Access<FrameCounter, &Renderer::m_hiZFrameCounter>;
template struct Access<SkipLatched, &Renderer::m_hiZSkipLatchedFrame>;
template struct Access<RtMsaa, &Renderer::m_rtIsMsaa>;
template struct Access<LastProbeDr, &Renderer::m_hiZLastProbeDr>;
template struct Access<Poll, &Renderer::PollHiZCullStats>;
template struct Access<ShouldBuild, &Renderer::ShouldRunTwoPhaseHiZ>;

bool VerifyAdaptiveHiZ(ID3D11Device *dev, Renderer &renderer, uint32_t rejectedByHiZ)
{
	constexpr D3D11_BUFFER_DESC desc{16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
	// Slot 0 = phase 0 (frustum only), slot 1 = phase 1 (frustum + Hi-Z). The occlusion
	// percentage is measured against the phase-0 count, never against submitted draws.
	const uint32_t inFrustum = 60u;
	const uint32_t counts[2][4] = {{inFrustum, 1, 1, 0}, {40, 1, 1, rejectedByHiZ}};
	for (size_t pass = 0; pass < 2; ++pass) {
		auto &stage = (renderer.*CullStage::value)[pass];
		if (stage) { stage->Release(); stage = nullptr; }
		const D3D11_SUBRESOURCE_DATA data{counts[pass], 0, 0};
		if (FAILED(dev->CreateBuffer(&desc, &data, &stage))) return false;
		auto *ctx = renderer.*Ctx::value;
		D3D11_MAPPED_SUBRESOURCE ready{};
		if (FAILED(ctx->Map(stage, 0, D3D11_MAP_READ, 0, &ready))) return false;
		ctx->Unmap(stage, 0);
		(renderer.*CullGroups::value)[pass] = 1;
	}
	renderer.*CullPending::value = true;
	renderer.*CullSb::value = true;
	renderer.*CullSubmitted::value = 1000;
	renderer.*CullSamples::value = 0;
	renderer.*SkipRemaining::value = 0;
	(renderer.*Poll::value)();
	bool snap = false;
	const bool shouldBuild = (renderer.*ShouldBuild::value)(1000, snap);
	mc::TelemetrySnapshot stats{};
	mc::TelemetryRead(stats);
	const uint32_t rejectedClamped = (rejectedByHiZ < inFrustum) ? rejectedByHiZ : inFrustum;
	const float expected = 100.0f * static_cast<float>(rejectedClamped) / static_cast<float>(inFrustum);
	const float actual = renderer.*CullPct::value;
	return !(renderer.*CullPending::value) && actual >= expected - 0.01f && actual <= expected + 0.01f &&
	       shouldBuild == (rejectedByHiZ != 0u) && stats.hiZCullPct > 89.9f && stats.hiZCullPct < 90.1f;
}

bool VerifyAdaptiveProbe(ID3D11Device *dev, Renderer &renderer)
{
	if (!VerifyAdaptiveHiZ(dev, renderer, 0u)) return false;
	renderer.*SkipRemaining::value = 1u;
	bool snap = false;
	if ((renderer.*ShouldBuild::value)(1000, snap) || snap) return false;
	renderer.*CullPending::value = true;
	if ((renderer.*ShouldBuild::value)(1000, snap) || snap) return false;
	renderer.*CullPending::value = false;
	if (!(renderer.*ShouldBuild::value)(1000, snap) || !snap) return false;
	snap = false;
	if (!(renderer.*ShouldBuild::value)(1000, snap) || !snap) return false;
	renderer.*ProbePending::value = false;
	renderer.*CullPending::value = true;
	snap = false;
	if ((renderer.*ShouldBuild::value)(1000, snap) || snap || renderer.*SkipRemaining::value != 0u) return false;
	return VerifyAdaptiveHiZ(dev, renderer, 0u);
}

bool VerifySamples(ID3D11Device *dev, ID3D11DeviceContext *ctx, Renderer &renderer, UINT samples)
{
	D3D11_TEXTURE2D_DESC desc{ kWidth, kHeight, 1, 1, DXGI_FORMAT_R32_TYPELESS, {samples, 0},
		D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	ComPtr<ID3D11Texture2D> depth;
	ComPtr<ID3D11RenderTargetView> rtv;
	ComPtr<ID3D11ShaderResourceView> srv;
	D3D11_RENDER_TARGET_VIEW_DESC rd{ DXGI_FORMAT_R32_FLOAT, samples > 1 ?
		D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D, {} };
	D3D11_SHADER_RESOURCE_VIEW_DESC sd{ DXGI_FORMAT_R32_FLOAT, samples > 1 ?
		D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D, {} };
	if (samples == 1) sd.Texture2D.MipLevels = 1;
	if (FAILED(dev->CreateTexture2D(&desc, nullptr, &depth)) ||
	    FAILED(dev->CreateRenderTargetView(depth.Get(), &rd, &rtv)) ||
	    FAILED(dev->CreateShaderResourceView(depth.Get(), &sd, &srv))) return false;

	const float full[] = {0.75f, 0.75f, 0.75f, 0.75f};
	ctx->ClearRenderTargetView(rtv.Get(), full);
	ID3D11RenderTargetView *target = rtv.Get();
	ctx->OMSetRenderTargets(1, &target, nullptr);
	ctx->OMSetBlendState(nullptr, nullptr, 1u << (samples - 1u));
	const D3D11_RECT left{0, 0, kWidth / 2, kHeight};
	ctx->RSSetScissorRects(1, &left);
	ctx->Draw(3, 0);
	ctx->OMSetRenderTargets(0, nullptr, nullptr);

	(renderer.*Build::value)(srv.Get(), kWidth, kHeight, RetainedFrameEnv{});
	if (!(renderer.*Valid::value)) return false;

	auto *pyramid = renderer.*Pyramid::value;
	pyramid->GetDesc(&desc);
	desc.BindFlags = 0;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> readback;
	if (FAILED(dev->CreateTexture2D(&desc, nullptr, &readback))) return false;
	ctx->CopyResource(readback.Get(), pyramid);
	bool ok = true;
	for (UINT mip = 0; mip < desc.MipLevels; ++mip) {
		D3D11_MAPPED_SUBRESOURCE map{};
		if (FAILED(ctx->Map(readback.Get(), mip, D3D11_MAP_READ, 0, &map))) return false;
		const auto *row = static_cast<const float *>(map.pData);
		const UINT width = desc.Width >> mip;
		ok = ok && row[0] == 0.0f && row[width - 1u] == 0.75f;
		if (width > 2) ok = ok && row[1] == 0.125f;
		ctx->Unmap(readback.Get(), mip);
	}
	return ok;
}
}

int main()
{
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                            D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return 2;
	auto *renderer = new Renderer;
	renderer->*Dev::value = dev.Get();
	renderer->*Ctx::value = ctx.Get();
	renderer->*IsReplay::value = true;
	const D3D11_BUFFER_DESC cb{ ConstantBufferSize(), D3D11_USAGE_DYNAMIC,
		D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
	if (FAILED(dev->CreateBuffer(&cb, nullptr, &(renderer->*Cb::value))) ||
	    !(renderer->*Shaders::value).Init(dev.Get())) return 3;

	constexpr char source[] = R"(
		float4 VS(uint id : SV_VertexID) : SV_Position {
			return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0);
		}
		float PS(float4 pos : SV_Position) : SV_Target { return pos.x < 2.0 && pos.y < 2.0 ? 0.0 : 0.125; }
	)";
	ComPtr<ID3DBlob> vsCode, psCode;
	ComPtr<ID3D11VertexShader> vs;
	ComPtr<ID3D11PixelShader> ps;
	if (FAILED(D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vsCode, nullptr)) ||
	    FAILED(D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &psCode, nullptr)) ||
	    FAILED(dev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs)) ||
	    FAILED(dev->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &ps))) return 4;
	D3D11_RASTERIZER_DESC raster{};
	raster.FillMode = D3D11_FILL_SOLID;
	raster.CullMode = D3D11_CULL_NONE;
	raster.DepthClipEnable = raster.ScissorEnable = raster.MultisampleEnable = TRUE;
	ComPtr<ID3D11RasterizerState> state;
	if (FAILED(dev->CreateRasterizerState(&raster, &state))) return 5;
	const D3D11_VIEWPORT viewport{0, 0, kWidth, kHeight, 0, 1};
	ctx->RSSetViewports(1, &viewport);
	ctx->RSSetState(state.Get());
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ctx->VSSetShader(vs.Get(), nullptr, 0);
	ctx->PSSetShader(ps.Get(), nullptr, 0);
	bool ok = true;
	for (UINT samples : {1u, 2u, 4u, 8u}) {
		if (samples == 2u && renderer->*FullPyramid::value) {
			(renderer->*FullPyramid::value)->Release();
			renderer->*FullPyramid::value = nullptr;
		}
		if (!VerifySamples(dev.Get(), ctx.Get(), *renderer, samples)) {
			std::fprintf(stderr, "Hi-Z %ux: the farthest sample must survive every mip\n", samples);
			ok = false;
		}
		ok = ok && (renderer->*FullPyramid::value);
	}
	D3D11_BUFFER_DESC unmappable = cb;
	unmappable.Usage = D3D11_USAGE_DEFAULT;
	unmappable.CPUAccessFlags = 0;
	ComPtr<ID3D11Buffer> failedUpload;
	if (FAILED(dev->CreateBuffer(&unmappable, nullptr, &failedUpload))) return 6;
	auto *savedCb = renderer->*Cb::value;
	renderer->*Cb::value = failedUpload.Get();
	D3D11_TEXTURE2D_DESC depthDesc{kWidth, kHeight, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0},
		D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
	ComPtr<ID3D11Texture2D> depth;
	ComPtr<ID3D11ShaderResourceView> depthSrv;
	if (FAILED(dev->CreateTexture2D(&depthDesc, nullptr, &depth)) ||
	    FAILED(dev->CreateShaderResourceView(depth.Get(), nullptr, &depthSrv))) return 7;
	(renderer->*Build::value)(depthSrv.Get(), kWidth, kHeight, RetainedFrameEnv{});
	if (renderer->*Valid::value) {
		std::fputs("Hi-Z: a failed constants upload must leave the pyramid invalid\n", stderr);
		ok = false;
	}
	renderer->*Cb::value = savedCb;
	if (!VerifyAdaptiveHiZ(dev.Get(), *renderer, 0u) || !VerifyAdaptiveHiZ(dev.Get(), *renderer, 50u)) {
		std::fputs("Hi-Z: adaptive policy must distinguish occlusion from frustum rejection\n", stderr);
		ok = false;
	}
	if (!VerifyAdaptiveProbe(dev.Get(), *renderer)) {
		std::fputs("Hi-Z: the adaptive probe must wait for staging and retry until sampled\n", stderr);
		ok = false;
	}
	// #160: multi-batch same-frame skip latch + MSAA higher threshold (25%/180) + unfocused skip
	{
		renderer->*RtMsaa::value = true;
		renderer->*CullPct::value = 18.0f; // <25% MSAA threshold -> must skip for 180 frames
		renderer->*CullSamples::value = 1u;
		renderer->*SkipRemaining::value = 0u;
		renderer->*ProbePending::value = false;
		renderer->*LastProbeDr::value = 600u;
		renderer->*FrameCounter::value = 10u;
		renderer->*SkipLatched::value = 0u;
		bool snap = false;
		// Batch #1 (small 120 draws) skips and latches frame 10 without shrinking LastProbeDr (600)
		if ((renderer->*ShouldBuild::value)(120u, snap) ||
		    renderer->*SkipRemaining::value != 180u || renderer->*LastProbeDr::value != 600u) {
			std::fputs("Hi-Z #160: MSAA small batch must skip 180 frames without clobbering LastProbeDr\n", stderr);
			ok = false;
		}
		// Batch #2 (large 600 draws) on the SAME Sim frame (frame 10) must stay skipped & not decrement SkipRem!
		if ((renderer->*ShouldBuild::value)(600u, snap) || renderer->*SkipRemaining::value != 180u) {
			std::fputs("Hi-Z #160: same-frame large batch must honor skip latch\n", stderr);
			ok = false;
		}
		// Unfocused window must always skip 2-phase Hi-Z
		renderer->*FrameCounter::value = 11u;
		renderer->*SkipRemaining::value = 0u;
		renderer->*CullPct::value = 60.0f;
		renderer->SetWindowFocused(false);
		if ((renderer->*ShouldBuild::value)(600u, snap)) {
			std::fputs("Hi-Z #160: unfocused window must skip 2-phase Hi-Z\n", stderr);
			ok = false;
		}
		renderer->SetWindowFocused(true);
		renderer->*RtMsaa::value = false;
	}
	ctx->ClearState();
	renderer->Shutdown();
	delete renderer;
	if (mc::TelemetryTakeHiZBuilds(false) != 1u || mc::TelemetryTakeHiZBuilds(true) != 3u) {
		std::fputs("Hi-Z: incorrect single-sample or multisample build counts\n", stderr);
		ok = false;
	}
	if (ok) std::puts("Hi-Z 1x/2x/4x/8x conservative depth PASS");
	return ok ? 0 : 1;
}
