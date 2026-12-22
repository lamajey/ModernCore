#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <vector>

#include "gfx/nv13_pass.h"

#pragma comment(lib, "d3d11.lib")

#define main ModernCoreOriginalGpuRegressions
#include "../tests/gpu_regressions.cpp"
#undef main

using Microsoft::WRL::ComPtr;

namespace {
struct DepthFixture {
	friend bool ReadLinearDepth(DepthFixture, mc::gfx::HbaoPass &, ID3D11Device *, ID3D11DeviceContext *,
	                            UINT, UINT, std::vector<Rgba8> &);
};

template<auto Pass, auto Targets, auto Linear>
struct DepthAccess {
	friend bool ReadLinearDepth(DepthFixture, mc::gfx::HbaoPass &pass, ID3D11Device *device,
	                            ID3D11DeviceContext *ctx, UINT width, UINT height, std::vector<Rgba8> &depth)
	{
		ComPtr<ID3D11Resource> resource;
		((pass.*Pass).*Targets)[Linear].srv->GetResource(&resource);
		ComPtr<ID3D11Texture2D> texture;
		return SUCCEEDED(resource.As(&texture)) && ReadbackTex2D(device, ctx, texture.Get(), width, height, depth, DXGI_FORMAT_R32_FLOAT);
	}
};

template struct DepthAccess<&mc::gfx::HbaoPass::m_nv13, &mc::gfx::nv13::Pass::m_targets,
                            mc::gfx::nv13::Pass::Linear>;
}

static double MeasureReplay(ID3D11Device *device, ID3D11DeviceContext *ctx, ID3D11CommandList *replay)
{
	ComPtr<ID3D11Query> disjoint, start, finish;
	const D3D11_QUERY_DESC frequencyDesc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
	const D3D11_QUERY_DESC timestampDesc{D3D11_QUERY_TIMESTAMP, 0};
	if (FAILED(device->CreateQuery(&frequencyDesc, &disjoint)) || FAILED(device->CreateQuery(&timestampDesc, &start)) ||
	    FAILED(device->CreateQuery(&timestampDesc, &finish))) return -1;
	constexpr unsigned repeats = 96;
	ctx->Begin(disjoint.Get());
	ctx->End(start.Get());
	for (unsigned i = 0; i < repeats; ++i) ctx->ExecuteCommandList(replay, FALSE);
	ctx->End(finish.Get());
	ctx->End(disjoint.Get());
	ctx->Flush();
	D3D11_QUERY_DATA_TIMESTAMP_DISJOINT frequency{};
	UINT64 first = 0, last = 0;
	const ULONGLONG deadline = GetTickCount64() + 5000;
	while (GetTickCount64() < deadline) {
		if (ctx->GetData(disjoint.Get(), &frequency, sizeof(frequency), 0) == S_OK &&
		    ctx->GetData(start.Get(), &first, sizeof(first), 0) == S_OK &&
		    ctx->GetData(finish.Get(), &last, sizeof(last), 0) == S_OK) {
			if (frequency.Disjoint || !frequency.Frequency || last < first) return -1;
			return 1000.0 * static_cast<double>(last - first) / static_cast<double>(frequency.Frequency) / repeats;
		}
		Sleep(1);
	}
	return -1;
}

static bool SmokeNv13(UINT width, UINT height, UINT samples = 1, bool hardware = false,
                      bool varied = false, bool distant = false)
{
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> ctx;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	if (FAILED(D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                             &level, 1, D3D11_SDK_VERSION, &device, nullptr, &ctx))) return false;
	if (hardware) {
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		DXGI_ADAPTER_DESC adapterDesc{};
		if (SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&adapterDesc)))
			std::printf("Adapter: %ls\n", adapterDesc.Description);
	}
	D3DMATRIX projection{};
	projection._11 = 1.2f;
	projection._22 = 1.5f;
	const float farZ = varied ? 35.0f : (distant ? 20000.0f : 500.0f);
	projection._33 = farZ / (farZ - 1.0f);
	projection._43 = -projection._33;
	projection._34 = 1.0f;
	std::vector<float> scene(width * height);
	for (UINT y = 0; y < height; ++y) {
		for (UINT x = 0; x < width; ++x) {
			float z = x > width / 3 && x < width * 2 / 3 && y > height / 5 && y < height * 3 / 5 ? 6.0f : 8.0f;
			if (varied && x >= width / 5) {
				z += 0.4f * std::sin(static_cast<float>(x) * 0.1f) + 0.25f * std::sin(static_cast<float>(y) * 0.13f);
				if (y > height * 3 / 4) z = 16.0f + static_cast<float>((x + 3 * y) % 65) * 0.25f;
			}
			if (distant && y < height / 2) {
				const float cutoff = 5.0f * static_cast<float>(height) * projection._22;
				z = x < width / 3 ? 400.0f + static_cast<float>((x + y) % 73)
					: (x < width * 2 / 3 ? cutoff + static_cast<float>(static_cast<int>(x % 9) - 4) : farZ);
			}
			scene[y * width + x] = 1.0f - (projection._33 + projection._43 / z);
		}
	}
	D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE,
	                         D3D11_BIND_SHADER_RESOURCE, 0, 0};
	const D3D11_SUBRESOURCE_DATA data{scene.data(), width * static_cast<UINT>(sizeof(float)), 0};
	ComPtr<ID3D11Texture2D> depth, singleSampleDepth;
	ComPtr<ID3D11ShaderResourceView> depthSrv, singleSampleSrv;
	if (samples > 1) {
		if (FAILED(device->CreateTexture2D(&desc, &data, &singleSampleDepth)) ||
		    FAILED(device->CreateShaderResourceView(singleSampleDepth.Get(), nullptr, &singleSampleSrv))) return false;
		desc.SampleDesc = {samples, 0};
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
		ComPtr<ID3D11RenderTargetView> depthTarget;
		if (FAILED(device->CreateTexture2D(&desc, nullptr, &depth)) ||
		    FAILED(device->CreateRenderTargetView(depth.Get(), nullptr, &depthTarget))) return false;
		const float farSample[]{scene[0], 0, 0, 0};
		char nearShader[128]{};
		std::snprintf(nearShader, sizeof(nearShader), "float main() : SV_Target { return %.9gf; }",
		              scene[width * (height / 2) + width / 2]);
		std::vector<uint8_t> bytecode;
		ComPtr<ID3D11VertexShader> vs;
		ComPtr<ID3D11PixelShader> ps;
		using mc::gfx::nv13::kFullscreen;
		if (!mc::gfx::CompileHlsl(nearShader, std::strlen(nearShader), "main", "ps_5_0", bytecode) ||
		    FAILED(device->CreatePixelShader(bytecode.data(), bytecode.size(), nullptr, &ps)) ||
		    FAILED(device->CreateVertexShader(kFullscreen, sizeof(kFullscreen), nullptr, &vs))) return false;
		const auto x = width / 3 + 1, y = height / 5 + 1;
		const D3D11_VIEWPORT rect{float(x), float(y), float(width * 2 / 3 - x), float(height * 3 / 5 - y), 0, 1};
		ctx->ClearRenderTargetView(depthTarget.Get(), farSample);
		// Only the last sample in the rectangle contains the nearer surface.
		ctx->OMSetBlendState(nullptr, nullptr, 1u << (samples - 1));
		ctx->OMSetRenderTargets(1, depthTarget.GetAddressOf(), nullptr);
		ctx->RSSetViewports(1, &rect);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(vs.Get(), nullptr, 0);
		ctx->PSSetShader(ps.Get(), nullptr, 0);
		ctx->Draw(3, 0);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
	} else if (FAILED(device->CreateTexture2D(&desc, &data, &depth))) {
		return false;
	}
	if (FAILED(device->CreateShaderResourceView(depth.Get(), nullptr, &depthSrv))) return false;
	ComPtr<ID3D11Texture2D> color, staging;
	ComPtr<ID3D11RenderTargetView> rtv;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET;
	if (FAILED(device->CreateTexture2D(&desc, nullptr, &color)) ||
	    FAILED(device->CreateRenderTargetView(color.Get(), nullptr, &rtv))) return false;
	ComPtr<ID3D11Texture2D> resolved;
	desc.SampleDesc = {1, 0};
	if (samples > 1 && FAILED(device->CreateTexture2D(&desc, nullptr, &resolved))) return false;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
	mc::gfx::HbaoPass pass;
	if (!pass.Init(device.Get())) return false;
	ComPtr<ID3D11DeviceContext> deferred;
	if (FAILED(device->CreateDeferredContext(0, &deferred))) return false;
	const D3DVIEWPORT9 vp{0, 0, width, height, 0.0f, 1.0f};
	unsigned darkened[2]{};
	for (unsigned mode = 0; mode < 2; ++mode) {
		const float white[4]{1, 1, 1, 1};
		ctx->ClearRenderTargetView(rtv.Get(), white);
		pass.Apply(ctx.Get(), rtv.Get(), nullptr, depthSrv.Get(), vp, width, height, projection, 1.0f, mode + 1);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
		if (resolved) ctx->ResolveSubresource(resolved.Get(), 0, color.Get(), 0, desc.Format);
		std::vector<Rgba8> immediate;
		if (!ReadbackTex2D(device.Get(), ctx.Get(), resolved ? resolved.Get() : color.Get(), width, height, immediate))
			return false;
		if (singleSampleSrv) {
			std::vector<Rgba8> singleDepth, multisampleDepth;
			if (!ReadLinearDepth(DepthFixture{}, pass, device.Get(), ctx.Get(), width, height, multisampleDepth))
				return false;
			ctx->ClearRenderTargetView(rtv.Get(), white);
			pass.Apply(ctx.Get(), rtv.Get(), nullptr, singleSampleSrv.Get(), vp, width, height, projection, 1.0f, mode + 1);
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
			ctx->ResolveSubresource(resolved.Get(), 0, color.Get(), 0, desc.Format);
			std::vector<Rgba8> single;
			if (!ReadLinearDepth(DepthFixture{}, pass, device.Get(), ctx.Get(), width, height, singleDepth) ||
			    !ReadbackTex2D(device.Get(), ctx.Get(), resolved.Get(), width, height, single) ||
			    std::memcmp(multisampleDepth.data(), singleDepth.data(), singleDepth.size() * sizeof(Rgba8)) != 0 ||
			    std::memcmp(immediate.data(), single.data(), single.size() * sizeof(Rgba8)) != 0) {
				std::fprintf(stderr, "NV13 resolved depth differs from the equivalent single-sample scene\n");
				return false;
			}
		}
		D3DMATRIX invalid = projection;
		invalid._33 = std::numeric_limits<float>::quiet_NaN();
		bool invalidUsed = false, invalidAborted = false;
		pass.Apply(deferred.Get(), rtv.Get(), nullptr, depthSrv.Get(), vp, width, height, invalid, 1.0f, mode + 1,
		           {}, true, &invalidUsed, &invalidAborted);
		if (invalidUsed || invalidAborted) {
			std::fprintf(stderr, "Invalid projection should skip NV13 without aborting replay\n");
			return false;
		}
		ctx->ClearRenderTargetView(rtv.Get(), white);
		bool used = false, aborted = false;
		pass.Apply(deferred.Get(), rtv.Get(), nullptr, depthSrv.Get(), vp, width, height, projection, 1.0f, mode + 1,
		           {}, true, &used, &aborted);
		ComPtr<ID3D11CommandList> replay;
		if (!used || aborted || FAILED(deferred->FinishCommandList(FALSE, &replay))) return false;
		unsigned maps = 0;
		pass.UpdateReplayClCbs(ctx.Get(), 1.0f, true, &maps);
		if (maps != 0) {
			std::fprintf(stderr, "Replay uploaded the same AO constants twice\n");
			return false;
		}
		pass.UpdateReplayClCbs(ctx.Get(), 1.1f, false, &maps);
		if (maps != 1) return false;
		pass.UpdateReplayClCbs(ctx.Get(), 1.0f, false, &maps);
		if (maps != 2) return false;
		ctx->ExecuteCommandList(replay.Get(), FALSE);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
		if (resolved) ctx->ResolveSubresource(resolved.Get(), 0, color.Get(), 0, desc.Format);
		ctx->CopyResource(staging.Get(), resolved ? resolved.Get() : color.Get());
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
		const unsigned minFlat = static_cast<const BYTE *>(mapped.pData)[4 * width / 10];
		unsigned extreme = 255;
		uint64_t hash = 14695981039346656037ull;
		bool alphaPreserved = true;
		for (UINT y = 0; y < height; ++y) {
			const auto *row = static_cast<const BYTE *>(mapped.pData) + y * mapped.RowPitch;
			if (std::memcmp(row, immediate.data() + y * width, width * sizeof(Rgba8)) != 0) {
				std::fprintf(stderr, "Immediate and replay output differ on row %u\n", y);
				ctx->Unmap(staging.Get(), 0);
				return false;
			}
			for (UINT x = 0; x < width; ++x) {
				const unsigned value = row[x * 4];
				extreme = value < extreme ? value : extreme;
				darkened[mode] += value < 246;
				alphaPreserved &= row[x * 4 + 3] == 255;
				for (unsigned c = 0; c < 4; ++c) hash = (hash ^ row[x * 4 + c]) * 1099511628211ull;
			}
		}
		ctx->Unmap(staging.Get(), 0);
		std::printf("%ux%u %ux samples NVIDIA 0x13 %s: flat=%u, darkest=%u, darkened=%u\n",
		            width, height, samples, mode == 1 ? "High" : "Performance", minFlat, extreme, darkened[mode]);
		std::printf("  Frame hash: %016llx\n", static_cast<unsigned long long>(hash));
		if (minFlat < 249 || extreme >= 240 || darkened[mode] == 0 || !alphaPreserved) return false;
		if (hardware) {
			if (MeasureReplay(device.Get(), ctx.Get(), replay.Get()) <= 0) return false;
			std::array<double, 5> timings{};
			for (auto &ms : timings) {
				ms = MeasureReplay(device.Get(), ctx.Get(), replay.Get());
				if (ms <= 0) return false;
			}
			std::sort(timings.begin(), timings.end());
			std::printf("  GPU AO passes: %.3f ms/frame (%.3f to %.3f)\n", timings[2], timings.front(), timings.back());
		}
	}
	pass.Shutdown();
	return darkened[1] > darkened[0];
}

int main(int argc, char **argv)
{
	if (!CheckNv13DriverConstants()) return 1;
	if (argc == 2 && std::strcmp(argv[1], "gpu") == 0)
		return SmokeNv13(1920, 1080, 2, true) && SmokeNv13(1920, 1080, 4, true) &&
		       SmokeNv13(1920, 1080, 8, true) && SmokeNv13(1920, 1080, 1, true, true) &&
		       SmokeNv13(1921, 1081, 1, true, false, true) &&
		       SmokeNv13(2560, 1440, 1, true, true) ? 0 : 1;
	return SmokeNv13(160, 128) && SmokeNv13(161, 129) &&
	       SmokeNv13(160, 128, 2) && SmokeNv13(160, 128, 4) && SmokeNv13(160, 128, 8) &&
	       SmokeNv13(167, 135, 1, false, true) && SmokeNv13(163, 131, 1, false, false, true) ? 0 : 1;
}
