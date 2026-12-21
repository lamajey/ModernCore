#pragma once

#include <d3d9.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#include "nv13_shaders.h"

namespace mc::gfx::nv13 {

struct Target {
	Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;

	bool Init(ID3D11Device *device, UINT width, UINT height, DXGI_FORMAT format,
	          ID3D11UnorderedAccessView **uav = nullptr)
	{
		const UINT bindings = D3D11_BIND_SHADER_RESOURCE |
		                      (uav ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_RENDER_TARGET);
		D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT,
		                         bindings, 0, 0};
		Microsoft::WRL::ComPtr<ID3D11Texture2D> image;
		return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &image)) &&
		       SUCCEEDED(device->CreateShaderResourceView(image.Get(), nullptr, &srv)) &&
		       (uav ? SUCCEEDED(device->CreateUnorderedAccessView(image.Get(), nullptr, uav))
		            : SUCCEEDED(device->CreateRenderTargetView(image.Get(), nullptr, &rtv)));
	}
};

using Register = std::array<float, 4>;
using Constants = std::array<Register, 32>;
static_assert(sizeof(Constants) == 512);

inline Constants MakeConstants(const D3DMATRIX &proj, float scale, UINT w, UINT h, UINT atlasW, UINT atlasH)
{
	const float p11 = std::abs(proj._11) * scale;
	const float p22 = std::abs(proj._22) * scale;
	const float nearZ = -proj._43 / proj._33;
	const float farZ = -proj._43 / (proj._33 - 1.0f);
	const float width = static_cast<float>(w);
	const float height = static_cast<float>(h);
	const float atlasWidth = static_cast<float>(atlasW);
	const float atlasHeight = static_cast<float>(atlasH);
	const float radius = nearZ * 10.0f;
	const float depthFalloff = nearZ * 512.0f;
	Constants c{};
	c[0] = {nearZ, farZ, nearZ * farZ, farZ - nearZ};
	c[1] = {width, height, 1.0f / width, 1.0f / height};
	c[2][1] = 3.2f;
	c[3][3] = 0.05f;
	c[4] = {0.5f * height * radius * p22, -1.0f / (radius * radius), atlasWidth - 1.0f, atlasHeight - 1.0f};
	c[5] = {atlasWidth * 0.25f, atlasHeight * 0.25f, 4.0f / atlasWidth, 4.0f / atlasHeight};
	c[6][1] = 1.0f / (depthFalloff * depthFalloff);
	// The driver rounds the quotient before scaling the depth packed into FP16.
	c[7][1] = (0.8f / nearZ) * 1.2011224f;
	c[8] = {atlasWidth, atlasHeight, 1.0f / atlasWidth, 1.0f / atlasHeight};
	c[9] = {2.0f / p11, -2.0f / p22, (-1.0f - proj._31) / p11, (1.0f - proj._32) / p22};
	c[12][0] = 1.0f;
	constexpr float jitter[16][3] = {
		{.463937f, .340042f, .223035f}, {.468465f, .322224f, .979269f},
		{.031798f, .973392f, .778313f}, {.456168f, .258593f, .330083f},
		{.387332f, .380117f, .179842f}, {.910755f, .511623f, .092933f},
		{.180794f, .620153f, .101348f}, {.556342f, .642479f, .442008f},
		{.215115f, .475218f, .157357f}, {.568868f, .501241f, .629229f},
		{.699218f, .707733f, .556725f}, {.005520f, .708315f, .583199f},
		{.236644f, .992380f, .981091f}, {.119804f, .510866f, .560499f},
		{.961497f, .557862f, .539955f}, {.332871f, .417807f, .920779f},
	};
	for (UINT i = 0; i < 16; ++i) {
		const float theta = static_cast<float>(static_cast<double>(jitter[i][0]) * 6.283185307179586 / 6.0);
		c[16 + i] = {static_cast<float>(std::cos(static_cast<double>(theta))),
		             static_cast<float>(std::sin(static_cast<double>(theta))), jitter[i][1], jitter[i][2]};
	}
	return c;
}

class Pass {
public:
	bool Init(ID3D11Device *device)
	{
		if (m_vs) return true;
		Pass next;
		const auto create = [&](const auto &code, auto &shader) {
			return SUCCEEDED(device->CreatePixelShader(code, sizeof(code), nullptr, &shader));
		};
		if (!create(kLinearizeDepth, next.m_linear) || !create(kLinearizeDepthMs, next.m_linearMs) ||
		    !create(kPerformance, next.m_performance) || !create(kHighNormals, next.m_normals) ||
		    !create(kHighDepthAtlas, next.m_atlas) || !create(kHighCoarse, next.m_coarse) ||
		    !create(kHighReinterleave, next.m_reinterleave) || !create(kFilterX, next.m_filterX) ||
		    !create(kFilterY, next.m_filterY) ||
		    FAILED(device->CreateVertexShader(kFullscreen, sizeof(kFullscreen), nullptr, &next.m_vs))) return false;
		const D3D11_BUFFER_DESC cbDesc{sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
		if (FAILED(device->CreateBuffer(&cbDesc, nullptr, &next.m_cb))) return false;
		UINT support = 0;
		if (SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_R16G16_FLOAT, &support)) &&
		    (support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW)) {
			device->CreateComputeShader(kFilterXTiled, sizeof(kFilterXTiled), nullptr, &next.m_filterXTiled);
			device->CreateComputeShader(kFilterXHighTiled, sizeof(kFilterXHighTiled), nullptr, &next.m_filterXHighTiled);
		}
		*this = std::move(next);
		return true;
	}

	void ReleaseTargets()
	{
		m_targets = {};
		m_filteredUav.Reset();
		m_width = m_height = 0;
	}

	bool Upload(ID3D11DeviceContext *ctx, const D3DMATRIX &proj, float scale, UINT width, UINT height)
	{
		const std::array<float, 9> inputs{proj._11, proj._22, proj._31, proj._32, proj._33, proj._43, scale,
		                                  static_cast<float>(width), static_cast<float>(height)};
		if (std::memcmp(m_uploadedInputs.data(), inputs.data(), sizeof(inputs)) == 0) return false;
		const Constants c = MakeConstants(proj, scale, width, height, (width + 3u) & ~3u, (height + 3u) & ~3u);
		ctx->UpdateSubresource(m_cb.Get(), 0, nullptr, c.data(), 0, 0);
		m_uploadedInputs = inputs;
		return true;
	}

	bool Apply(ID3D11Device *device, ID3D11DeviceContext *ctx, ID3D11RenderTargetView *color,
	           ID3D11DepthStencilView *dsv, ID3D11ShaderResourceView *depth,
	           UINT width, UINT height, const D3DMATRIX &proj, float scale, bool high, bool msaa,
	           ID3D11SamplerState *point, ID3D11BlendState *opaque, ID3D11BlendState *multiply,
	           ID3D11RasterizerState *rasterizer, ID3D11DepthStencilState *depthOff, bool recording = false)
	{
		if (proj._33 <= 1.0f || proj._43 >= 0.0f) return false;
		if (recording) {
			if (!m_vs || width != m_width || height != m_height || high != m_high) return false;
		} else {
			if (!Init(device) || !EnsureTargets(device, width, height, high)) return false;
			Upload(ctx, proj, scale, width, height);
		}
		const UINT atlasW = (width + 3u) & ~3u;
		const UINT atlasH = (height + 3u) & ~3u;
		ctx->PSSetConstantBuffers(0, 1, m_cb.GetAddressOf());
		ID3D11SamplerState *samplers[2]{point, point};
		ctx->PSSetSamplers(0, 2, samplers);
		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(m_vs.Get(), nullptr, 0);
		ctx->RSSetState(rasterizer);
		ctx->OMSetDepthStencilState(depthOff, 0);
		ctx->OMSetBlendState(opaque, nullptr, 0xFFFFFFFFu);
		Draw(ctx, m_targets[Linear].rtv.Get(), width, height, msaa ? m_linearMs.Get() : m_linear.Get(), depth);

		auto *linear = m_targets[Linear].srv.Get();
		const bool fused = high && m_filteredUav && m_filterXHighTiled;
		if (high) {
			Draw(ctx, m_targets[Normals].rtv.Get(), width, height, m_normals.Get(), linear);
			Draw(ctx, m_targets[DepthAtlas].rtv.Get(), atlasW, atlasH, m_atlas.Get(), linear);
			Draw(ctx, m_targets[Coarse].rtv.Get(), atlasW, atlasH, m_coarse.Get(),
			     m_targets[DepthAtlas].srv.Get(), m_targets[Normals].srv.Get());
			if (!fused)
				Draw(ctx, m_targets[Packed].rtv.Get(), width, height, m_reinterleave.Get(), linear, m_targets[Coarse].srv.Get());
		} else {
			Draw(ctx, m_targets[Packed].rtv.Get(), width, height, m_performance.Get(), linear);
		}
		if (m_filteredUav) {
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
			ctx->CSSetShader(fused ? m_filterXHighTiled.Get() : m_filterXTiled.Get(), nullptr, 0);
			ctx->CSSetConstantBuffers(0, 1, m_cb.GetAddressOf());
			ID3D11ShaderResourceView *inputs[]{fused ? linear : nullptr,
				fused ? m_targets[Coarse].srv.Get() : m_targets[Packed].srv.Get()};
			ctx->CSSetShaderResources(0, 2, inputs);
			ctx->CSSetUnorderedAccessViews(0, 1, m_filteredUav.GetAddressOf(), nullptr);
			ctx->Dispatch((width + 127u) / 128u, height, 1);
			ID3D11UnorderedAccessView *nullUav = nullptr;
			ID3D11Buffer *nullBuffer = nullptr;
			ID3D11ShaderResourceView *nullSrvs[2]{};
			ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
			ctx->CSSetShaderResources(0, 2, nullSrvs);
			ctx->CSSetConstantBuffers(0, 1, &nullBuffer);
			ctx->CSSetShader(nullptr, nullptr, 0);
		} else {
			Draw(ctx, m_targets[Filtered].rtv.Get(), width, height, m_filterX.Get(), nullptr, m_targets[Packed].srv.Get());
		}
		ctx->OMSetBlendState(multiply, nullptr, 0xFFFFFFFFu);
		Draw(ctx, color, width, height, m_filterY.Get(), nullptr, m_targets[Filtered].srv.Get());
		ID3D11ShaderResourceView *clear[2]{};
		ctx->PSSetShaderResources(0, 2, clear);
		ctx->OMSetRenderTargets(1, &color, dsv);
		return true;
	}

private:
	enum { Linear, Packed, Filtered, Normals, DepthAtlas, Coarse, Count };

	static void Draw(ID3D11DeviceContext *ctx, ID3D11RenderTargetView *target, UINT width, UINT height,
	                 ID3D11PixelShader *shader, ID3D11ShaderResourceView *source0, ID3D11ShaderResourceView *source1 = nullptr)
	{
		const D3D11_VIEWPORT vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
		ID3D11ShaderResourceView *sources[2]{source0, source1};
		ctx->RSSetViewports(1, &vp);
		ctx->OMSetRenderTargets(1, &target, nullptr);
		ctx->PSSetShader(shader, nullptr, 0);
		ctx->PSSetShaderResources(0, 2, sources);
		ctx->Draw(3, 0);
	}

	bool EnsureTargets(ID3D11Device *device, UINT width, UINT height, bool high)
	{
		if (width == m_width && height == m_height && high == m_high) return true;
		const UINT atlasW = (width + 3u) & ~3u;
		const UINT atlasH = (height + 3u) & ~3u;
		std::array<Target, Count> targets;
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> filteredUav;
		if (!m_filterXTiled || !targets[Filtered].Init(device, width, height, DXGI_FORMAT_R16G16_FLOAT, &filteredUav)) {
			targets[Filtered] = {};
			if (!targets[Filtered].Init(device, width, height, DXGI_FORMAT_R16G16_FLOAT)) return false;
		}
		if (!targets[Linear].Init(device, width, height, DXGI_FORMAT_R32_FLOAT)) return false;
		if (!(high && filteredUav && m_filterXHighTiled) &&
		    !targets[Packed].Init(device, width, height, DXGI_FORMAT_R16G16_FLOAT)) return false;
		if (high && (!targets[Normals].Init(device, width, height, DXGI_FORMAT_R8G8B8A8_UNORM) ||
		             !targets[DepthAtlas].Init(device, atlasW, atlasH, DXGI_FORMAT_R32_FLOAT) ||
		             !targets[Coarse].Init(device, atlasW, atlasH, DXGI_FORMAT_R16_FLOAT))) return false;
		m_targets = std::move(targets);
		m_filteredUav = std::move(filteredUav);
		m_width = width;
		m_height = height;
		m_high = high;
		return true;
	}

	Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vs;
	Microsoft::WRL::ComPtr<ID3D11PixelShader> m_linear, m_linearMs, m_performance, m_normals, m_atlas,
	                                        m_coarse, m_reinterleave, m_filterX, m_filterY;
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_cb;
	Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_filterXTiled, m_filterXHighTiled;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_filteredUav;
	std::array<Target, Count> m_targets;
	std::array<float, 9> m_uploadedInputs{};
	UINT m_width = 0;
	UINT m_height = 0;
	bool m_high = false;
};

}
