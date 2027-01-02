// vk_rt_scene.h -- the persistent ray-visible scene: one TLAS over every STATIC object of the loaded map (displaced terrain + registry static props).
//
// WHAT: a registry of scene records keyed by stable object IDs, one BLAS per static-prop type (shared by every instance of that type) plus one terrain
// BLAS, and one TLAS whose instances are the whole registry. Nothing here renders or binds the TLAS to a pass yet (RT foundation only).
// KEYS: the TLAS instance custom index of a record is its object ID, the same encoding the raster object-ID target writes
// (RenderWorld::objectIdRawForStaticPropRecipe(GpuStaticPropRegistry::getRecipeIndexForType(typeID)) = 0x100000 | recipeIndex; the raster writer lands with
// claude/vk-guides-ids). Terrain is 0 (the raster "background" id). The mech range kMechIdFirst..kMechIdLast is reserved for the movers (part 2).
// MEMBERSHIP: the full registry, never the camera frustum: off-screen geometry is in the TLAS so a ray leaving the view still hits it.
// FOG OF WAR: terrain and static props are map geometry that the raster draws under the fog too (the fog darkens them, it does not hide them), so every one
// is ray-visible. Movers (part 2) are gameplay-hidden outside sensor range and must enter with an instance mask a consumer can exclude.
// GEOMETRY: props trace their raster mesh (the colour-prop VBO), one BLAS geometry per non-empty packet; a packet
// the raster alpha-tests (vegetation, fences) is a NON-OPAQUE geometry that a ray query must alpha-test (MATERIALS below), every other geometry is OPAQUE. Terrain traces the terrain_tier1.vert surface: the 4x visual-bake grid (hiresNearHeight's interior path) when the bake is loaded, else the
// coarse 128-unit grid, split per quad by the shared terrain_diagonal.h rule (as the raster patches), cut into the kTerrainTileCoarse world tiles (one BLAS each). The per-patch visualMode 0 (GL keeps
// a few patches undisplaced) is not mirrored: the traced surface is displaced everywhere the bake exists. TLAS space is MC2 world (x, y, z up).
// BUILD FLAGS: every static BLAS is PREFER_FAST_TRACE (no ALLOW_UPDATE, no ALLOW_COMPACTION: compaction saved KBs and the mid-mission compact copies
// were the 11-26 device-lost window on the RX 7900 XTX); the TLAS is rebuilt (never refit) when membership changes.
// LIFETIME: map-load and terrain builds use blocking one-shots. Prop membership and new types publish on the graphics frame queue, including mover-less
// frames. Replacements use new owners; the replaced TLAS,
// then the replaced BLASes, retire through VulkanContext::retire. A failed build keeps the last valid snapshot (never a partial membership) and stops
// retrying until the inputs change. Without RT capability and a registered consumer, nothing is collected, uploaded or built.
// MATERIALS (part 3, docs/rt-scene-contract.md): one MaterialRow per BLAS geometry in one storage buffer published with the TLAS. A hit's row is
// instanceShaderBindingTableRecordOffset + geometry index (the custom index stays the object ID). Row 0 is the movers' row, the prop rows follow type by
// type (packet order), then one row per terrain tile (row = terrainRowBase + tile ID).
#ifndef MC2_VK_RT_SCENE_H
#define MC2_VK_RT_SCENE_H

#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <mdspan>
#include <optional>
#include <span>
#include <array>
#include <vector>

namespace mc2vk::rt {
class RayQuerySet;
}

#include "mover_sun_mask.h"
namespace mc2vk::rt::scene {

enum class Kind : uint8_t { Terrain = 0, StaticProp = 1, Mover = 2 };

// PathTracer (vulkan_pt_reference.cpp): the whole static set (terrain, every prop) and the movers, not only what the sun ray can hit.
enum class Consumer : uint32_t { SelfTest = 1, SunShadows = 2, PathTracer = 4 };
struct Demand {
    uint32_t consumers = 0;
    // Returns true only when the last consumer leaves (invalidate snapshots).
    constexpr bool set(Consumer consumer, bool registered) {
        const bool hadConsumers = consumers != 0;
        const uint32_t bit = static_cast<uint32_t>(consumer);
        if (registered) consumers |= bit;
        else consumers &= ~bit;
        return hadConsumers && consumers == 0;
    }
    constexpr bool needed(bool capable) const { return capable && consumers != 0; }
};
constexpr bool updateNeeded(bool snapshotValid, bool changed) { return !snapshotValid || changed; }
constexpr bool deferPropBuild(bool snapshotValid, bool sameGeometry) { return snapshotValid && sameGeometry; }

inline constexpr uint32_t kTerrainObjectId = 0;
inline constexpr uint32_t kMechIdFirst = 0x10000;   // the movers: kMechIdFirst + scene-table slot
inline constexpr uint32_t kMechIdLast = 0x3FFFF;
inline constexpr uint32_t kCustomIndexMask = 0xFFFFFF;   // VkAccelerationStructureInstanceKHR::instanceCustomIndex is 24 bits
inline constexpr uint8_t kMaskStatic = 0x01;              // instance mask bit of terrain + static props
inline constexpr uint8_t kMaskMover = 0x02;               // skinned movers (mechs, vehicles): gameplay-hidden in the fog, so a consumer can exclude them
// RT-ALPHA-SET: the sun-eligible static props are two disjoint sets. kMaskSunProp is the opaque set (every geometry OPAQUE: a ray never leaves the
// traversal for it); kMaskCutout the alpha-cut set (a type with a NON-OPAQUE geometry, the mixed cutout triangles of the software opacity micromap).
// The sun ray traces both and runs the alpha test on the cutout set only; a consumer that skips the alpha test leaves kMaskCutout out. Trees retain
// raster shadows.
inline constexpr uint8_t kMaskSunProp = 0x04;
inline constexpr uint8_t kMaskCutout = 0x08;
inline constexpr uint8_t kMaskTree = 0x10;
// Props and movers a sun shadow ray traces (the static snapshot alone carries no mover). rt_sun_shadow.glsl carries the literal.
inline constexpr uint8_t kMaskSunTrace = kMaskSunProp | kMaskCutout | kMaskMover;
static_assert(kMaskSunTrace == 0x0E);
// A live rigid prop (turret, demoted static owner) in the movers TLAS. Kept apart from kMaskMover so each ray kind can skip an empty set; like a mech it
// casts ONE hard sun ray (owner 12-05: "one hard ray looks the same as soft"; the 16-ray ring cost +1.6-1.9 ms on terrain).
// rt_sun_shadow.glsl carries the literal.
inline constexpr uint8_t kMaskLiveProp = 0x20;
static_assert((kMaskLiveProp & (kMaskStatic | kMaskMover | kMaskSunProp | kMaskCutout | kMaskTree)) == 0);
// The sun set's binding-3 movers word: which ray kinds the movers TLAS can answer, so a receiver skips the traversal it cannot hit.
// The moon shadow is the sun shadow (owner 12-08): night traces the same casters as day, only the floors fade.
inline constexpr uint32_t kSunMoversMech = 1u, kSunMoversLiveProp = 2u;
constexpr uint32_t sunMoversPresentBits(bool haveTlas, bool dirty, uint32_t moverInstances, uint32_t livePropInstances) {
    if (!haveTlas) return 0u;
    return dirty ? (kSunMoversMech | kSunMoversLiveProp)   // rebuilt this frame: membership not known yet
        : (moverInstances != 0 ? kSunMoversMech : 0u) | (livePropInstances != 0 ? kSunMoversLiveProp : 0u);
}
// A mover mask comes only from boxes of the movers TLAS built for this frame; before that TLAS is current the receiver takes the all-set mask.
constexpr bool moverMaskReady(bool haveTlas, bool dirty, bool boxesOk, uint32_t moverInstances, bool sunRead, uint64_t tlasFrame, uint64_t frame) {
    return haveTlas && !dirty && boxesOk && moverInstances != 0 && sunRead && tlasFrame == frame;
}
static_assert((kMaskSunProp & kMaskCutout) == 0);

// PERF-55 S1: which receiver cells a sun ray from z >= floorZ can reach a static caster from, so a water pixel elsewhere skips its prop rays
// (same result: lit). Words: 4 sun bits, origin x, origin y, 1 / cell, nx, ny, floor z, then one bit per cell (row major); a cell outside the grid
// is clear. Empty (no skip) when the sun cone is not fully above the horizon or a caster box is not finite. water_geom.frag reads it.
struct SunCasterBox { float min[3], max[3]; };
std::vector<uint32_t> sunCasterOccupancy(std::span<const SunCasterBox> casters, const float (&sun)[4], float floorZ);
// 986: the terrain sun cache cells a changed static caster's sweep can alter, as half-open cell rectangles of the chunks they lie in (chunk =
// column + row * side, 1024 cells a side), padded by what the bake reads around a cell. nullopt: every cell of every chunk (a caster without a
// finite box, a sun too low for the sweep), never "none". The boxes' z is not read: the sweep keeps the ray's whole reach.
struct SunCellRange { uint32_t chunk, x0, y0, x1, y1; };
std::optional<std::vector<SunCellRange>> sunChangedCells(std::span<const SunCasterBox> changed, const float (&sun)[4], float halfMap,
                                                         uint32_t side);

// The sun bits of a static prop's instance mask: none when the type is not sun-eligible, else its set.
constexpr uint8_t sunPropMask(bool eligible, bool hasCutoutGeometry) {
    return eligible ? static_cast<uint8_t>(hasCutoutGeometry ? kMaskCutout : kMaskSunProp) : 0;
}

// PERF-52: copy the published transform, custom index and material row as one unit.
// A missing rest BLAS invalidates the whole candidate, never silently drop a caster.
template<class Instance, class RestAddress>
bool collectTreeInstances(const std::vector<Instance>& scene, RestAddress address, std::vector<Instance>& trees) {
    trees.clear();
    for (auto inst : scene) {
        if (!(inst.mask & kMaskTree)) continue;
        inst.mask = kMaskTree;
        inst.accelerationStructureReference = address(inst.accelerationStructureReference);
        if (!inst.accelerationStructureReference) {
            trees.clear();
            return false;
        }
        trees.push_back(inst);
    }
    return true;
}

// A TLAS built for the sun ray alone keeps only the instances that ray can hit; any other consumer (the self-test) keeps every instance.
constexpr bool tlasKeepsInstance(uint8_t mask, bool sunOnly) { return !sunOnly || (mask & (kMaskSunTrace | kMaskTree)) != 0; }

constexpr bool sunPropEligible(uint32_t instanceFlags, bool hasMaterials) {
    return (instanceFlags & 4u) == 0 && hasMaterials;
}

// A live rigid leaf (turret, demoted static owner) the movers TLAS places: not alpha-tested (the static sun set's sway rule) and its type holds a
// prop BLAS. Every other live leaf casts into the raster mover map instead, so no caster is left without a shadow.
constexpr bool liveLeafTraceable(uint32_t instanceFlags, bool typeHasBlas) { return (instanceFlags & 4u) == 0 && typeHasBlas; }
// A live leaf's type the movers TLAS wants a BLAS for: traceable but not built, and not asked for since the last map load (a refused build
// stays raster-cast instead of retrying every frame).
constexpr bool liveTypeWanted(uint32_t instanceFlags, bool typeHasBlas, bool alreadyAsked) {
    return (instanceFlags & 4u) == 0 && !typeHasBlas && !alreadyAsked;
}

// MOVERS (part 2): one updatable BLAS per actor (a mech or a vehicle), built in the frame command buffer straight from the GPU skin output
// (MechSkinPass, no readback), refit every frame it is drawn and rebuilt on a topology / LOD change or after kRefitsBeforeRebuild refits. Its TLAS
// instance custom index is kMechIdFirst + a bounded scene-table slot (never the 32-bit handle; the table keeps the key). An actor not drawn this frame
// (off screen) keeps its last pose and stays in the TLAS; it leaves when its RenderWorld handle dies (mechs) or after kMoverUnseenFrames unseen frames
// (vehicles, keyed by shape address), and on map unload. A left slot is reused only after every fresh slot was used (FIFO), so a stale index ages out.
inline constexpr uint32_t kMoverSlots = kMechIdLast - kMechIdFirst + 1;
constexpr std::optional<uint32_t> moverCustomIndex(uint32_t slot) {
    if (slot >= kMoverSlots) return std::nullopt;
    return kMechIdFirst + slot;
}
inline constexpr uint64_t kMoverUnseenFrames = 600;
// A mech's key is its RenderWorld object handle (bit 31 clear); a vehicle's carries bit 31 (shape address based, no liveness query).
constexpr bool moverIsHandleKey(uint32_t key) { return (key & 0x80000000u) == 0; }
constexpr bool moverLeaves(bool handleKey, bool alive, uint64_t unseenFrames) { return handleKey ? !alive : unseenFrames >= kMoverUnseenFrames; }
// A mover TLAS build reads its host-written instance buffer when the GPU runs it, so a second build in one frame (a publish dirtied the TLAS
// between the shadow and mech islands) must not overwrite the buffer the first build reads: it takes a fresh one, the old one retires with the frame.
constexpr bool moverInstancesNeedFresh(uint32_t capacity, uint32_t count, uint64_t writtenFrame, uint64_t frame) {
    return capacity < count || writtenFrame == frame;
}
// The skin output is MC2 Stuff space (x, y = -mc2 x, mc2 z (up), mc2 y order as GpuStaticPropInstance): the mover instance transform into MC2 world
// (the static-prop axis swap with an identity model), and the same map for one point.
void moverTransform(float out[12]);
void stuffToWorld(const float in[3], float out[3]);
bool moverAnchor(const void* instances64, const void* bones64, uint32_t instanceCount, uint32_t boneCount, uint32_t i, float out[3]);
// MC2_PERF_AS_SKIP: the identity of one instance's skin input, never 0: its type/LOD record and its actor's whole bone palette (the span from its
// baseBoneOffset to the next actor's, as MechMotionHistory spans it). 0 = unknown (a bad index or a palette outside the bone array): the caller must
// refit. moverPoseRun folds in one run's vertex/index ranges and the geometry generation (0 stays 0).
uint64_t moverPoseId(const void* instances64, const void* bones64, uint32_t instanceCount, uint32_t boneCount, uint32_t i);
uint64_t moverPoseRun(uint64_t pose, uint32_t baseVertex, uint32_t vertexCount, uint32_t firstIndex, uint32_t indexCount, uint32_t geomGen);
// A mover whose every run kept the pose id of its last successful build, with the same BLAS and the same refit budget, needs no BLAS job.
constexpr bool moverPoseUnchanged(bool gate, bool haveBlas, uint64_t built, uint64_t now) { return gate && haveBlas && now != 0 && built == now; }

// A record's identity: kind, object ID and the occurrence of that ID (props of one type share the type's object ID; the ordinal is the instance's rank among
// them in registry order, so the key of a given placed prop is stable while the registry is).
struct Key {
    Kind kind = Kind::Terrain;
    uint32_t objectId = 0;
    uint32_t ordinal = 0;
    friend constexpr auto operator<=>(const Key&, const Key&) = default;
};

struct Record {
    Key key;
    uint32_t typeId = 0;          // static props: the registry typeID (the BLAS slot); terrain: 0
    float transform[12] = {};     // row-major 3x4, object -> TLAS space
    uint32_t flags = 0;           // raster instance flags, including leaf sway
};

// The 24-bit instance custom index holds a bounded ID only: a static prop's per-type object ID (0x100000 | recipe) or terrain's 0. A 32-bit generational
// handle (RenderCore/Handle.h) never goes in it: movers (part 2) store a bounded scene-table slot in the mech range and keep handle + generation in the table.
constexpr bool customIndexFits(uint32_t objectId) { return objectId <= kCustomIndexMask; }
constexpr uint32_t customIndexOf(const Key& k) { return k.objectId & kCustomIndexMask; }
constexpr bool isMechId(uint32_t id) { return id >= kMechIdFirst && id <= kMechIdLast; }

// GpuStaticPropInstance::modelMatrix (row-major, render space: x = -mc2 x, y = mc2 z (up), z = mc2 y) -> the 3x4 into MC2 world.
void propTransform(const float model[16], float out[12]);
void identityTransform(float out[12]);

// One placed static prop as the registry hands it out.
struct PropPlacement {
    uint32_t typeId = 0;
    uint32_t objectId = 0;
    const float* model = nullptr;   // 16 floats
    uint32_t flags = 0;
};

// Lighting, fog and raster visibility do not change the ray-visible placement.
constexpr bool samePlacement(const PropPlacement& a, const PropPlacement& b) {
    if (a.typeId != b.typeId || a.objectId != b.objectId) return false;
    if (!a.model || !b.model) return a.model == b.model;
    for (uint32_t i = 0; i < 16; ++i)
        if (a.model[i] != b.model[i]) return false;
    return true;
}

// Records for `terrainChunks` terrain chunks (ordinal = chunk index) and `props`, sorted by key, prop ordinals assigned per object ID in input order. Props
// whose object ID is 0 (no recipe; it would alias terrain) or does not fit the custom index are dropped and counted in `dropped`.
std::vector<Record> buildRecords(std::span<const PropPlacement> props, uint32_t terrainChunks, uint32_t* dropped = nullptr);

// The terrain surface the raster draws (see the header comment).
struct TerrainSource {
    int32_t mapSide = 0;
    float halfMap = 0.0f;
    const float* heights = nullptr;   // mapSide^2
    const float* fine = nullptr;      // visualSide^2, null = coarse grid
    int32_t visualSide = 0;
    float displaceFar = 1.0f;
    uint64_t heightVersion = 0;
    uint64_t visualVersion = 0;
};

bool terrainUsable(const TerrainSource& t);
bool terrainUsesFine(const TerrainSource& t);
// Vertices per side of the traced grid.
uint32_t terrainGridSide(const TerrainSource& t);
// Height of grid vertex (gx, gy) (fine units when terrainUsesFine, else coarse) and its world x / y.
float terrainGridHeight(const TerrainSource& t, int32_t gx, int32_t gy);
float terrainGridX(const TerrainSource& t, int32_t gx);
float terrainGridY(const TerrainSource& t, int32_t gy);
// TILE CONTRACT (p35 section 6): the terrain is cut into stable world-space tiles of kTerrainTileCoarse coarse intervals (2048 world units), one BLAS each,
// anchored at the map's north-west corner (grid 0, 0). Tile (tx, ty) has ID ty * tilesPerSide + tx; the count and IDs depend only on mapSide (never the
// camera, never whether the visual bake is loaded); a loaded bake only makes each tile 4x denser. The last row / column holds the remainder.
inline constexpr uint32_t kTerrainTileCoarse = 16;
inline constexpr float kTerrainTileWorld = static_cast<float>(kTerrainTileCoarse) * 128.0f;
uint32_t terrainTilesPerSide(const TerrainSource& t);
// Grid cells per tile side: kTerrainTileCoarse, x4 when terrainUsesFine.
uint32_t terrainTileCells(const TerrainSource& t);
inline uint32_t terrainTileId(const TerrainSource& t, uint32_t tx, uint32_t ty) { return ty * terrainTilesPerSide(t) + tx; }
// Vertex positions (xyz floats, TLAS space) and uint32 indices of tile (tx, ty); empty when out of range. Each quad's diagonal comes from
// mc2terrain::quadSplitsTrBl on the raw bake corners (the raster rule), TL-BR without a bake.
void buildTerrainTile(const TerrainSource& t, uint32_t tx, uint32_t ty, std::vector<float>& positions, std::vector<uint32_t>& indices);
// What a rebuild of the terrain BLAS keys on.
uint64_t terrainKey(const TerrainSource& t);

// One packet of the shared static-prop geometry (mirrors Mc2ShadowPacket).
struct PacketRange {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    uint32_t baseVertex = 0;
};
// Appends the indices of `packets` (whole triangles only) to `out`, each rebased by its packet's baseVertex, so one index list addresses the shared VBO from
// its base. Indices >= vertexCount, ranges past the IBO and partial triangles are dropped. Returns the number of triangles appended.
uint32_t appendRebasedIndices(std::span<const uint32_t> ibo, std::span<const PacketRange> packets, uint32_t vertexCount, std::vector<uint32_t>& out);

// ---- materials (part 3) ----
inline constexpr uint32_t kMatAlphaOn = 1;    // albedoLayer indexes the colour-prop island's alpha-ON array (else alpha-OFF)
inline constexpr uint32_t kMatCutout = 2;     // the geometry is NON-OPAQUE: commit a candidate only when its albedo alpha >= alphaCut
inline constexpr uint32_t kMatTerrain = 4;    // materialId / packet = the terrain tile ID
inline constexpr uint32_t kMatMover = 8;
inline constexpr uint32_t kMatProp = 16;
inline constexpr float kAlphaCut = 0.5f;      // the raster's mip-0 cut (color_prop_tier1.frag)

// One row per BLAS geometry; std430 twin in shaders/vulkan/rt_scene_probe.comp.slang.
struct MaterialRow {
    int32_t albedoLayer = -1;    // layer in the array kMatAlphaOn selects; -1 = untextured
    uint32_t flags = 0;
    float alphaCut = kAlphaCut;
    int32_t materialId = -1;     // props: the raster PropMaterialGpu index (packetMaterialIds); terrain: the tile ID; -1 none
    float uvScaleX = 1.0f, uvScaleY = 1.0f;   // the raster's per-packet crop: uv = fract(uv) * scale
    uint32_t firstIndex = 0;     // props: first of this geometry's rebased indices in the published uv-index buffer
    uint32_t packet = 0;         // props: the global packet; terrain: the tile ID
    float canopy[3]{};            // procedural leaf vertices use the raster sway parameters
    float padding = 0.0f;
    friend constexpr bool operator==(const MaterialRow&, const MaterialRow&) = default;
};
static_assert(sizeof(MaterialRow) == 48);

inline constexpr uint32_t kMoverRow = 0;
inline constexpr uint32_t kPropRowBase = 1;
constexpr uint32_t terrainRowBase(uint32_t propRows) { return kPropRowBase + propRows; }
constexpr bool moverRowsCompatible(uint32_t oldPropRows, uint32_t newPropRows) {
    return terrainRowBase(oldPropRows) == terrainRowBase(newPropRows);
}

// What the colour-prop island routes for one packet.
struct PacketMaterial {
    int32_t layerOff = -1;       // alpha-OFF array layer (alpha class 0 types)
    int32_t layerOn = -1;        // alpha-ON array layer (alpha class 1 types)
    float uvX = 1.0f, uvY = 1.0f;
    int alphaTest = 0;           // mc2_static_prop_packet_alpha_test
    int32_t materialId = -1;
};
// The raster cuts an ON packet always and an OFF packet when it is alpha-tested and textured (untextured OFF samples vec4(1): never cut).
constexpr bool packetIsCutout(const PacketMaterial& p) { return p.layerOn >= 0 || (p.alphaTest != 0 && p.layerOff >= 0); }
constexpr MaterialRow propMaterialRow(const PacketMaterial& p, uint32_t firstIndex, uint32_t packet) {
    MaterialRow r;
    const bool on = p.layerOn >= 0;
    r.albedoLayer = on ? p.layerOn : p.layerOff;
    r.flags = kMatProp | (on ? kMatAlphaOn : 0u) | (packetIsCutout(p) ? kMatCutout : 0u);
    r.materialId = p.materialId;
    r.uvScaleX = p.uvX;
    r.uvScaleY = p.uvY;
    r.firstIndex = firstIndex;
    r.packet = packet;
    return r;
}
constexpr MaterialRow terrainMaterialRow(uint32_t tile) {
    MaterialRow r;
    r.flags = kMatTerrain;
    r.materialId = static_cast<int32_t>(tile);
    r.packet = tile;
    return r;
}
constexpr MaterialRow moverMaterialRow() {
    MaterialRow r;
    r.flags = kMatMover;
    return r;
}

// ---- software opacity micromap: whole-triangle cutout classes ----
// WHAT: a cutout triangle whose every possibly-sampled texel passes the cut is OPAQUE (the hardware accepts it, no shader alpha loop), one whose every texel
// fails is dropped from the BLAS, anything else stays NON-OPAQUE. WHY: the sun ray samples the alpha layer with a NEAREST, mip-0, clamp sampler at
// fract(uv) * uvScale (rt_sun_shadow.glsl), so the sampled texel set of a triangle is bounded by its uv box; the classes therefore never change a shadow.
// NOT PROVED for the footprint-filtered sun ray of surface receivers (linear, mips): vk_rt_scene.cpp keeps every cutout triangle Mixed (kClassifyCutouts).
enum class CutoutClass : uint8_t { Opaque, Transparent, Mixed };

// Count of texels passing the cut over a W x H alpha plane (summed-area table, O(1) rectangle queries).
class AlphaCoverage {
public:
    AlphaCoverage() = default;
    // `rgba` is W * H * 4 bytes (R first); a texel passes when alpha / 255 >= cut, the shader's compare.
    AlphaCoverage(std::span<const uint8_t> rgba, uint32_t w, uint32_t h, float cut = kAlphaCut) : w_(w), h_(h) {
        if (w == 0 || h == 0 || rgba.size() < static_cast<size_t>(w) * h * 4) { w_ = h_ = 0; return; }
        sum_.assign(static_cast<size_t>(w + 1) * (h + 1), 0u);
        for (uint32_t y = 0; y < h; ++y) {
            uint32_t row = 0;
            for (uint32_t x = 0; x < w; ++x) {
                row += (static_cast<float>(rgba[(static_cast<size_t>(y) * w + x) * 4 + 3]) / 255.0f >= cut) ? 1u : 0u;
                sum_[static_cast<size_t>(y + 1) * (w + 1) + x + 1] = sum_[static_cast<size_t>(y) * (w + 1) + x + 1] + row;
            }
        }
    }
    bool valid() const { return w_ != 0; }
    uint32_t width() const { return w_; }
    uint32_t height() const { return h_; }
    // Passing texels in [x0, x1] x [y0, y1] (inclusive, already inside the plane).
    uint32_t passing(int64_t x0, int64_t y0, int64_t x1, int64_t y1) const {
        const std::mdspan<const uint32_t, std::dextents<size_t, 2>> t(sum_.data(), h_ + 1u, w_ + 1u);
        return t[y1 + 1, x1 + 1] - t[y0, x1 + 1] - t[y1 + 1, x0] + t[y0, x0];
    }
private:
    uint32_t w_ = 0, h_ = 0;
    std::vector<uint32_t> sum_;
};

// The fract() intervals a coordinate range [lo, hi] covers: one, two when it wraps an integer, the whole [0, 1] when it spans a period. False on NaN / inf.
inline bool fractIntervals(float lo, float hi, float out[2][2], int& n) {
    if (!(lo <= hi) || !(hi - lo < 1.0e9f) || !(lo > -1.0e9f)) return false;
    const float fl = std::floor(lo), fh = std::floor(hi);
    if (fl == fh) { out[0][0] = lo - fl; out[0][1] = hi - fl; n = 1; }
    else if (fh == fl + 1.0f) { out[0][0] = lo - fl; out[0][1] = 1.0f; out[1][0] = 0.0f; out[1][1] = hi - fh; n = 2; }
    else { out[0][0] = 0.0f; out[0][1] = 1.0f; n = 1; }
    return true;
}

// Classifies one triangle given its three uvs (u0 v0 u1 v1 u2 v2). `margin` texels of slack on every side absorb the float error of the interpolated uv.
inline CutoutClass classifyCutoutTriangle(const AlphaCoverage& alpha, const float uv[6], float scaleX, float scaleY, int32_t margin = 1) {
    if (!alpha.valid()) return CutoutClass::Mixed;
    float lo[2] = {uv[0], uv[1]}, hi[2] = {uv[0], uv[1]};
    for (int k = 1; k < 3; ++k)
        for (int a = 0; a < 2; ++a) {
            lo[a] = uv[2 * k + a] < lo[a] ? uv[2 * k + a] : lo[a];
            hi[a] = uv[2 * k + a] > hi[a] ? uv[2 * k + a] : hi[a];
        }
    float iu[2][2], iv[2][2];
    int nu = 0, nv = 0;
    if (!fractIntervals(lo[0], hi[0], iu, nu) || !fractIntervals(lo[1], hi[1], iv, nv)) return CutoutClass::Mixed;
    const float sx = scaleX * static_cast<float>(alpha.width()), sy = scaleY * static_cast<float>(alpha.height());
    const int64_t maxX = static_cast<int64_t>(alpha.width()) - 1, maxY = static_cast<int64_t>(alpha.height()) - 1;
    uint64_t pass = 0, area = 0;
    for (int a = 0; a < nu; ++a)
        for (int b = 0; b < nv; ++b) {
            int64_t x0 = static_cast<int64_t>(std::floor(iu[a][0] * sx)) - margin, x1 = static_cast<int64_t>(std::floor(iu[a][1] * sx)) + margin;
            int64_t y0 = static_cast<int64_t>(std::floor(iv[b][0] * sy)) - margin, y1 = static_cast<int64_t>(std::floor(iv[b][1] * sy)) + margin;
            x0 = x0 < 0 ? 0 : x0 > maxX ? maxX : x0;   // clamp-to-edge: an out-of-range read lands on the border texel, which the clamped box holds
            x1 = x1 < 0 ? 0 : x1 > maxX ? maxX : x1;
            y0 = y0 < 0 ? 0 : y0 > maxY ? maxY : y0;
            y1 = y1 < 0 ? 0 : y1 > maxY ? maxY : y1;
            pass += alpha.passing(x0, y0, x1, y1);
            area += static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(y1 - y0 + 1);
        }
    return pass == area ? CutoutClass::Opaque : pass == 0 ? CutoutClass::Transparent : CutoutClass::Mixed;
}

}  // namespace mc2vk::rt::scene

#ifndef MC2_RT_PURE_ONLY

struct VkCommandBuffer_T;   // VkCommandBuffer, without pulling volk into every includer
struct VkAccelerationStructureKHR_T;
struct VkBuffer_T;
struct Mc2TerrainTier1Feed;

namespace mc2vk {
class VulkanContext;
}

namespace mc2vk::rt::scene {

// Main thread. SelfTest registers from its existing diagnostic setting. Losing
// the last consumer invalidates cached placements; feeds are sampled on demand.
bool demanded();
// PERF-03.11 S3a: running count of mover BLAS builds + rebuilds + refits (main thread), for per-frame deltas.
uint64_t moverBlasActions();
void setConsumer(Consumer consumer, bool registered);
// The static snapshot TLAS (props only, built once per membership change); binding 0 of the sun set. Null while unavailable or disabled.
VkAccelerationStructureKHR_T* sunShadowTlas();
void bakeTerrainSun(const Mc2TerrainTier1Feed& feed, VkBuffer_T* heights, VkBuffer_T* fineHeights);
// Mission load: builds the sun-bake compute pipeline and every frame slot's descriptor set so the first drawn frame creates none. True when nothing is needed.
bool prewarmTerrainSun();
// Mission load: allocates the sun-bake visibility buffer and chunk order for the mission's sun and heights (otherwise 8 ms in the first drawn frame).
void prewarmTerrainSunVisibility(const Mc2TerrainTier1Feed& feed, bool fineHeights);
// Writes the sun ray's alpha-cutout resources (kSunShadowBindings 1..11, binding 3 also says whether any mover is in the movers TLAS) and the movers-only TLAS (12) into `set`; false (set unusable this frame) until the prop materials, VBO and
// colour-prop alpha arrays exist. Call beside writeTlas, for the set drawn this frame.
// waterFloorZ (the water island only): appends sunCasterOccupancy for receivers at or above that height to binding 3.
bool writeSunCutouts(RayQuerySet& set, std::optional<float> waterFloorZ = std::nullopt);
bool sunMoversDemanded();
// The path tracer's view of the scene (vulkan_pt_reference.cpp): one TLAS over the static set and the movers, the material rows, the uv index, the prop
// VBO and the colour-prop alpha / albedo arrays. The handles are this frame's: use them inside the frame that asked, never keep them, and write every
// binding again each frame. False until the static TLAS, rows, uv index and VBO exist; an absent texture group leaves its views null (it may arrive
// later). `generation` changes at every static publish or invalidate, with the colour-prop map generation and with any texture view: restart the gather.
struct PtScene {
    VkAccelerationStructureKHR_T* tlas = nullptr;
    VkAccelerationStructureKHR_T* moverTlas = nullptr;   // the frame's movers-only TLAS; the static one stands in while `movers` is false
    bool movers = false;
    VkBuffer_T* materials = nullptr;
    VkBuffer_T* uvIndex = nullptr;
    uint64_t propVbo = 0;
    uint32_t propStride = 0;
    void* alphaOff[4] = {};   // VkImageView per size bucket, null where the bucket is absent
    void* alphaOn[4] = {};
    uint64_t generation = 0;
};
bool ptScene(PtScene& out);
// Terrain classes (MC2_TERRAIN_LEAN): the world rectangles (x0, y0, x1, y1) where a ground sun ray could meet a static caster, and where it could meet
// a live mover; false = unknown (sun unreadable or too low). Trees are not included: the caller has their positions.
// The static rectangles are kept and rebuilt only when the static TLAS is published again (or the sun or floor changes); `version` changes only
// when their content does (0 = none). The movers are listed afresh.
struct SunCasterReach {
    const std::vector<std::array<float, 4>>* statics = nullptr;
    uint64_t version = 0;
};
bool sunReachRects(float floorZ, SunCasterReach& casters, std::vector<std::array<float, 4>>& movers);
bool sunMoversReady();
// True when recordMovers will place this live rigid leaf in the movers TLAS (its shadow is ray traced); false keeps it in the raster mover map.
bool liveLeafTraced(uint32_t typeId, uint32_t instanceFlags);

// The terrain island's frame feed: rebuilds the terrain BLAS (and the TLAS) when the surface changed. Main thread.
void noteTerrain(const TerrainSource& t);
// The colour-prop island once its map geometry is resident (`propVbo` = its VBO's device address, 0 when the VBO lacks BDA usage): builds the missing type
// BLASes and rebuilds the TLAS when the registry generation moved. Main thread.
void updateProps(uint64_t propVbo);
// Scene flush, after the static-prop feed and before mechs; runs on mover-less frames too.
void recordFrame();
// Map unload (the prop geometry is going away): retires every prop BLAS, the records and the TLAS, and every mover.
void invalidateProps();

// One draw run of one mover this frame, already skinned on the GPU: positions R32G32B32_SFLOAT at `vertices` (device address, `vertexStride` apart),
// uint32 indices at `indices` (the node range's own vertex numbering). `anchor` is the actor's root in MC2 world (the self-test aims at it).
struct MoverGeometry {
    uint32_t key = 0;
    uint64_t vertices = 0;
    uint32_t vertexStride = 0;
    uint32_t vertexCount = 0;
    uint64_t indices = 0;
    uint32_t triangleCount = 0;
    float anchor[3] = {};
    bool vehicle = false;
    uint64_t pose = 0;   // moverPoseId of this run (0 = unknown: always refit)
    std::span<const CasterBox> boxes;   // this pose's bounds, one per bone; empty = unknown
    // Deferred bounds (the island leaves boxes empty): recordMovers computes them only when the actor's pose changed.
    const RunBones* runBones = nullptr;
    const float* bones = nullptr;
    uint32_t boneCount = 0;
    uint32_t baseBone = 0;
};
// A live rigid prop (a turret, a demoted static owner) at this frame's pose: an instance of its type's shared prop BLAS in the movers-only TLAS (mask
// kMaskLiveProp: one hard sun ray like a mech), with the type's own material rows so cutout geometry keeps its alpha test.
// `model` is GpuStaticPropInstance::modelMatrix.
struct LiveProp {
    uint32_t typeId = 0;
    float model[16] = {};
    uint32_t flags = 0;
};
// The mech island, in its frame command buffer `cb` (outside a render pass, after the skin dispatch), with its frame slot `slot` (the slot's previous
// submit has retired): refits / builds every drawn mover's BLAS and rebuilds the frame TLAS (static instances + every live mover).
// The first call of a frame records; a second call of the same frame has nothing to add. Main thread.
void recordMovers(VkCommandBuffer_T* cb, uint32_t slot, std::span<const MoverGeometry> geos,
                  std::optional<std::span<const LiveProp>> placements = std::nullopt);

}  // namespace mc2vk::rt::scene

#endif  // MC2_RT_PURE_ONLY
#endif  // MC2_VK_RT_SCENE_H
