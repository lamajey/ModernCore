// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/site_owner.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using mc::ProbeSite;
using mc::SiteShape;
using mc::SiteShapeNote;

static int failures;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; std::printf("FAIL %s\n", message); }
}

int main()
{
	alignas(8) uint8_t site[8] = {};

	// Call site: E8 rel32 (can be redirected by another mod to its own hook).
	site[0] = 0xE8; site[1] = 0x10; site[2] = 0; site[3] = 0; site[4] = 0;
	Check(ProbeSite(site, sizeof(site)).shape == SiteShape::kCall, "E8 is a call");
	Check(ProbeSite(site, sizeof(site)).target == reinterpret_cast<uintptr_t>(site) + 5 + 0x10,
	      "E8 call target follows rel32");
	Check(ProbeSite(site, 5, 0x005534D1u).target == 0x005534D1u + 5u + 0x10u,
	      "explicit siteAddr resolves target for stack copies");

	// Somebody already redirected it: E9 rel32 to +0x40 from the instruction end.
	site[0] = 0xE9; site[1] = 0x40; site[2] = 0; site[3] = 0; site[4] = 0;
	{
		const auto probe = ProbeSite(site, sizeof(site));
		Check(probe.shape == SiteShape::kJump, "E9 is an existing redirect");
		Check(probe.target == reinterpret_cast<uintptr_t>(site) + 5 + 0x40, "target follows the rel32");
	}

	// Negative displacement must sign-extend, not zero-extend.
	site[1] = 0xF0; site[2] = 0xFF; site[3] = 0xFF; site[4] = 0xFF;
	{
		const auto probe = ProbeSite(site, sizeof(site));
		Check(probe.target == reinterpret_cast<uintptr_t>(site) + 5 - 16, "backward rel32 sign-extends");
	}

	// Win32 hotpatch stub: reported as such, with no target (the far jump sits before the entry).
	site[0] = 0xEB; site[1] = 0xF9;
	Check(ProbeSite(site, sizeof(site)).shape == SiteShape::kHotpatch, "EB F9 is a hotpatch stub");
	Check(ProbeSite(site, sizeof(site)).target == 0, "a hotpatch stub hides its target");

	// Short jump: the handler is inside the function, so it is still a redirect we can name.
	site[0] = 0xEB; site[1] = 0x20;
	{
		const auto probe = ProbeSite(site, sizeof(site));
		Check(probe.shape == SiteShape::kShortJump, "EB rel8 is a short jump");
		Check(probe.target == reinterpret_cast<uintptr_t>(site) + 2 + 0x20, "short jump target is rel8");
	}
	site[1] = 0xEE; // -18
	Check(ProbeSite(site, sizeof(site)).target == reinterpret_cast<uintptr_t>(site) + 2 - 18,
	      "short jump rel8 sign-extends");

	// A foreign hook that is not a plain jump (push/ret, 6-byte or longer) must not be guessed at.
	site[0] = 0x68; site[1] = 0x00;
	Check(ProbeSite(site, sizeof(site)).shape == SiteShape::kOther, "unknown opcode is not a jump");

	// Truncated reads are reported, never trusted.
	Check(ProbeSite(site, 1).shape == SiteShape::kUnreadable, "one byte is unreadable");
	Check(ProbeSite(nullptr, 8).shape == SiteShape::kUnreadable, "null is unreadable");
	site[0] = 0xE9;
	Check(ProbeSite(site, 3).shape == SiteShape::kUnreadable, "an E9 without its rel32 is unreadable");
	site[0] = 0xE8;
	Check(ProbeSite(site, 3).shape == SiteShape::kUnreadable, "an E8 without its rel32 is unreadable");

	// Every shape explains itself in a distinct sentence: a log line that reads like another one
	// is no better than no line at all.
	const SiteShape all[] = { SiteShape::kCall, SiteShape::kJump, SiteShape::kHotpatch,
	                          SiteShape::kShortJump, SiteShape::kOther, SiteShape::kUnreadable };
	for (const SiteShape a : all) {
		const char *na = SiteShapeNote(a);
		Check(na && na[0], "every shape has a note");
		for (const SiteShape b : all) {
			if (a == b) continue;
			Check(std::strcmp(na, SiteShapeNote(b)) != 0, "notes are distinct");
		}
	}

	// Once-per-site gate: the install path runs again after Reset, and a second line for the same
	// target would bury the first one.
	{
		mc::SiteNoteTable notes;
		Check(notes.Claim(0x401000u), "the first note for a site is claimed");
		Check(!notes.Claim(0x401000u), "a repeat for the same site is not");
		Check(notes.Claim(0x402000u), "a different site is claimed");
		Check(!notes.Claim(0u), "a null site is never claimed");
		for (uintptr_t a = 0x410000u; a < 0x410000u + 512u; a += 0x10u) notes.Claim(a);
		Check(!notes.Claim(0x500000u), "past the table, new sites stay quiet instead of flooding");
	}

	if (!failures) std::puts("Site occupancy: PASS");
	return failures ? 1 : 0;
}
