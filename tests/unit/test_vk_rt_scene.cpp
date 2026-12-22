// RT scene registry logic (vk_rt_scene.h Vulkan-free half): record keys and ordinals, the drop rules that keep the 24-bit custom index equal to the raster
// object ID, the prop transform into MC2 world, the terrain surface the BLAS traces (coarse and 4x fine) and its chunking, and the packet index rebase.
#include "doctest.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#define MC2_RT_PURE_ONLY
#include "vk_rt_scene.h"
#include "mover_hidden_keys.h"
#include "terrain_diagonal.h"
#include "../../RenderCore/gpu_abi/GpuStaticPropInstance.h"

using namespace mc2vk::rt::scene;

TEST_CASE("PERF-52 tree snapshot shares geometry and preserves placement and material rows") {
    struct Instance {
        uint8_t mask;
        uint64_t accelerationStructureReference;
        int translation, customIndex, firstRow;
    };
    const std::vector<Instance> scene{{kMaskMover, 1}, {kMaskStatic, 2},
        {kMaskTree, 3, 10, 11, 12}, {kMaskTree, 3, -10, 13, 12},
        {kMaskTree | kMaskCutout, 4, 20, 14, 21}};
    std::vector<Instance> trees;
    auto rest = [](uint64_t a) { return a == 3 ? 30 : a; };
    REQUIRE(collectTreeInstances(scene, rest, trees));
    REQUIRE(trees.size() == 3);
    CHECK(trees[0].accelerationStructureReference == 30);
    CHECK(trees[1].accelerationStructureReference == 30);
    CHECK(trees[1].translation == -10);
    CHECK(trees[1].customIndex == 13);
    CHECK(trees[1].firstRow == 12);
    CHECK(trees[2].mask == kMaskTree);
    CHECK(trees[2].firstRow == 21);
    CHECK(trees[2].accelerationStructureReference == 4);
    CHECK_FALSE(collectTreeInstances(scene, [](uint64_t a) { return a == 4 ? 0 : a; }, trees));
    CHECK(trees.empty());
    REQUIRE(collectTreeInstances(scene, rest, trees));
    CHECK(collectTreeInstances({}, rest, trees));
    CHECK(trees.empty());
}

namespace {
void model(float tx, float ty, float tz, float out[16]) {
    for (int i = 0; i < 16; ++i) out[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    out[3] = tx;
    out[7] = ty;
    out[11] = tz;
}
}  // namespace

TEST_CASE("rt scene: a second mover TLAS build in one frame never overwrites the instance buffer the first build reads") {
    CHECK_FALSE(moverInstancesNeedFresh(64, 10, 41, 42));   // first build of the frame: the slot's buffer is free to rewrite
    CHECK(moverInstancesNeedFresh(64, 10, 42, 42));         // same frame (publish dirtied the TLAS): fresh buffer
    CHECK(moverInstancesNeedFresh(8, 10, 41, 42));          // growth
    CHECK_FALSE(moverInstancesNeedFresh(64, 10, UINT64_MAX, 0));   // never written
}

TEST_CASE("rt scene: demand requires capability and a registered consumer") {
    Demand d;
    CHECK_FALSE(d.needed(false));
    CHECK_FALSE(d.needed(true));
    d.set(Consumer::SelfTest, true);
    CHECK_FALSE(d.needed(false));
    CHECK(d.needed(true));
    CHECK_FALSE(d.set(Consumer::SelfTest, true));   // registration is idempotent
    CHECK(d.set(Consumer::SelfTest, false));        // losing demand invalidates terrain too
    CHECK_FALSE(d.set(Consumer::SelfTest, false));  // an already idle scene stays idle
    CHECK_FALSE(d.needed(true));
}

TEST_CASE("rt scene: sun consumer coexists with selftest and excludes unsafe casters") {
    Demand d;
    d.set(Consumer::SunShadows, true);
    d.set(Consumer::SelfTest, true);
    CHECK_FALSE(d.set(Consumer::SelfTest, false));
    CHECK(d.needed(true));
    CHECK(d.set(Consumer::SunShadows, false));
    CHECK_FALSE(d.needed(true));
    CHECK(sunPropEligible(0, true));
    CHECK(sunPropEligible(1, true));
    CHECK_FALSE(sunPropEligible(4, true)); // RT has no sway parity
    CHECK_FALSE(sunPropEligible(0, false)); // delayed material feed is not opaque proof
    CHECK((kMaskSunProp & (kMaskStatic | kMaskMover)) == 0);
    CHECK(tlasKeepsInstance(kMaskStatic | kMaskSunProp, true));    // a sun-only TLAS keeps what the 0x0E ray can hit
    CHECK(tlasKeepsInstance(kMaskMover, true));
    CHECK_FALSE(tlasKeepsInstance(kMaskStatic, true));             // terrain and the untextured/other statics: dead for the sun ray
    CHECK(tlasKeepsInstance(kMaskStatic, false));                  // the self-test keeps every instance
    float placement[16];
    model(0, 0, 0, placement);
    const PropPlacement props[] = {{1, 0x100001, placement, 4}, {1, 0x100001, placement, 0}};
    const auto records = buildRecords(props, 0);
    REQUIRE(records.size() == 2);
    CHECK_FALSE(sunPropEligible(records[0].flags, true));
    CHECK(sunPropEligible(records[1].flags, true));
}

TEST_CASE("rt scene: a live rigid leaf is traced once its type holds a BLAS, else the raster map casts it") {
    // fog-shadow-fix-3: the turret's live-only types never reached the static snapshot, so they had no BLAS and cast only into the
    // coarse raster map. Each such type is asked for once; until it is built (or if it is refused) the raster map keeps casting it.
    CHECK(liveLeafTraceable(0, true));
    CHECK(liveLeafTraceable(1, true));
    CHECK_FALSE(liveLeafTraceable(0, false));      // no BLAS yet: raster
    CHECK_FALSE(liveLeafTraceable(4, true));       // alpha-tested sway leaf: raster, like the static sun set
    CHECK(liveTypeWanted(0, false, false));        // the first sighting of a live-only type asks for its BLAS
    CHECK_FALSE(liveTypeWanted(0, false, true));   // asked once per map: a refused build is not retried every frame
    CHECK_FALSE(liveTypeWanted(0, true, false));   // already built
    CHECK_FALSE(liveTypeWanted(4, false, false));  // a sway leaf never enters the movers TLAS
    // Every leaf is either traced or raster-cast: the two rules never both refuse a non-sway leaf that holds a BLAS.
    for (uint32_t flags : {0u, 1u, 2u, 4u, 5u})
        for (bool blas : {false, true}) {
            const bool traced = liveLeafTraceable(flags, blas);
            CHECK(traced == (blas && (flags & 4u) == 0));
        }
}

TEST_CASE("rt scene: live props are their own movers-TLAS mask so the sun gives them the penumbra ring and mechs one hard ray") {
    // rt_sun_shadow.glsl traces mask 0x02 with one ray (mechs, owner 11-28) and mask 0x20 with the 16-ray ring (a turret's soft edge,
    // like the static props); the fog's hard ray uses 0x22.
    CHECK(kMaskMover == 0x02);
    CHECK(kMaskLiveProp == 0x20);
    CHECK((kMaskLiveProp & (kMaskStatic | kMaskMover | kMaskSunProp | kMaskCutout | kMaskTree)) == 0);
    // sunMoversPresent: bit 1 mechs, bit 2 live props; each ray kind skips its traversal when its set is empty.
    CHECK(sunMoversPresentBits(false, true, 3, 3) == 0u);                                   // no TLAS: nothing to trace
    CHECK(sunMoversPresentBits(true, true, 0, 0) == (kSunMoversMech | kSunMoversLiveProp)); // a dirty TLAS may hold either
    CHECK(sunMoversPresentBits(true, false, 2, 0) == kSunMoversMech);
    CHECK(sunMoversPresentBits(true, false, 0, 5) == kSunMoversLiveProp);
    CHECK(sunMoversPresentBits(true, false, 1, 1) == (kSunMoversMech | kSunMoversLiveProp));
    CHECK(sunMoversPresentBits(true, false, 0, 0) == 0u);
}

TEST_CASE("rt scene: mover mask requires the movers TLAS built this frame") {
    CHECK(moverMaskReady(true, false, true, 2, true, 41, 41));
    CHECK_FALSE(moverMaskReady(true, false, true, 2, true, 40, 41));   // old TLAS boxes: all-set mask
    CHECK_FALSE(moverMaskReady(true, true, true, 2, true, 41, 41));
    CHECK_FALSE(moverMaskReady(false, false, true, 2, true, 41, 41));
    CHECK_FALSE(moverMaskReady(true, false, true, 0, true, 41, 41));
}

TEST_CASE("rt scene: the alpha-cut set is its own instance mask, disjoint from the opaque prop set") {
    CHECK(kMaskSunProp == 0x04);
    CHECK(kMaskCutout == 0x08);
    CHECK((kMaskSunProp & kMaskCutout) == 0);
    CHECK((kMaskSunProp | kMaskCutout) == 0x0C);       // the sun ray's cull mask over the static props
    CHECK(sunPropMask(true, true) == kMaskCutout);     // a type with a NON-OPAQUE geometry joins the alpha-cut set only
    CHECK(sunPropMask(true, false) == kMaskSunProp);   // every geometry OPAQUE: the opaque set, a ray never leaves the traversal
    CHECK(sunPropMask(false, true) == 0);              // not sun-eligible (sway, no materials): no sun bit, whatever its geometry
    CHECK(sunPropMask(false, false) == 0);
    CHECK(tlasKeepsInstance(kMaskStatic | sunPropMask(true, true), true));
    CHECK_FALSE(tlasKeepsInstance(kMaskStatic | sunPropMask(false, true), true));
    for (int cutout = 0; cutout < 2; ++cutout) {        // what each cull mask sees of a sun-eligible prop instance
        const uint8_t m = static_cast<uint8_t>(kMaskStatic | sunPropMask(true, cutout != 0));
        CHECK((m & 0x0C) != 0);                         // the sun ray: both sets
        CHECK(((m & kMaskSunProp) != 0) == (cutout == 0));   // a consumer skipping the alpha test: the opaque set only
        CHECK(((m & kMaskCutout) != 0) == (cutout != 0));
    }
}

TEST_CASE("rt scene: a sun shadow ray traces the eligible props and every mover; a mover's root follows its base bone") {
    CHECK(kMaskSunTrace == 0x0E);                       // the literals rt_sun_shadow.glsl traces: props 0x0C, movers 0x02
    CHECK((kMaskSunTrace & kMaskSunProp) != 0);
    CHECK((kMaskSunTrace & kMaskCutout) != 0);
    CHECK((kMaskSunTrace & kMaskMover) != 0);
    CHECK((kMaskSunTrace & kMaskStatic) == 0);          // terrain and the other static props keep their baked / raster shadow
    alignas(16) uint8_t instances[2 * 64]{}, bones[2 * 64]{};
    *reinterpret_cast<uint32_t*>(instances + 4) = 1;    // instance 0 hangs off bone 1
    *reinterpret_cast<uint32_t*>(instances + 64 + 4) = 5;   // instance 1 names a bone outside the palette
    float* translation = reinterpret_cast<float*>(bones + 64 + 12 * sizeof(float));
    translation[0] = 2.0f; translation[1] = 30.0f; translation[2] = 4.0f;   // Stuff space (x, y up, z)
    float anchor[3] = {};
    REQUIRE(moverAnchor(instances, bones, 2, 2, 0, anchor));
    CHECK(anchor[0] == -2.0f); CHECK(anchor[1] == 4.0f); CHECK(anchor[2] == 30.0f);   // MC2 world (x, y, z up)
    anchor[0] = 7.0f;
    CHECK_FALSE(moverAnchor(instances, bones, 2, 2, 1, anchor));
    CHECK_FALSE(moverAnchor(instances, bones, 2, 2, 2, anchor));
    CHECK_FALSE(moverAnchor(nullptr, bones, 2, 2, 0, anchor));
    CHECK(anchor[0] == 7.0f);                           // a refused lookup leaves the caller's anchor alone
}

TEST_CASE("rt scene: first demand samples current placements and invalidated snapshots rebuild") {
    Demand d;
    float oldModel[16], currentModel[16];
    model(1, 2, 3, oldModel);
    model(4, 5, 6, currentModel);   // the world moved while no consumer existed
    const PropPlacement old{7, 0x100007, oldModel}, current{7, 0x100007, currentModel};
    CHECK_FALSE(d.needed(true));
    d.set(Consumer::SelfTest, true);
    CHECK(d.needed(true));
    CHECK(updateNeeded(false, false));   // no cached generation was recorded without demand
    CHECK(updateNeeded(true, !samePlacement(old, current)));
    CHECK_FALSE(updateNeeded(true, !samePlacement(current, current)));
    d.set(Consumer::SelfTest, false);
    CHECK_FALSE(d.needed(true));
    d.set(Consumer::SelfTest, true);
    CHECK(updateNeeded(false, false));   // unregistering the last consumer invalidates placements
}

TEST_CASE("rt scene: unchanged RT state skips publication despite raster-only writes") {
    float m[16], moved[16];
    model(1, 2, 3, m);
    model(2, 2, 3, moved);
    const PropPlacement p{7, 0x100007, m};
    GpuStaticPropInstance before{};
    for (uint32_t i = 0; i < 16; ++i) before.modelMatrix[i] = m[i];
    before.typeID = 7;
    auto after = before;
    after.actorTint = 42;
    after.flags = 7;
    after.lightDataIndex = 88;
    after.fogRGB[0] = 0.5f;
    after.aRGBHighlight[0] = 1.0f;
    CHECK(samePlacement({before.typeID, p.objectId, before.modelMatrix}, {after.typeID, p.objectId, after.modelMatrix}));
    CHECK(samePlacement(p, {7, 0x100007, m}));
    CHECK_FALSE(samePlacement(p, {8, 0x100007, m}));
    CHECK_FALSE(samePlacement(p, {7, 0x100008, m}));
    CHECK_FALSE(samePlacement(p, {7, 0x100007, moved}));
    CHECK_FALSE(updateNeeded(true, false));   // static snapshot or held off-screen mover TLAS
    CHECK(updateNeeded(true, true));         // geometry, membership or a freshly skinned pose
    CHECK(updateNeeded(false, false));       // empty/invalidated snapshots still publish
    auto row = propMaterialRow({}, 3, 4);
    CHECK(row == propMaterialRow({}, 3, 4));
    row.firstIndex = 6;
    CHECK_FALSE(row == propMaterialRow({}, 3, 4));
}

TEST_CASE("rt scene: prop-row growth invalidates retained mover terrain offsets") {
    CHECK(moverRowsCompatible(20, 20));
    CHECK_FALSE(moverRowsCompatible(20, 21));
    CHECK_FALSE(moverRowsCompatible(21, 20));
    const uint32_t tile = 4;
    CHECK(terrainRowBase(20) + tile != terrainRowBase(21) + tile);
    CHECK(updateNeeded(false, false));   // the retired mover TLAS rebuilds even without new poses
}

TEST_CASE("rt scene: membership deltas keep type IDs and rebuild record ordinals") {
    float a[16], b[16], c[16];
    model(1, 2, 3, a);
    model(4, 5, 6, b);
    model(7, 8, 9, c);
    const PropPlacement before[] = {{7, 0x100007, a}, {7, 0x100007, b}};
    const PropPlacement destroyed[] = {{7, 0x100007, b}};
    const PropPlacement added[] = {{7, 0x100007, b}, {7, 0x100007, c}};
    const auto initial = buildRecords(before, 2);
    const auto removed = buildRecords(destroyed, 2);
    const auto grown = buildRecords(added, 2);
    REQUIRE(initial.size() == 4);
    REQUIRE(removed.size() == 3);
    REQUIRE(grown.size() == 4);
    CHECK(removed[2].key == Key{Kind::StaticProp, 0x100007, 0});
    CHECK(removed[2].transform[3] == -4.0f);
    CHECK(grown[3].key == Key{Kind::StaticProp, 0x100007, 1});
    CHECK(grown[3].transform[3] == -7.0f);
    CHECK(grown[3].typeId == initial[3].typeId);
    CHECK(moverRowsCompatible(4, 4));   // membership changes do not move material rows
    CHECK(buildRecords({}, 2).size() == 2);   // last prop destroyed, terrain stays
    CHECK(deferPropBuild(true, true));       // includes mover-less mission frames
    CHECK_FALSE(deferPropBuild(false, true)); // map load stays blocking
    CHECK_FALSE(deferPropBuild(true, false)); // replacement map geometry stays blocking
}

TEST_CASE("rt scene: a new type changes membership and terrain row offsets together") {
    float m[16];
    model(1, 2, 3, m);
    const PropPlacement props[] = {{7, 0x100007, m}, {8, 0x100008, m}};
    const auto records = buildRecords(props, 1);
    REQUIRE(records.size() == 3);
    CHECK(records[2].typeId == 8);
    CHECK(records[2].key.objectId == 0x100008);
    CHECK_FALSE(moverRowsCompatible(4, 5));
    CHECK(deferPropBuild(true, true));   // new type in the same VBO uses the frame queue
}

TEST_CASE("rt scene: records are keyed by kind, object ID and per-ID ordinal") {
    float a[16], b[16], c[16];
    model(1, 2, 3, a);
    model(4, 5, 6, b);
    model(7, 8, 9, c);
    const PropPlacement props[] = {{7, 0x100002, b}, {3, 0x100001, a}, {7, 0x100002, c}};
    uint32_t dropped = 99;
    const std::vector<Record> r = buildRecords(props, 2, &dropped);
    REQUIRE(r.size() == 5);
    CHECK(dropped == 0);
    CHECK(r[0].key == Key{Kind::Terrain, kTerrainObjectId, 0});
    CHECK(r[1].key == Key{Kind::Terrain, kTerrainObjectId, 1});
    CHECK(r[2].key == Key{Kind::StaticProp, 0x100001, 0});
    CHECK(r[2].typeId == 3);
    CHECK(r[3].key == Key{Kind::StaticProp, 0x100002, 0});
    CHECK(r[3].transform[3] == -4.0f);   // input order decides the ordinal: b first
    CHECK(r[4].key == Key{Kind::StaticProp, 0x100002, 1});
    CHECK(r[4].transform[3] == -7.0f);
    CHECK(r[0].transform[0] == 1.0f);
    CHECK(r[0].transform[5] == 1.0f);
    CHECK(r[0].transform[10] == 1.0f);
    // The same input gives the same keys (stable while the registry is).
    const std::vector<Record> again = buildRecords(props, 2);
    for (size_t i = 0; i < r.size(); ++i) CHECK(again[i].key == r[i].key);
}

TEST_CASE("rt scene: a prop without a recipe, an oversize ID or no matrix is dropped, never aliased") {
    float m[16];
    model(0, 0, 0, m);
    const PropPlacement props[] = {{1, 0, m}, {2, 0x1000000, m}, {3, 0x100003, nullptr}, {4, 0x100004, m}};
    uint32_t dropped = 0;
    const std::vector<Record> r = buildRecords(props, 0, &dropped);
    CHECK(dropped == 3);
    REQUIRE(r.size() == 1);
    CHECK(r[0].key.objectId == 0x100004);
    CHECK(customIndexOf(r[0].key) == 0x100004);   // the custom index is the raster object ID
    CHECK(customIndexFits(0xFFFFFF));
    CHECK_FALSE(customIndexFits(0x1000000));
    CHECK(isMechId(0x10000));
    CHECK(isMechId(0x3FFFF));
    CHECK_FALSE(isMechId(0x100000));   // static props never land in the reserved mover range
    CHECK_FALSE(isMechId(kTerrainObjectId));
}

TEST_CASE("rt scene: the prop transform maps render space (-x, z, y) into MC2 world") {
    float m[16];
    model(10, 20, 30, m);    // render translation (10, 20, 30) = MC2 (-10, 30, 20)
    m[1] = 2.0f;             // render x gets object y
    float t[12];
    propTransform(m, t);
    CHECK(t[3] == -10.0f);
    CHECK(t[7] == 30.0f);
    CHECK(t[11] == 20.0f);
    CHECK(t[0] == -1.0f);
    CHECK(t[1] == -2.0f);
    CHECK(t[6] == 1.0f);    // MC2 y <- render z <- object z
    CHECK(t[9] == 1.0f);    // MC2 z (up) <- render y <- object y
}

TEST_CASE("rt scene: the coarse terrain grid is the vertex heights at 128-unit spacing") {
    const float h[9] = {0, 8, 16, 1, 2, 3, 4, 5, 6};
    TerrainSource t;
    t.mapSide = 3;
    t.halfMap = 128.0f;
    t.heights = h;
    REQUIRE(terrainUsable(t));
    CHECK_FALSE(terrainUsesFine(t));
    CHECK(terrainGridSide(t) == 3);
    CHECK(terrainGridX(t, 0) == -128.0f);
    CHECK(terrainGridX(t, 2) == 128.0f);
    CHECK(terrainGridY(t, 0) == 128.0f);
    CHECK(terrainGridY(t, 2) == -128.0f);
    CHECK(terrainGridHeight(t, 1, 0) == 8.0f);
    CHECK(terrainGridHeight(t, 2, 2) == 6.0f);
    // A bake whose side does not match (mapSide-1)*4+1 is ignored.
    const std::vector<float> fine(8 * 8, 100.0f);
    t.fine = fine.data();
    t.visualSide = 8;
    CHECK_FALSE(terrainUsesFine(t));
    CHECK_FALSE(terrainUsable(TerrainSource{}));
    CHECK(terrainTilesPerSide(TerrainSource{}) == 0);
}

TEST_CASE("rt scene: the fine grid follows hiresNearHeight (coarse triangle, far fade, edge ramp)") {
    const float h[9] = {0, 8, 0, 0, 8, 0, 0, 0, 0};
    const std::vector<float> fine(9 * 9, 100.0f);
    TerrainSource t;
    t.mapSide = 3;
    t.halfMap = 128.0f;
    t.heights = h;
    t.fine = fine.data();
    t.visualSide = 9;
    t.displaceFar = 1.0f;
    REQUIRE(terrainUsesFine(t));
    CHECK(terrainGridSide(t) == 9);
    CHECK(terrainGridX(t, 1) == -96.0f);
    CHECK(terrainGridY(t, 8) == -128.0f);
    CHECK(terrainGridHeight(t, 0, 0) == doctest::Approx(0.0f));     // border: edge ramp 0 -> the coarse surface
    CHECK(terrainGridHeight(t, 2, 0) == doctest::Approx(4.0f));     // u = 0.5 on the h00-h10 edge
    CHECK(terrainGridHeight(t, 4, 4) == doctest::Approx(54.0f));    // hc 8, edge 0.5: 8 + (100 - 8) * 0.5
    t.displaceFar = 0.0f;
    CHECK(terrainGridHeight(t, 4, 4) == doctest::Approx(8.0f));
}

TEST_CASE("rt scene: terrain tiles are 16 coarse intervals, cover the grid once and keep the TL-BR diagonal without a bake") {
    std::vector<float> h(130 * 130, 0.0f);
    TerrainSource t;
    t.mapSide = 130;
    t.halfMap = 129.0f * 64.0f;
    t.heights = h.data();
    CHECK(kTerrainTileWorld == 2048.0f);
    CHECK(terrainTileCells(t) == 16);
    CHECK(terrainTilesPerSide(t) == 9);   // 129 intervals = 8 * 16 + 1
    CHECK(terrainTileId(t, 3, 2) == 21);
    std::vector<float> pos;
    std::vector<uint32_t> idx;
    size_t tris = 0;
    for (uint32_t ty = 0; ty < 9; ++ty)
        for (uint32_t tx = 0; tx < 9; ++tx) {
            buildTerrainTile(t, tx, ty, pos, idx);
            tris += idx.size() / 3;
            for (uint32_t i : idx) CHECK(i < pos.size() / 3);
        }
    CHECK(tris == size_t(129) * 129 * 2);
    buildTerrainTile(t, 8, 0, pos, idx);
    CHECK(pos.size() == size_t(2) * 17 * 3);
    CHECK(pos[0] == terrainGridX(t, 128));   // tiles share their border vertices
    buildTerrainTile(t, 1, 1, pos, idx);
    CHECK(pos[0] == -t.halfMap + kTerrainTileWorld);   // tile origins sit on the 2048-unit world lattice
    CHECK(pos[1] == t.halfMap - kTerrainTileWorld);
    buildTerrainTile(t, 0, 0, pos, idx);
    REQUIRE(idx.size() >= 6);
    CHECK(idx[0] == 0);
    CHECK(idx[1] == 18);
    CHECK(idx[2] == 17);
    buildTerrainTile(t, 9, 0, pos, idx);
    CHECK(pos.empty());
    CHECK(idx.empty());
}

TEST_CASE("rt scene: tile count and IDs do not depend on the visual bake") {
    std::vector<float> h(33 * 33, 0.0f), fine(129 * 129, 0.0f);
    TerrainSource t;
    t.mapSide = 33;
    t.halfMap = 32.0f * 64.0f;
    t.heights = h.data();
    CHECK(terrainTilesPerSide(t) == 2);
    t.fine = fine.data();
    t.visualSide = 129;
    REQUIRE(terrainUsesFine(t));
    CHECK(terrainTilesPerSide(t) == 2);
    CHECK(terrainTileCells(t) == 64);
    std::vector<float> pos;
    std::vector<uint32_t> idx;
    buildTerrainTile(t, 1, 1, pos, idx);
    CHECK(pos[0] == -t.halfMap + kTerrainTileWorld);
    CHECK(pos[1] == t.halfMap - kTerrainTileWorld);
}

TEST_CASE("terrain diagonal: one rule, the flatter diagonal, TL-BR on ties") {
    CHECK_FALSE(mc2terrain::quadSplitsTrBl(0, 0, 0, 0));
    // Saddle: TL / BR low (0, 0.2), TR / BL high (1, 1): TR-BL spread 0 < TL-BR spread 0.2, so TR-BL.
    CHECK(mc2terrain::quadSplitsTrBl(0.0f, 1.0f, 1.0f, 0.2f));
    CHECK_FALSE(mc2terrain::quadSplitsTrBl(1.0f, 0.0f, 0.2f, 1.0f));
}

TEST_CASE("rt scene: a saddle quad in the bake is split like the raster (TR-BL), so the traced interior height matches") {
    // 2x2 coarse map, 5x5 bake. Every fine quad is flat except fine quad (2, 2), a saddle: TL 0, TR 1, BL 1, BR 0.2.
    const float hc[4] = {0, 0, 0, 0};
    std::vector<float> fine(25, 0.0f);
    fine[2 + 2 * 5] = 0.0f;
    fine[3 + 2 * 5] = 1.0f;
    fine[2 + 3 * 5] = 1.0f;
    fine[3 + 3 * 5] = 0.2f;
    TerrainSource t;
    t.mapSide = 2;
    t.halfMap = 64.0f;
    t.heights = hc;
    t.fine = fine.data();
    t.visualSide = 5;
    t.displaceFar = 1.0f;
    REQUIRE(terrainUsesFine(t));
    REQUIRE(terrainTilesPerSide(t) == 1);
    std::vector<float> pos;
    std::vector<uint32_t> idx;
    buildTerrainTile(t, 0, 0, pos, idx);
    REQUIRE(idx.size() == size_t(4) * 4 * 6);
    const size_t q = (2 * 4 + 2) * 6;   // quad (2, 2)
    const uint32_t i00 = 2 * 5 + 2, i10 = i00 + 1, i01 = i00 + 5, i11 = i01 + 1;
    CHECK(idx[q + 0] == i00);
    CHECK(idx[q + 1] == i10);
    CHECK(idx[q + 2] == i01);
    CHECK(idx[q + 3] == i10);
    CHECK(idx[q + 4] == i11);
    CHECK(idx[q + 5] == i01);
    // The raster rule picks the same split on the same corners.
    CHECK(mc2terrain::quadSplitsTrBl(fine[i00], fine[i10], fine[i01], fine[i11]));
    // Height at (0.25, 0.25) inside the quad: on the TL / TR / BL triangle of the TR-BL split, h = TL + (TR - TL) u + (BL - TL) v.
    const float zTL = pos[i00 * 3 + 2], zTR = pos[i10 * 3 + 2], zBL = pos[i01 * 3 + 2];
    const float traced = zTL + (zTR - zTL) * 0.25f + (zBL - zTL) * 0.25f;
    const float raster = fine[i00] + (fine[i10] - fine[i00]) * 0.25f + (fine[i01] - fine[i00]) * 0.25f;
    // RT vertex heights are the blended hiresNearHeight values (coarse 0, so bake x edge ramp: TL 0 x 0.25, TR / BL 1 x 0.125, BR 0.2 x 0.125); the split is
    // the shared one. u + v = 0.5 < 1 puts the point in the TL / TR / BL triangle for both. The TL-BR split would trace 0.00625 there.
    CHECK(raster == doctest::Approx(0.5f));
    CHECK(traced == doctest::Approx(0.0625f));
}

TEST_CASE("rt scene: the terrain key moves with every surface input") {
    std::vector<float> h(9, 0.0f), fine(81, 1.0f);
    TerrainSource t;
    t.mapSide = 3;
    t.halfMap = 128.0f;
    t.heights = h.data();
    const uint64_t k0 = terrainKey(t);
    CHECK(terrainKey(t) == k0);
    TerrainSource u = t;
    u.heightVersion = 1;
    CHECK(terrainKey(u) != k0);
    u = t;
    u.fine = fine.data();
    u.visualSide = 9;
    const uint64_t kFine = terrainKey(u);
    CHECK(kFine != k0);
    u.displaceFar = 0.5f;
    CHECK(terrainKey(u) != kFine);
    u.displaceFar = 1.0f;
    u.visualVersion = 7;
    CHECK(terrainKey(u) != kFine);
}

TEST_CASE("rt scene: packet indices are rebased onto the shared VBO, bad ranges dropped") {
    const std::vector<uint32_t> ibo = {0, 1, 2, 0, 2, 3, 0, 1};
    std::vector<uint32_t> out;
    const PacketRange ok[] = {{0, 3, 10}, {3, 3, 20}};
    CHECK(appendRebasedIndices(ibo, ok, 24, out) == 2);
    CHECK(out == std::vector<uint32_t>{10, 11, 12, 20, 22, 23});
    out.clear();
    const PacketRange bad[] = {{3, 3, 21}, {6, 3, 0}, {3, 4, 0}};   // index 24 out of range; past the IBO; a partial triangle
    CHECK(appendRebasedIndices(ibo, bad, 24, out) == 1);
    CHECK(out == std::vector<uint32_t>{0, 2, 3});
}

TEST_CASE("rt scene movers: custom index slots stay inside the reserved mech range (24-bit)") {
    REQUIRE(moverCustomIndex(0).has_value());
    CHECK(*moverCustomIndex(0) == kMechIdFirst);
    const std::optional<uint32_t> last = moverCustomIndex(kMoverSlots - 1);
    REQUIRE(last.has_value());
    CHECK(*last == 0x3FFFFu);
    CHECK(isMechId(*last));
    CHECK(*last <= 0xFFFFFFu);
    CHECK_FALSE(moverCustomIndex(kMoverSlots).has_value());
}

TEST_CASE("rt scene movers: Stuff space to MC2 world and the mover transform") {
    const float in[3] = {1.0f, 2.0f, 3.0f};
    float out[3] = {};
    stuffToWorld(in, out);
    CHECK(out[0] == -1.0f);
    CHECK(out[1] == 3.0f);
    CHECK(out[2] == 2.0f);
    float xf[12] = {};
    moverTransform(xf);
    for (int r = 0; r < 3; ++r) {   // the 3x4 applied to a Stuff-space point matches stuffToWorld
        const float v = xf[r * 4 + 0] * in[0] + xf[r * 4 + 1] * in[1] + xf[r * 4 + 2] * in[2] + xf[r * 4 + 3];
        CHECK(v == out[r]);
    }
}

TEST_CASE("rt scene materials: row layout is mover, props, then one row per terrain tile") {
    CHECK(kMoverRow == 0);
    CHECK(kPropRowBase == 1);
    CHECK(terrainRowBase(0) == 1);
    CHECK(terrainRowBase(37) == 38);
    const MaterialRow t = terrainMaterialRow(5);
    CHECK(t.flags == kMatTerrain);
    CHECK(t.materialId == 5);
    CHECK(t.packet == 5);
    CHECK(t.albedoLayer == -1);
    CHECK(moverMaterialRow().flags == kMatMover);
}

TEST_CASE("rt scene materials: the cutout predicate follows the raster's alpha cut") {
    PacketMaterial m;
    CHECK_FALSE(packetIsCutout(m));                 // untextured: opaque
    m.alphaTest = 1;
    CHECK_FALSE(packetIsCutout(m));                 // alpha-tested but untextured OFF samples vec4(1): never cut
    m.layerOff = 3;
    CHECK(packetIsCutout(m));                       // alpha-tested, textured OFF
    m.alphaTest = 0;
    CHECK_FALSE(packetIsCutout(m));                 // textured OFF, not alpha-tested: opaque
    PacketMaterial on;
    on.layerOn = 2;
    CHECK(packetIsCutout(on));                      // alpha-ON array always cuts

    on.uvX = 0.5f;
    on.materialId = 9;
    const MaterialRow r = propMaterialRow(on, 120, 44);
    CHECK(r.albedoLayer == 2);
    CHECK(r.flags == (kMatProp | kMatAlphaOn | kMatCutout));
    CHECK(r.uvScaleX == 0.5f);
    CHECK(r.materialId == 9);
    CHECK(r.firstIndex == 120);
    CHECK(r.packet == 44);
    CHECK(r.alphaCut == kAlphaCut);
    const MaterialRow o = propMaterialRow(m, 0, 1);
    CHECK(o.albedoLayer == 3);
    CHECK(o.flags == kMatProp);                     // opaque row, alpha-OFF array
}

TEST_CASE("rt scene movers: leave rules") {
    CHECK(moverIsHandleKey(0x00100005u));
    CHECK_FALSE(moverIsHandleKey(0x80001234u));
    CHECK(moverLeaves(true, false, 0));                               // a dead handle leaves at once
    CHECK_FALSE(moverLeaves(true, true, kMoverUnseenFrames * 10));    // a live off-screen mech stays
    CHECK_FALSE(moverLeaves(false, false, kMoverUnseenFrames - 1));
    CHECK(moverLeaves(false, false, kMoverUnseenFrames));             // vehicles leave by timeout
}

TEST_CASE("rt scene movers: a hidden mech is published until it is seen again") {
    mc2::movers::HiddenKeys k;
    k.set(0x00100005u, true);
    CHECK(k.contains(0x00100005u));
    k.set(0x00100005u, false);
    CHECK_FALSE(k.contains(0x00100005u));
    k.set(0u, true);   // no handle: never published
    CHECK(k.empty());
}

TEST_CASE("rt scene movers: a hidden vehicle is keyed by its shape pointer, the key the mech batcher feeds the scene") {
    int shape = 0;
    const uint32_t key = mc2::movers::shapePointerKey(&shape);
    CHECK((key & 0x80000000u) != 0u);
    mc2::movers::HiddenKeys k;
    k.set(key, true);
    CHECK(k.contains(mc2::movers::shapePointerKey(&shape)));
    k.set(key, false);
    CHECK(k.empty());
}

TEST_CASE("rt scene movers: an undrawn mover keeps its held pose until it walks away from it (no orphan shadow)") {
    using mc2::movers::OffscreenPoseTracker;
    OffscreenPoseTracker t;
    CHECK_FALSE(t.settle(false, 100.f, 100.f, 0.f));           // never drawn: nothing held, nothing stale
    CHECK_FALSE(t.settle(true, 100.f, 100.f, 0.f));            // drawn: the pose is held here
    CHECK_FALSE(t.settle(false, 100.5f, 100.f, 0.f));          // off screen, standing still (within tolerance): keeps casting
    CHECK_FALSE(t.settle(false, 101.f, 100.f, 1.f));
    CHECK(t.settle(false, 110.f, 100.f, 0.f));                 // walked away while off screen: the held shadow is false
    CHECK(t.settle(false, 100.f, 100.f, 0.f) == false);        // back at the held pose: consistent again
    CHECK_FALSE(t.settle(true, 110.f, 100.f, 0.f));            // drawn again: the held pose is renewed
    CHECK_FALSE(t.settle(false, 110.f, 100.f, 0.f));
    mc2::movers::HiddenKeys k;
    k.set(0x00100005u, true);
    CHECK(k.contains(0x00100005u));
}

TEST_CASE("rt scene: a 3-node prop yields 3 instances under one recipe, an unknown type still drops with a count") {
    float m[16];
    model(0, 0, 0, m);
    const PropPlacement props[] = {{10, 0x100007, m}, {11, 0x100007, m}, {12, 0x100007, m}, {99, 0, m}};   // nodes 10..12 of one recipe, one unmapped
    uint32_t dropped = 0;
    const std::vector<Record> r = buildRecords(props, 0, &dropped);
    CHECK(dropped == 1);
    REQUIRE(r.size() == 3);
    for (uint32_t i = 0; i < 3; ++i) CHECK(r[i].key.ordinal == i);
}

namespace {
// 16x16 alpha plane: columns [0, split) pass the cut, the rest fail.
AlphaCoverage halfPlane(uint32_t split) {
    std::vector<uint8_t> px(16 * 16 * 4, 0);
    for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) px[(y * 16 + x) * 4 + 3] = x < split ? 255 : 0;
    return AlphaCoverage(px, 16, 16);
}
}  // namespace

TEST_CASE("rt scene cutout classes: a triangle is opaque, dropped or mixed by the texels its uv box can sample") {
    const AlphaCoverage a = halfPlane(8);
    const float inLeft[6] = {0.05f, 0.1f, 0.25f, 0.1f, 0.05f, 0.4f};    // texels 0..4 (+1 margin): all pass
    const float inRight[6] = {0.8f, 0.1f, 0.95f, 0.1f, 0.8f, 0.4f};    // texels 12..15: all fail
    const float cross[6] = {0.3f, 0.1f, 0.7f, 0.1f, 0.3f, 0.4f};
    CHECK(classifyCutoutTriangle(a, inLeft, 1.0f, 1.0f) == CutoutClass::Opaque);
    CHECK(classifyCutoutTriangle(a, inRight, 1.0f, 1.0f) == CutoutClass::Transparent);
    CHECK(classifyCutoutTriangle(a, cross, 1.0f, 1.0f) == CutoutClass::Mixed);
}

TEST_CASE("rt scene cutout classes: the one-texel margin keeps a triangle next to the cut edge mixed") {
    const AlphaCoverage a = halfPlane(8);
    const float touching[6] = {0.1f, 0.1f, 0.48f, 0.1f, 0.1f, 0.3f};   // u up to 0.48 = texel 7.7: its neighbour 8 fails
    CHECK(classifyCutoutTriangle(a, touching, 1.0f, 1.0f) == CutoutClass::Mixed);
    CHECK(classifyCutoutTriangle(a, touching, 1.0f, 1.0f, 0) == CutoutClass::Opaque);   // without the margin the box ends in texel 7
}

TEST_CASE("rt scene cutout classes: fract wrap, uv scale and clamp are covered") {
    const AlphaCoverage a = halfPlane(8);
    const float wrap[6] = {0.9f, 0.1f, 1.1f, 0.1f, 0.9f, 0.3f};         // spans the integer: texels 14..15 and 0..1
    CHECK(classifyCutoutTriangle(a, wrap, 1.0f, 1.0f) == CutoutClass::Mixed);
    const float period[6] = {-0.2f, 0.1f, 2.5f, 0.1f, 0.5f, 0.3f};      // wider than one period: the whole plane
    CHECK(classifyCutoutTriangle(a, period, 1.0f, 1.0f) == CutoutClass::Mixed);
    const float full[6] = {0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.5f};
    CHECK(classifyCutoutTriangle(a, full, 0.4f, 1.0f) == CutoutClass::Opaque);   // uv scale 0.4 crops the box to texels 0..4 (margin included): left half only
    CHECK(classifyCutoutTriangle(a, full, 1.0f, 1.0f) == CutoutClass::Mixed);
    const float negative[6] = {-0.95f, 0.1f, -0.8f, 0.1f, -0.95f, 0.3f};   // fract(-0.95) = 0.05 .. 0.2
    CHECK(classifyCutoutTriangle(a, negative, 1.0f, 1.0f) == CutoutClass::Opaque);
}

TEST_CASE("rt scene cutout classes: a non-finite uv or a missing plane stays mixed; a plane that is all pass or all fail classifies whole") {
    const AlphaCoverage a = halfPlane(8);
    const float nanUv[6] = {std::nanf(""), 0.1f, 0.2f, 0.1f, 0.1f, 0.2f};
    CHECK(classifyCutoutTriangle(a, nanUv, 1.0f, 1.0f) == CutoutClass::Mixed);
    const float any[6] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
    CHECK(classifyCutoutTriangle(AlphaCoverage(), any, 1.0f, 1.0f) == CutoutClass::Mixed);
    CHECK(classifyCutoutTriangle(halfPlane(16), any, 1.0f, 1.0f) == CutoutClass::Opaque);
    CHECK(classifyCutoutTriangle(halfPlane(0), any, 1.0f, 1.0f) == CutoutClass::Transparent);
    std::vector<uint8_t> edge(4 * 4 * 4, 0);
    edge[(3 * 4 + 3) * 4 + 3] = 128;   // alpha 128 / 255 >= 0.5 passes; 127 does not
    const AlphaCoverage e(edge, 4, 4);
    const float corner[6] = {0.8f, 0.8f, 0.99f, 0.8f, 0.8f, 0.99f};
    CHECK(classifyCutoutTriangle(e, corner, 1.0f, 1.0f) == CutoutClass::Mixed);   // the passing texel sits inside the box
    edge[(3 * 4 + 3) * 4 + 3] = 127;
    CHECK(classifyCutoutTriangle(AlphaCoverage(edge, 4, 4), corner, 1.0f, 1.0f) == CutoutClass::Transparent);
}

TEST_CASE("PERF-55: a clear occupancy cell has no sun-cone ray into any caster box") {
    std::mt19937 rng(55);
    auto uni = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    for (int scene = 0; scene < 6; ++scene) {
        const float sun[4] = {uni(-0.7f, 0.7f), uni(-0.7f, 0.7f), uni(0.3f, 0.9f), uni(0.0f, 0.05f)};
        std::vector<SunCasterBox> casters;
        for (int i = 0; i < 12; ++i) {
            const float x = uni(-3000.0f, 3000.0f), y = uni(-3000.0f, 3000.0f);
            casters.push_back({{x, y, -20.0f}, {x + uni(5.0f, 200.0f), y + uni(5.0f, 200.0f), uni(-40.0f, 300.0f)}});
        }
        constexpr float floorZ = -32.0f;
        const std::vector<uint32_t> occ = sunCasterOccupancy(casters, sun, floorZ);
        REQUIRE(occ.size() >= 10);
        auto mayHit = [&](float px, float py) {
            const float cx = (px - std::bit_cast<float>(occ[4])) * std::bit_cast<float>(occ[6]);
            const float cy = (py - std::bit_cast<float>(occ[5])) * std::bit_cast<float>(occ[6]);
            if (cx < 0.0f || cy < 0.0f || cx >= static_cast<float>(occ[7]) || cy >= static_cast<float>(occ[8])) return false;
            const uint32_t bit = static_cast<uint32_t>(cx) + static_cast<uint32_t>(cy) * occ[7];
            return (occ[10 + bit / 32] & (1u << (bit % 32))) != 0u;
        };
        const float len = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
        int hits = 0, missed = 0;
        for (int i = 0; i < 20000; ++i) {
            const SunCasterBox& c = casters[i % casters.size()];
            // A point inside the box, traced back along one ray of the cone: the receiver it came from must be marked.
            const float q[3] = {uni(c.min[0], c.max[0]), uni(c.min[1], c.max[1]), uni(std::min(c.min[2], c.max[2]), std::max(c.min[2], c.max[2]))};
            const float l[3] = {sun[0] / len, sun[1] / len, sun[2] / len};
            const float h = std::hypot(l[0], l[1]);
            const float t[3] = {h > 1e-3f ? l[1] / h : 1.0f, h > 1e-3f ? -l[0] / h : 0.0f, 0.0f};
            const float bi[3] = {l[1] * t[2] - l[2] * t[1], l[2] * t[0] - l[0] * t[2], l[0] * t[1] - l[1] * t[0]};
            const float a = uni(0.0f, 6.2831853f), r = uni(0.0f, sun[3]);
            float d[3];
            for (int k = 0; k < 3; ++k) d[k] = l[k] + r * (std::cos(a) * t[k] + std::sin(a) * bi[k]);
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (float& v : d) v /= dl;
            const float s = uni(0.0f, 510.0f);
            const float p[3] = {q[0] - s * d[0], q[1] - s * d[1], q[2] - s * d[2]};
            if (p[2] < floorZ || q[2] > c.max[2]) continue;
            ++hits;
            missed += mayHit(p[0], p[1]) ? 0 : 1;
        }
        CHECK(hits > 100);
        CHECK(missed == 0);
    }
    const float low[4] = {1.0f, 0.0f, 0.01f, 0.05f};
    CHECK(sunCasterOccupancy({}, low, 0.0f).empty());   // the cone dips below the horizon: no table, every pixel traces
}

TEST_CASE("rt scene: mover pose id follows the actor's bone palette and the run, never 0 for a valid actor") {
    uint32_t inst[32] = {};   // two 64-byte instances: type/LOD word 0, baseBoneOffset word 1
    inst[0] = 5; inst[1] = 0;
    inst[16] = 6; inst[17] = 2;
    float bones[4 * 16] = {};
    for (int i = 0; i < 64; ++i) bones[i] = static_cast<float>(i);
    const uint64_t a = moverPoseId(inst, bones, 2, 4, 0);
    REQUIRE(a != 0);
    CHECK(moverPoseId(inst, bones, 2, 4, 0) == a);
    bones[16 + 3] += 1.0f;                                   // bone 1 belongs to actor 0 (bones 0..1): its pose changed
    CHECK(moverPoseId(inst, bones, 2, 4, 0) != a);
    const uint64_t b = moverPoseId(inst, bones, 2, 4, 1);
    bones[16 + 3] -= 1.0f;
    CHECK(moverPoseId(inst, bones, 2, 4, 1) == b);           // actor 1 (bones 2..3) never saw it
    bones[3 * 16 + 5] += 1.0f;
    CHECK(moverPoseId(inst, bones, 2, 4, 1) != b);           // its last bone counts
    CHECK(moverPoseId(inst, bones, 2, 4, 2) == 0);           // no such instance
    CHECK(moverPoseId(inst, bones, 2, 2, 1) == 0);           // palette outside the bone array
    CHECK(moverPoseRun(0, 1, 2, 3, 4, 5) == 0);              // unknown stays unknown
    const uint64_t r = moverPoseRun(a, 1, 2, 3, 4, 5);
    CHECK(r != 0); CHECK(r != moverPoseRun(a, 1, 2, 3, 4, 6)); CHECK(r != moverPoseRun(a, 1, 2, 3, 5, 5));
    CHECK(moverPoseUnchanged(true, true, r, r));
    CHECK_FALSE(moverPoseUnchanged(false, true, r, r));      // gate off: always refit
    CHECK_FALSE(moverPoseUnchanged(true, false, r, r));      // no BLAS held
    CHECK_FALSE(moverPoseUnchanged(true, true, 0, 0));       // never built / unknown pose
    CHECK_FALSE(moverPoseUnchanged(true, true, r, r + 1));
}

TEST_CASE("sun mask: a mover box marks the cells a receiver below its shadow lives in, at the map edge, outside the map and larger than the map") {
    const float sun[4] = {0.0f, 0.0f, 1.0f, 0.0f};   // straight up: T = +y, B = -x
    float L[3], T[3], B[3];
    sunBasis(sun, L, T, B);
    std::vector<uint32_t> words(kMaskWords);
    auto marked = [&](float x, float y) {
        const int64_t cx = static_cast<int64_t>(std::floor((x * T[0] + y * T[1]) / kMaskCell)), cy = static_cast<int64_t>(std::floor((x * B[0] + y * B[1]) / kMaskCell));
        const uint32_t bit = static_cast<uint32_t>(cx & (kMaskN - 1)) + static_cast<uint32_t>(cy & (kMaskN - 1)) * kMaskN;
        return ((words[bit >> 5] >> (bit & 31u)) & 1u) != 0u;
    };
    auto box = [](float x, float y, float half) { CasterBox b{}; b.c[0] = x; b.c[1] = y; b.c[2] = 10.0f; for (int a = 0; a < 3; ++a) b.ax[a][a] = half; return b; };
    const float edge = 0.5f * kMaskCell * static_cast<float>(kMaskN);   // half the wrap period
    for (const CasterBox& b : {box(edge - 4.0f, -edge + 4.0f, 4.0f), box(3.0f * edge, 5.0f * edge, 4.0f)}) {   // at the map edge, then far outside it
        rasterMask(std::span(&b, 1), sun, 0.0f, 0.0f, words);
        CHECK(marked(b.c[0], b.c[1]));
        CHECK(marked(b.c[0] + 4.0f + 0.5f * kMaskCell, b.c[1]));   // one cell of margin
        CHECK_FALSE(marked(b.c[0] + 4.0f + 3.0f * kMaskCell, b.c[1]));
    }
    const CasterBox big = box(0.0f, 0.0f, 3.0f * edge);   // wider than the grid: every cell
    rasterMask(std::span(&big, 1), sun, 0.0f, 0.0f, words);
    CHECK(std::all_of(words.begin(), words.end(), [](uint32_t w) { return w == ~0u; }));
}

TEST_CASE("sun mask: a lower ground reaches further across the sun, and a blended vertex gives no bound") {
    const float sun[4] = {1.0f, 0.0f, 1.0f, 0.0f};
    float L[3], T[3], B[3];
    sunBasis(sun, L, T, B);
    std::vector<uint32_t> words(kMaskWords);
    CasterBox b{}; b.c[2] = 10.0f; for (int a = 0; a < 3; ++a) b.ax[a][a] = 4.0f;
    auto marked = [&](float y) {
        const int64_t cx = static_cast<int64_t>(std::floor(y * T[1] / kMaskCell));
        const uint32_t bit = static_cast<uint32_t>(cx & (kMaskN - 1));
        return ((words[bit >> 5] >> (bit & 31u)) & 1u) != 0u;
    };
    rasterMask(std::span(&b, 1), sun, 0.1f, 0.0f, words);
    CHECK_FALSE(marked(60.0f));
    rasterMask(std::span(&b, 1), sun, 0.1f, -500.0f, words);
    CHECK(marked(60.0f));
    uint8_t vbo[80] = {};
    vbo[28] = 128; vbo[29] = 127;
    vbo[40 + 28] = 255;
    RunBoneCache cache;
    CHECK_FALSE(cache.get(vbo, 2, 1, 0, 1).ok);   // two bones on one vertex
    CHECK(cache.get(vbo, 2, 1, 1, 1).ok);         // one bone
}

TEST_CASE("986: one changed caster zeroes only the sun cache cells its sweep reaches, padded, across chunk borders") {
    std::mt19937 rng(986);
    auto uni = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    const float sun[4] = {0.9f, 0.3f, 0.42f, 0.02f};   // about 25 degrees up: the shadow falls towards -x, -y
    auto covered = [](const std::vector<SunCellRange>& ranges, uint32_t chunk, int64_t x, int64_t y) {
        return std::any_of(ranges.begin(), ranges.end(), [&](const SunCellRange& r) {
            return r.chunk == chunk && x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1;
        });
    };
    // One ready chunk (side 1, the map spans -1280..1280) and one prop in its middle.
    const SunCasterBox tree{{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 0.0f}};
    const auto cells = sunChangedCells(std::span(&tree, 1), sun, 1280.0f, 1);
    REQUIRE(cells.has_value());
    REQUIRE_FALSE(cells->empty());
    uint64_t zeroed = 0;
    for (const SunCellRange& r : *cells) {
        CHECK(r.chunk == 0u);
        CHECK(r.x1 <= 1024u);
        CHECK(r.y1 <= 1024u);
        zeroed += uint64_t{r.x1 - r.x0} * (r.y1 - r.y0);
    }
    CHECK(zeroed < 1024u * 1024u / 4u);   // most of the chunk keeps its answers (before 986: all of it was lost)
    // Towards the sun no ray can reach the prop: cells there stay valid. Cell x = (world x + 1280) / 2.5, cell y = (1280 - world y) / 2.5.
    CHECK_FALSE(covered(*cells, 0, (40 + 1280) * 2 / 5, 512));
    CHECK_FALSE(covered(*cells, 0, 512, (1280 - 40) * 2 / 5));
    // Every receiver whose cone ray reaches the prop within the 512 wu reach is zeroed, with the two cells around it the 4x4 window reads.
    const float len = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    int hits = 0, missed = 0;
    for (int i = 0; i < 20000; ++i) {
        const float q[2] = {uni(tree.min[0], tree.max[0]), uni(tree.min[1], tree.max[1])};
        const float a = uni(0.0f, 6.2831853f), r = uni(0.0f, sun[3]);
        const float d[2] = {sun[0] / len + r * std::cos(a), sun[1] / len + r * std::sin(a)};   // the horizontal step can only shrink when normalized
        const float s = uni(0.0f, 512.0f);
        const float px = q[0] - s * d[0], py = q[1] - s * d[1];
        const int64_t cx = static_cast<int64_t>(std::floor((px + 1280.0f) / 2.5f)), cy = static_cast<int64_t>(std::floor((1280.0f - py) / 2.5f));
        ++hits;
        for (int64_t y = cy - 2; y <= cy + 2; ++y)
            for (int64_t x = cx - 2; x <= cx + 2; ++x) missed += covered(*cells, 0, x, y) ? 0 : 1;
    }
    CHECK(hits == 20000);
    CHECK(missed == 0);

    // The same prop on the border of two chunks (side 2, the border at x = 0): the range runs into the neighbour, both sides of the border.
    const SunCasterBox edge{{1.0f, 1000.0f, 0.0f}, {6.0f, 1005.0f, 0.0f}};
    const auto both = sunChangedCells(std::span(&edge, 1), sun, 2560.0f, 2);
    REQUIRE(both.has_value());
    const auto west = std::find_if(both->begin(), both->end(), [](const SunCellRange& r) { return r.chunk == 0u; });
    const auto east = std::find_if(both->begin(), both->end(), [](const SunCellRange& r) { return r.chunk == 1u; });
    REQUIRE(west != both->end());
    REQUIRE(east != both->end());
    CHECK(west->x1 == 1024u);
    CHECK(east->x0 == 0u);
    CHECK(east->x1 >= 5u);   // 6 wu + the margin and the pad: past cell 5
    CHECK(east->x1 < 20u);
    CHECK(std::none_of(both->begin(), both->end(), [](const SunCellRange& r) { return r.chunk >= 2u; }));   // y 1000 lies in row 0

    // Many changed props in one chunk collapse to their union; two stay apart.
    std::vector<SunCasterBox> many;
    for (int i = 0; i < 6; ++i) many.push_back({{-1000.0f + 400.0f * i, 0.0f, 0.0f}, {-990.0f + 400.0f * i, 10.0f, 0.0f}});
    const auto two = sunChangedCells(std::span(many.data(), 2), sun, 1280.0f, 1);
    REQUIRE(two.has_value());
    CHECK(two->size() == 2u);
    const auto six = sunChangedCells(many, sun, 1280.0f, 1);
    REQUIRE(six.has_value());
    REQUIRE(six->size() == 1u);
    for (const SunCellRange& r : *two) {
        CHECK((*six)[0].x0 <= r.x0);
        CHECK((*six)[0].x1 >= r.x1);
    }

    // Empty means all, never none: a prop without a known box, or a sun too low for the sweep.
    constexpr float inf = std::numeric_limits<float>::infinity();
    const SunCasterBox unknown{{-inf, -inf, 0.0f}, {inf, inf, 0.0f}};
    CHECK_FALSE(sunChangedCells(std::span(&unknown, 1), sun, 1280.0f, 1).has_value());
    const float low[4] = {1.0f, 0.0f, 0.01f, 0.05f};
    CHECK_FALSE(sunChangedCells(std::span(&tree, 1), low, 1280.0f, 1).has_value());
    // Off the map: nothing to clear.
    const SunCasterBox away{{9000.0f, 9000.0f, 0.0f}, {9010.0f, 9010.0f, 0.0f}};
    const auto none = sunChangedCells(std::span(&away, 1), sun, 1280.0f, 1);
    REQUIRE(none.has_value());
    CHECK(none->empty());
}
