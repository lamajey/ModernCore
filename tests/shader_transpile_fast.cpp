// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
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

#include "gfx/d3d11_shaders.h"

#include <cstdio>
#include <cstring>
#include <d3d9types.h>
#include <vector>

namespace {

constexpr DWORD RegToken(DWORD type, DWORD num, DWORD swizOrMask = 0xE40000u, bool isDst = false)
{
	const DWORD tLow = type & 0x7u;
	const DWORD tHi  = (type >> 3) & 0x3u;
	const DWORD base = 0x80000000u | (tLow << 28) | (tHi << 11) | (num & 0x7FFu);
	return isDst ? (base | (0xFu << 16)) : (base | swizOrMask);
}

constexpr DWORD InstToken(DWORD op, DWORD paramCount)
{
	return (op & 0xFFFFu) | ((paramCount & 0xFu) << 24);
}

} // namespace

int main()
{
	// Minimal SM 3.0 PS with a 4-iteration REP loop containing texld (gradient op -> direct [unroll], LEVEL1).
	const std::vector<DWORD> ps = {
		D3DPS_VERSION(3, 0),
		// defi i0, 4, 0, 0, 0
		InstToken(D3DSIO_DEFI, 5), RegToken(D3DSPR_CONSTINT, 0, 0, true), 4u, 0u, 0u, 0u,
		// dcl_texcoord0 v0.xy
		InstToken(D3DSIO_DCL, 2), 0x80000005u, RegToken(D3DSPR_INPUT, 0, 0, true),
		// dcl_2d s0
		InstToken(D3DSIO_DCL, 2), 0x90000000u, RegToken(D3DSPR_SAMPLER, 0, 0, true),
		// mov r0, c0
		InstToken(D3DSIO_MOV, 2), RegToken(D3DSPR_TEMP, 0, 0, true), RegToken(D3DSPR_CONST, 0),
		// rep i0
		InstToken(D3DSIO_REP, 1), RegToken(D3DSPR_CONSTINT, 0),
		// texld r1, v0, s0
		InstToken(D3DSIO_TEX, 3), RegToken(D3DSPR_TEMP, 1, 0, true), RegToken(D3DSPR_INPUT, 0), RegToken(D3DSPR_SAMPLER, 0),
		// add r0, r0, r1
		InstToken(D3DSIO_ADD, 3), RegToken(D3DSPR_TEMP, 0, 0, true), RegToken(D3DSPR_TEMP, 0), RegToken(D3DSPR_TEMP, 1),
		// endrep
		InstToken(D3DSIO_ENDREP, 0),
		// mov oC0, r0
		InstToken(D3DSIO_MOV, 2), RegToken(D3DSPR_COLOROUT, 0, 0, true), RegToken(D3DSPR_TEMP, 0),
		D3DPS_END(),
	};

	mc::gfx::TranspiledShader out{};
	if (!mc::gfx::TranspileD3D9Shader(nullptr, ps.data(), ps.size(), out, false)) {
		std::puts("FAIL: TranspileD3D9Shader failed on REP+texld SM3 PS");
		return 1;
	}
	if (out.dxbc.size() < 4 || std::memcmp(out.dxbc.data(), "DXBC", 4) != 0) {
		std::puts("FAIL: missing DXBC magic on base PS");
		return 1;
	}
	if (out.dxbcAlphaTest.size() < 4 || std::memcmp(out.dxbcAlphaTest.data(), "DXBC", 4) != 0) {
		std::puts("FAIL: missing DXBC magic on alpha-test PS");
		return 1;
	}

	// SM 3.0 VS exercising D3DSIO_DST and D3DSIO_SGN (F3.7 regression).
	const std::vector<DWORD> vsDstSgn = {
		D3DVS_VERSION(3, 0),
		// dcl_position0 v0
		InstToken(D3DSIO_DCL, 2), 0x80000000u, RegToken(D3DSPR_INPUT, 0, 0, true),
		// dcl_position0 o0
		InstToken(D3DSIO_DCL, 2), 0x80000000u, RegToken(D3DSPR_OUTPUT, 0, 0, true),
		// dst r0, v0, c0
		InstToken(D3DSIO_DST, 3), RegToken(D3DSPR_TEMP, 0, 0, true), RegToken(D3DSPR_INPUT, 0), RegToken(D3DSPR_CONST, 0),
		// sgn r1, r0, r2, r3
		InstToken(D3DSIO_SGN, 4), RegToken(D3DSPR_TEMP, 1, 0, true), RegToken(D3DSPR_TEMP, 0),
		RegToken(D3DSPR_TEMP, 2), RegToken(D3DSPR_TEMP, 3),
		// mov o0, r1
		InstToken(D3DSIO_MOV, 2), RegToken(D3DSPR_OUTPUT, 0, 0, true), RegToken(D3DSPR_TEMP, 1),
		D3DVS_END(),
	};
	mc::gfx::TranspiledShader outVs{};
	if (!mc::gfx::TranspileD3D9Shader(nullptr, vsDstSgn.data(), vsDstSgn.size(), outVs, false) ||
	    outVs.dxbc.size() < 4 || std::memcmp(outVs.dxbc.data(), "DXBC", 4) != 0) {
		std::puts("FAIL: TranspileD3D9Shader failed on SM3 VS with DST+SGN");
		return 1;
	}

	// SM 1.4 PS exercising D3DSIO_CND (4 params with zeroed SM1 length field, F3.7 regression).
	const std::vector<DWORD> psCnd14 = {
		D3DPS_VERSION(1, 4),
		// cnd r0, r0, c0, c1  (SM 1.x encodes nParam=0 in instruction token; parser must decode 4 params)
		InstToken(D3DSIO_CND, 0), RegToken(D3DSPR_TEMP, 0, 0, true), RegToken(D3DSPR_TEMP, 0),
		RegToken(D3DSPR_CONST, 0), RegToken(D3DSPR_CONST, 1),
		D3DPS_END(),
	};
	mc::gfx::TranspiledShader outCnd{};
	if (!mc::gfx::TranspileD3D9Shader(nullptr, psCnd14.data(), psCnd14.size(), outCnd, false) ||
	    outCnd.dxbc.size() < 4 || std::memcmp(outCnd.dxbc.data(), "DXBC", 4) != 0) {
		std::puts("FAIL: TranspileD3D9Shader failed on SM1.4 PS with CND");
		return 1;
	}

	std::puts("shader_transpile_fast: PASS (REP+texld, SM3 DST+SGN, SM1.4 CND)");
	return 0;
}
