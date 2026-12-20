// Standalone x86 test. From the repo root in an MSVC Native Tools prompt, run
// cl /std:c++20 /EHsc /O2 /W4 /WX /DNOMINMAX /Isrc tests\geometry_prelight.cpp && geometry_prelight.exe
#ifdef NDEBUG
#error This test requires assertions
#endif
#include "gfx/d3d11_device9.h"

#include <cassert>
#include <cstdio>
#include <limits>
#include <new>

namespace mc::gfx {
class MeshRecorder {
public:
	uint64_t frame = 1;
	uint32_t uploads = 0;
	CanonicalRigidVertex vertex{}, second{};

	uint64_t CurrentFrameId() const { return frame; }
	bool RecordRetainedUploadMesh(uint32_t, const CanonicalRigidVertex *data, uint32_t count,
	                              uint32_t, const uint32_t *, uint32_t)
	{
		assert(data && count >= 3);
		second = data[1];
		vertex = data[0];
		++uploads;
		return true;
	}
};
}

// Substitute only the device at the cache boundary. No game or presentation thread required.
#define ProxyD3D11Device9 MeshRecorder
#include "retained/geometry_cache.cpp"
#undef ProxyD3D11Device9

namespace mc {
struct Building {
	rw::RpGeometry geom{};
	rw::CDNGeomExtension colors{};
};

bool externalLighting = false;
int changed = 0, unchanged = 0;
void DebugDeepRecordPrelight(PrelightEvent e)
{
	if (e == PrelightEvent::NativeChanged) ++changed;
	if (e == PrelightEvent::NativeUnchanged) ++unchanged;
}

bool SafeReadBytes(const void *src, void *dst, size_t size)
{
	if (src != reinterpret_cast<const void *>(gta::kExtraVertColPluginOff) || size != sizeof(int32_t)) return false;
	const int32_t offset = offsetof(Building, colors);
	memcpy(dst, &offset, size);
	return true;
}

bool sim::IsBuildingDnExternalMod() { return externalLighting; }
void retained::FlushLeafCaptureBatch() {}
JobSystem &JobSystem::Instance() { static JobSystem pool; return pool; }
void JobSystem::Shutdown() {}
void JobSystem::ParallelFor(uint32_t count, uint32_t, RangeFn fn, void *ctx) { fn(0, count, ctx); }
}

static void CheckPackedNormals()
{
	using namespace mc;
	const auto encode = [](float v) {
		v = (std::clamp)(v, -1.0f, 1.0f);
		return static_cast<uint32_t>(static_cast<int32_t>(v * 511.0f + (v >= 0.0f ? 0.5f : -0.5f))) & 0x3FFu;
	};
	SYSTEM_INFO si{};
	GetSystemInfo(&si);
	const auto page = si.dwPageSize;
	auto *memory = static_cast<uint8_t *>(VirtualAlloc(nullptr, 2u * page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	assert(memory);
	DWORD oldProtect = 0;
	assert(VirtualProtect(memory + page, page, PAGE_NOACCESS, &oldProtect));
	constexpr uint32_t count = 7;
	auto *normals = ::new (memory + page - count * sizeof(rw::RwV3d)) rw::RwV3d[count];
	rw::RwV3d positions[count]{};
	gfx::CanonicalRigidVertex packed[count]{};
	retained::VertexPackCtx ctx{positions, normals, nullptr, nullptr, nullptr, nullptr, packed};
	packed[0].packedNormal = 0xDEADBEEFu;
	for (int step = -511; step <= 511; ++step) {
		const float edge = (static_cast<float>(step) + 0.5f) / 511.0f;
		const float inf = std::numeric_limits<float>::infinity();
		normals[1] = {edge, -edge, -0.0f};
		normals[2] = {nextafterf(edge, -inf), nextafterf(edge, inf), edge};
		normals[3] = {inf, -inf, 0.0f};
		normals[4] = {1.0f, -2.0f, edge};
		normals[5] = {-1.0f, 2.0f, -edge};
		normals[6] = {edge, -edge, 1.0f};
		retained::PackVertRange(1, count, &ctx);
		for (uint32_t i = 1; i < count; ++i) {
			const auto &n = normals[i];
			assert(packed[i].packedNormal == (encode(n.x) | (encode(n.y) << 10u) | (encode(n.z) << 20u)));
		}
	}
	assert(packed[0].packedNormal == 0xDEADBEEFu);
	ctx.normals = nullptr;
	retained::PackVertRange(count - 1, count, &ctx);
	assert(packed[count - 1].packedNormal == 0u);
	VirtualFree(memory, 0, MEM_RELEASE);
}

static void CheckExtractedBounds()
{
	using namespace mc;
	uint16_t indices[258];
	for (uint32_t i = 0; i < 258u; i += 3u) {
		indices[i] = 0;
		indices[i + 1u] = 1;
		indices[i + 2u] = 7;
	}
	struct { rw::RpMeshHeader header; rw::RpMesh mesh; } meshes{{0, 1, 1, 3, 0}, {indices, 3, nullptr}};
	rw::RwV3d positions[] = {{-2, -4, -6}, {2, 4, 6}, {80, 80, 80}};
	rw::RwRGBA day[] = {{12, 7, 4, 255}, {12, 7, 4, 254}, {12, 7, 4, 0}};
	rw::RpMorphTarget morph{};
	morph.verts = positions;
	Building building;
	auto &geom = building.geom;
	geom.mesh = &meshes.header;
	geom.morphTarget = &morph;
	geom.flags = rw::kRpGeomPrelit;
	geom.numVertices = 3;
	geom.preLitLum = day;
	gfx::MeshRecorder dev;
	retained::GeometryCache cache;
	for (const uint32_t indexCount : {3u, 258u}) {
		meshes.header.totalIndicesInMesh = meshes.mesh.numIndices = indexCount;
		for (const uint8_t alpha : {uint8_t{254}, uint8_t{255}}) {
			day[1].a = alpha;
			const auto *entry = cache.GetOrExtract(&dev, &geom, false);
			assert(entry && entry->submeshes.size() == 1 && entry->totalIndices == indexCount);
			const auto &submesh = entry->submeshes[0];
			assert(submesh.hasVertexAlpha == (alpha < 255));
			const auto &s = submesh.localSphere;
			assert(s[0] == 0.0f && s[1] == 0.0f && s[2] == 0.0f && s[3] == sqrtf(56.0f) + 0.05f);
			cache.Clear();
		}
	}
	geom.preLitLum = nullptr;
	const auto *entry = cache.GetOrExtract(&dev, &geom, false);
	assert(entry && !entry->submeshes[0].hasVertexAlpha);
}

int main()
{
	CheckPackedNormals();
	CheckExtractedBounds();
	using namespace mc;
	uint16_t indices[] = {0, 1, 2};
	struct { rw::RpMeshHeader header; rw::RpMesh mesh; } meshes{{0, 1, 1, 3, 0}, {indices, 3, nullptr}};
	rw::RwV3d positions[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
	rw::RpMorphTarget morph{};
	morph.verts = positions;
	rw::RwRGBA live[3]{}, day[3]{}, night[3]{};
	live[0] = {16, 16, 16, 255};
	day[0] = {224, 224, 224, 255};
	night[0] = {64, 64, 64, 255};
	// A partial extension must not require a day pointer to read the available table.
	const auto onlyNight = retained::ComputeFastGeomHash(positions, nullptr, night, nullptr, 3);
	assert(onlyNight != retained::ComputeFastGeomHash(positions, nullptr, nullptr, nullptr, 3));
	Building building;
	auto &geom = building.geom;
	geom.mesh = &meshes.header;
	geom.morphTarget = &morph;
	geom.flags = rw::kRpGeomPrelit;
	geom.numVertices = 3;
	geom.preLitLum = live;
	building.colors.dayColTable = day;
	building.colors.nightColTable = night;

	gfx::MeshRecorder dev;
	retained::GeometryCache cache;
	auto check = [&](bool dn, bool hasNight, uint32_t red) {
		const auto *cg = cache.GetOrExtract(&dev, &geom, dn);
		assert(cg && cg->hasDayNight == hasNight);
		assert((dev.vertex.dayCol & 255u) == red);
		if (hasNight) assert((dev.vertex.nightCol & 255u) == 64);
		assert(!cache.PeekCached(&geom, dev.frame, !dn));
		++dev.frame;
	};
	check(false, false, 16);
	assert(cache.PeekCached(&geom, dev.frame, false));
	check(false, false, 16);
	assert(dev.uploads == 1);
	for (int i = 0; i < 5; ++i) {
		check(true, true, 224);
		geom.lockedSinceLastInst = (i % 2) ? 8 : 0;
		check(false, false, 16);
		geom.lockedSinceLastInst = 0;
	}

	// A native instance can still need the prelight update after a retained upload.
	// Reusing immutable day/night buffers must not consume that update.
	check(true, true, 224);
	const auto before = dev.uploads;
	geom.lockedSinceLastInst = rw::kPrelightLock;
	cache.BeforeNativeInstance(&geom);
	if (!cache.PeekCached(&geom, dev.frame, true)) {
		printf("FAIL pending native prelight forces a retained cache miss\n");
		return 1;
	}
	check(true, true, 224);
	assert(dev.uploads == before && geom.lockedSinceLastInst == rw::kPrelightLock);
	geom.lockedSinceLastInst |= 2;
	assert(!cache.PeekCached(&geom, dev.frame, true));
	geom.lockedSinceLastInst = 0;
	check(false, false, 16);

	// A zeroed night table still selects the day table. A late mod must switch to live colors
	// even if those initially match the day table and the mesh serial never changes.
	night[0] = {};
	check(true, false, 224);
	externalLighting = true;
	live[0] = day[0];
	assert(!cache.PeekCached(&geom, dev.frame, true));
	check(true, false, 224);
	live[0].r = 192;
	dev.frame += 3;
	assert(!cache.PeekCached(&geom, dev.frame, true));
	check(true, false, 192);

	// A client pass can consume the prelight lock before a delegated render callback.
	// No mesh serial change is required, and a partial update may miss every sampled vertex.
	static constexpr int kVerts = 967;
	static rw::RwV3d treePositions[kVerts]{};
	static rw::RwRGBA colors[kVerts]{};
	morph.verts = treePositions;
	geom.preLitLum = colors;
	geom.numVertices = kVerts;
	geom.flags |= rw::kRpGeomTextured;
	cache.Clear();
	colors[0] = colors[1] = {110, 110, 110, 255};
	check(false, false, 110);
	g_manualTrace = true;
	auto nativePass = [&] {
		geom.lockedSinceLastInst = rw::kPrelightLock;
		cache.BeforeNativeInstance(&geom);
		assert(geom.lockedSinceLastInst == rw::kPrelightLock);
		geom.lockedSinceLastInst = 0;
	};
	colors[0] = {15, 15, 15, 255};
	nativePass();
	if (cache.PeekCached(&geom, dev.frame, false)) {
		printf("FAIL retained color after native update is %u instead of 15\n", dev.vertex.dayCol & 255u);
		return 1;
	}
	check(false, false, 15);
	const auto nightUploads = dev.uploads;
	nativePass();
	check(false, false, 15);
	assert(dev.uploads == nightUploads && cache.PeekCached(&geom, dev.frame, false));
	colors[1] = colors[0];
	nativePass();
	check(false, false, 15);
	assert(changed == 2 && unchanged == 1);
	if ((dev.second.dayCol & 255u) != 15u) {
		printf("FAIL sparse color update lost after native pass\n");
		return 1;
	}
}
