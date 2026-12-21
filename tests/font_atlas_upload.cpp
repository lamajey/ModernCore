// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <d3d9.h>
#include <cstdio>
#include <vector>

#pragma comment(lib, "gdi32.lib")

struct TestTexture {
	std::vector<uint32_t> pixels = std::vector<uint32_t>(1024u * 1024u);
	HRESULT lockResult = D3D_OK;
	HRESULT unlockResult = D3D_OK;
	bool nullBits = false;
	unsigned regionLocks = 0;
	unsigned unlocks = 0;
	void Release() {}
	HRESULT LockRect(UINT, D3DLOCKED_RECT *out, const RECT *rect, DWORD)
	{
		const bool full = rect->right == 1024;
		if (!full) ++regionLocks;
		if (FAILED(lockResult)) return lockResult;
		out->Pitch = 1024 * sizeof(uint32_t);
		out->pBits = !full && nullBits ? nullptr : pixels.data() + rect->top * 1024 + rect->left;
		return D3D_OK;
	}
	HRESULT UnlockRect(UINT) { ++unlocks; return unlockResult; }
};

struct TestDevice {
	TestTexture texture;
	bool scissorDisabled = false;
	void AddRef() {}
	void Release() {}
	HRESULT CreateTexture(UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, TestTexture **out, HANDLE *)
	{
		*out = &texture;
		return D3D_OK;
	}
	void GetTexture(DWORD, IDirect3DBaseTexture9 **out) { *out = nullptr; }
	void SetTexture(DWORD, IDirect3DBaseTexture9 *) {}
	void SetTexture(DWORD, TestTexture *) {}
	void GetVertexShader(IDirect3DVertexShader9 **) {}
	void GetPixelShader(IDirect3DPixelShader9 **) {}
	void GetVertexDeclaration(IDirect3DVertexDeclaration9 **) {}
	void GetStreamSource(UINT, IDirect3DVertexBuffer9 **, UINT *, UINT *) {}
	void GetIndices(IDirect3DIndexBuffer9 **) {}
	void GetFVF(DWORD *) {}
	void GetRenderState(D3DRENDERSTATETYPE, DWORD *) {}
	void GetSamplerState(DWORD, D3DSAMPLERSTATETYPE, DWORD *) {}
	void GetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD *) {}
	void SetVertexShader(IDirect3DVertexShader9 *) {}
	void SetPixelShader(IDirect3DPixelShader9 *) {}
	void SetVertexDeclaration(IDirect3DVertexDeclaration9 *) {}
	void SetStreamSource(UINT, IDirect3DVertexBuffer9 *, UINT, UINT) {}
	void SetIndices(IDirect3DIndexBuffer9 *) {}
	void SetFVF(DWORD) {}
	void SetRenderState(D3DRENDERSTATETYPE rs, DWORD val)
	{
		if (rs == D3DRS_SCISSORTESTENABLE && val == FALSE) scissorDisabled = true;
	}
	void SetSamplerState(DWORD, D3DSAMPLERSTATETYPE, DWORD) {}
	void SetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) {}
	void DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE, UINT, UINT, UINT, const void *, D3DFORMAT, const void *, UINT) {}
};

#define IDirect3DDevice9 TestDevice
#define IDirect3DTexture9 TestTexture
#include "../src/gfx/font_atlas.cpp"
#undef IDirect3DTexture9
#undef IDirect3DDevice9

namespace mc {
Config g_cfg;
std::atomic<bool> g_debugSessionActive{};
DiagCounters &Diag() { static DiagCounters counters; return counters; }
bool IsSimDumpActive() { return false; }
void DebugDumpLine(const char *, ...) {}
void DebugSessionRecordFontFallback(const char *, uint32_t) {}
void LogInfo(const char *, ...) {}
bool PatchExportJump5(HMODULE, const char *, void *, void **) { return false; }
}

namespace {
struct TestFont final : mc::gfx::ID3DXFontRaw {
	HDC dc = CreateCompatibleDC(nullptr);
	unsigned fallback = 0;
	bool faultOnDrawW = false;
	wchar_t lastText[8]{};
	~TestFont() { if (dc) DeleteDC(dc); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
	ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
	ULONG STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE GetDevice(TestDevice **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDescA(mc::gfx::D3DXFontDescA *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDescW(mc::gfx::D3DXFontDescW *) override { return E_NOTIMPL; }
	BOOL STDMETHODCALLTYPE GetTextMetricsA(TEXTMETRICA *tm) override { return ::GetTextMetricsA(dc, tm); }
	BOOL STDMETHODCALLTYPE GetTextMetricsW(TEXTMETRICW *tm) override { return ::GetTextMetricsW(dc, tm); }
	HDC STDMETHODCALLTYPE GetDC() override { return dc; }
	HRESULT STDMETHODCALLTYPE GetGlyphData(UINT, TestTexture **, RECT *, POINT *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadCharacters(UINT, UINT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadGlyphs(UINT, UINT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadTextA(LPCSTR, INT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadTextW(LPCWSTR, INT) override { return E_NOTIMPL; }
	INT STDMETHODCALLTYPE DrawTextA(void *, LPCSTR, INT, LPRECT, DWORD, D3DCOLOR) override { return 0; }
	INT STDMETHODCALLTYPE DrawTextW(void *, LPCWSTR text, INT count, LPRECT, DWORD, D3DCOLOR) override
	{
		++fallback;
		if (faultOnDrawW) {
			volatile int *p = nullptr;
			return *p;
		}
		wcsncpy_s(lastText, text, count >= 0 ? (std::min)(static_cast<size_t>(count), size_t{7}) : 7u);
		return 0;
	}
	HRESULT STDMETHODCALLTYPE OnLostDevice() override { return D3D_OK; }
	HRESULT STDMETHODCALLTYPE OnResetDevice() override { return D3D_OK; }
};
}

int main()
{
	TestDevice dev;
	TestFont real;
	if (!real.dc) return 1;
	mc::gfx::ProxyID3DXFont font(&dev, &real);
	RECT rect{};
	auto measure = [&](wchar_t ch) { return font.DrawTextW(nullptr, &ch, 1, &rect, DT_CALCRECT, 0); };
	if (!measure(L'W')) return 1;
	auto &tex = dev.texture;
	unsigned failures = 0;
	const auto check = [&](bool ok, const char *label) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", label); }
	};
	tex.lockResult = E_FAIL;
	measure(L'B');
	check(real.fallback == 1, "failed glyph lock must use native font");
	tex.lockResult = D3D_OK;
	const auto beforeRetry = tex.regionLocks;
	check(measure(L'B') > 0 && tex.regionLocks == beforeRetry + 1, "failed glyph must retry its upload");
	tex.nullBits = true;
	const auto beforeUnlock = tex.unlocks;
	measure(L'C');
	check(real.fallback == 2 && tex.unlocks == beforeUnlock + 1, "null bits must unlock and use native font");
	tex.nullBits = false;
	tex.unlockResult = E_FAIL;
	measure(L'D');
	check(real.fallback == 3, "failed glyph unlock must use native font");
	tex.unlockResult = D3D_OK;
	const auto beforeUnlockRetry = tex.regionLocks;
	check(measure(L'D') > 0 && tex.regionLocks == beforeUnlockRetry + 1, "failed glyph unlock must be retried");
	mc::gfx::ProxyID3DXFont sampFont(&dev, &real, true);
	sampFont.DrawTextA(nullptr, "A\xD0\xAF" "B", -1, &rect, DT_RTLREADING, 0);
	check(wcscmp(real.lastText, L"A\u042FB") == 0, "UTF-8 chat must reach the native wide fallback decoded");
	const char legacyText[] = "\xD0\xB8\xDF";
	wchar_t legacyWide[8]{};
	MultiByteToWideChar(CP_ACP, 0, legacyText, -1, legacyWide, 8);
	sampFont.DrawTextA(nullptr, legacyText, 3, &rect, DT_RTLREADING, 0);
	check(wcscmp(real.lastText, legacyWide) == 0, "An invalid UTF-8 tail keeps the entire line in the legacy code page");
	sampFont.DrawTextA(nullptr, "\xD0\xB8", 2, &rect, DT_RTLREADING, 0);
	check(wcscmp(real.lastText, L"\u0438") == 0, "A fully valid but ambiguous byte sequence prefers UTF-8");

	// Multi-line text renders on fast-path without falling back to native ID3DXFont / TextShaping.dll.
	{
		const unsigned fbBefore = real.fallback;
		RECT mrc{ 0, 0, 400, 200 };
		const int h1 = font.DrawTextW(nullptr, L"Line1", -1, &mrc, DT_CALCRECT, 0xFFFFFFFFu);
		RECT mrc2{ 0, 0, 400, 200 };
		const int h2 = font.DrawTextW(nullptr, L"Line1\nLine2", -1, &mrc2, DT_CALCRECT, 0xFFFFFFFFu);
		check(real.fallback == fbBefore && h1 > 0 && h2 == h1 * 2, "multiline text uses fast atlas path");
		dev.scissorDisabled = false;
		RECT drc{ 0, 0, 400, 200 };
		font.DrawTextW(nullptr, L"Line1\nLine2", -1, &drc, DT_NOCLIP, 0xFFFFFFFFu);
		check(!dev.scissorDisabled, "DrawCachedW must preserve caller D3DRS_SCISSORTESTENABLE");
	}
	// SEH containment prevents d3dx9_25.dll OOM NULL-deref crashes from taking down the game.
	{
		TestFont crashingReal;
		crashingReal.faultOnDrawW = true;
		mc::gfx::ProxyID3DXFont safeFont(&dev, &crashingReal);
		RECT frc{ 0, 0, 100, 50 };
		const int r1 = safeFont.DrawTextW(nullptr, L"Test", -1, &frc, DT_RTLREADING, 0xFFFFFFFFu);
		const int r2 = safeFont.DrawTextW(nullptr, L"Test", -1, &frc, DT_RTLREADING, 0xFFFFFFFFu);
		check(r1 > 0 && r2 > 0 && crashingReal.fallback == 1, "SEH catches native DrawTextW crash and latches suppression");
	}
	return failures != 0;
}
