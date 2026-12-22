// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {

// 0x554992 sends occluded entities through the ordinary queue even in a near or forward sector.
inline bool ShouldRequestSectorModel(bool nearOrFacing, bool loaded, bool occluded,
                                     uint8_t &loadingPriority, int32_t pending)
{
	if (nearOrFacing && (loaded || !occluded)) {
		if (!loaded) loadingPriority = 1u;
		return true;
	}
	return !loadingPriority || pending < 1;
}

// GTA SA 1.0 US CEntity::m_pRwObject and CBaseModelInfo::m_pRwObject. An uninstanced
// model can still be rendered immediately if its shared geometry is already resident.
inline bool ReplayEntityResident(const uint8_t *entity, int id, void *const *models, int32_t count, const void *activeTable)
{
	if (*reinterpret_cast<void *const *>(entity + 0x18)) return true;
	// The capacity probe and sector scan read different instructions, which can be patched independently.
	if (!models || models != activeTable || id < 0 || id == 0xFFFF || id >= count) return false;
	const auto *mi = static_cast<const uint8_t *>(models[id]);
	return reinterpret_cast<uintptr_t>(mi) >= 0x10000u && *reinterpret_cast<void *const *>(mi + 0x1C);
}

// Replay needs a wider draw list, but a synchronous load can drain every speculative request.
template <typename Check>
inline bool InStreamingView(bool &wideScan, bool &widePhase, Check onScreen)
{
	const bool scan = wideScan, phase = widePhase;
	wideScan = widePhase = false;
	const bool visible = onScreen();
	wideScan = scan;
	widePhase = phase;
	return visible;
}

// samp.dll hooks CRenderer::AddEntityToRenderList, drops server objects there and pre-renders them itself, but only
// while they are inside the real frustum. An object kept only by the replay guard then gets no PreRender at all and
// its 2dfx lights go out. Returns true when the caller has to treat such an object as off-screen, like vanilla does.
template <typename Add, typename Listed, typename OnScreen>
inline bool AddOrKeepOffscreen(bool hasPreRenderEffects, Add add, Listed listed, OnScreen onScreen)
{
	if (!hasPreRenderEffects) {
		add();
		return false;
	}
	const auto before = listed();
	add();
	return listed() == before && !onScreen();
}

// Ordinary map requests are consumed on a later streaming tick. A client 038B inside
// the current draw would drain them synchronously along with its own urgent requests.
struct SectorHandoff {
	static constexpr unsigned kCapacity = 256;
	uint16_t models[kCapacity];
	unsigned count = 0;
	bool overflow = false;

	int32_t Pending(int32_t queued) const
	{
		return !queued && count ? 1 : queued;
	}

	template <typename Request>
	void Flush(Request request)
	{
		const auto n = count;
		count = 0;
		for (unsigned i = 0; i < n; ++i) request(models[i], 0);
	}

	template <typename Request>
	bool Hold(int id, unsigned type, unsigned state, Request request)
	{
		// Only unloaded buildings and dummies. Existing priority, residency and script requests stay native.
		if (overflow || state || (type != 1 && type != 5) || id < 0 || id >= 0xFFFF) return false;
		if (count == kCapacity) {
			overflow = true;
			Flush(request);
			return false;
		}
		models[count++] = static_cast<uint16_t>(id);
		return true;
	}
};
inline thread_local SectorHandoff *g_sectorHandoff = nullptr; // [SimThread] Scoped to one outer idle call.

// Installs SSE2 CCamera::IsSphereVisible, FLA-safe fused CEntity::GetIsOnScreen,
// prefetched trig-free CRenderer::ScanSectorList / ScanBigBuildingList / SetupBigBuildingVisibility,
// and finger-indexed CLinkList<AlphaObjectInfo>::InsertSorted (0x733910).
void  InstallRendererOpt(bool retainedReady = true);
void  SetRendererOptWidePhase(bool active);
int   InstallRendererPreAndInsertOpt(uintptr_t modelInfoPtrs, bool unsignedId, void *insertSortedFn);
void *GrowAlphaLinkFreeList(void *listVoid);

} // namespace mc::sim
