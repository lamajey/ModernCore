// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/core/rw_types.h"
#include "../src/retained/ped_skin_pack.h"

#include <limits>
#include <stdio.h>
#include <stdlib.h>

using namespace mc::rw;
using namespace mc::retained;

static int g_fails = 0;
#define CHECK(expr) do { if (!(expr)) { printf("[FAIL] line %d: %s\n", __LINE__, #expr); ++g_fails; } } while (0)

int main()
{
	// 1. Child RwFrame dirty check must observe root->privateFlags bit 0 (RwFrameGetLTM 0x007F0990).
	RwFrame root{};
	RwFrame child{};
	root.root  = &root;
	child.root = &root;

	root.object.privateFlags  = 0x00u;
	child.object.privateFlags = 0x00u;
	CHECK(IsFrameLtmClean(&root));
	CHECK(IsFrameLtmClean(&child));

	// RwFrameUpdateObjects(root) sets bits 0..3 on root only, leaving child->privateFlags == 0.
	root.object.privateFlags = 0x0Fu;
	CHECK(!IsFrameLtmClean(&root));
	CHECK(!IsFrameLtmClean(&child));

	// Root bit 0 only (hierarchy dirty) must also force LTM sync on child.
	root.object.privateFlags = 0x01u;
	CHECK(!IsFrameLtmClean(&child));

	// Clean root with locally dirty child (bit 2) must force LTM sync on child.
	root.object.privateFlags  = 0x00u;
	child.object.privateFlags = 0x04u;
	CHECK(IsFrameLtmClean(&root));
	CHECK(!IsFrameLtmClean(&child));

	// Null root pointer falls back to inspecting the frame itself.
	child.root = nullptr;
	child.object.privateFlags = 0x00u;
	CHECK(IsFrameLtmClean(&child));
	child.object.privateFlags = 0x01u;
	CHECK(!IsFrameLtmClean(&child));

	// 2. Single used-bone rigid skinning (maxWeights==1, numUsedBones==1) must use usedBoneList[0].
	{
		const float rawW[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const uint8_t used[1] = { 17u };
		uint32_t pw = 0u, pb = 0u;
		PackSkinVertexWeights(rawW, 0u, 1u, 32u, 1u, used, pw, pb);
		CHECK(pw == 255u);
		CHECK(pb == 17u);
	}

	// 3. maxWeights==2 must ignore uninitialized huge/NaN tail weights in slots 2..3.
	{
		const float rawW[4] = { 0.6f, 0.4f, 1e20f, std::numeric_limits<float>::quiet_NaN() };
		const uint32_t rawIdx = 5u | (8u << 8u) | (0u << 16u) | (1u << 24u);
		uint32_t pw = 0u, pb = 0u;
		PackSkinVertexWeights(rawW, rawIdx, 2u, 32u, 20u, nullptr, pw, pb);
		CHECK((pw & 0xFFu) == 153u);
		CHECK(((pw >> 8u) & 0xFFu) == 102u);
		CHECK(((pw >> 16u) & 0xFFu) == 0u);
		CHECK(((pw >> 24u) & 0xFFu) == 0u);
		CHECK((pb & 0xFFu) == 5u);
		CHECK(((pb >> 8u) & 0xFFu) == 8u);
		CHECK(((pb >> 16u) & 0xFFu) == 0u);
		CHECK(((pb >> 24u) & 0xFFu) == 0u);
	}

	// 4. Out-of-range bone indices & NaN weights are stripped before renormalization.
	{
		const float rawW[4] = { 0.25f, 0.5f, 0.25f, std::numeric_limits<float>::infinity() };
		const uint32_t rawIdx = 3u | (99u << 8u) | (7u << 16u) | (2u << 24u);
		uint32_t pw = 0u, pb = 0u;
		PackSkinVertexWeights(rawW, rawIdx, 4u, 32u, 20u, nullptr, pw, pb);
		CHECK((pw & 0xFFu) == 128u);
		CHECK(((pw >> 8u) & 0xFFu) == 0u);
		CHECK(((pw >> 16u) & 0xFFu) == 128u);
		CHECK(((pw >> 24u) & 0xFFu) == 0u);
		CHECK((pb & 0xFFu) == 3u);
		CHECK(((pb >> 16u) & 0xFFu) == 7u);
	}

	// 5. Stock vs foreign RpSkinD3D9AtomicAllInOneNode privateData callbacks.
	{
		const uintptr_t stock[7] = { 0x00756DF0u, 0x007C8600u, 0x007C8060u, 0x007C8100u, 0x007C8200u, 0u, 0u };
		CHECK(AreSkinPipelineCallbacksStock(stock));
		uintptr_t foreign[7] = { 0x00756DF0u, 0x007C8600u, 0x51CA1234u, 0u, 0u, 0u, 0u };
		CHECK(!AreSkinPipelineCallbacksStock(foreign));
		CHECK(AreSkinPipelineCallbacksStock(nullptr));
	}

	if (g_fails == 0) printf("[PASS] ped_skin_capture\n");
	return g_fails ? 1 : 0;
}
