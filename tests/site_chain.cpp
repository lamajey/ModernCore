// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for the inline-jump chaining decision in PatchTrampoline.
#include "core/site_chain_policy.h"

#include <cstdint>
#include <cstdio>

using mc::CanChainOntoInlineJump;

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

int main()
{
	const uintptr_t site = 0x005D9900u;

	// The normal case: another module placed a working detour we can call through.
	Check(CanChainOntoInlineJump(site, 0x10040000u, true), "a detour into executable memory is chained");

	// A relocation of zero would make the trampoline call itself.
	Check(!CanChainOntoInlineJump(site, 0u, true), "a null destination is never chained");
	Check(!CanChainOntoInlineJump(site, site, true), "a jump back to its own site is never chained");

	// The case that used to be chained blindly: byte 0xE9 that is not a real jump, so the destination is
	// data, a heap block, or nothing mapped at all. Chaining there handed every call to a garbage address.
	Check(!CanChainOntoInlineJump(site, 0x00A00000u, false), "a destination that is not executable code is refused");
	Check(!CanChainOntoInlineJump(site, 0u, false), "and so is a null destination that is not executable");

	if (g_fails) {
		std::printf("Site chain policy: %d FAIL(s)\n", g_fails);
		return 1;
	}
	std::printf("Site chain policy: PASS\n");
	return 0;
}
