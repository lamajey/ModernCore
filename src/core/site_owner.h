// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc {

// What sits in the first bytes of a game function or call site we wanted to patch. A mod that
// quietly skips a site leaves no trace in the log today: the counter says "2/4" and nobody knows
// which two, or who took them (issue #186 is exactly that report - another ASI plugin stopped
// working and the log had nothing to say).
enum class SiteShape : uint8_t {
	kCall,        // E8 rel32 - the vanilla call we expect at a call site
	kJump,        // E9 rel32 - somebody already redirected this site
	kHotpatch,    // EB F9   - a Win32 hotpatch stub sits at the entry
	kShortJump,   // EB rel8 - a short jump to a handler inside the same function
	kOther,       // anything else: a different opcode, or a longer foreign hook
	kUnreadable,  // fewer readable bytes than a jump needs
};

struct SiteProbe {
	SiteShape shape;
	uintptr_t target; // where the existing jump leads, 0 when there is no rel32 to follow
};

// Pure byte classification: no allocation, no module lookup, so a host test can feed it fixtures.
// Pass explicit siteAddr when probing a stack copy read via SafeReadBytes().
inline SiteProbe ProbeSite(const uint8_t *bytes, size_t available, uintptr_t siteAddr = 0)
{
	if (!bytes || available < 2)
		return { SiteShape::kUnreadable, 0 };
	const uintptr_t base = siteAddr ? siteAddr : reinterpret_cast<uintptr_t>(bytes);
	if (bytes[0] == 0xEB && bytes[1] == 0xF9)
		return { SiteShape::kHotpatch, 0 }; // the far target lives at bytes-5, outside the site
	if (bytes[0] == 0xEB)
		return { SiteShape::kShortJump,
		         base + 2 + static_cast<intptr_t>(static_cast<int8_t>(bytes[1])) };
	if (bytes[0] == 0xE9 || bytes[0] == 0xE8) {
		if (available < 5)
			return { SiteShape::kUnreadable, 0 };
		uint32_t urel = 0;
		for (int i = 0; i < 4; ++i)
			urel |= static_cast<uint32_t>(bytes[1 + i]) << (8 * i);
		const int32_t rel = static_cast<int32_t>(urel);
		return { bytes[0] == 0xE9 ? SiteShape::kJump : SiteShape::kCall,
		         base + 5 + static_cast<intptr_t>(rel) };
	}
	return { SiteShape::kOther, 0 };
}

// Once-per-site gate: install paths run several times (Reset, re-init), and a line per attempt
// would bury the first one. Bounded on purpose - past the table, later sites stay quiet rather
// than flood the log. The caller owns the lock; this type is not thread-safe by itself.
struct SiteNoteTable {
	uintptr_t seen[16]{};
	size_t    used{};

	bool Claim(uintptr_t site)
	{
		if (!site)
			return false;
		for (size_t i = 0; i < used; ++i)
			if (seen[i] == site)
				return false;
		if (used >= sizeof(seen) / sizeof(seen[0]))
			return false;
		seen[used++] = site;
		return true;
	}
};

inline const char *SiteShapeNote(SiteShape shape)
{
	switch (shape) {
	case SiteShape::kCall:       return "vanilla call";
	case SiteShape::kJump:       return "already redirected";
	case SiteShape::kHotpatch:   return "Win32 hotpatch stub";
	case SiteShape::kShortJump:  return "short jump";
	case SiteShape::kOther:      return "unrecognised opcode";
	case SiteShape::kUnreadable: return "unreadable bytes";
	}
	return "unknown";
}

} // namespace mc
