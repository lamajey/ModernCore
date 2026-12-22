// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression: with the camera looking back at a vehicle, wedges of its headlight pool vanished under the road.
// Stored shadows/lights reuse whole road triangles (up to ~30 m), so a corner often sits next to the camera plane.
// VsRetainedIm3D biased only w>0 vertices and clamped z to w there, which bent the whole decal plane below the road.
// Draws a road triangle and the same triangle as a stored-shadow decal with the REAL shader on WARP while the camera
// moves, and requires the decal to cover the road wherever the road is visible.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {
int g_fails = 0;
void Check(bool ok, const char *what)
{
	if (!ok) { ++g_fails; fprintf(stderr, "[FAIL] %s\n", what); }
}

std::string ExtractHlsl(const std::string &src, const char *marker)
{
	const size_t p = src.find(marker);
	size_t s = (p == std::string::npos) ? p : src.find("R\"HLSL(", p);
	if (s == std::string::npos) return {};
	s += 7u;
	const size_t e = src.find(")HLSL\"", s);
	return (e == std::string::npos) ? std::string{} : src.substr(s, e - s);
}

struct Vert { float pos[3]; uint32_t bgra; float u, v, zBias; uint32_t motionId; };
struct alignas(16) FrameCB {
	float viewProj[4][4], view[4][4], planes[6][4], camPosDn[4], sunDirFlags[4], sunColor[4], ambient[4];
	float fogColor[4], fogParams[4]; uint32_t counts[4]; float motionParams[4], localAimRot[4];
};
static_assert(sizeof(FrameCB) == 368u);
struct DrawItem { float rows[4][4]; uint32_t ids[4]; uint32_t flags; float alphaRef; uint32_t rest[10]; };
static_assert(sizeof(DrawItem) == 128u);
struct V3 { float x, y, z; };
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

// Camera-relative row-vector view * reversed-Z projection.
void SetCamera(FrameCB &cb, V3 cam, float yaw, float pitch, float zn, float zf)
{
	const V3 f = { cosf(yaw) * cosf(pitch), sinf(yaw) * cosf(pitch), sinf(pitch) };
	const V3 r = { sinf(yaw), -cosf(yaw), 0.0f }, u = Cross(r, f);
	const float ax[3][3] = { { r.x, r.y, r.z }, { u.x, u.y, u.z }, { f.x, f.y, f.z } };
	const float a = -zn / (zf - zn), b = zn * zf / (zf - zn);
	memset(cb.view, 0, sizeof(cb.view)); memset(cb.viewProj, 0, sizeof(cb.viewProj));
	for (int i = 0; i < 3; ++i) {
		for (int k = 0; k < 3; ++k) cb.view[i][k] = ax[k][i];
		cb.viewProj[i][0] = ax[0][i]; cb.viewProj[i][1] = ax[1][i] * 1.78f;
		cb.viewProj[i][2] = ax[2][i] * a; cb.viewProj[i][3] = ax[2][i];
	}
	cb.view[3][3] = 1.0f; cb.viewProj[3][2] = b;
	cb.camPosDn[0] = cam.x; cb.camPosDn[1] = cam.y; cb.camPosDn[2] = cam.z;
}
} // namespace

int main()
{
	std::ifstream in("src\\gfx\\retained_shaders.cpp", std::ios::binary);
	std::ostringstream ss; ss << in.rdbuf();
	const std::string file = ss.str();
	const std::string hlsl = ExtractHlsl(file, "kRetainedHlslPart1A") + "\n" + ExtractHlsl(file, "kRetainedHlslPart1B");
	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
		fprintf(stderr, "ground_light_near_clip: no WARP device\n"); return 1;
	}
	ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
	if (FAILED(D3DCompile(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr, "VsRetainedIm3D", "vs_5_0",
	                      D3DCOMPILE_PACK_MATRIX_ROW_MAJOR, 0, &vsb, &err))) {
		fprintf(stderr, "VsRetainedIm3D: %s\n", err ? static_cast<const char *>(err->GetBufferPointer()) : "compile failed"); return 1;
	}
	static const char kPs[] = "float4 main() : SV_TARGET { return float4(1, 1, 1, 1); }";
	if (FAILED(D3DCompile(kPs, sizeof(kPs) - 1u, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, nullptr))) return 1;
	ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr; ID3D11InputLayout *il = nullptr;
	dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
	dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
	const D3D11_INPUT_ELEMENT_DESC ie[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "COLOR",    0, DXGI_FORMAT_B8G8R8A8_UNORM,  0, 12, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 16, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 1, DXGI_FORMAT_R32_UINT,        0, 24, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 3, DXGI_FORMAT_R32_UINT,        0, 28, D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 2, DXGI_FORMAT_R32_UINT,        1,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
	};
	dev->CreateInputLayout(ie, 6, vsb->GetBufferPointer(), vsb->GetBufferSize(), &il);

	// draw 0 = the road itself (no bias), draw 1 = stored light on it (128), vertices 3..5 also carry a D3D depth bias.
	const V3 tri[3] = { { 0.0f, 0.0f, 0.0f }, { 24.0f, 0.0f, 0.0f }, { 6.0f, 18.0f, 0.0f } };
	Vert verts[6]{};
	for (int i = 0; i < 6; ++i) {
		const V3 p = tri[i % 3];
		verts[i].pos[0] = p.x; verts[i].pos[1] = p.y; verts[i].pos[2] = p.z;
		verts[i].bgra = 0xFFFFFFFFu; verts[i].zBias = (i >= 3) ? 0.0008f : 0.0f;
	}
	DrawItem items[3]{}; items[1].flags = 128u; items[2].flags = 0u;
	const uint32_t ids[3] = { 0u, 1u, 2u };
	FrameCB cb{};
	auto buf = [&](const void *data, UINT bytes, UINT bind, UINT misc = 0u, UINT stride = 0u) {
		D3D11_BUFFER_DESC bd{}; bd.ByteWidth = bytes; bd.BindFlags = bind; bd.MiscFlags = misc; bd.StructureByteStride = stride;
		D3D11_SUBRESOURCE_DATA sd{}; sd.pSysMem = data;
		ID3D11Buffer *b = nullptr; dev->CreateBuffer(&bd, &sd, &b); return b;
	};
	ID3D11Buffer *vb = buf(verts, sizeof(verts), D3D11_BIND_VERTEX_BUFFER), *ib = buf(ids, sizeof(ids), D3D11_BIND_VERTEX_BUFFER);
	ID3D11Buffer *cbuf = buf(&cb, sizeof(cb), D3D11_BIND_CONSTANT_BUFFER);
	ID3D11Buffer *sb = buf(items, sizeof(items), D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(DrawItem));
	ID3D11ShaderResourceView *srv = nullptr; dev->CreateShaderResourceView(sb, nullptr, &srv);

	constexpr UINT W = 160u, H = 90u;
	D3D11_TEXTURE2D_DESC td{}; td.Width = W; td.Height = H; td.MipLevels = td.ArraySize = 1u; td.SampleDesc.Count = 1u;
	td.Format = DXGI_FORMAT_D32_FLOAT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	ID3D11Texture2D *dt = nullptr; ID3D11DepthStencilView *dsv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &dt); dev->CreateDepthStencilView(dt, nullptr, &dsv);
	auto dss = [&](bool write) {
		D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable = TRUE; dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
		dd.DepthWriteMask = write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
		ID3D11DepthStencilState *s = nullptr; dev->CreateDepthStencilState(&dd, &s); return s;
	};
	ID3D11DepthStencilState *dsWrite = dss(true), *dsRead = dss(false);
	D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
	ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rd, &rs);
	D3D11_QUERY_DESC qd{ D3D11_QUERY_OCCLUSION, 0u }; ID3D11Query *q = nullptr; dev->CreateQuery(&qd, &q);
	if (!vs || !ps || !il || !vb || !ib || !cbuf || !srv || !dsv || !dsWrite || !dsRead || !rs || !q) {
		fprintf(stderr, "ground_light_near_clip: D3D11 setup failed\n"); return 1;
	}

	const D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(W), static_cast<float>(H), 0.0f, 1.0f };
	ID3D11Buffer *vbs[2] = { vb, ib }; const UINT strides[2] = { sizeof(Vert), 4u }, offs[2] = { 0u, 0u };
	ctx->IASetInputLayout(il); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ctx->IASetVertexBuffers(0, 2, vbs, strides, offs);
	ctx->VSSetShader(vs, nullptr, 0); ctx->VSSetConstantBuffers(0, 1, &cbuf); ctx->VSSetShaderResources(0, 1, &srv);
	ctx->PSSetShader(ps, nullptr, 0); ctx->RSSetViewports(1, &vp); ctx->RSSetState(rs); ctx->OMSetRenderTargets(0, nullptr, dsv);
	auto draw = [&](UINT firstVert, UINT item) -> UINT64 {
		UINT64 px = 0u;
		ctx->Begin(q); ctx->DrawInstanced(3u, 1u, firstVert, item); ctx->End(q);
		while (ctx->GetData(q, &px, sizeof(px), 0u) == S_FALSE) {}
		return px;
	};

	// Camera 1.2-2.4 m above the road, sweeping sideways so each corner passes through the near plane.
	uint32_t views = 0u, lostStored = 0u, lostBiased = 0u;
	for (const float zn : { 0.3f, 0.9f }) {
		for (float yaw = 0.0f; yaw < 6.28f; yaw += 0.35f) {
			for (float t = -2.0f; t <= 2.0f; t += 0.1f) {
				for (int c = 0; c < 3; ++c) {
					const V3 cam = { tri[c].x + cosf(yaw) * t, tri[c].y + sinf(yaw) * t, 1.2f + 0.4f * c };
					SetCamera(cb, cam, yaw, -0.35f, zn, 1500.0f);
					ctx->UpdateSubresource(cbuf, 0, nullptr, &cb, 0, 0);
					ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
					ctx->OMSetDepthStencilState(dsWrite, 0);
					const UINT64 road = draw(0u, 0u);
					if (road < 200u) continue;
					++views;
					ctx->OMSetDepthStencilState(dsRead, 0);
					// 2% slack: the decal is clipped a hair earlier than the road at the near plane itself.
					if (draw(0u, 1u) * 100u < road * 98u) ++lostStored;
					if (draw(3u, 2u) * 100u < road * 98u) ++lostBiased;
				}
			}
		}
	}
	printf("views=%u stored-light losses=%u depth-biased losses=%u\n", views, lostStored, lostBiased);
	Check(views > 500u, "the sweep must actually see the road");
	Check(lostStored == 0u, "stored light/shadow must stay on top of its road triangle for every camera position");
	Check(lostBiased == 0u, "depth-biased decal must stay on top of its road triangle for every camera position");
	if (g_fails != 0) { fprintf(stderr, "ground_light_near_clip: FAILED (%d errors)\n", g_fails); return 1; }
	printf("ground_light_near_clip: PASS\n");
	return 0;
}
