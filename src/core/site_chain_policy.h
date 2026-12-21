// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// A site that already starts with E9 is chained onto, not overwritten: the other module keeps its hook
// and our trampoline calls through it. The three other prologue forms (EB F9 hotpatch, push+ret and
// jmp [mem32]) already refuse to chain onto a destination that is not executable code; the E9 form did
// not, so a site whose first byte only looked like a jump - data, or a prologue byte that happens to be
// E9 - sent every call through this module to a garbage address.
constexpr bool CanChainOntoInlineJump(uintptr_t site, uintptr_t target, bool targetIsExecutable)
{
	return target != 0u && target != site && targetIsExecutable;
}

} // namespace mc
