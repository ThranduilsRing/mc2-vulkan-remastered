// Trigger paths: mclib/terrtxm.*, mclib/mapdata.cpp.
// The overlay half of a vertex's texture word and the cement flags of a terrain tile. The bodies under test are source slices
// of the production files (tests/unit/CMakeLists.txt); only the classes around them are doubles, because the real ones need a device.
#include "dstd.h"
#include "doctest.h"

#include <array>
#include <vector>

#define USE_TRANSITIONS
#define gosASSERT(condition) REQUIRE((condition))

namespace terrain_overlay_handles {
#include "terrain_texture_constants.inc"

enum Overlays { INVALID_OVERLAY = -1, DirtRoad, PavedRoad };
constexpr DWORD kNoOverlay = 0xffff;    // overlayInfo of a tile without one
constexpr long kTransition = 50;        // the slot createTransition hands out

struct TerrainTextures {
	struct Type { long baseTXMIndex; };
	struct Overlay { long baseTXMIndex, numTextures; };

	long numTypes = 32;
	std::array<Type, 32> types{};
	std::array<TerrainTXM, 64> textures{};
	long numOverlays = 2;
	std::array<Overlay, 2> overlays{Overlay{100, 10}, Overlay{110, 5}};
	long firstTransition = -1;
	int transitionsMade = 0;

	TerrainTextures () { for (long i = 0; i < numTypes; ++i) types[i].baseTXMIndex = i; }
	long createTransition (DWORD, DWORD) { ++transitionsMade; return kTransition; }

	long getOverlayHandle (Overlays id, int Offset);
	void getOverlayInfoFromHandle (long handle, Overlays& kind, DWORD& tileOffset);
	long setTexture (DWORD typeInfo, DWORD overlayInfo);
};

struct PostcompVertex { DWORD textureData; long terrainType; };
using PostcompVertexPtr = PostcompVertex*;

struct Terrain {
	static inline long realVerticesMapSide = 4, blocksMapSide = 1, verticesBlockSide = 4;
	static inline TerrainTextures* terrainTextures = nullptr;
};

struct MapData {
	PostcompVertexPtr blocks = nullptr;
	std::vector<std::array<long, 3>> retextured;    // the setTerrain calls

	void setTerrain (long row, long col, int type) { retextured.push_back({row, col, type}); }
	void setOverlayTile (long block, long vertex, long offset);
	void setOverlay (long row, long col, Overlays kind, DWORD tileOffset);
	long getTerrain (long row, long col);
	void getOverlay (long row, long col, Overlays& kind, DWORD& tileOffset);
};

#include "terrain_texture_handles.inc"
#include "vertex_overlay.inc"

DWORD corners (DWORD v0, DWORD v1, DWORD v2, DWORD v3) { return v0 | v1 << 8 | v2 << 16 | v3 << 24; }
}

using namespace terrain_overlay_handles;

TEST_CASE("TerrainOverlay/a handle gives its overlay kind and tile")
{
	TerrainTextures textures;
	struct Row { DWORD slot; Overlays kind; DWORD offset; };
	const Row rows[] = {
		{99, INVALID_OVERLAY, 0xffffffff}, {100, DirtRoad, 0}, {109, DirtRoad, 9}, {110, PavedRoad, 0},
		{114, PavedRoad, 4}, {115, INVALID_OVERLAY, 0xffffffff}, {0xffff, INVALID_OVERLAY, 0xffffffff},
	};
	for (const auto& row : rows)
		for (const DWORD baseTexture : {0x0000u, 0x1234u})
		{
			CAPTURE(row.slot);
			Overlays kind = PavedRoad;
			DWORD offset = 77;
			textures.getOverlayInfoFromHandle(static_cast<long>(row.slot << 16 | baseTexture), kind, offset);
			CHECK(kind == row.kind);
			CHECK(offset == row.offset);
		}
}

TEST_CASE("TerrainOverlay/a vertex keeps its base texture and gives back the overlay it was set to")
{
	TerrainTextures textures;
	Terrain::terrainTextures = &textures;
	std::array<PostcompVertex, 16> vertices{};
	for (DWORD i = 0; i < 16; ++i)
		vertices[i].textureData = 0xffff0000 | (0x40 + i);
	MapData map;
	map.blocks = vertices.data();

	Overlays kind = DirtRoad;
	DWORD offset = 77;
	map.getOverlay(2, 1, kind, offset);
	CHECK(kind == INVALID_OVERLAY);
	CHECK(offset == 0xffffffff);

	map.setOverlay(2, 1, PavedRoad, 3);
	map.getOverlay(2, 1, kind, offset);
	CHECK(kind == PavedRoad);
	CHECK(offset == 3);
	for (DWORD i = 0; i < 16; ++i)
		CHECK(vertices[i].textureData == ((i == 9 ? 113u << 16 : 0xffff0000u) | (0x40 + i)));

	map.setOverlay(2, 1, INVALID_OVERLAY, 0);
	map.getOverlay(2, 1, kind, offset);
	CHECK(kind == INVALID_OVERLAY);
	CHECK(offset == 0xffffffff);
	CHECK(vertices[9].textureData == (0xffff0000u | 0x49u));

	// Terrain type -1: keep the type, choose the textures again.
	CHECK(map.retextured == std::vector<std::array<long, 3>>{{2, 1, -1}, {2, 1, -1}});
	Terrain::terrainTextures = nullptr;
}

TEST_CASE("TerrainCement/which terrain types are cement")
{
	for (const DWORD type : {0, 9, 11, 12, 21, 255})
		CHECK_FALSE(isCementType(type));
	for (const DWORD type : {10, 13, 16, 20})
		CHECK(isCementType(type));
}

TEST_CASE("TerrainCement/flags of a tile follow its four corners and the overlay")
{
	constexpr DWORD solid = MC2_TERRAIN_CEMENT_FLAG, blended = MC2_TERRAIN_CEMENT_FLAG | MC2_TERRAIN_ALPHA_FLAG;
	TerrainTextures textures;
	auto flagsOf = [&](DWORD typeInfo, DWORD overlayInfo, long slot) {
		for (auto& texture : textures.textures)
			texture.flags = 0xff;
		CHECK(textures.setTexture(typeInfo, overlayInfo) == slot);
		return textures.textures[slot].flags;
	};

	// One type and no overlay, or no cement at all: the type's own texture.
	CHECK(flagsOf(corners(13, 13, 13, 13), kNoOverlay, 13) == solid);
	CHECK(flagsOf(corners(3, 3, 3, 3), kNoOverlay, 3) == 0);
	CHECK(flagsOf(corners(3, 4, 5, 6), kNoOverlay, 3) == 0);
	CHECK(textures.transitionsMade == 0);
	CHECK(textures.firstTransition == -1);

	// Everything else is a transition; it is opaque only when all four corners are cement.
	CHECK(flagsOf(corners(10, 13, 20, 10), kNoOverlay, kTransition) == solid);
	CHECK(textures.firstTransition == kTransition);
	CHECK(flagsOf(corners(3, 13, 20, 10), kNoOverlay, kTransition) == blended);
	CHECK(flagsOf(corners(10, 3, 20, 10), kNoOverlay, kTransition) == blended);
	CHECK(flagsOf(corners(10, 13, 3, 10), kNoOverlay, kTransition) == blended);
	CHECK(flagsOf(corners(10, 13, 20, 3), kNoOverlay, kTransition) == blended);
	CHECK(flagsOf(corners(3, 3, 3, 3), 100, kTransition) == blended);
	CHECK(flagsOf(corners(13, 13, 13, 13), 100, kTransition) == solid);
	CHECK(textures.transitionsMade == 7);
}
