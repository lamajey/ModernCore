
#include "retained/draw_pass.h"
#include "retained/vertex_alpha.h"

#include <stdio.h>
#include <stdlib.h>

using namespace mc::retained;

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

DrawPassInputs Make(bool texHasAlpha, bool hasVertexAlpha, bool hasPrelit, bool zWrite,
                    bool alphaRefZero, bool carPipe, uint8_t matAlpha)
{
	DrawPassInputs in{};
	in.texHasAlpha    = texHasAlpha;
	in.hasVertexAlpha = hasVertexAlpha;
	in.hasPrelit   = hasPrelit;
	in.zWrite         = zWrite;
	in.alphaRefZero   = alphaRefZero;
	in.carPipe        = carPipe;
	in.matAlpha       = matAlpha;
	return in;
}

const char *Name(DrawPassKind k)
{
	switch (k) {
	case DrawPassKind::Solid:       return "Solid";
	case DrawPassKind::Cutout:      return "Cutout";
	case DrawPassKind::Transparent: return "Transparent";
	}
	return "?";
}

void ExpectPass(DrawPassInputs in, DrawPassKind want, const char *what)
{
	const DrawPassKind got = SelectDrawPass(in);
	if (got != want) {
		++g_failures;
		printf("  FAIL: %s (got %s, want %s)\n", what, Name(got), Name(want));
	}
}

void ExpectTranslucent(DrawPassInputs in, bool want, const char *what)
{
	if (IsTranslucentDraw(in) != want) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

} // namespace

int main()
{
	puts("[retained_pass_select]");


	ExpectPass(Make(false, true, true, true, true, false, 255u), DrawPassKind::Cutout,
	           "lit vertex alpha + prelit stream blends");
	ExpectTranslucent(Make(false, true, true, true, true, false, 255u), true,
	                  "lit vertex alpha + prelit stream is translucent");


	ExpectPass(Make(false, true, false, true, true, false, 255u), DrawPassKind::Solid,
	           "vertex alpha without prelit stream stays opaque");
	ExpectTranslucent(Make(false, true, false, true, true, false, 255u), false,
	                  "vertex alpha without prelit stream is not translucent");

	ExpectPass(Make(true, false, false, true, true, false, 255u), DrawPassKind::Cutout,
	           "texture alpha keeps the cutout pass");
	ExpectPass(Make(false, false, false, true, true, false, 100u), DrawPassKind::Transparent,
	           "material alpha with zero ALPHAREF stays transparent");
	ExpectPass(Make(false, false, true, true, false, false, 100u), DrawPassKind::Cutout,
	           "material alpha with a live ALPHAREF stays cutout");
	ExpectPass(Make(false, false, false, false, true, false, 255u), DrawPassKind::Transparent,
	           "ZWrite off always stays transparent");


	ExpectPass(Make(false, false, false, true, true, true, 100u), DrawPassKind::Cutout,
	           "car pipe keeps ZWrite but still blends material alpha");
	ExpectPass(Make(false, true, false, true, true, true, 255u), DrawPassKind::Solid,
	           "car pipe with vertex alpha and no prelit stream stays solid");
	ExpectPass(Make(false, true, true, true, true, true, 255u), DrawPassKind::Cutout,
	           "car pipe vertex alpha blends with prelighting");

	// Merged vertex_alpha_policy truth-table check: VertAlphaBlends == (hasVertexAlpha && hasPrelit).
	Check(VertAlphaBlends(true, true), "vertex alpha with prelighting blends");
	Check(!VertAlphaBlends(true, false), "vertex alpha without prelighting stays opaque");
	Check(!VertAlphaBlends(false, true), "no vertex alpha never blends because of the prelit flag");
	Check(!VertAlphaBlends(false, false), "nothing to blend");
	for (int va = 0; va < 2; ++va) {
		for (int prelit = 0; prelit < 2; ++prelit) {
			Check(VertAlphaBlends(va != 0, prelit != 0) == (va != 0 && prelit != 0),
			      "VertAlphaBlends predicate is exact conjunction");
			DrawPassInputs in = Make(false, va != 0, prelit != 0, true, true, false, 255u);
			Check(BlendsVertexAlpha(in) == (va != 0 && prelit != 0),
			      "BlendsVertexAlpha tracks VertAlphaBlends");
			ExpectTranslucent(in, (va != 0 && prelit != 0),
			                  "translucency tracks vertex alpha AND prelit only");
		}
	}

	// #169: Dual-Pass Transparency (core.asi / SkyGFX) & WantsRetainedAlphaTest (4521211 foliage fix).
	Check(WantsRetainedAlphaTest(true, true), "translucent + alphaFuncActive enables alpha test");
	Check(!WantsRetainedAlphaTest(true, false), "translucent without alphaFuncActive skips alpha test");
	Check(!WantsRetainedAlphaTest(false, true), "opaque draw never enables alpha test");
	Check(NeedsDualPassAlpha(Make(false, true, true, true, true, false, 255u), true, 0u),
	      "dual-pass mod splits vertex-alpha prelit cutout draw");
	Check(NeedsDualPassAlpha(Make(true, false, false, true, true, false, 255u), true, 20u),
	      "dual-pass mod splits low-ALPHAREF texture-alpha cutout draw");
	Check(!NeedsDualPassAlpha(Make(true, false, false, true, false, false, 255u), true, 140u),
	      "high-ALPHAREF (140) foliage cutout does not split");
	Check(!NeedsDualPassAlpha(Make(false, true, true, true, true, false, 255u), false, 0u),
	      "without dual-pass mod, cutout stays single pass");
	Check(!NeedsDualPassAlpha(Make(false, true, true, true, true, true, 255u), true, 0u),
	      "car pipe never splits dual-pass");

	if (g_failures) {
		printf("[retained_pass_select] %d failure(s)\n", g_failures);
		return 1;
	}
	puts("[retained_pass_select] OK");
	return 0;
}
