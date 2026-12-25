// vk_rt_scene.cpp -- the Vulkan half of the persistent ray-visible scene (see vk_rt_scene.h for the policy). Owns, in IslandSlot::RtScene: one BLAS
// per static-prop type, one per terrain chunk, and the TLAS over the whole registry. Map-load builds block; prop updates use the frame queue. Replacements use new
// owners and published only when the TLAS over it was built, then the replaced TLAS and BLASes retire through VulkanContext::retire.
#include "vk_rt_scene.h"
#include "vk_rt_tet.h"
#include "../../mclib/anim_freeze.h"   // MC2_SMOKE_FREEZE_ANIM: tree sway holds still for pixel self-floors
#include "vk_rt_descriptors.h"
#include "visual_tuning_profile.h"
#ifdef MC2_RT_RAY_CENSUS
#include "rt_ray_census.h"   // PERF-52 ray census build only
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <cstdio>
#include <cstring>
#include <deque>
#include <format>
#include <filesystem>
#include <fstream>
#include <future>
#include <zlib.h>
#include <cstring>
#include <iterator>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "Gates/gate.h"
#include "Gates/render_options.h"
#include "../../RenderCore/gpu_abi/GpuStaticPropInstance.h"
#include "../../RenderWorld/RenderWorld.h"
#include "../../code/render_view.h"
#include "../../code/sim_tick_clock.h"
#include "../../mclib/battle_bench_sink.h"
#include "diagnostic_trace.h"
#include "gos_static_prop_batcher.h"
#include "gos_static_prop_registry.h"
#include "gos_static_prop_registry_internal.h"
#include "prop_array_buckets.h"
#include "texture_decode.h"
#include "mover_hidden_keys.h"
#include "utils/mc2log.h"
#include "vk_one_shot.h"
#include <vk_mem_alloc.h>   // VmaAllocationCreateInfo: the terrain-sun buffer is created concurrent over two queue families
#include "gameos.hpp"   // gos_GetUserDataDirectory (the stored tree share cache)
#include "vk_gpu_profile.h"
#include "vk_gpu_timestamps.h"
#include "hitch_stats.h"
#include "vk_island_util.h"
#include <tracy/Tracy.hpp>
#include "vk_rt_acceleration.h"
#include "vk_render_infra.h"   // headroom() for the prop build back-off
#include "vk_rt_selftest.h"
#include "vulkan_color_prop_island.h"
#include "vulkan_context.h"
#include "vulkan_mover_shadow.h"
#include "vulkan_shadow_island_live.h"
#include "vulkan_terrain_island.h"
#include "Gates/own/MC2_SHADOW_MOVER_SOFT.h"
#include "Gates/own/MC2_TREE_TET_SHADOW.h"
#include "Gates/own/MC2_TREE_CARD_SHADOW.h"
#include "Gates/own/MC2_TREE_REF_RAY.h"
#include "Gates/own/MC2_TREE_STORED_SHADOW.h"
#include "Gates/own/MC2_TREE_STORED_TILE.h"
#include "Gates/own/MC2_TREE_SUN_RADIUS_X100.h"
#include "shadow_bake_math.h"
#include "Gates/own/MC2_TREE_FINE_MILLI.h"
#include "Gates/own/MC2_TREE_FINE_CX.h"
#include "Gates/own/MC2_TREE_FINE_CY.h"
#include "Gates/own/MC2_TREE_FINE_SIZE.h"
#include "Gates/own/MC2_TREE_FINE_PASSES.h"
#include "Gates/own/MC2_TREE_FINE_RAYS.h"
#include "Gates/own/MC2_TREE_SHARE_BAKE.h"
#include "Gates/own/MC2_TREE_SHARE_ONLY.h"
#include "Gates/own/MC2_TREE_SCENE_DUMP.h"
#include "Gates/own/MC2_TREE_FELL_MS.h"
#include "Gates/own/MC2_TREE_FELL_X.h"
#include "Gates/own/MC2_TREE_FELL_Y.h"
#include "Gates/own/MC2_TREE_FELL_R.h"

namespace mc2vk::rt::scene {

namespace {

constexpr VkBufferUsageFlags kBuildInput = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr uint64_t kNone = ~0ull;
constexpr uint32_t kNoRow = ~0u;
constexpr uint32_t kMatWaitCalls = 120;        // updateProps calls a new type waits for the colour-prop material feed before building without materials
constexpr uint32_t kMatProbeWaitCalls = 600;   // MC2_VK_RT_SELFTEST: calls the material probe waits for the island's albedo arrays before it FAILs
constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
// FOLIAGE-LAB S: the sun disc radius (0.01 deg) the lab tree shadows are traced with; 0 = one hard ray, also the value outside the lab gates.
static uint32_t treeSunRadius100() {
    if (!mc2::gate::get<"MC2_TREE_STORED_SHADOW">() && !mc2::gate::get<"MC2_TREE_REF_RAY">()) return 0;
    const int g = mc2::gate::get<"MC2_TREE_SUN_RADIUS_X100">();
    return g >= 0 ? static_cast<uint32_t>(std::min(g, 600)) : static_cast<uint32_t>(std::lround(mc2shadow::kSunAngularRadiusDeg * 100.0f));
}
constexpr uint32_t kSunChunkQuads = 20, kSunChunkSamples = 1025, kSunHeaderWords = 7;
constexpr uint32_t kSunChunkCells = (kSunChunkSamples - 1) * (kSunChunkSamples - 1);
// FOLIAGE-LAB S, layout after the coarse share (mirrors terrainSunAccBase / terrainSunSparse* in the slang includes): ray-sum chunk, then the sparse fine store
constexpr uint64_t kAccWords = 1024ull * 1024ull, kSparseBlocks = 128ull * 128ull, kSparseSlotsPerChunk = 983ull;
constexpr uint64_t accBaseWord(uint32_t count) {
    return kSunHeaderWords + count * (1ull + kSunChunkCells) + kSunChunkSamples * kSunChunkSamples + count + count * kSunChunkCells / 4;
}
constexpr uint64_t sparseBaseWord(uint32_t count) { return accBaseWord(count) + kAccWords; }
constexpr uint64_t sparseSlots(uint32_t count) { return count * kSparseSlotsPerChunk; }
constexpr uint64_t kListWords = 4096 + 1 + 16384 + 1;   // the bake's work lists (mirrors terrainSunListBase)
constexpr uint64_t sparseWords(uint32_t count) { return 1 + count * kSparseBlocks + sparseSlots(count) * (64 + 256) + kListWords; }
constexpr uint64_t listBaseWord(uint32_t count) { return sparseBaseWord(count) + sparseWords(count) - kListWords; }
constexpr uint64_t sparseTableWord(uint32_t count) { return sparseBaseWord(count) + 1; }
constexpr uint64_t sparsePoolWord(uint32_t count) { return sparseTableWord(count) + count * kSparseBlocks; }   // one 32-bit cell word per cell (rt_terrain_sun_cache.glsl)
constexpr uint32_t kSunCellGroups = (kSunChunkSamples - 1) / 8;
constexpr uint32_t kSunChunkGroups = (kSunChunkSamples + 7) / 8;
constexpr uint32_t kSunMissionGroups = 8, kSunLoadGroups = 32;
// Include the ray's 512-unit reach and the receiver's half-unit normal offset.
constexpr float kSunCasterReach = 513.0f;

struct SunChunkPush {
    float sun[4];
    float halfMap, visualBlend;
    int32_t mapSide, fineSide;
    uint32_t side, chunk, firstRow, pass;   // pass 0: sample strip into the scratch chunk; 1: reduce the finished scratch chunk to cell words
};
static_assert(sizeof(SunChunkPush) == 48);

struct SunBakeSlot {
    RayQuerySet set;
    OwnedQueryPool timings;
    uint32_t batch = 0, chunks = 0;
};

struct SunCaster {
    VkAccelerationStructureInstanceKHR instance;
    std::array<float, 4> bounds;   // min X, min Y, max X, max Y in ray space
};

struct TerrainSunBake {
    OwnedBuffer visibility;
    OwnedPipeline pipeline;
    std::array<SunBakeSlot, kMaxFramesInFlight> slots;
    std::vector<uint32_t> order;
    int32_t orderCameraChunk[2]{INT32_MIN, INT32_MIN};   // the camera chunk `order` was sorted for
    std::vector<uint8_t> ready;
    std::vector<SunCaster> casters;
    std::array<uint64_t, 2> heightVersions{};
    std::array<float, 4> sun{};
    std::chrono::steady_clock::time_point published{}, snapshot{};
    uint32_t next = 0, firstGroup = 0, batch = 0;
    std::vector<uint8_t> shareHave;   // FOLIAGE-LAB S: per chunk, the stored tree share is valid (traced or loaded from disk)
    uint64_t shareKey = 0;
    std::chrono::steady_clock::time_point shareKeyedAt{};
    std::vector<uint8_t> shareDirty;   // a tree near the chunk changed: its old share stays in use until the rows are traced again
    uint32_t shareChunk = 0xFFFFFFFFu, shareGroup = 0;   // the chunk whose share is being traced, and its next row group (8 rows each)
    SunBakeSlot asyncSlot;   // the share's own descriptor set for the async compute queue (one job in flight)
    uint64_t asyncValue = 0;   // timeline value of the job in flight (0 = none)
    uint32_t asyncChunk = 0, asyncG = 0;
    bool asyncLast = false, asyncStale = false, asyncFine = false;
    uint32_t fineGroup = 0;   // dense fine patch: row groups done (over all ray passes)
    // THE LIMITER: groups (32x8 cells) per async tree-bake submit, one estimate per kind of work (coarse rays, find, sparse rays, dense lab patch)
    uint32_t tile[4] = {32, 16, 32, 32};
    uint32_t asyncStage = 0;
    double maxMs = 0.0, sumMs = 0.0, floorMs = 1e9;   // floorMs: the smallest submit seen = the queue's latency floor, not work
    uint32_t subs = 0, overs = 0;
    std::chrono::steady_clock::time_point asyncT0{};   // when the job in flight was submitted (wall clock, for the 50 ms whole-submit stop)
    double stageMs[4]{}, stageG[4]{}; uint32_t stageN[4]{};   // per stage: GPU ms, groups and submits so far (fixed part = ms that does not shrink with the groups)
    bool listMode = false;   // this chunk is traced from work lists (first bake of the chunk); a re-trace sweeps as before
    uint32_t listActive = 0, listSparseN = 0;   // coarse groups on the list; sparse blocks the find pass listed (read back)
    std::vector<uint32_t> listIds;
    OwnedBuffer readback;
    double stageStart[4]{}, stageDisp[4]{}, stageTail[4]{}; uint32_t stageDispN[4]{}, stageMarked[4]{};   // per submit: start overhead, dispatches, tail (GPU ms)
    bool aborted = false;   // HARD RULE: one submit over 30 ms stops the bake for good (log line), never goes on
    bool fineDone = false;
    std::chrono::steady_clock::time_point fineT0{};
    std::chrono::steady_clock::time_point shareT0{};
    bool shareSaved = false;
    std::future<std::vector<uint8_t>> loadFut;   // the cache file read on a worker thread (empty vector = no usable file)
    uint64_t loadKey = 0;
    std::chrono::steady_clock::time_point loadT0{};
    std::future<void> saveFut;   // the cache file write on a worker thread
    uint64_t terrainHash = 0, terrainHashVersion = ~0ull;
    bool shareTrust = false;   // loaded from disk for the current scene: the first caster diff (everything is "new") must not drop it
    uint32_t bindsCached = 0, bindsUncached = 0;   // PERF-54 SUN_BAKE rows: receivers bound with / without the cache since the last row
    float timestampNs = 0.0f;
    bool unavailable = false;
};

struct ProbePoint {
    float x = 0, y = 0, h = 0;   // a grid vertex (the object-ID probe)
    float mx = 0, my = 0;        // the centre of the cell right of / above it, inside `tile` (the material probe)
    uint32_t tile = 0;
};

// MC2_VK_RT_SELFTEST material probe target: one triangle of a prop type, local space.
struct Target {
    float v[9] = {};
    uint32_t row = 0;            // local prop row (MaterialRow index - kPropRowBase)
    uint32_t prim = 0;           // primitive index inside that row's geometry
    float area = 0.0f;
    bool cutout = false;
    bool valid = false;
};
constexpr size_t kTargetCandidates = 8;   // per type and class, largest first, none with a coplanar twin

// CPU copy of the traced terrain grid (MC2_VK_RT_SELFTEST only): the probe keeps its targets above the ground.
struct TerrainGrid {
    int32_t side = 0;
    float step = 128.0f, halfMap = 0.0f;
    std::vector<float> h;
    // The highest of the four grid corners around world (x, y): a conservative terrain height.
    float maxAt(float x, float y) const {
        if (side < 2) return 0.0f;
        const int32_t gx = std::clamp(static_cast<int32_t>(std::floor((x + halfMap) / step)), 0, side - 2);
        const int32_t gy = std::clamp(static_cast<int32_t>(std::floor((halfMap - y) / step)), 0, side - 2);
        const size_t i = static_cast<size_t>(gx) + static_cast<size_t>(gy) * static_cast<size_t>(side);
        return std::max({h[i], h[i + 1], h[i + static_cast<size_t>(side)], h[i + static_cast<size_t>(side) + 1]});
    }
};

// Plane data of a triangle (local space).
struct TriPlane {
    float n[3], c[3], radius;
    bool ok;
};
TriPlane triPlane(const float v[9]) {
    TriPlane p{};
    const float e1[3] = {v[3] - v[0], v[4] - v[1], v[5] - v[2]}, e2[3] = {v[6] - v[0], v[7] - v[1], v[8] - v[2]};
    p.n[0] = e1[1] * e2[2] - e1[2] * e2[1];
    p.n[1] = e1[2] * e2[0] - e1[0] * e2[2];
    p.n[2] = e1[0] * e2[1] - e1[1] * e2[0];
    const float len = std::sqrt(p.n[0] * p.n[0] + p.n[1] * p.n[1] + p.n[2] * p.n[2]);
    p.ok = len > 1e-6f;
    if (!p.ok) return p;
    for (float& c : p.n) c /= len;
    for (int r = 0; r < 3; ++r) p.c[r] = (v[r] + v[3 + r] + v[6 + r]) / 3.0f;
    for (int k = 0; k < 3; ++k) {
        float d2 = 0.0f;
        for (int r = 0; r < 3; ++r) d2 += (v[3 * k + r] - p.c[r]) * (v[3 * k + r] - p.c[r]);
        p.radius = std::max(p.radius, std::sqrt(d2));
    }
    return p;
}

// The candidate targets of one class: the largest triangles with no coplanar, overlapping twin (a ground plate or a doubled face would win the ray
// instead of the target).
std::vector<Target> pickCandidates(const std::vector<Target>& all, bool cutout) {
    constexpr float kEps = 0.05f;
    constexpr size_t kExamine = 64;
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < all.size(); ++i)
        if (all[i].cutout == cutout) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return all[a].area > all[b].area; });
    std::vector<Target> out;
    for (size_t k = 0; k < order.size() && k < kExamine && out.size() < kTargetCandidates; ++k) {
        const Target& tg = all[order[k]];
        const TriPlane p = triPlane(tg.v);
        if (!p.ok) continue;
        bool twin = false;
        for (uint32_t j = 0; j < all.size() && !twin; ++j) {
            if (j == order[k]) continue;
            const TriPlane q = triPlane(all[j].v);
            if (!q.ok) continue;
            const float dot = p.n[0] * q.n[0] + p.n[1] * q.n[1] + p.n[2] * q.n[2];
            if (std::abs(dot) < 0.999f) continue;
            bool inPlane = true;
            for (int v = 0; v < 3 && inPlane; ++v) {
                float dist = 0.0f;
                for (int r = 0; r < 3; ++r) dist += (all[j].v[3 * v + r] - p.c[r]) * p.n[r];
                inPlane = std::abs(dist) < kEps;
            }
            if (!inPlane) continue;
            float apart = 0.0f;
            for (int r = 0; r < 3; ++r) apart += (q.c[r] - p.c[r]) * (q.c[r] - p.c[r]);
            twin = std::sqrt(apart) < p.radius + q.radius;
        }
        if (!twin) out.push_back(tg);
    }
    return out;
}

struct BuildStats {
    uint64_t builtBytes = 0;
    uint32_t buildCalls = 0;     // vkCmdBuildAccelerationStructuresKHR calls for the BLASes (batched)
    uint64_t scratchSpan = 0;    // the largest batch's scratch span
};

// One skinned mover (a mech or a vehicle): its updatable BLAS over every draw run of the actor, rebuilt by refitAction.
struct Mover {
    uint32_t key = 0;          // feed.motionKeys (RenderWorld handle, or bit 31 + shape address)
    uint32_t slot = 0;         // custom index kMechIdFirst + slot
    AccelStructure blas;
    uint32_t refits = 0;       // since the last build
    uint64_t pose = 0;         // MC2_PERF_AS_SKIP: the combined pose id the BLAS last built or refitted from successfully (0 = none)
    uint64_t lastSeen = 0;     // the frame it was last drawn
    float anchor[3] = {};      // root bone, MC2 world, at lastSeen
    bool vehicle = false;
};

// TREE-TT-3 tet canopy proxies (MC2_TREE_TET_SHADOW): one hull BLAS per species, the walk data in one storage buffer (sun set binding 17).
struct TetProxies {
    std::string key;                    // the species set these were built for ("uncovered": a tree type has no species)
    std::vector<AccelStructure> blas;   // by slot
    OwnedBuffer data;
};

class State final : public IslandState {
public:
    ScratchArena scratch;
    AsStoragePool propPool;                         // storage of the static prop BLASes (shared pool buffers, not one buffer each)
    VkCommandBuffer frameCmd = VK_NULL_HANDLE;
    bool frameWork = false;
    uint64_t queuedVbo = 0;
    // Movers (part 2). The mover TLAS is rebuilt in the mech frame command buffer every frame over the static instances + every live mover.
    std::vector<VkAccelerationStructureInstanceKHR> pendingInst, staticInst;   // the static TLAS's instances (built / published)
    // One rest copy per procedural type/LOD. Rigid trees already have triangle BLASes.
    std::map<VkDeviceAddress, AccelStructure> treeRest;
    AccelStructure treeTlas;
    bool treesPresent = false;
    float maxTreeTopZ = 1e9f;                       // world z of the highest static tree AABB top incl. sway padding (sun tree ray cap); 1e9 = unbounded
    bool treeTopDirty = true;                       // the tree set, their bounds or the sway padding changed
    std::map<VkDeviceAddress, std::array<float, 6>> sunCasterBounds;
    std::vector<Mover> movers;                      // sorted by key
    uint32_t nextSlot = 0;
    std::deque<uint32_t> freeSlots;                 // left slots, reused FIFO once nextSlot reached kMoverSlots
    std::vector<OwnedBuffer> moverInst;             // per frame slot: the TLAS build input (host-written; the slot's previous submit retired)
    std::vector<uint32_t> moverInstCap;             // instances per moverInst
    std::vector<uint64_t> moverInstFrame;           // the frame that last wrote each moverInst (a same-frame rebuild takes a fresh buffer)
    uint32_t moverInstSameFrame = 0;                // same-frame fresh buffers taken (logged, rate-limited)
    std::vector<VkAccelerationStructureInstanceKHR> instStage;
    AccelStructure moverTlas;
    bool moverTlasDirty = true;
    uint64_t liveHash = 0;           // the live props (type + pose) of the last built movers TLAS: a change rebuilds it
    uint32_t moverLive = 0;          // mover instances in the last built movers TLAS (the sun ray skips mover work at 0)
    uint32_t moverLiveProps = 0;     // of those, the live rigid props (kMaskLiveProp)
    // Live rigid props offered this frame and the ones the movers TLAS cannot place (sway flag, or a type with no BLAS): those cast nowhere on RT.
    uint32_t liveOffered = 0, liveSway = 0, liveNoBlas = 0;
    // Live-only types (registered for the raster, absent from the static snapshot) whose BLAS the movers TLAS needs: built by the next prop update.
    // liveAsked (by typeID) holds every type already handed over, so a refused build is not retried every frame.
    std::vector<uint32_t> liveTypesWanted;
    std::vector<uint8_t> liveAsked;
    ScratchArena moverScratch;
    uint64_t moverBuilds = 0, moverRefits = 0, moverRebuilds = 0, moverRetired = 0, moverLeft = 0, moverDropped = 0, moverFailed = 0;
    uint64_t lastLedgerFrame = 0, lastLiveFrame = 0, firstMoverFrame = 0;
    uint32_t lastLedgerLive = ~0u;
    uint64_t moverPoseSkips = 0;                    // MC2_PERF_AS_SKIP: BLAS jobs skipped for an unchanged pose
    uint32_t moverProbe = 0;                        // MC2_VK_RT_SELFTEST: 0 pending, 1 victim despawned, 2 done
    uint32_t moverTlasFailed = 0;                   // frame TLAS build failures (first three logged)
    uint64_t moverTlasFrame = ~0ull;
    uint64_t moverProbeFrame = 0;
    uint32_t victimKey = 0, victimIndex = 0;
    float victimAnchor[3] = {};
    std::vector<uint32_t> suppressed;               // the self-test's despawned victim stays out
    std::vector<AccelStructure> propBlas;           // by typeID; empty: no geometry (or not built yet)
    std::vector<uint8_t> propTried;                 // by typeID: a build was attempted with the current VBO
    std::vector<float> swayPadding;                // by typeID: conservative local-space padding of procedural leaf bounds
    // TREE-TT-3 tet canopy proxies (MC2_TREE_TET_SHADOW): one hull BLAS per species, the walk data in one storage buffer (sun set binding 17).
    TetProxies tet;                                 // published together with the TLAS that references them
    std::map<uint32_t, uint32_t> tetSlotOfType;     // tree type -> proxy slot of that TLAS; empty: no proxy casters
    std::vector<AccelStructure> terrainBlas;        // by chunk
    AccelStructure tlas;
    std::vector<GpuStaticPropInstance> instances;   // the registry snapshot the records point into
    std::vector<uint32_t> objectIds;                // per instance
    uint64_t propVbo = 0, propGen = kNone, propGenFailed = kNone;
    uint64_t propNeedFailed = 0;                    // bytes the last refused prop build asked for: no retry until the budget has that much room
    bool propBackoffLogged = false;
    bool warmSkip = false;                          // the warm (camera-move LOD) types were given up for this map: a build with them did not fit
    bool warmDone = false;                          // the warm types have their BLASes: later builds do not collect them again
    uint64_t terrainKeyLive = kNone, terrainKeyFailed = kNone;
    std::vector<ProbePoint> terrainProbe;
    uint32_t tlasInstances = 0, tlasProps = 0, dropped = 0;
    bool probed = false;
    // Materials (part 3): published with the TLAS (row layout in vk_rt_scene.h MATERIALS).
    std::vector<MaterialRow> propRows;              // local prop rows (row - kPropRowBase), type by type in build order
    std::vector<uint32_t> typeRowBase;              // by typeID: the type's first local prop row, kNoRow until built
    std::vector<uint32_t> uvIndices;                // every prop geometry's rebased indices (MaterialRow::firstIndex), CPU copy of uvIndex
    OwnedBuffer materials, uvIndex, pendingMat, pendingUv;
    uint64_t materialBytes = 0, pendingMaterialBytes = 0;
    std::vector<std::array<std::vector<Target>, 2>> typeTarget;  // by typeID: [0] opaque, [1] cutout candidates (pickCandidates)
    TerrainGrid terrainGrid;                        // MC2_VK_RT_SELFTEST only
    uint32_t propStride = 0;
    struct SunParamsSlice {
        std::array<uint32_t, 9> params;
        FrameAlloc slice;
    };
    uint64_t sunParamsFrame = ~0ull;
    std::vector<SunParamsSlice> sunParams;
#ifdef MC2_RT_RAY_CENSUS
    // PERF-52 ray census (rt_ray_census.h): one host-visible counter buffer bound at kBinding of every sun set; the GPU only adds to it.
    OwnedBuffer rayCensus;
    std::array<uint32_t, census::kWords> censusBefore{};
    uint64_t censusBeforeFrame = 0;
    bool censusFailed = false;
#endif
    // PERF-55 S1: sunCasterOccupancy of the published static casters, rebuilt when the snapshot, the sun or the floor changes.
    std::vector<uint32_t> waterOcc;
    std::chrono::steady_clock::time_point waterOccSnapshot{};
    std::array<float, 5> waterOccKey{};   // sun, floor z
    uint32_t waterOccBuilds = 0;
    uint64_t livePropsFrame = ~0ull;
    std::vector<LiveProp> liveProps;
    TerrainSunBake sunBake;
    OwnedSampler sunSampler;
    uint32_t matWait = 0, matProbeWait = 0, propsWithoutMaterial = 0, deadInstances = 0, deadSway = 0, deadUntextured = 0, deadNoRow = 0;   // deadInstances: sun-dead instances left out of the last static TLAS
    uint64_t cutoutTrisOpaque = 0, cutoutTrisDropped = 0, cutoutTrisMixed = 0;   // software-OMM classes of every published cutout triangle (vk_rt_scene.h)
    bool matProbed = false;

    static bool exists() {
        auto* ctx = mc2vk::engineVulkanContextIfValid();
        return ctx && ctx->islandSlot(IslandSlot::RtScene) != nullptr;
    }
    static State& instance() {
        auto& slot = mc2vk::getOrCreateEngineVulkanContext().islandSlot(IslandSlot::RtScene);
        if (!slot) slot = std::make_unique<State>();
        return static_cast<State&>(*slot);
    }
};

VulkanContext* rayContext() {
    if (!mc2vk::engineVulkanContextValid()) return nullptr;
    VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    return (ctx.device() != VK_NULL_HANDLE && ctx.rt().accel && ctx.rt().rayQuery) ? &ctx : nullptr;
}

Demand& consumers() {
    static Demand demand = [] {
        Demand d;
        d.set(Consumer::SelfTest, mc2::gate::get<"MC2_VK_RT_SELFTEST">());
        return d;
    }();
    return demand;
}

double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

template <class Seq>
void retireEach(VulkanContext& ctx, Seq& seq) {
    for (auto& a : seq)
        if (a) ctx.retire(std::move(a));
    seq.clear();
}

// Builds one BLAS per geometry list into `out` (same order) with PREFER_FAST_TRACE; static BLASes are never compacted (vk_rt_scene.h BUILD FLAGS). All
// or nothing: on any failure `out` is retired and false returned. An empty list yields an empty structure (every listed geometry must have triangles).
const char* g_failStage = "none";   // the last scene-build failure point, printed on the FAIL lines
std::string g_failWhy;   // the failed check and its values (takeLastRecordFailure), printed after the stage

bool buildStatic(VulkanContext& ctx, State& s, const std::vector<std::vector<TriangleGeometry>>& geos, std::string_view name, std::vector<AccelStructure>& out,
                 BuildStats& st, AsStoragePool* pool = nullptr) {
    out.clear();
    out.resize(geos.size());
    if (std::all_of(geos.begin(), geos.end(), [](const std::vector<TriangleGeometry>& g) { return g.empty(); })) return true;
    std::vector<BlasJob> jobs(geos.size());
    for (size_t i = 0; i < geos.size(); ++i) {
        jobs[i].geometries = geos[i];
        jobs[i].blas = &out[i];
    }
    bool ok = true;
    auto record = [&](VkCommandBuffer cmd) {
        recordBarrier(ctx, cmd, Phase::Upload, Phase::Blas);
        // One build call per scratch group, each BLAS on its own scratch sub-range (scratchBatchPlan), instead of one call and one barrier per BLAS.
        uint32_t calls = 0;
        VkDeviceSize span = 0;
        if (!recordBlasJobs(ctx, cmd, jobs, BuildFlags{}, name, s.scratch, &calls, &span, pool)) {
            g_failStage = "blas_record";
            ok = false;
            return;
        }
        for (size_t i = 0; i < geos.size(); ++i)
            if (!geos[i].empty() && !jobs[i].ok) { g_failStage = "blas_job"; ok = false; }   // recorded builds of the others still complete; everything retires below
        st.buildCalls += calls;
        st.scratchSpan = std::max<uint64_t>(st.scratchSpan, span);
        recordBarrier(ctx, cmd, Phase::Blas, Phase::Tlas);
    };
    if (s.frameCmd) {
        s.frameWork = true;
        record(s.frameCmd);
        for (const auto& a : out) st.builtBytes += a ? a.size() : 0;
        s.scratch.retireStale(ctx);
        if (!ok) retireEach(ctx, out);
        return ok;
    }
    const bool submitted = submitOneShot(ctx, record, "rt_scene blas");
    s.scratch.retireStale(ctx);
    if (!submitted || !ok) {
        if (!submitted) g_failStage = "blas_submit";
        retireEach(ctx, out);
        return false;
    }
    for (const auto& a : out) if (a) st.builtBytes += a.size();
    return true;
}

// Builds the TLAS over `terrain` + the prop BLASes (`props` replaces s.propBlas entries where non-empty) into a new owner. Nothing is published here.
// Also builds the material table (mover row, `propRows`, one row per terrain tile) and the uv-index buffer into s.pendingMat / s.pendingUv: the caller
// publishes them with the TLAS (publishMaterials) or retires them.
void retirePending(VulkanContext& ctx, State& s) {
    if (s.pendingMat) ctx.retire(std::move(s.pendingMat));
    if (s.pendingUv) ctx.retire(std::move(s.pendingUv));
    s.pendingMaterialBytes = 0;
}

void publishMaterials(VulkanContext& ctx, State& s) {
    if (s.pendingMat) {
        if (s.materials) ctx.retire(std::move(s.materials));
        s.materials = std::move(s.pendingMat);
    }
    if (s.pendingUv) {
        if (s.uvIndex) ctx.retire(std::move(s.uvIndex));
        s.uvIndex = std::move(s.pendingUv);
    }
    s.materialBytes = s.pendingMaterialBytes;
    s.pendingMaterialBytes = 0;
}

std::optional<AccelStructure> buildInstanceTlas(VulkanContext& ctx, State& s,
        const std::vector<VkAccelerationStructureInstanceKHR>& inst, std::string_view name) {
    AccelStructure tlas;
    if (inst.empty()) return tlas;   // an empty scene: nothing to trace, still a valid (empty) snapshot

    mc2_hitch2::Scope hsInst("rt.tlas.instbuf");
    OwnedBuffer buf;
    if (!buf.createFilled(ctx.allocator(), ctx.device(), inst.data(), inst.size() * sizeof(inst[0]), kBuildInput, "rt_scene.instances", kInstanceAddressAlignment)) {
        g_failStage = "instance_buffer";
        return std::nullopt;
    }
    // Membership changes always use BUILD, including the static publish on mover-less frames.
    BuildFlags flags;
    flags.preferFastTrace = true;   // built once per membership change and traced every frame; the per-frame mover TLAS is the fast-build one
    hsInst.end();
    mc2_hitch2::Scope hsTlas("rt.tlas.record");
    bool ok = false;
    auto record = [&](VkCommandBuffer cmd) {
        recordBarrier(ctx, cmd, Phase::Upload, Phase::Tlas);
        if (!recordTlasBuild(ctx, cmd, buf.deviceAddress(), static_cast<uint32_t>(inst.size()), flags, name, tlas, s.scratch)) { g_failStage = "tlas_record"; g_failWhy = takeLastRecordFailure(); return; }
        recordBarrier(ctx, cmd, Phase::Tlas, Phase::Consumer);
        ok = true;
    };
    bool submitted = true;
    if (s.frameCmd) { s.frameWork = true; record(s.frameCmd); }
    else submitted = submitOneShot(ctx, record, "rt_scene tlas");
    s.scratch.retireStale(ctx);
    ctx.retire(std::move(buf));
    if (!submitted || !ok) {
        if (!submitted) g_failStage = "tlas_submit";
        if (tlas) ctx.retire(std::move(tlas));
        return std::nullopt;
    }
    return tlas;
}

bool treeControl() {
    static const bool enabled = mc2::gate::get<"MC2_PERF_TREE_TLAS">();
    return enabled;
}

// PERF-52 structural control only. Keep the animated TLAS bound until static visibility
// is validated. TODO(PERF-52): bind treeTlas only at rtSunTreeVisibility's query,
// falling back to sunPropTlas. Compare with sway disabled in both arms before testing
// affine motion (which cannot reproduce per-vertex sway exactly).
void publishTreeControl(VulkanContext& ctx, State& s) {
    ZoneScopedN("RT.Tree.RestTLAS");
    if (s.treeTlas) ctx.retire(std::move(s.treeTlas));
    std::vector<VkAccelerationStructureInstanceKHR> trees;
    std::set<VkDeviceAddress> unique;
    auto rest = [&](VkDeviceAddress source) -> VkDeviceAddress {
        auto it = s.treeRest.find(source);
        if (it == s.treeRest.end()) return source;
        const auto& [key, blas] = *it;
        return blas ? blas.address() : 0;
    };
    if (!collectTreeInstances(s.staticInst, rest, trees)) {
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "PERF-52 missing rest BLAS");
        return;
    }
    for (const auto& tree : trees) unique.insert(tree.accelerationStructureReference);
    // Serialize reuse of the static build scratch arena after the scene TLAS.
    if (s.frameCmd && !trees.empty()) recordBarrier(ctx, s.frameCmd, frameRebuildBarrier());
    auto result = buildInstanceTlas(ctx, s, trees, "rt_scene.tree_tlas");
    if (!result) {
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "PERF-52 tree TLAS failed stage={}", g_failStage);
        return;
    }
    s.treeTlas = std::move(*result);
    TracyPlot("RT.Tree.RestBLAS.Active", static_cast<int64_t>(unique.size()));
    TracyPlot("RT.Tree.Instances", static_cast<int64_t>(trees.size()));
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "PERF-52 rest_blas={} tree_instances={} tlas_bytes={}",
              unique.size(), trees.size(), s.treeTlas ? s.treeTlas.size() : 0);
}

// TREE-TT-3: the sidecar layout and its parser live in vk_rt_tet.h (tools/tree_foliage_cook.py --tet-proxy writes it).
std::optional<tet::Sidecar> readTetSidecar(std::string_view species) {
    const std::string name(species);
    std::ifstream in("data/model_overrides/" + name + "/" + name + ".tetproxy.bin", std::ios::binary);   // path-audit: loose-only (beside the species' glb files)
    if (!in) return std::nullopt;
    return tet::parseSidecar(in);
}

std::optional<tet::CardSidecar> readCardSidecar(std::string_view species) {
    const std::string name(species);
    std::ifstream in("data/model_overrides/" + name + "/" + name + ".cardproxy.bin", std::ios::binary);   // path-audit: loose-only (beside the species' glb files)
    if (!in) return std::nullopt;
    return tet::parseCardSidecar(in);
}

void retireTet(VulkanContext& ctx, TetProxies&& t) {
    for (AccelStructure& a : t.blas) if (a) ctx.retire(std::move(a));
    t.blas.clear();
    if (t.data) ctx.retire(std::move(t.data));
}

// What the next TLAS carries for the tree types of `instances`. Nothing here touches the published state: `staged` (set only when the species set changed)
// is published together with the TLAS that references it, or retired unpublished when that build fails.
struct TetPlan {
    std::optional<TetProxies> staged;
    std::map<uint32_t, uint32_t> slotOfType;   // tree type -> proxy slot; empty: no proxy casters
};

TetPlan planTetProxies(VulkanContext& ctx, State& s, const std::vector<GpuStaticPropInstance>& instances) {
    TetPlan plan;
    const bool cardMode = mc2::gate::get<"MC2_TREE_CARD_SHADOW">();   // FOLIAGE-LAB S stand-in B: masked cards in the same hull slot (mask 0x40, sunTreesPresent bits 1 and 2)
    if (!mc2::gate::get<"MC2_TREE_TET_SHADOW">() && !cardMode) {
        if (!s.tet.key.empty() || !s.tet.blas.empty() || s.tet.data) plan.staged.emplace();
        return plan;
    }
    std::set<uint32_t> treeTypes;
    std::map<uint32_t, std::string> speciesOf;
    for (const GpuStaticPropInstance& g : instances) {
        float canopy[3];
        if (treeTypes.contains(g.typeID) || !mc2PeekStaticPropTreeCanopy(g.typeID, canopy)) continue;
        treeTypes.insert(g.typeID);
        if (auto name = mc2_static_prop_tree_species(g.typeID)) speciesOf.emplace(g.typeID, std::move(*name));
    }
    const bool covered = tet::coversEveryTree(treeTypes, speciesOf);
    std::set<std::string> species;
    std::string key = treeTypes.empty() ? "" : "uncovered";
    if (covered) {
        for (const auto& [ty, name] : speciesOf) species.insert(name);
        key.clear();
        for (const std::string& n : species) key += n + ";";
    }
    if (key != s.tet.key) {
        plan.staged.emplace();
        plan.staged->key = key;
        if (!covered && !treeTypes.empty())
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "tet proxies off: {} of {} tree types name no data/model_overrides species (they keep the baked/raster tree shadow)",
                      treeTypes.size() - speciesOf.size(), treeTypes.size());
        std::vector<tet::Sidecar> sidecars;
        std::vector<tet::CardSidecar> cardCars;
        bool ok = covered;
        for (const std::string& n : species) {
            if (cardMode) {
                auto card = readCardSidecar(n);
                if (!card) {
                    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "card proxies off: no readable data/model_overrides/{0}/{0}.cardproxy.bin", n);
                    ok = false;
                    break;
                }
                cardCars.push_back(std::move(*card));
                continue;
            }
            auto sidecar = readTetSidecar(n);
            if (!sidecar) {
                MC2_EVENT(Vk, "VK_RT_SCENE", 1, "tet proxies off: no readable data/model_overrides/{0}/{0}.tetproxy.bin", n);
                ok = false;
                break;
            }
            sidecars.push_back(std::move(*sidecar));
        }
        if (ok && !cardCars.empty()) {
            // Blob: per slot {vertWord, maskWord, res, cards}, then per species the card corners (floats) and the alpha bytes packed four to a word.
            std::vector<uint32_t> blob(4 * cardCars.size());
            for (size_t i = 0; i < cardCars.size(); ++i) {
                const tet::CardSidecar& c = cardCars[i];
                const uint32_t vertWord = static_cast<uint32_t>(blob.size());
                for (float v : c.verts) blob.push_back(std::bit_cast<uint32_t>(v));
                const uint32_t maskWord = static_cast<uint32_t>(blob.size());
                blob.resize(blob.size() + (c.mask.size() + 3) / 4, 0u);
                std::memcpy(blob.data() + maskWord, c.mask.data(), c.mask.size());
                blob[4 * i] = vertWord, blob[4 * i + 1] = maskWord, blob[4 * i + 2] = c.res, blob[4 * i + 3] = c.cards;
            }
            std::vector<OwnedBuffer> hullBuffers(cardCars.size());
            std::vector<std::vector<TriangleGeometry>> geos(cardCars.size());
            ok = plan.staged->data.createFilled(ctx.allocator(), ctx.device(), blob.data(), blob.size() * sizeof(uint32_t), kStorage, "rt_scene.card_proxy");
            for (size_t i = 0; ok && i < cardCars.size(); ++i) {
                const tet::CardSidecar& c = cardCars[i];
                std::vector<uint32_t> bytes(c.verts.size() + 6 * c.cards);   // vertices then indices, one buffer per species
                std::memcpy(bytes.data(), c.verts.data(), c.verts.size() * 4);
                for (uint32_t k = 0; k < c.cards; ++k) {
                    uint32_t* ix = bytes.data() + c.verts.size() + 6 * k;
                    ix[0] = 4 * k, ix[1] = 4 * k + 1, ix[2] = 4 * k + 2, ix[3] = 4 * k, ix[4] = 4 * k + 2, ix[5] = 4 * k + 3;
                }
                ok = hullBuffers[i].createFilled(ctx.allocator(), ctx.device(), bytes.data(), bytes.size() * 4, kBuildInput, "rt_scene.card_hull", 16);
                if (!ok) break;
                TriangleGeometry g;
                g.vertices = hullBuffers[i].deviceAddress();
                g.vertexStride = 12;
                g.vertexCount = 4 * c.cards;
                g.indices = g.vertices + c.verts.size() * 4;
                g.triangleCount = 2 * c.cards;
                g.opaque = false;   // the shader's alpha test decides every candidate
                geos[i].push_back(g);
            }
            BuildStats st;
            ok = ok && buildStatic(ctx, s, geos, "rt_scene.card_hull", plan.staged->blas, st);
            for (OwnedBuffer& b : hullBuffers) if (b) ctx.retire(std::move(b));
            if (!ok) MC2_EVENT(Vk, "VK_RT_SCENE", 1, "card proxies off: hull BLAS or data buffer failed stage={}", g_failStage);
            else {
                uint64_t cards = 0, blasBytes = 0;
                for (const tet::CardSidecar& c : cardCars) cards += c.cards;
                for (const AccelStructure& a : plan.staged->blas) blasBytes += a.size();
                MC2_EVENT(Vk, "VK_RT_SCENE", 1, "card proxies published species={} cards={} tris={} data_bytes={} blas_bytes={}", species.size(), cards, 2 * cards, blob.size() * sizeof(uint32_t), blasBytes);
            }
        } else if (ok && !sidecars.empty()) {
            std::vector<uint32_t> blob(4 * sidecars.size());
            for (size_t i = 0; i < sidecars.size(); ++i) {
                const tet::Sidecar& c = sidecars[i];
                const uint32_t vertWord = static_cast<uint32_t>(blob.size());
                for (float v : c.verts) blob.push_back(std::bit_cast<uint32_t>(v));
                const uint32_t tetWord = static_cast<uint32_t>(blob.size());
                for (size_t t = 0; t < c.sigma.size(); ++t) {
                    for (int k = 0; k < 4; ++k) blob.push_back(c.tets[4 * t + k]);
                    for (int k = 0; k < 4; ++k) blob.push_back(static_cast<uint32_t>(c.adj[4 * t + k]));
                    blob.push_back(std::bit_cast<uint32_t>(c.sigma[t]));
                }
                const uint32_t hullWord = static_cast<uint32_t>(blob.size());
                for (int32_t t : c.hullTet) blob.push_back(static_cast<uint32_t>(t));
                blob[4 * i] = vertWord, blob[4 * i + 1] = tetWord, blob[4 * i + 2] = hullWord, blob[4 * i + 3] = static_cast<uint32_t>(c.sigma.size());
            }
            std::vector<OwnedBuffer> hullBuffers(sidecars.size());
            std::vector<std::vector<TriangleGeometry>> geos(sidecars.size());
            ok = plan.staged->data.createFilled(ctx.allocator(), ctx.device(), blob.data(), blob.size() * sizeof(uint32_t), kStorage, "rt_scene.tet_proxy");
            for (size_t i = 0; ok && i < sidecars.size(); ++i) {
                const tet::Sidecar& c = sidecars[i];
                std::vector<uint32_t> bytes(c.verts.size() + c.hull.size());   // vertices then indices, one buffer per species
                std::memcpy(bytes.data(), c.verts.data(), c.verts.size() * 4);
                std::memcpy(bytes.data() + c.verts.size(), c.hull.data(), c.hull.size() * 4);
                ok = hullBuffers[i].createFilled(ctx.allocator(), ctx.device(), bytes.data(), bytes.size() * 4, kBuildInput, "rt_scene.tet_hull", 16);
                if (!ok) break;
                TriangleGeometry g;
                g.vertices = hullBuffers[i].deviceAddress();
                g.vertexStride = 12;
                g.vertexCount = static_cast<uint32_t>(c.verts.size() / 3);
                g.indices = g.vertices + c.verts.size() * 4;
                g.triangleCount = static_cast<uint32_t>(c.hull.size() / 3);
                g.opaque = false;   // every hull crossing is a candidate the shader walks; none commits by itself
                geos[i].push_back(g);
            }
            BuildStats st;
            ok = ok && buildStatic(ctx, s, geos, "rt_scene.tet_hull", plan.staged->blas, st);
            for (OwnedBuffer& b : hullBuffers) if (b) ctx.retire(std::move(b));
            if (!ok) MC2_EVENT(Vk, "VK_RT_SCENE", 1, "tet proxies off: hull BLAS or data buffer failed stage={}", g_failStage);
            else {
                uint64_t tets = 0, hullTris = 0;
                for (const tet::Sidecar& c : sidecars) tets += c.sigma.size(), hullTris += c.hull.size() / 3;
                MC2_EVENT(Vk, "VK_RT_SCENE", 1, "tet proxies published species={} tets={} hull_tris={} data_bytes={}", species.size(), tets, hullTris, blob.size() * sizeof(uint32_t));
            }
        }
        if (!ok) retireTet(ctx, std::move(*plan.staged)), plan.staged->key = key;   // the key stays: a refused set is not retried until the species change
    }
    const TetProxies& use = plan.staged ? *plan.staged : s.tet;
    if (use.blas.empty() || !use.data) return plan;
    for (const auto& [ty, name] : speciesOf) plan.slotOfType[ty] = static_cast<uint32_t>(std::distance(species.begin(), species.find(name)));
    return plan;
}

std::optional<AccelStructure> buildTlas(VulkanContext& ctx, State& s, const std::vector<AccelStructure>& terrain,
                                        const std::vector<std::pair<uint32_t, AccelStructure>>& added, const std::vector<MaterialRow>& propRows,
                                        const std::vector<uint32_t>& typeRowBase, const std::vector<uint32_t>& uv, uint32_t& instanceCount,
                                        uint32_t& propCount, uint32_t& dropped, const TetProxies& tetProxies, const std::map<uint32_t, uint32_t>& tetSlots) {
    ZoneScopedN("RT.Scene.StaticTlas");
    retirePending(ctx, s);
    const size_t rowCount = 1 + propRows.size() + terrain.size();
    const bool sameRows = s.materials && propRows == s.propRows && terrain.size() == s.terrainBlas.size();
    std::vector<MaterialRow> rows;
    if (!sameRows) {
        rows.reserve(rowCount);
        rows.push_back(moverMaterialRow());
        rows.insert(rows.end(), propRows.begin(), propRows.end());
        for (uint32_t tile = 0; tile < terrain.size(); ++tile) rows.push_back(terrainMaterialRow(tile));
    }
    const uint32_t terrainBase = terrainRowBase(static_cast<uint32_t>(propRows.size()));
    // No padding: every buffer whose address the build needs aligned asks VMA for it (rt_scene.instances below, AS storage, scratch).
    const uint32_t zero = 0;
    const std::span<const uint32_t> uvOrZero = uv.empty() ? std::span<const uint32_t>(&zero, 1) : std::span<const uint32_t>(uv);
    const VkDeviceSize uvBytes = uvOrZero.size() * sizeof(uint32_t);
    const bool sameUv = s.uvIndex && uv == s.uvIndices;
    g_failStage = !customIndexFits(static_cast<uint32_t>(rowCount)) ? "rows_fit" : "material_buffers";
    if (!customIndexFits(static_cast<uint32_t>(rowCount)) ||
        (!sameRows && !s.pendingMat.createFilled(ctx.allocator(), ctx.device(), rows.data(), rows.size() * sizeof(MaterialRow), kStorage, "rt_scene.materials")) ||
        (!sameUv && !s.pendingUv.createFilled(ctx.allocator(), ctx.device(), uvOrZero.data(), uvBytes, kStorage, "rt_scene.uv_index"))) {
        retirePending(ctx, s);
        return std::nullopt;
    }
    s.pendingMaterialBytes = rowCount * sizeof(MaterialRow) + uvBytes;
    mc2_hitch2::Scope hsRec("rt.tlas.records");
    std::vector<PropPlacement> placements;
    placements.reserve(s.instances.size());
    for (size_t i = 0; i < s.instances.size(); ++i) placements.push_back({s.instances[i].typeID, s.objectIds[i], s.instances[i].modelMatrix, s.instances[i].flags});
    const std::vector<Record> records = buildRecords(placements, static_cast<uint32_t>(terrain.size()), &dropped);
    auto propAddress = [&](uint32_t type) -> VkDeviceAddress {
        for (const auto& [t, a] : added)
            if (t == type) return a.address();
        return (type < s.propBlas.size() && s.propBlas[type]) ? s.propBlas[type].address() : 0;
    };
    std::vector<VkAccelerationStructureInstanceKHR> inst;
    inst.reserve(records.size());
    propCount = 0;
    // The sun ray traces only kMaskSunTrace: with no other consumer the instances it can never hit stay out of the TLAS.
    const bool sunOnly = (consumers().consumers & static_cast<uint32_t>(Consumer::SelfTest)) == 0;
    uint32_t deadSkipped = 0;
    tet::ProxyPlacements tetPlaced;
    s.deadSway = s.deadUntextured = s.deadNoRow = 0;
    for (const Record& r : records) {
        VkDeviceAddress blas = 0;
        if (r.key.kind == Kind::Terrain) blas = (r.key.ordinal < terrain.size() && terrain[r.key.ordinal]) ? terrain[r.key.ordinal].address() : 0;
        else blas = propAddress(r.typeId);
        if (blas == 0) continue;   // a type or chunk with no triangles
        // The instance's first material row (ray query: row = instanceShaderBindingTableRecordOffset + geometry index).
        uint32_t sbt = kMoverRow;
        if (r.key.kind == Kind::Terrain) sbt = terrainBase + r.key.ordinal;
        else if (r.typeId < typeRowBase.size() && typeRowBase[r.typeId] != kNoRow) sbt = kPropRowBase + typeRowBase[r.typeId];
        uint8_t mask = kMaskStatic;
        if (r.key.kind == Kind::StaticProp && r.typeId < typeRowBase.size() && typeRowBase[r.typeId] != kNoRow) {
            const uint32_t first = typeRowBase[r.typeId];
            uint32_t end = static_cast<uint32_t>(propRows.size());
            for (uint32_t base : typeRowBase) if (base > first && base < end) end = base;
            bool materials = first < end, cutout = false;   // cutout: a row of the type keeps kMatCutout, so the type's BLAS has a NON-OPAQUE geometry
            for (uint32_t row = first; row < end; ++row) {
                materials &= propRows[row].albedoLayer >= 0;
                cutout |= (propRows[row].flags & kMatCutout) != 0;
            }
            const bool eligible = sunPropEligible(r.flags, materials);
            mask |= sunPropMask(eligible, cutout);
            float canopy[3];
            if (first < end && (r.flags & 2u) == 0u && mc2PeekStaticPropTreeCanopy(r.typeId, canopy)) {
                mask |= kMaskTree;
                // Procedural leaf candidates need the tree query; the original prop query still handles rigid trunks.
                if (propRows[first].canopy[1] > 0.0f) mask = kMaskTree;
            }
            if (!eligible && (r.flags & 4u) != 0) ++s.deadSway;
            else if (!eligible) ++s.deadUntextured;   // some packet has no albedo layer: opaque in the raster too (untextured samples vec4(1))
        } else if (r.key.kind == Kind::StaticProp) {
            ++s.deadNoRow;
        }
        propCount += r.key.kind == Kind::StaticProp ? 1u : 0u;
        if (!tlasKeepsInstance(mask, sunOnly)) {
            ++deadSkipped;
            continue;
        }
        inst.push_back(makeInstance(blas, r.transform, customIndexOf(r.key), mask, sbt));
        if (r.key.kind == Kind::StaticProp && (mask & kMaskTree) != 0) {   // TREE-TT-3: the species' canopy proxy hull rides on the tree's own transform
            if (const auto slot = tetSlots.find(r.typeId); slot != tetSlots.end()) {
                const auto& [type, index] = *slot;
                if (index < tetProxies.blas.size() && tetProxies.blas[index] && tetPlaced.first(index, r.transform))   // one per tree, not per node
                    inst.push_back(makeInstance(tetProxies.blas[index].address(), r.transform, index, kMaskTetProxy, kMoverRow));
            }
        }
    }
    s.deadInstances = deadSkipped;
    instanceCount = static_cast<uint32_t>(inst.size());
    s.pendingInst = inst;   // the per-frame mover TLAS carries the same static instances once this snapshot publishes
    if (!inst.empty()) hsRec.end();
    auto result = buildInstanceTlas(ctx, s, inst, "rt_scene.tlas");
    if (!result) retirePending(ctx, s);
    return result;
}

void logPublish(const State& s, std::string_view why, const BuildStats& st, double ms) {
    uint64_t blasBytes = 0;
    uint32_t types = 0, blasCount = 0, blasBuffers = 0;
    uint64_t allocBytes = 0, separateBytes = 0;   // allocBytes: AS storage actually allocated; separateBytes: what one buffer per structure would take
    for (const AccelStructure& a : s.terrainBlas)
        if (a) {
            blasBytes += a.size();
            ++blasCount, ++blasBuffers;
            allocBytes += asStorageBytes(a.size());
            separateBytes += asStorageBytes(a.size());
        }
    for (const AccelStructure& a : s.propBlas)
        if (a) {
            blasBytes += a.size();
            ++types, ++blasCount;
            separateBytes += asStorageBytes(a.size());
            if (!a.pooled()) {
                ++blasBuffers;
                allocBytes += asStorageBytes(a.size());
            }
        }
    blasBuffers += s.propPool.poolCount();
    allocBytes += s.propPool.poolBytes();
    // Byte ledger: every resident RT byte by kind. instance_bytes is the TLAS build input (64 per instance, uploaded per build, retired after it).
    // material_bytes: the material table + the uv-index buffer (resident with the TLAS).
    const uint64_t tlasBytes = s.tlas ? s.tlas.size() : 0, instanceBytes = static_cast<uint64_t>(s.tlasInstances) * kInstanceBytes;
    uint32_t cutouts = 0, sunProps = 0, cutoutProps = 0;
    for (const auto& instance : s.staticInst) {
        sunProps += (instance.mask & (kMaskSunProp | kMaskCutout)) != 0 ? 1u : 0u;
        cutoutProps += (instance.mask & kMaskCutout) != 0 ? 1u : 0u;
    }
    for (const MaterialRow& r : s.propRows) cutouts += (r.flags & kMatCutout) ? 1u : 0u;
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "publish why={} tlas_instances={} terrain_tiles={} props={} prop_types={} dropped={} blas_bytes={} built_bytes={} "
         "tlas_bytes={} scratch_bytes={} instance_bytes={} material_bytes={} material_rows={} cutout_rows={} total_bytes={} blas_build_calls={} "
         "blas_count={} blas_buffers={} blas_alloc_bytes={} blas_separate_bytes={} prop_pools={} prop_pool_bytes={} prop_pool_used={} "
         "batch_scratch_bytes={} build_ms={:.1f} sun_props={} cutout_props={} dead_skipped={} dead_sway={} dead_untextured={} dead_norow={} cutout_tris_opaque={} cutout_tris_dropped={} cutout_tris_mixed={}",
         why, s.tlasInstances, s.terrainBlas.size(), s.tlasProps, types, s.dropped, blasBytes, st.builtBytes, tlasBytes,
         s.scratch.capacity(), instanceBytes, s.materialBytes, 1 + s.propRows.size() + s.terrainBlas.size(), cutouts,
         blasBytes + tlasBytes + s.scratch.capacity() + instanceBytes + s.materialBytes, st.buildCalls, blasCount, blasBuffers, allocBytes, separateBytes,
         s.propPool.poolCount(), s.propPool.poolBytes(), s.propPool.usedBytes(), st.scratchSpan, ms, sunProps, cutoutProps, s.deadInstances, s.deadSway, s.deadUntextured, s.deadNoRow, s.cutoutTrisOpaque, s.cutoutTrisDropped, s.cutoutTrisMixed);
}

bool terrainOccluder(const State& s, uint32_t id, uint32_t prim, float x, float y, float z);

// MC2_VK_RT_SELFTEST: once the scene holds terrain and props, fixed downward rays at known props and terrain vertices; logs every hit.
void probe(VulkanContext& ctx, State& s) {
    if (s.probed || !s.tlas || s.terrainBlas.empty() || s.tlasProps == 0 || !mc2::gate::get<"MC2_VK_RT_SELFTEST">()) return;
    s.probed = true;
    constexpr float kTop = 20000.0f;
    std::vector<float> rays;
    std::vector<uint32_t> expect;
    std::vector<float> expectT;
    const size_t step = std::max<size_t>(1, s.instances.size() / 8);
    for (size_t i = 0; i < s.instances.size() && expect.size() < 8; i += step) {
        if (s.objectIds[i] == kTerrainObjectId || !customIndexFits(s.objectIds[i])) continue;
        float t[12];
        propTransform(s.instances[i].modelMatrix, t);
        rays.insert(rays.end(), {t[3], t[7], kTop, 0.0f, 0.0f, 0.0f, -1.0f, 2.0f * kTop});
        expect.push_back(s.objectIds[i]);
        expectT.push_back(-1.0f);
    }
    const size_t props = expect.size();
    for (const ProbePoint& p : s.terrainProbe) {
        rays.insert(rays.end(), {p.x, p.y, kTop, 0.0f, 0.0f, 0.0f, -1.0f, 2.0f * kTop});
        expect.push_back(kTerrainObjectId);
        expectT.push_back(kTop - p.h);
    }
    const uint32_t n = static_cast<uint32_t>(expect.size());
    std::vector<float> out(static_cast<size_t>(n) * 4, 0.0f);
    if (n == 0 || !traceRays(ctx, s.tlas.get(), rays, out)) {
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe FAIL trace rays={}", n);
        return;
    }
    uint32_t propOk = 0, terrainOk = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const float* o = &out[static_cast<size_t>(i) * 4];
        const bool hit = o[0] != 0.0f;
        const uint32_t idx = static_cast<uint32_t>(o[3]);
        const bool isProp = i < props;
        bool match = hit && idx == expect[i] && (isProp || std::abs(o[1] - expectT[i]) < 1.0f);
        // A prop ray can be occluded by a taller neighbour at the same x,y (the ray starts far above the map). Continue the ray past each
        // occluder: finding the expected custom index behind it proves the instance mapping and only the occlusion is at fault; never
        // finding it is a wrong-instance fault. passes= is the number of occluders skipped.
        if (isProp && hit && !match) {
            const size_t base = static_cast<size_t>(i) * 8;
            float z = kTop - o[1] - 0.05f;
            uint32_t passes = 0;
            while (passes < 8 && z > -kTop) {
                ++passes;
                const float ray[8] = {rays[base], rays[base + 1], z, 0.0f, 0.0f, 0.0f, -1.0f, z + kTop};
                float r[4] = {};
                if (!traceRays(ctx, s.tlas.get(), ray, r) || r[0] == 0.0f) break;
                if (static_cast<uint32_t>(r[3]) == expect[i]) {
                    match = true;
                    break;
                }
                z -= r[1] + 0.05f;
            }
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe ray={} occluded_by=0x{:x} behind_found={} passes={}", i, idx, match ? 1 : 0, passes);
        }
        if (!isProp && hit && !match && idx != kTerrainObjectId) {
            const ProbePoint& p = s.terrainProbe[i - props];
            // Only move below an occluder independently confirmed in the CPU source geometry at the reported GPU hit.
            const bool correct = terrainOccluder(s, idx, static_cast<uint32_t>(o[2]), p.x, p.y, kTop - o[1]);
            float r[4] = {};
            const float ray[8] = {p.x, p.y, p.h + 1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 2.0f};
            if (correct && kTop - o[1] > p.h + 1.0f && traceRays(ctx, s.tlas.get(), ray, r))
                match = r[0] != 0.0f && static_cast<uint32_t>(r[3]) == kTerrainObjectId && std::abs(r[1] - 1.0f) < 0.1f;
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe terrain ray={} occluder_correct={} moved_origin_z={:.3f} hit={} t={:.3f} custom=0x{:x} match={}",
                      i, correct ? 1 : 0, p.h + 1.0f, r[0], r[1], static_cast<uint32_t>(r[3]), match ? 1 : 0);
        }
        (isProp ? propOk : terrainOk) += match ? 1u : 0u;
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe ray={} kind={} origin=({:.1f},{:.1f}) hit={} t={:.2f} prim={} custom=0x{:x} expect=0x{:x} expect_t={:.2f} match={}", i,
             isProp ? "prop" : "terrain", rays[static_cast<size_t>(i) * 8], rays[static_cast<size_t>(i) * 8 + 1], hit ? 1 : 0, o[1], static_cast<uint32_t>(o[2]), idx, expect[i],
             expectT[i], match ? 1 : 0);
    }
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe result props={}/{} terrain={}/{} tlas_instances={}", propOk, props, terrainOk, n - props, s.tlasInstances);
}

struct WorldTri {
    float a[3], b[3], c[3], n[3];
};

// The target triangle through the instance's 3x4 transform; false when degenerate.
bool worldTri(const float t[12], const float v[9], WorldTri& w) {
    float* dst[3] = {w.a, w.b, w.c};
    for (int k = 0; k < 3; ++k)
        for (int r = 0; r < 3; ++r) dst[k][r] = t[4 * r] * v[3 * k] + t[4 * r + 1] * v[3 * k + 1] + t[4 * r + 2] * v[3 * k + 2] + t[4 * r + 3];
    const float e1[3] = {w.b[0] - w.a[0], w.b[1] - w.a[1], w.b[2] - w.a[2]}, e2[3] = {w.c[0] - w.a[0], w.c[1] - w.a[1], w.c[2] - w.a[2]};
    w.n[0] = e1[1] * e2[2] - e1[2] * e2[1];
    w.n[1] = e1[2] * e2[0] - e1[0] * e2[2];
    w.n[2] = e1[0] * e2[1] - e1[1] * e2[0];
    const float len = std::sqrt(w.n[0] * w.n[0] + w.n[1] * w.n[1] + w.n[2] * w.n[2]);
    if (!(len > 1e-4f)) return false;
    for (float& c : w.n) c /= len;
    return true;
}

// Validate the original hit against CPU vertices and current placements, independently of BLAS/TLAS contents.
bool terrainOccluder(const State& s, uint32_t id, uint32_t prim, float x, float y, float z) {
    Mc2ShadowGeomFeed feed{};
    const void *vb = nullptr, *ib = nullptr;
    uint64_t vbBytes = 0, ibBytes = 0;
    if (!mc2_shadow_island_get_geometry_feed(&feed) || !feed.vertexStride ||
        !mc2_static_prop_geometry_cpu(&vb, &vbBytes, &ib, &ibBytes) || !vb) return false;
    for (size_t i = 0; i < s.instances.size(); ++i) {
        const uint32_t ty = s.instances[i].typeID;
        if (s.objectIds[i] != id || ty >= s.typeRowBase.size() || ty >= feed.typeCount) continue;
        float t[12];
        propTransform(s.instances[i].modelMatrix, t);
        for (size_t row = s.typeRowBase[ty]; row < s.propRows.size(); ++row) {
            const MaterialRow& m = s.propRows[row];
            if (m.packet >= feed.typeFirstPacket[ty] + feed.typePacketCount[ty]) break;
            if (m.packet >= feed.packetCount || prim >= feed.packets[m.packet].indexCount / 3) continue;
            const size_t at = static_cast<size_t>(m.firstIndex) + 3ull * prim;
            if (at + 2 >= s.uvIndices.size()) continue;
            float v[9];
            bool valid = true;
            for (size_t k = 0; k < 3; ++k) {
                const size_t offset = static_cast<size_t>(s.uvIndices[at + k]) * feed.vertexStride;
                if (offset + 12 > vbBytes) { valid = false; break; }
                std::memcpy(v + 3 * k, static_cast<const uint8_t*>(vb) + offset, 12);
            }
            WorldTri w{};
            if (!valid || !worldTri(t, v, w)) continue;
            const float bx = w.b[0] - w.a[0], by = w.b[1] - w.a[1], cx = w.c[0] - w.a[0], cy = w.c[1] - w.a[1];
            const float det = bx * cy - by * cx;
            if (std::abs(det) < 1e-6f) continue;
            const float u = ((x - w.a[0]) * cy - (y - w.a[1]) * cx) / det;
            const float vWeight = (bx * (y - w.a[1]) - by * (x - w.a[0])) / det;
            const float cpuZ = w.a[2] + u * (w.b[2] - w.a[2]) + vWeight * (w.c[2] - w.a[2]);
            if (u < 0 || vWeight < 0 || u + vWeight > 1 || std::abs(cpuZ - z) > 0.1f) continue;
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe occluder CPU instance={} type={} row={} prim={} xy=({:.3f},{:.3f}) bary=({:.6f},{:.6f}) z={:.3f} gpu_z={:.3f}",
                      i, ty, row, prim, x, y, u, vWeight, cpuZ, z);
            return true;
        }
    }
    return false;
}

// A ray along -normal through barycentric (u, v) of `w`, starting 2 units off the surface: no neighbour above can occlude it (the 1/8 object-ID miss).
// The ray starts kProbeLift above the target triangle along its normal: short, so terrain or another part of the same mesh rarely sits between
// (a 2-unit lift let the terrain hide buried props on mc2_10 and other triangles of the mesh win on mc2_01).
constexpr float kProbeLift = 0.25f;
constexpr float kProbeClear = 0.1f;   // a target's ray must start and end at least this far above the (conservative) terrain height
void pushTriRay(std::vector<float>& rays, const WorldTri& w, float u, float v) {
    const float k = 1.0f - u - v;
    float p[3];
    for (int r = 0; r < 3; ++r) p[r] = w.a[r] * k + w.b[r] * u + w.c[r] * v + w.n[r] * kProbeLift;
    rays.insert(rays.end(), {p[0], p[1], p[2], 0.0f, -w.n[0], -w.n[1], -w.n[2], 2.0f * kProbeLift});
}

struct ProbeHit {
    bool hit;
    float t;
    uint32_t prim, custom, row;
    int32_t layer, packet, flags;
};
ProbeHit hitAt(const std::vector<float>& out, size_t i) {
    const float* o = &out[i * 8];
    return {o[0] != 0.0f, o[1], static_cast<uint32_t>(o[2]), static_cast<uint32_t>(o[3]), static_cast<uint32_t>(o[4]), static_cast<int32_t>(o[5]),
            static_cast<int32_t>(o[6]), static_cast<int32_t>(o[7])};
}
bool sameHit(const ProbeHit& a, const ProbeHit& b) {
    if (a.hit != b.hit) return false;
    return !a.hit || (a.custom == b.custom && a.row == b.row && a.prim == b.prim && std::abs(a.t - b.t) < 1e-3f);
}

// MC2_VK_RT_SELFTEST part 3: material rows, albedo layers and alpha cutouts through rt_scene_probe.comp.slang, every ray traced twice (alpha-tested and every
// candidate committed). props / vegetation: rays along the normal of the type's largest opaque / cutout triangle that has no coplanar twin and sits above
// the terrain (pickTarget) must report that instance, row, layer and packet (a different triangle of the same row passes; `material info` lines). terrain: an upward ray from below each probe cell must report the tile's row. holes: a 16x16 barycentric grid over each
// vegetation triangle; a hole is a ray the opaque trace lands on the triangle and the alpha trace passes through. false_holes: grid rays whose opaque
// hit is a non-cutout row and whose alpha trace differs; opaque_diffs: prop / terrain rays whose two traces differ. FAIL unless every check passes,
// at least one hole was found and both difference counts are 0.
void probeMaterials(VulkanContext& ctx, State& s) {
    if (s.matProbed || !s.tlas || s.terrainBlas.empty() || s.tlasProps == 0 || !s.materials || !s.uvIndex || !mc2::gate::get<"MC2_VK_RT_SELFTEST">()) return;
    bool needOn = false, needOff = false;
    for (const MaterialRow& r : s.propRows)
        if (r.albedoLayer >= 0) ((r.flags & kMatAlphaOn) ? needOn : needOff) = true;
    void* offViews[mc2::prop_buckets::kMaxBuckets]{};
    void* onViews[mc2::prop_buckets::kMaxBuckets]{};
    uint32_t gen = 0;
    const bool off = mc2_color_prop_island_get_albedo_off_arrays(offViews, &gen) != 0;
    const bool on = mc2_color_prop_island_get_alpha_arrays(onViews, &gen) != 0;
    const uint32_t rowCount = static_cast<uint32_t>(1 + s.propRows.size() + s.terrainBlas.size());
    if ((needOff && !off) || (needOn && !on) || (!off && !on)) {
        if (++s.matProbeWait < kMatProbeWaitCalls) return;
        s.matProbed = true;
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "material result=FAIL reason=albedo_arrays off={} on={} need_off={} need_on={} rows={}", off ? 1 : 0, on ? 1 : 0,
                  needOff ? 1 : 0, needOn ? 1 : 0, rowCount);
        return;
    }
    s.matProbed = true;

    struct Expect {
        uint32_t custom, row, prim, packet;
        int32_t layer;
    };
    std::vector<float> rays;
    std::vector<Expect> propX, vegX, terrX;
    std::vector<size_t> vegGridFirst, vegGridCount;
    auto expectOf = [&](uint32_t id, const Target& tg) {
        const MaterialRow& r = s.propRows[tg.row];
        return Expect{id, kPropRowBase + tg.row, tg.prim, r.packet, r.albedoLayer};
    };
    // The first candidate of the type (largest first, no coplanar twin) whose centroid, and the ray's whole 0.5 span, sits clearly above the terrain at
    // that point: otherwise the ray would land on the ground or on a plate in the terrain plane.
    auto pickTarget = [&](size_t inst, uint32_t ty, int cls, WorldTri& w, Target& out) {
        float t[12];
        propTransform(s.instances[inst].modelMatrix, t);
        for (const Target& tg : s.typeTarget[ty][cls]) {
            if (!worldTri(t, tg.v, w)) continue;
            const float cx = (w.a[0] + w.b[0] + w.c[0]) / 3.0f, cy = (w.a[1] + w.b[1] + w.c[1]) / 3.0f, cz = (w.a[2] + w.b[2] + w.c[2]) / 3.0f;
            if (cz - kProbeLift * std::abs(w.n[2]) < s.terrainGrid.maxAt(cx, cy) + kProbeClear) continue;
            out = tg;
            return true;
        }
        return false;
    };
    // Props: up to 8 instances spread over the registry (a second pass over the rest when targets were skipped); vegetation: up to 4 instances of
    // distinct cutout types.
    const size_t step = std::max<size_t>(1, s.instances.size() / 64);
    std::vector<size_t> propInst;
    auto tryProp = [&](size_t i) {
        const uint32_t ty = s.instances[i].typeID, id = s.objectIds[i];
        if (id == kTerrainObjectId || !customIndexFits(id) || ty >= s.typeTarget.size() || std::find(propInst.begin(), propInst.end(), i) != propInst.end()) return;
        WorldTri w;
        Target tg;
        if (!pickTarget(i, ty, 0, w, tg)) return;
        pushTriRay(rays, w, 1.0f / 3.0f, 1.0f / 3.0f);
        propX.push_back(expectOf(id, tg));
        propInst.push_back(i);
    };
    for (size_t i = 0; i < s.instances.size() && propX.size() < 8; i += step) tryProp(i);
    for (size_t i = 0; i < s.instances.size() && propX.size() < 8; ++i) tryProp(i);
    const size_t vegFirst = propX.size();
    std::vector<uint32_t> vegTypes;
    std::vector<size_t> vegInst;
    std::vector<Target> vegTarget;
    for (size_t i = 0; i < s.instances.size() && vegX.size() < 4; ++i) {
        const uint32_t ty = s.instances[i].typeID, id = s.objectIds[i];
        if (id == kTerrainObjectId || !customIndexFits(id) || ty >= s.typeTarget.size() || std::find(vegTypes.begin(), vegTypes.end(), ty) != vegTypes.end()) continue;
        WorldTri w;
        Target tg;
        if (!pickTarget(i, ty, 1, w, tg)) continue;
        vegTypes.push_back(ty);
        vegInst.push_back(i);
        vegTarget.push_back(tg);
        pushTriRay(rays, w, 1.0f / 3.0f, 1.0f / 3.0f);
        vegX.push_back(expectOf(id, tg));
    }
    const size_t gridFirst = vegFirst + vegX.size();
    {   // the hole grids, after the centroid rays so the indices stay contiguous
        size_t at = gridFirst;
        for (size_t k = 0; k < vegX.size(); ++k) {
            float t[12];
            propTransform(s.instances[vegInst[k]].modelMatrix, t);
            WorldTri w;
            worldTri(t, vegTarget[k].v, w);
            vegGridFirst.push_back(at);
            size_t n = 0;
            for (int gy = 0; gy < 16; ++gy)
                for (int gx = 0; gx < 16; ++gx) {
                    const float u = (gx + 0.5f) / 16.0f, v = (gy + 0.5f) / 16.0f;
                    if (u + v >= 1.0f) continue;
                    pushTriRay(rays, w, u, v);
                    ++n;
                }
            vegGridCount.push_back(n);
            at += n;
        }
    }
    const size_t terrFirst = rays.size() / 8;
    const uint32_t terrainBase = terrainRowBase(static_cast<uint32_t>(s.propRows.size()));
    for (const ProbePoint& p : s.terrainProbe) {
        rays.insert(rays.end(), {p.mx, p.my, p.h - 2000.0f, 0.0f, 0.0f, 0.0f, 1.0f, 4000.0f});   // from below: nothing can occlude the terrain
        terrX.push_back({kTerrainObjectId, terrainBase + p.tile, 0, p.tile, -1});
    }
    const size_t n = rays.size() / 8;
    std::vector<float> outA(n * 8, 0.0f), outO(n * 8, 0.0f);
    SceneProbeInputs in;
    in.tlas = s.tlas.get();
    in.materials = s.materials.get();
    in.uvIndex = s.uvIndex.get();
    in.vbo = s.propVbo;
    in.stride = s.propStride;
    for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) {
        in.alphaOff[b] = off ? reinterpret_cast<VkImageView>(offViews[b]) : VK_NULL_HANDLE;
        in.alphaOn[b] = on ? reinterpret_cast<VkImageView>(onViews[b]) : VK_NULL_HANDLE;
    }
    if (n == 0 || !traceSceneRays(ctx, in, rays, outA, false) || !traceSceneRays(ctx, in, rays, outO, true)) {
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "material result=FAIL reason=trace rays={} rows={}", n, rowCount);
        return;
    }
    uint32_t propOk = 0, vegOk = 0, terrOk = 0, holes = 0, falseHoles = 0, opaqueDiffs = 0, logged = 0, primDiffs = 0;
    // The triangle index is information only: another triangle of the same mesh row may sit coplanar with or just in front of the target.
    auto primInfo = [&](std::string_view kind, size_t i, const ProbeHit& h, const Expect& e) {
        ++primDiffs;
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "material info kind={} ray={} prim={}/{} t={:.3f} custom=0x{:x} row={}", kind, i, h.prim, e.prim, h.t, h.custom, h.row);
    };
    auto report = [&](std::string_view kind, size_t i, const ProbeHit& h, const Expect& e) {
        if (logged++ < 12)
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "material miss kind={} ray={} hit={} t={:.3f} custom=0x{:x}/0x{:x} row={}/{} prim={}/{} layer={}/{} packet={}/{} flags={}", kind, i,
                      h.hit ? 1 : 0, h.t, h.custom, e.custom, h.row, e.row, h.prim, e.prim, h.layer, e.layer, h.packet, e.packet, h.flags);
    };
    for (size_t i = 0; i < propX.size(); ++i) {
        const ProbeHit a = hitAt(outA, i), o = hitAt(outO, i);
        const Expect& e = propX[i];
        const bool ok = a.hit && a.custom == e.custom && a.row == e.row && a.layer == e.layer && a.packet == static_cast<int32_t>(e.packet) &&
                        (a.flags & static_cast<int32_t>(kMatProp)) != 0;
        if (ok) {
            ++propOk;
            if (a.prim != e.prim) primInfo("prop", i, a, e);
        } else {
            report("prop", i, a, e);
        }
        opaqueDiffs += sameHit(a, o) ? 0u : 1u;
    }
    for (size_t k = 0; k < vegX.size(); ++k) {
        const size_t i = vegFirst + k;
        const ProbeHit o = hitAt(outO, i);
        const Expect& e = vegX[k];
        const bool ok = o.hit && o.custom == e.custom && o.row == e.row && o.layer == e.layer && o.packet == static_cast<int32_t>(e.packet) &&
                        (o.flags & static_cast<int32_t>(kMatCutout)) != 0;
        if (ok) {
            ++vegOk;
            if (o.prim != e.prim) primInfo("vegetation", i, o, e);
        } else {
            report("vegetation", i, o, e);
        }
        for (size_t g = vegGridFirst[k]; g < vegGridFirst[k] + vegGridCount[k]; ++g) {
            const ProbeHit ga = hitAt(outA, g), go = hitAt(outO, g);
            const bool onTri = go.hit && go.custom == e.custom && go.row == e.row && go.prim == e.prim;
            const bool alphaOnTri = ga.hit && ga.custom == e.custom && ga.row == e.row && ga.prim == e.prim;
            if (onTri && !alphaOnTri) ++holes;
            if (go.hit && go.flags >= 0 && (go.flags & static_cast<int32_t>(kMatCutout)) == 0 && !sameHit(ga, go)) ++falseHoles;
        }
    }
    for (size_t k = 0; k < terrX.size(); ++k) {
        const size_t i = terrFirst + k;
        const ProbeHit a = hitAt(outA, i), o = hitAt(outO, i);
        const Expect& e = terrX[k];
        const bool ok = a.hit && a.custom == e.custom && a.row == e.row && a.packet == static_cast<int32_t>(e.packet) && a.flags >= 0 &&
                        (a.flags & static_cast<int32_t>(kMatTerrain)) != 0;
        if (ok) ++terrOk;
        else report("terrain", i, a, e);
        opaqueDiffs += sameHit(a, o) ? 0u : 1u;
    }
    const bool pass = !propX.empty() && propOk == propX.size() && !vegX.empty() && vegOk == vegX.size() && !terrX.empty() && terrOk == terrX.size() &&
                      holes > 0 && falseHoles == 0 && opaqueDiffs == 0;
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "material result={} props={}/{} vegetation={}/{} terrain={}/{} holes={} false_holes={} opaque_diffs={} prim_info={} rows={} rays={}",
              pass ? "PASS" : "FAIL", propOk, propX.size(), vegOk, vegX.size(), terrOk, terrX.size(), holes, falseHoles, opaqueDiffs, primDiffs, rowCount, n);
}

// A mover leaves: its BLAS retires frame-fenced (the TLAS of an in-flight frame may still reference it) and its slot becomes reusable.
void dropMover(VulkanContext& ctx, State& s, size_t i, std::string_view why) {
    s.moverTlasDirty = true;
    Mover& m = s.movers[i];
    if (m.blas) {
        const VkDeviceSize bytes = m.blas.size();
        ctx.retire(std::move(m.blas), bytes);
        ++s.moverRetired;
    }
    s.freeSlots.push_back(m.slot);
    ++s.moverLeft;
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "mover leave key=0x{:x} slot={} why={}", m.key, m.slot, why);
    s.movers.erase(s.movers.begin() + static_cast<std::ptrdiff_t>(i));
}

void dropAllMovers(VulkanContext& ctx, State& s) {
    s.moverTlasDirty = true;
    if (s.moverTlas) ctx.retire(std::move(s.moverTlas));
    while (!s.movers.empty()) dropMover(ctx, s, s.movers.size() - 1, "unload");
    s.moverScratch.retireAll(ctx);
    s.nextSlot = 0;
    s.freeSlots.clear();
    s.suppressed.clear();
}

bool takeMoverSlot(State& s, uint32_t& slot) {
    if (s.nextSlot < kMoverSlots) {
        slot = s.nextSlot++;
        return true;
    }
    if (s.freeSlots.empty()) return false;
    slot = s.freeSlots.front();
    s.freeSlots.pop_front();
    return true;
}

// Traces one downward ray at (x, y), continuing past occluders (up to 8): true when custom index `want` is found along it.
bool rayFinds(VulkanContext& ctx, VkAccelerationStructureKHR tlas, float x, float y, uint32_t want, bool& traced) {
    constexpr float kTop = 20000.0f;
    float z = kTop;
    traced = true;
    for (uint32_t pass = 0; pass < 9 && z > -kTop; ++pass) {
        const float ray[8] = {x, y, z, 0.0f, 0.0f, 0.0f, -1.0f, z + kTop};
        float r[4] = {};
        if (!traceRays(ctx, tlas, ray, r)) {
            traced = false;
            return false;
        }
        if (r[0] == 0.0f) return false;
        if (static_cast<uint32_t>(r[3]) == want) return true;
        z -= r[1] + 0.05f;
    }
    return false;
}

// MC2_VK_RT_SELFTEST, movers: (0) once the mover TLAS has run 30 frames, rays at each mover's root must find its custom index, then one victim is
// despawned; (1) a later frame's TLAS must not contain the victim anywhere along its ray. traceRays is a blocking one-shot on the published moverTlas,
// whose build was submitted in an earlier frame.
void probeMovers(VulkanContext& ctx, State& s, uint64_t frame) {
    if (s.moverProbe >= 2 || !s.moverTlas || !mc2::gate::get<"MC2_VK_RT_SELFTEST">()) return;
    if (s.moverProbe == 0) {
        if (s.movers.empty() || frame < s.firstMoverFrame + 30) return;
        uint32_t hit = 0, n = 0;
        for (const Mover& m : s.movers) {
            if (n >= 8 || !m.blas) continue;
            ++n;
            const uint32_t want = moverCustomIndex(m.slot).value_or(0);
            bool found = false, traced = true;
            for (const float d : {0.0f, 8.0f, -8.0f})
                if (!found) found = rayFinds(ctx, s.moverTlas.get(), m.anchor[0] + d, m.anchor[1] + d, want, traced);
            hit += found ? 1u : 0u;
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe mover key=0x{:x} slot={} anchor=({:.1f},{:.1f},{:.1f}) traced={} found={}", m.key, m.slot, m.anchor[0], m.anchor[1],
                      m.anchor[2], traced ? 1 : 0, found ? 1 : 0);
        }
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe movers={}/{}", hit, n);
        for (size_t i = 0; i < s.movers.size(); ++i)
            if (s.movers[i].blas) {
                s.victimKey = s.movers[i].key;
                s.victimIndex = moverCustomIndex(s.movers[i].slot).value_or(0);
                std::copy(s.movers[i].anchor, s.movers[i].anchor + 3, s.victimAnchor);
                s.suppressed.push_back(s.victimKey);
                dropMover(ctx, s, i, "selftest_despawn");
                s.moverProbe = 1;
                s.moverProbeFrame = frame;
                return;
            }
        s.moverProbe = 2;
        return;
    }
    if (frame < s.moverProbeFrame + 2) return;   // the next TLAS (built without the victim) has been submitted
    bool traced = true, found = false;
    for (const float d : {0.0f, 8.0f, -8.0f})
        if (!found) found = rayFinds(ctx, s.moverTlas.get(), s.victimAnchor[0] + d, s.victimAnchor[1] + d, s.victimIndex, traced);
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "probe despawn_clean={} key=0x{:x} index=0x{:x} traced={}", (!found && traced) ? 1 : 0, s.victimKey, s.victimIndex, traced ? 1 : 0);
    s.moverProbe = 2;
}

void logMoverLedger(const VulkanContext& ctx, State& s, uint64_t frame, uint32_t instances) {
    const uint32_t live = static_cast<uint32_t>(s.movers.size());
    if (live == s.lastLedgerLive && frame < s.lastLedgerFrame + 300) return;
    s.lastLedgerLive = live;
    s.lastLedgerFrame = frame;
    uint64_t blasBytes = 0, instBytes = 0;
    for (const Mover& m : s.movers) blasBytes += m.blas ? m.blas.size() : 0;
    for (size_t i = 0; i < s.moverInst.size(); ++i) instBytes += s.moverInst[i] ? static_cast<uint64_t>(s.moverInstCap[i]) * kInstanceBytes : 0;
    MC2_EVENT(Vk, "VK_RT_SCENE", 1, "movers live={} static_instances={} tlas_instances={} blas_bytes={} builds={} refits={} rebuilds={} retired={} left={} dropped={} failed={} "
              "pending_retire={} pending_retire_bytes={} tlas_bytes={} instance_bytes={} scratch_bytes={} live_props={} live_sway={} live_no_blas={}", live, s.staticInst.size(), instances, blasBytes, s.moverBuilds, s.moverRefits,
              s.moverRebuilds, s.moverRetired, s.moverLeft, s.moverDropped, s.moverFailed, ctx.deferred().size(), ctx.deferred().bytes(),
              s.moverTlas ? s.moverTlas.size() : 0, instBytes, s.moverScratch.capacity(), s.liveOffered, s.liveSway, s.liveNoBlas);
}

#ifdef MC2_RT_RAY_CENSUS
// PERF-52 ray census: once per frame (the first writeSunCutouts of the frame). Creates the zeroed counter buffer on first use, then every
// kCensusWindow frames logs the per-frame average of every slot over the window (one VK_RT_CENSUS line per pass). The GPU never resets the
// counters, so a frame still in flight at a snapshot only moves its counts into the next window; over a short window that moves at most one frame of counts (the log is a sampled average, the per-frame figures are stable).
// DRAFT: atomics on host-visible (non device-local) memory are slow; acceptable for a counting build, never time it.
constexpr uint64_t kCensusWindow = 8;   // 32-bit counters: 8.8M px x <= ~40 rays x 8 frames stays under 2^32; a longer window can wrap
void censusTick(VulkanContext& ctx, State& s, uint64_t frame) {
    if (s.censusFailed) return;
    if (!s.rayCensus) {
        if (!s.rayCensus.createHostWritable(ctx.allocator(), ctx.device(), census::kWords * sizeof(uint32_t), kStorage, "rt_scene.rayCensus")) {
            s.censusFailed = true;
            MC2_EVENT(Vk, "VK_RT_CENSUS", 1, "PERF-52 census buffer allocation failed; census off");
            return;
        }
        const std::array<uint32_t, census::kWords> zero{};
        s.rayCensus.upload(zero.data(), sizeof(zero));
        s.censusBefore = zero;
        s.censusBeforeFrame = frame;
        return;
    }
    if (frame < s.censusBeforeFrame + kCensusWindow) return;
    std::array<uint32_t, census::kWords> now{};
    if (!s.rayCensus.read(now.data(), sizeof(now))) return;
    const uint64_t frames = frame - s.censusBeforeFrame;
    for (uint32_t pass = 0; pass < census::kPasses; ++pass)
        MC2_EVENT(Vk, "VK_RT_CENSUS", 1, "frame={} {}", frame, census::formatWindow(pass, now, s.censusBefore, frames));
    s.censusBefore = now;
    s.censusBeforeFrame = frame;
}
#endif

}  // namespace

bool sunMoversDemanded() {
    const auto* ctx = rayContext();
    return ctx && ctx->rt().rayQuery && mc2::options::current().rtSunShadows;
}

bool liveLeafTraced(uint32_t typeId, uint32_t instanceFlags) {
    if (!sunMoversDemanded() || !State::exists()) return false;
    const State& s = State::instance();
    return liveLeafTraceable(instanceFlags, typeId < s.propBlas.size() && s.propBlas[typeId]);
}

uint64_t moverBlasActions() {
    if (!State::exists()) return 0;
    const State& s = State::instance();
    return s.moverBuilds + s.moverRefits + s.moverRebuilds;
}

bool demanded() {
    const auto* ctx = rayContext();
    setConsumer(Consumer::SunShadows, sunMoversDemanded());
    return consumers().needed(ctx != nullptr);
}

VkAccelerationStructureKHR_T* sunShadowTlas() {
    VulkanContext* ctx = rayContext();
    if (!ctx || !ctx->rt().rayQuery || !mc2::options::current().rtSunShadows || !State::exists()) return nullptr;
    State& s = State::instance();
    return (s.tlas ? s.tlas : s.moverTlas).get();   // no static snapshot (a map without props): the mover TLAS stands in
}

// PERF-55 S1: world boxes of the instances the static sun ray (mask 0x0C) can hit; one without BLAS bounds disables the skip (infinite box).

// World z above which no static tree geometry exists: each tree instance's rest AABB (sunCasterBounds) padded by the type's sway padding
// (swayPadding, from the tree sway shader's 1.5/0.9 amplitudes), through the instance transform. A tree with no bounds leaves it unbounded (1e9).
static float treeTopZ(State& s) {
    if (!s.treeTopDirty) return s.maxTreeTopZ;
    s.treeTopDirty = false;
    std::map<VkDeviceAddress, float> padByBlas;
    for (size_t ty = 0; ty < s.propBlas.size(); ++ty)
        if (s.propBlas[ty]) padByBlas[s.propBlas[ty].address()] = ty < s.swayPadding.size() ? s.swayPadding[ty] + 0.01f : 0.0f;
    float top = -std::numeric_limits<float>::infinity();
    for (const auto& instance : s.staticInst) {
        if (!(instance.mask & kMaskTree)) continue;
        const auto it = s.sunCasterBounds.find(instance.accelerationStructureReference);
        const auto padIt = padByBlas.find(instance.accelerationStructureReference);
        if (it == s.sunCasterBounds.end() || padIt == padByBlas.end()) {
            top = 1e9f;
            break;
        }
        const auto& [address, local] = *it;
        const auto& [padAddress, pad] = *padIt;
        if (!std::isfinite(local[2]) || !std::isfinite(local[5])) {
            top = 1e9f;
            break;
        }
        const auto& row = instance.transform.matrix[2];
        float hi = row[3];
        for (int j = 0; j < 3; ++j) hi += std::max(row[j] * local[j], row[j] * local[j + 3]) + std::abs(row[j]) * pad;
        top = std::max(top, hi);
    }
    s.maxTreeTopZ = std::isfinite(top) ? top : 1e9f;
    return s.maxTreeTopZ;
}
static void updateWaterOcc(State& s, float floorZ) {
    float sun[4]{};
    if (!s.tlas || !readMoverShadowSun(sun)) {
        s.waterOcc.clear();
        s.waterOccKey = {};
        return;
    }
    const std::array<float, 5> key{sun[0], sun[1], sun[2], sun[3], floorZ};
    if (key == s.waterOccKey && s.waterOccSnapshot == s.sunBake.published) return;
    const auto t0 = std::chrono::steady_clock::now();
    s.waterOccKey = key;
    s.waterOccSnapshot = s.sunBake.published;
    constexpr float inf = std::numeric_limits<float>::infinity();
    std::vector<SunCasterBox> boxes;
    for (const auto& instance : s.staticInst) {
        if (!(instance.mask & (kMaskSunProp | kMaskCutout))) continue;
        SunCasterBox box{{-inf, -inf, -inf}, {inf, inf, inf}};
        if (const auto it = s.sunCasterBounds.find(instance.accelerationStructureReference); it != s.sunCasterBounds.end()) {
            const auto& [address, local] = *it;
            for (int axis = 0; axis < 3; ++axis) {
                const auto& row = instance.transform.matrix[axis];
                float lo = row[3], hi = row[3];
                for (int j = 0; j < 3; ++j) {
                    const float a = row[j] * local[j], b = row[j] * local[j + 3];
                    lo += std::min(a, b);
                    hi += std::max(a, b);
                }
                box.min[axis] = lo;
                box.max[axis] = hi;
            }
        }
        boxes.push_back(box);
    }
    s.waterOcc = sunCasterOccupancy(boxes, sun, floorZ);
    if (++s.waterOccBuilds <= 8) {
        uint32_t cells = 0, setCells = 0;
        if (!s.waterOcc.empty()) cells = s.waterOcc[7] * s.waterOcc[8];
        for (size_t i = 10; i < s.waterOcc.size(); ++i) setCells += static_cast<uint32_t>(std::popcount(s.waterOcc[i]));
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "water sun occupancy casters={} cells={} set={} words={} sun=({:.3f},{:.3f},{:.3f},{:.4f}) floor={:.1f} ms={:.2f}",
                  boxes.size(), cells, setCells, s.waterOcc.size(), sun[0], sun[1], sun[2], sun[3], floorZ, msSince(t0));
    }
}

bool writeSunCutouts(RayQuerySet& set, std::optional<float> waterFloorZ) {
    VulkanContext* ctx = rayContext();
    if (!ctx || !State::exists()) return false;
    State& s = State::instance();
    if (!s.materials || !s.uvIndex || s.propVbo == 0 || s.propStride == 0) return false;
    void* offViews[mc2::prop_buckets::kMaxBuckets]{};
    void* onViews[mc2::prop_buckets::kMaxBuckets]{};
    uint32_t gen = 0;
    const bool off = mc2_color_prop_island_get_albedo_off_arrays(offViews, &gen) != 0;
    const bool on = mc2_color_prop_island_get_alpha_arrays(onViews, &gen) != 0;
    if (!off && !on) return false;
    const uint64_t frame = ctx->frameContext().frame;
    if (s.sunParamsFrame != frame) {
        s.sunParams.clear();
        s.sunParamsFrame = frame;
#ifdef MC2_RT_RAY_CENSUS
        censusTick(*ctx, s, frame);
#endif
    }
    const bool night = visualTuning_environment().lighting.night;
    const uint32_t moversPresent = sunMoversPresentBits(static_cast<bool>(s.moverTlas), s.moverTlasDirty, s.moverLive - s.moverLiveProps, s.moverLiveProps) |
        (static_cast<uint32_t>(std::lround(std::clamp(mc2::gate::get<"MC2_SHADOW_MOVER_SOFT">(), 0.0f, 1.5f) * 128.0f)) << 8);   // the mover sun-disk half-angle (1/128 degree) rides above the kind bits
    const bool moversLive = s.moverTlas && (s.moverTlasDirty || s.moverLive != 0);
    // LOCAL-LIGHTS-RT (rt_sun_shadow.glsl lpa_rtLampVisibility): at night the lamps without an atlas tile trace the
    // props and every mover.
    const bool lampShadows = night && mc2::options::current().rtLampShadows;
    const uint32_t lampMoverMask = lampShadows && moversLive ? static_cast<uint32_t>(kMaskMover | kMaskLiveProp) : 0u;
    const auto& clock = mc2::render_view::clock();
    const float sway = mc2::animationsFrozen() ? 0.0f : std::max(0.0f, clock.scenarioTime - (1.0f - clock.alpha) * mc2::sim::kTickSecondsF);
    const uint32_t treesPresent = s.tlas && s.treesPresent && mc2::options::current().rtTreeShadows &&
        (!mc2_static_prop_has_gpu_tree_lods() || mc2::gate::get<"MC2_TREE_REF_RAY">() || mc2::gate::get<"MC2_TREE_STORED_SHADOW">()) ? 1u : 0u;
    const uint32_t tetPresent = s.tlas && !s.tetSlotOfType.empty() && mc2::options::current().rtTreeShadows ? (mc2::gate::get<"MC2_TREE_CARD_SHADOW">() ? 6u : 2u) : 0u;
    const uint32_t storedBit = mc2::gate::get<"MC2_TREE_STORED_SHADOW">() && mc2::gate::get<"MC2_TREE_SHARE_BAKE">() ? 8u : 0u;   // FOLIAGE-LAB S: stored share mode, terrain never traces the tree ray itself   // bit 1 of sunTreesPresent: the tet canopy proxies
    const std::array<uint32_t, 9> params = {static_cast<uint32_t>(s.propVbo), static_cast<uint32_t>(s.propVbo >> 32), s.propStride, moversPresent,
        std::bit_cast<uint32_t>(sway), treesPresent | tetPresent | storedBit | (treeSunRadius100() << 8), lampShadows ? 1u : 0u, lampMoverMask, std::bit_cast<uint32_t>(treeTopZ(s))};
    const auto existing = std::find_if(s.sunParams.begin(), s.sunParams.end(),
        [&](const State::SunParamsSlice& entry) { return entry.params == params; });
    FrameAlloc slice;
    if (existing != s.sunParams.end()) {
        slice = existing->slice;
    } else {
        // Earlier receivers may already be executing with their snapshot.
        slice = ctx->frameAlloc(sizeof(params));
        if (!slice) return false;
        std::memcpy(slice.ptr, params.data(), sizeof(params));
        s.sunParams.push_back({params, slice});
    }
    FrameAlloc waterSlice;   // the params plus the occupancy tail (PERF-55); every other receiver keeps the bare params (empty tail: trace)
    if (waterFloorZ) {
        updateWaterOcc(s, *waterFloorZ);
        if (!s.waterOcc.empty()) {
            const size_t tail = s.waterOcc.size() * sizeof(uint32_t);
            waterSlice = ctx->frameAlloc(sizeof(params) + tail);
            if (!waterSlice) return false;
            std::memcpy(waterSlice.ptr, params.data(), sizeof(params));
            std::memcpy(static_cast<uint8_t*>(waterSlice.ptr) + sizeof(params), s.waterOcc.data(), tail);
        }
    }
    const FrameAlloc& paramSlice = waterSlice ? waterSlice : slice;
    const VkDevice dev = ctx->device();
    set.writeTlas(dev, 12, (s.moverTlas ? s.moverTlas : s.tlas).get());   // no mover TLAS yet: the static one (movers are absent from it, so nothing is hit twice)
    if (!s.sunSampler) {
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        // Prop-array views expose all resident mips; Potato rebases the image after dropping the top mip.
        sci.maxLod = VK_LOD_CLAMP_NONE;
        // The far fence shadow reads alpha along the long side of the pixel's footprint (sunCutoutOcclusion, 1119). Without the feature: the plain sampler.
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(ctx->physicalDevice(), &props);
        sci.anisotropyEnable = ctx->featureEnabled("samplerAnisotropy") ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = sci.anisotropyEnable ? std::min(8.0f, props.limits.maxSamplerAnisotropy) : 1.0f;
        if (!mc2vk::create(s.sunSampler, dev, [&](VkSampler* h) { return vkCreateSampler(dev, &sci, nullptr, h); })) return false;
    }
    set.writeBuffer(dev, 1, s.materials.get());
    set.writeBuffer(dev, 2, s.uvIndex.get());
    set.writeBuffer(dev, 3, paramSlice.buffer, paramSlice.offset, paramSlice.size);
    set.writeBuffer(dev, 17, s.tet.data ? s.tet.data.get() : s.materials.get());   // placeholder while no proxy is published: the shader reads it only behind sunTreesPresent bit 1
    const auto& bake = s.sunBake;
    const bool cached = bake.visibility && bake.batch && bake.snapshot == bake.published;
    ++(cached ? s.sunBake.bindsCached : s.sunBake.bindsUncached);
    if (cached) set.writeBuffer(dev, 13, bake.visibility.get());
    else set.writeBuffer(dev, 13, slice.buffer, slice.offset, kSunHeaderWords * sizeof(uint32_t));   // header-sized: no cache
#ifdef MC2_RT_RAY_CENSUS
    if (!s.rayCensus) return false;   // the census layout has binding 16: a set without it is unusable this frame
    set.writeBuffer(dev, census::kBinding, s.rayCensus.get());
#endif
    const VkImageView off0 = reinterpret_cast<VkImageView>(off ? offViews[0] : onViews[0]);
    const VkImageView on0 = reinterpret_cast<VkImageView>(on ? onViews[0] : offViews[0]);
    for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) {   // a missing bucket or array binds the nearest valid one
        const VkImageView o = off && offViews[b] ? reinterpret_cast<VkImageView>(offViews[b]) : off0;
        const VkImageView n = on && onViews[b] ? reinterpret_cast<VkImageView>(onViews[b]) : on0;
        set.writeImage(dev, 4 + b, s.sunSampler.get(), o);
        set.writeImage(dev, 8 + b, s.sunSampler.get(), n);
    }
    return true;
}

static std::vector<uint32_t> invalidateSunChunks(State& s, float halfMap, uint32_t side) {
    auto& bake = s.sunBake;
    std::vector<SunCaster> casters;
    // FOLIAGE-LAB S: with the stored tree share on, trees are casters too (a felled tree must drop the share of the ground it shaded)
    static const bool treesToo = mc2::gate::get<"MC2_TREE_STORED_SHADOW">();
    for (const auto& instance : s.staticInst) {
        if (!(instance.mask & (kMaskSunProp | kMaskCutout | (treesToo ? kMaskTree : 0)))) continue;
        constexpr float inf = std::numeric_limits<float>::infinity();
        SunCaster caster{instance, {-inf, -inf, inf, inf}};
        if (const auto it = s.sunCasterBounds.find(instance.accelerationStructureReference); it != s.sunCasterBounds.end()) {
            const auto& [address, local] = *it;
            for (int axis = 0; axis < 2; ++axis) {
                const auto& row = instance.transform.matrix[axis];
                float lo = row[3], hi = row[3];
                for (int j = 0; j < 3; ++j) {
                    const float a = row[j] * local[j], b = row[j] * local[j + 3];
                    lo += std::min(a, b);
                    hi += std::max(a, b);
                }
                caster.bounds[axis] = lo;
                caster.bounds[axis + 2] = hi;
            }
        }
        casters.push_back(caster);
    }
    auto less = [](const SunCaster& a, const SunCaster& b) {
        return std::memcmp(&a.instance, &b.instance, sizeof(a.instance)) < 0;
    };
    std::sort(casters.begin(), casters.end(), less);
    std::vector<SunCaster> changed;
    std::set_symmetric_difference(bake.casters.begin(), bake.casters.end(), casters.begin(), casters.end(),
                                  std::back_inserter(changed), less);
    bake.casters = std::move(casters);
    std::vector<uint32_t> clear;
    const uint32_t active = bake.order[bake.next];
    constexpr float chunkWorld = kSunChunkQuads * 128.0f;
    for (uint32_t chunk = 0; chunk < side * side; ++chunk) {
        const float x = (chunk % side) * chunkWorld - halfMap;
        const float y = halfMap - (chunk / side) * chunkWorld;
        auto touches = [&](const SunCaster& caster) {
            const auto& b = caster.bounds;
            return b[0] <= x + chunkWorld + kSunCasterReach && b[2] >= x - kSunCasterReach &&
                   b[1] <= y + kSunCasterReach && b[3] >= y - chunkWorld - kSunCasterReach;
        };
        const bool affected = std::any_of(changed.begin(), changed.end(), touches);
        if (!affected) continue;
        // FOLIAGE-LAB S: only a changed TREE drops the stored leaf share of the chunk (a moved rock or a wreck leaves it)
        const bool treeChanged = !bake.shareTrust && std::any_of(changed.begin(), changed.end(), [&](const SunCaster& caster) {
            return (caster.instance.mask & kMaskTree) != 0 && touches(caster);
        });
        if (bake.ready[chunk]) clear.push_back(chunk);
        bake.ready[chunk] = 0;
        if (treeChanged && chunk < bake.shareDirty.size()) {   // a changed tree: its area is traced again; the old share serves meanwhile
            bake.shareDirty[chunk] = 1;
            bake.shareSaved = false;
            if (chunk == bake.shareChunk) { bake.shareGroup = 0; bake.asyncStale = true; }
        }
        if (chunk == active && bake.firstGroup) {
            bake.firstGroup = 0;
            bake.next = (bake.next + 1) % bake.order.size();
        }
    }
    return clear;
}

// FOLIAGE-LAB S debug: fell the trees of one area some ms after the first prop build (what a despawn does: the registry changes, the TLAS rebuilds without them)
static bool treeFelled() {
    const int32_t ms = mc2::gate::get<"MC2_TREE_FELL_MS">();
    if (ms <= 0) return false;
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() >= ms;
}
static uint64_t rtPropGeneration() { return GpuStaticPropRegistry::getRtPropGeneration() + (treeFelled() ? 1000000u : 0u); }

// The slot's descriptor set and the shared compute pipeline; false when either cannot be built.
static bool ensureSunBakeSlot(VulkanContext& ctx, TerrainSunBake& bake, SunBakeSlot& slot) {
    const VkDevice dev = ctx.device();
    if (!slot.set.set() && !slot.set.create(ctx, kSunBakeBindings, sizeof(SunChunkPush))) return false;
    if (bake.pipeline) return true;
    OwnedShaderModule shader(dev, vk_island_util::loadSpv(dev, vk_island_util::spvDir() + "rt_terrain_sun_bake.comp.spv", nullptr));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = shader.get();
    ci.stage.pName = "main";
    ci.layout = slot.set.pipelineLayout();
    return shader && mc2vk::create(bake.pipeline, dev, [&](VkPipeline* p) { return infra::compute(dev, VK_NULL_HANDLE, 1, &ci, nullptr, p); });
}

bool prewarmTerrainSun() {
    VulkanContext* ctx = rayContext();
    if (!ctx) return true;   // no ray query on this device: the bake never runs
    if (!State::exists()) return true;   // instance() would create the scene state here; bakeTerrainSun guards the same way
    auto& bake = State::instance().sunBake;
    for (auto& slot : bake.slots)
        if (!ensureSunBakeSlot(*ctx, bake, slot)) return false;
    return true;
}

// Nearest chunk to the camera first, so the chunks on screen finish before the far ones. Re-run whenever the camera crosses into another chunk
// while no chunk is part-way through its strips: a sort of a few hundred ids, and only a ready flag decides what is baked next.
static void sortSunOrder(TerrainSunBake& bake, const Mc2TerrainTier1Feed& feed, uint32_t side) {
    const float chunkWorld = kSunChunkQuads * 128.0f;
    const float cameraX = (feed.halfMap - feed.cameraPosMC2[0]) / chunkWorld;
    const float cameraY = (feed.halfMap - feed.cameraPosMC2[2]) / chunkWorld;
    bake.orderCameraChunk[0] = static_cast<int32_t>(std::floor(cameraX));
    bake.orderCameraChunk[1] = static_cast<int32_t>(std::floor(cameraY));
    auto distance2 = [&](uint32_t chunk) {
        const float dx = static_cast<float>(chunk % side) + 0.5f - cameraX;
        const float dy = static_cast<float>(chunk / side) + 0.5f - cameraY;
        return dx * dx + dy * dy;
    };
    std::stable_sort(bake.order.begin(), bake.order.end(), [&](uint32_t a, uint32_t b) { return distance2(a) < distance2(b); });
    bake.next = 0;
}

// The visibility buffer and chunk order for this height/sun pair; false once the bake is unavailable. Rebuilt only when the pair changes.
// The dense fine patch (1500 wu square) at MC2_TREE_FINE_MILLI thousandths of a wu per cell: cells per side, 0 = off.
static uint32_t fineSideCells() {
    const int milli = mc2::gate::get<"MC2_TREE_FINE_MILLI">();
    if (milli <= 0 || !mc2::gate::get<"MC2_TREE_STORED_SHADOW">()) return 0;
    return static_cast<uint32_t>(std::lround(static_cast<double>(std::max(64, mc2::gate::get<"MC2_TREE_FINE_SIZE">())) * 1000.0 / milli) / 32) * 32;
}

// FOLIAGE-LAB S: an async share job reads the TLAS, the heights and the visibility buffer; nothing it reads may be retired under it.
static void waitAsyncShare(VulkanContext& ctx, TerrainSunBake& bake) {
    if (bake.asyncValue) ctx.waitAsyncCompute(bake.asyncValue, 2000000000ull);
}

static bool ensureSunVisibility(VulkanContext& ctx, TerrainSunBake& bake, const Mc2TerrainTier1Feed& feed,
                                const std::array<uint64_t, 2>& heightVersions, const std::array<float, 4>& direction) {
    const uint32_t side = (static_cast<uint32_t>(feed.mapSide) - 2) / kSunChunkQuads + 1;
    const uint32_t count = side * side;
    if (bake.visibility && bake.heightVersions == heightVersions && bake.sun == direction && bake.order.size() == count) return true;
    // A buffer no dispatch has touched (the load prewarm's) is reset in place; its heights and sun only name what the next bake covers.
    if (bake.visibility && bake.batch == 0 && bake.order.size() == count) {
        bake.next = bake.firstGroup = 0;
        bake.snapshot = {};
        bake.casters.clear();
        bake.ready.assign(count, 0);
        bake.shareHave.assign(count, 0);
        bake.shareDirty.assign(count, 0);
        bake.shareChunk = 0xFFFFFFFFu;
        bake.shareGroup = 0;
        bake.shareKey = 0;
        bake.shareKeyedAt = {};
        bake.shareSaved = false;
        bake.heightVersions = heightVersions;
        bake.sun = direction;
        return true;
    }
    mc2_hitch2::Scope hitchAlloc("sun.alloc");
    const VkDevice dev = ctx.device();
    waitAsyncShare(ctx, bake);
    bake.asyncValue = 0;
    if (bake.visibility) ctx.retire(std::move(bake.visibility));
    bake.next = bake.firstGroup = bake.batch = 0;
    bake.snapshot = {};
    bake.casters.clear();
    bake.ready.assign(count, 0);
    bake.shareHave.assign(count, 0);
    bake.shareDirty.assign(count, 0);
    bake.shareChunk = 0xFFFFFFFFu;
    bake.shareGroup = 0;
    bake.shareKey = 0;
    bake.shareKeyedAt = {};
    bake.shareSaved = false;
    bake.fineGroup = 0;
    bake.fineDone = false;
    bake.heightVersions = heightVersions;
    bake.sun = direction;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &props);
    const VkDeviceSize shareWords = mc2::gate::get<"MC2_TREE_STORED_SHADOW">() ? count * (1ull + kSunChunkCells / 4) : 0;   // FOLIAGE-LAB S: flags + packed bytes
    const uint64_t fineN = fineSideCells();
    const VkDeviceSize fineWords = fineN ? 5 + fineN * fineN / 4 + fineN * fineN : 0;   // header, packed bytes, one u32 ray-sum per cell
    const VkDeviceSize accWords = shareWords ? kAccWords + sparseWords(count) : 0;   // coarse ray sums of the chunk in work + the sparse fine store
    const VkDeviceSize bytes = (kSunHeaderWords + count * (1ull + kSunChunkCells) + kSunChunkSamples * kSunChunkSamples + shareWords + accWords + fineWords) * sizeof(uint32_t);   // + one chunk of raw samples
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    const uint32_t families[2] = {ctx.graphicsFamily(), ctx.asyncComputeFamily()};
    if (mc2::gate::get<"MC2_TREE_STORED_SHADOW">() && ctx.asyncComputeAvailable()) {   // the async queue writes the share region: concurrent over both families
        bci.sharingMode = VK_SHARING_MODE_CONCURRENT;
        bci.queueFamilyIndexCount = 2;
        bci.pQueueFamilyIndices = families;
    }
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (bytes > props.limits.maxStorageBufferRange ||
        !bake.visibility.create(ctx.allocator(), dev, bci, aci, "rt_scene.terrain_sun")) {
        bake.unavailable = true;
        return false;
    }
    bake.order.resize(count);
    std::iota(bake.order.begin(), bake.order.end(), 0u);
    sortSunOrder(bake, feed, side);
    bake.timestampNs = props.limits.timestampPeriod;
    return true;
}

// Load-time: allocate the visibility buffer before the first gameplay frame needs it (8 ms there). The mover sun only exists once frames run, so
// the buffer is left unkeyed (zero sun) and the first bake resets it in place.
void prewarmTerrainSunVisibility(const Mc2TerrainTier1Feed& feed, bool fineHeights) {
    VulkanContext* ctx = rayContext();
    if (!ctx || feed.mapSide <= 1) return;
    auto& bake = State::instance().sunBake;
    if (bake.unavailable) return;
    (void)ensureSunVisibility(*ctx, bake, feed, {feed.heightVersion, fineHeights ? feed.visualHeightVersion : 0}, {0.0f, 0.0f, 0.0f, 0.0f});
}

// PERF-54 (bench runs with MC2_DIAG_TAGS=SUN_BAKE only): one frames.jsonl "sunbake" row per frame, the bake state this frame leaves for the
// terrain draw, joined to the gpu rows by frame: chunks ready overall and around the camera chunk, the strip position, both sun keys.
struct SunBakeRow {
    TerrainSunBake& bake;
    const Mc2TerrainTier1Feed& feed;
    std::string_view status = "busy";
    size_t cleared = 0;
    ~SunBakeRow() {
        const uint32_t side = (static_cast<uint32_t>(feed.mapSide) - 2) / kSunChunkQuads + 1;
        const float chunkWorld = kSunChunkQuads * 128.0f;
        const int32_t cx = static_cast<int32_t>(std::floor((feed.halfMap - feed.cameraPosMC2[0]) / chunkWorld));
        const int32_t cy = static_cast<int32_t>(std::floor((feed.halfMap - feed.cameraPosMC2[2]) / chunkWorld));
        auto readyAt = [&](int32_t x, int32_t y) {
            const size_t i = static_cast<size_t>(y) * side + static_cast<size_t>(x);
            return x >= 0 && y >= 0 && x < static_cast<int32_t>(side) && y < static_cast<int32_t>(side) && i < bake.ready.size() && bake.ready[i];
        };
        uint32_t around = 0, aroundReady = 0;
        for (int32_t y = cy - 1; y <= cy + 1; ++y)
            for (int32_t x = cx - 1; x <= cx + 1; ++x)
                if (x >= 0 && y >= 0 && x < static_cast<int32_t>(side) && y < static_cast<int32_t>(side)) { ++around; aroundReady += readyAt(x, y); }
        float live[4]{};
        (void)readMoverShadowSun(live);
        char line[640];
        const int len = std::snprintf(line, sizeof line,
            "{\"type\":\"sunbake\",\"frame\":%llu,\"status\":\"%.*s\",\"batch\":%u,\"ready\":%zu,\"chunks\":%zu,\"cam\":[%d,%d],\"cam_pos\":[%.1f,%.1f,%.1f],"
            "\"cam_ready\":%d,\"near_ready\":%u,\"near\":%u,\"order_cam\":[%d,%d],\"next\":%d,\"first_group\":%u,\"mission_ready\":%d,\"cleared\":%zu,\"binds_cached\":%u,\"binds_uncached\":%u,"
            "\"sun_bake\":[%.9g,%.9g,%.9g,%.9g],\"sun_live\":[%.9g,%.9g,%.9g,%.9g]}\n",
            static_cast<unsigned long long>(mc2::battlebench::frame), static_cast<int>(status.size()), status.data(), bake.batch,
            static_cast<size_t>(std::count(bake.ready.begin(), bake.ready.end(), uint8_t{1})), bake.ready.size(), cx, cy,
            feed.cameraPosMC2[0], feed.cameraPosMC2[1], feed.cameraPosMC2[2], readyAt(cx, cy) ? 1 : 0,
            aroundReady, around, bake.orderCameraChunk[0], bake.orderCameraChunk[1], bake.order.empty() ? -1 : static_cast<int32_t>(bake.order[bake.next]),
            bake.firstGroup, mc2_hitch2::stats().missionReady.load(std::memory_order_relaxed) ? 1 : 0, cleared,
            bake.bindsCached, bake.bindsUncached, bake.sun[0], bake.sun[1], bake.sun[2], bake.sun[3], live[0], live[1], live[2], live[3]);
        if (len > 0 && len < static_cast<int>(sizeof line)) std::fputs(line, mc2::battlebench::output);   // one fputs: the sim worker shares the stream
        bake.bindsCached = bake.bindsUncached = 0;
    }
};

// ---- FOLIAGE-LAB S: the stored tree share on disk (userdata/cache/shadow/tree_share_<key>.bin) ----
constexpr uint32_t kShareFileMagic = 0x32485354u;   // "TSH2": header (magic, chunks, key lo, key hi), u32 raw size, then zlib of [coarse bytes][sparse: counter, table, pool of the used slots]
constexpr uint32_t kShareVersion = 5;                // bump when the trace (rays, cell size, layout) changes
// The shipped copy: <game folder>/data/shadow/ (read first); the per-user cache is where this game writes what it traced itself.
static std::filesystem::path shareShippedFile(uint64_t key) {
    char name[48];
    std::snprintf(name, sizeof(name), "tree_share_%016llx.tsz", static_cast<unsigned long long>(key));
    return std::filesystem::path("data") / "shadow" / name;
}
static std::filesystem::path shareCacheFile(uint64_t key) {
    std::array<char, 1024> dir{};
    if (!gos_GetUserDataDirectory(dir)) return {};
    char name[48];
    std::snprintf(name, sizeof(name), "tree_share_%016llx.tsz", static_cast<unsigned long long>(key));
    return std::filesystem::path(dir.data()) / "cache" / "shadow" / name;
}
// FNV-style hash of the height field (8 bytes a step), cached per height version: a mod map or a changed terrain gets another key.
static const uint64_t& terrainHashOf(const State& s, const Mc2TerrainTier1Feed& feed) {
    auto& bake = const_cast<State&>(s).sunBake;
    if (bake.terrainHashVersion != feed.heightVersion) {
        uint64_t h = 1469598103934665603ull;
        const auto* w = reinterpret_cast<const uint64_t*>(feed.heightCpu);
        const size_t n = feed.heightCpu ? static_cast<size_t>(feed.heightBytes / 8) : 0;
        for (size_t i = 0; i < n; ++i) { h ^= w[i]; h *= 1099511628211ull; h ^= h >> 29; }
        bake.terrainHash = h;
        bake.terrainHashVersion = feed.heightVersion;
    }
    return bake.terrainHash;
}
// Key = what the trace depends on: version, map size, sun, every tree instance's placement and its model's bounds.
static uint64_t shareKeyOf(const State& s, const Mc2TerrainTier1Feed& feed, const std::array<float, 4>& sun) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* p, size_t n) { const auto* b = static_cast<const uint8_t*>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } };
    const uint32_t head[3] = {kShareVersion, static_cast<uint32_t>(feed.mapSide), kSunChunkCells};
    mix(head, sizeof(head));
    mix(sun.data(), sizeof(float) * 4);
    mix(&feed.halfMap, sizeof(float));
    { const uint32_t r100 = treeSunRadius100(); mix(&r100, sizeof(r100)); }
    mix(&terrainHashOf(s, feed), sizeof(uint64_t));   // different terrain -> different file
    uint32_t trees = 0;
    for (const auto& inst : s.staticInst) {
        if (!(inst.mask & kMaskTree)) continue;
        ++trees;
        mix(&inst.transform, sizeof(inst.transform));
        const uint32_t custom = inst.instanceCustomIndex;
        mix(&custom, sizeof(custom));
        const auto it = s.sunCasterBounds.find(inst.accelerationStructureReference);
        if (it != s.sunCasterBounds.end()) mix(it->second.data(), sizeof(float) * 6);
    }
    mix(&trees, sizeof(trees));
    return h;
}
static VkDeviceSize shareRegionOffset(uint32_t count) {
    return sizeof(uint32_t) * (static_cast<VkDeviceSize>(kSunHeaderWords) + count * (1ull + kSunChunkCells) + kSunChunkSamples * kSunChunkSamples + count);
}
// One step per bake call: key the current scene, load a stored share that matches, or write the finished one.
static void shareDiskStep(VulkanContext& ctx, TerrainSunBake& bake, const State& s, const Mc2TerrainTier1Feed& feed, const std::array<float, 4>& sun, uint32_t count) {
    if (!bake.visibility || bake.shareHave.size() != count) return;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(count) * kSunChunkCells;
    if (bake.shareKeyedAt != bake.published) {
        bake.shareKeyedAt = bake.published;
        const uint64_t key = shareKeyOf(s, feed, sun);
        if (key != bake.shareKey) {
            bake.shareKey = key;
            bake.shareSaved = false;
            const auto path = shareCacheFile(key);
            std::error_code ec;
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share key={:016x} published, file {}", key, path.empty() ? 0 : (std::filesystem::exists(path) ? 1 : 0));
            const auto shipped = shareShippedFile(key);
            const auto found = std::filesystem::exists(shipped, ec) ? shipped : path;
            if (!found.empty() && std::filesystem::exists(found, ec)) {
                bake.loadT0 = std::chrono::steady_clock::now();
                bake.loadKey = key;
                bake.loadFut = std::async(std::launch::async, [found, bytes, count, key]() -> std::vector<uint8_t> {   // worker thread: file read, header check, inflate; empty = unusable (never an error to the game)
                    std::vector<uint8_t> data;
                    std::ifstream in(found, std::ios::binary);
                    uint32_t hdr[5]{};
                    in.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
                    const uint64_t fileKey = (static_cast<uint64_t>(hdr[3]) << 32) | hdr[2];
                    if (!in || hdr[0] != kShareFileMagic || hdr[1] != count || fileKey != key || hdr[4] < bytes + 4 || hdr[4] > bytes + 4 + (count * kSparseBlocks + sparseSlots(count) * 64) * 4) return data;
                    std::vector<uint8_t> packed((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    data.resize(hdr[4]);
                    uLongf outLen = hdr[4];
                    if (uncompress(data.data(), &outLen, packed.data(), static_cast<uLong>(packed.size())) != Z_OK || outLen != hdr[4]) { data.clear(); return data; }
                    uint32_t nSlots = 0;
                    std::memcpy(&nSlots, data.data() + bytes, 4);
                    if (nSlots > sparseSlots(count) || data.size() != bytes + 4 + (count * kSparseBlocks + static_cast<uint64_t>(nSlots) * 64) * 4) data.clear();
                    return data;
                });
            }
        }
    }
    if (bake.loadFut.valid() && bake.loadFut.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::vector<uint8_t> data = bake.loadFut.get();
        if (data.size() <= bytes) MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share file unusable (damaged, wrong size or stale key={:016x}): ignored, live tree ray, no tracing", bake.loadKey);
        if (data.size() > bytes && bake.loadKey == bake.shareKey) {
            OwnedBuffer staging;
            if (staging.createHostWritable(ctx.allocator(), ctx.device(), data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "rt_scene.tree_share_stage") &&
                staging.upload(data.data(), data.size())) {
                const VkBuffer dst = bake.visibility.get();
                const VkDeviceSize flagOffset = shareRegionOffset(count) - sizeof(uint32_t) * count;
                const VkDeviceSize off = shareRegionOffset(count);
                const bool ok = submitOneShot(ctx, [&](VkCommandBuffer cb) {
                    VkBufferCopy copy{0, off, bytes};
                    vkCmdCopyBuffer(cb, staging.get(), dst, 1, &copy);
                    VkBufferCopy tail{bytes, sizeof(uint32_t) * sparseBaseWord(count), data.size() - bytes};   // counter, table, pool of the used slots
                    vkCmdCopyBuffer(cb, staging.get(), dst, 1, &tail);
                    vkCmdFillBuffer(cb, dst, flagOffset, sizeof(uint32_t) * count, 1u);
                    VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                    m.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; m.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                    m.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; m.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
                    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &m;
                    ctx.cmdPipelineBarrier2(cb, dep);
                }, "tree share load");
                if (!ok) MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share load submit failed");
                if (ok) {
                    waitAsyncShare(ctx, bake);
                    bake.asyncStale = true;
                    std::fill(bake.shareHave.begin(), bake.shareHave.end(), 1);
                    std::fill(bake.shareDirty.begin(), bake.shareDirty.end(), 0);
                    bake.shareChunk = 0xFFFFFFFFu;
                    bake.shareGroup = 0;
                    bake.shareSaved = true;
                    bake.shareTrust = true;
                    MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share LOADED from disk key={:016x} bytes={} ms={:.1f} (file read on a worker thread): no tracing", bake.loadKey, bytes,
                              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bake.loadT0).count());
                }
            }
        }
    }
    if (bake.shareSaved || bake.shareKey == 0 || bake.snapshot != bake.published) return;
    if (!std::all_of(bake.shareHave.begin(), bake.shareHave.end(), [](uint8_t v) { return v != 0; }) ||
        std::any_of(bake.shareDirty.begin(), bake.shareDirty.end(), [](uint8_t v) { return v != 0; })) return;
    const auto path = shareCacheFile(bake.shareKey);
    if (path.empty()) { bake.shareSaved = true; return; }
    const auto t0 = std::chrono::steady_clock::now();
    OwnedBuffer readback;
    const VkDeviceSize sparseBytes = sizeof(uint32_t) * (1 + count * kSparseBlocks + sparseSlots(count) * 64);   // counter, table, the whole pool
    if (!readback.createHostWritable(ctx.allocator(), ctx.device(), bytes + sparseBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "rt_scene.tree_share_read")) { bake.shareSaved = true; return; }
    const VkBuffer src = bake.visibility.get();
    const bool ok = submitOneShot(ctx, [&](VkCommandBuffer cb) {
        VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        m.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT; m.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        m.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; m.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &m;
        ctx.cmdPipelineBarrier2(cb, dep);
        VkBufferCopy copy{shareRegionOffset(count), 0, bytes};
        vkCmdCopyBuffer(cb, src, readback.get(), 1, &copy);
        VkBufferCopy sp{sizeof(uint32_t) * sparseBaseWord(count), bytes, sparseBytes};
        vkCmdCopyBuffer(cb, src, readback.get(), 1, &sp);
    }, "tree share save");
    bake.shareSaved = true;
    if (!ok) return;
    std::vector<uint8_t> data(bytes + sparseBytes);
    if (!readback.read(data.data(), data.size())) return;
    {   // trim the pool to the used slots (the counter may have run past the cap)
        uint32_t nSlots = 0;
        std::memcpy(&nSlots, data.data() + bytes, 4);
        nSlots = static_cast<uint32_t>(std::min<uint64_t>(nSlots, sparseSlots(count)));
        std::memcpy(data.data() + bytes, &nSlots, 4);
        data.resize(bytes + 4 + (count * kSparseBlocks + static_cast<uint64_t>(nSlots) * 64) * 4);
    }
    const double renderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const uint64_t key = bake.shareKey;
    bake.saveFut = std::async(std::launch::async, [path, key, count, bytes, renderMs, data = std::move(data)]() {   // worker thread: deflate and the file write
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        uLongf packedLen = compressBound(static_cast<uLong>(data.size()));
        std::vector<uint8_t> packed(packedLen);
        if (compress2(packed.data(), &packedLen, data.data(), static_cast<uLong>(data.size()), 6) != Z_OK) return;
        const uint32_t hdr[5] = {kShareFileMagic, count, static_cast<uint32_t>(key & 0xFFFFFFFFu), static_cast<uint32_t>(key >> 32), static_cast<uint32_t>(data.size())};
        out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        out.write(reinterpret_cast<const char*>(packed.data()), static_cast<std::streamsize>(packedLen));
        MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share SAVED key={:016x} raw={} packed={} sparse_slots={} render-thread ms={:.1f} (deflate + file write on a worker thread) file={}", key, data.size(), packedLen, (data.size() - bytes - 4 - count * kSparseBlocks * 4) / 256, renderMs, path.generic_string());
    });
}

// FOLIAGE-LAB S: the coarse groups (32 x 8 cells = 80 x 20 wu) of a chunk that a tree can shade: each tree's footprint swept along the sun by its height
// (+40 wu for slope) and padded by 30 wu. Every other group is lit by the leaves, so it keeps the 255 the chunk was filled with.
static void buildCoarseList(const State& s, const TerrainSunBake& bake, uint32_t chunk, uint32_t side, float halfMap, const float sun[4], std::vector<uint32_t>& out) {
    out.clear();
    std::vector<uint8_t> mask(32 * 128, 0);
    constexpr float cw = kSunChunkQuads * 128.0f;
    const float x0 = static_cast<float>(chunk % side) * cw - halfMap, y0 = halfMap - static_cast<float>(chunk / side) * cw;
    const float lz = std::max(sun[2], 0.05f), kx = -sun[0] / lz, ky = -sun[1] / lz;
    for (const auto& c : bake.casters) {
        if (!(c.instance.mask & kMaskTree)) continue;
        float ax0 = c.bounds[0], ay0 = c.bounds[1], ax1 = c.bounds[2], ay1 = c.bounds[3];
        float height = 200.0f;
        if (const auto it = s.sunCasterBounds.find(c.instance.accelerationStructureReference); it != s.sunCasterBounds.end()) {
            const auto& row = c.instance.transform.matrix[2];
            float lo = row[3], hi = row[3];
            for (int j = 0; j < 3; ++j) { const float a = row[j] * it->second[j], b = row[j] * it->second[j + 3]; lo += std::min(a, b); hi += std::max(a, b); }
            height = hi - lo + 40.0f;
        }
        const float sx = kx * height, sy = ky * height;
        ax0 = std::min(ax0, ax0 + sx) - 30.0f; ax1 = std::max(ax1, ax1 + sx) + 30.0f;
        ay0 = std::min(ay0, ay0 + sy) - 30.0f; ay1 = std::max(ay1, ay1 + sy) + 30.0f;
        if (ax1 < x0 || ax0 > x0 + cw || ay1 < y0 - cw || ay0 > y0) continue;
        const int gx0 = std::clamp(static_cast<int>(std::floor((ax0 - x0) / 80.0f)), 0, 31), gx1 = std::clamp(static_cast<int>(std::floor((ax1 - x0) / 80.0f)), 0, 31);
        const int gy0 = std::clamp(static_cast<int>(std::floor((y0 - ay1) / 20.0f)), 0, 127), gy1 = std::clamp(static_cast<int>(std::floor((y0 - ay0) / 20.0f)), 0, 127);
        for (int gy = gy0; gy <= gy1; ++gy) for (int gx = gx0; gx <= gx1; ++gx) mask[static_cast<size_t>(gy) * 32 + gx] = 1;
    }
    for (uint32_t i = 0; i < mask.size(); ++i) if (mask[i]) out.push_back(i);
}

static void bakeTerrainSunOnce(const Mc2TerrainTier1Feed& feed, VkBuffer heights, VkBuffer fineHeights) {
    VulkanContext* ctx = rayContext();
    if (!ctx || !State::exists() || feed.mapSide <= 1 || !heights) return;
    State& s = State::instance();
    auto& bake = s.sunBake;
    static const bool rowWanted = mc2_diag::tagRequested("SUN_BAKE");
    std::optional<SunBakeRow> row;
    if (rowWanted && mc2::battlebench::output) row.emplace(bake, feed);
    auto note = [&row](std::string_view status) { if (row) row->status = status; };
    const VkDevice dev = ctx->device();
    auto& slot = bake.slots[ctx->frameContext().slot % bake.slots.size()];
    if (slot.batch) {
        uint64_t ticks[2]{};
        if (vkGetQueryPoolResults(dev, slot.timings.get(), 0, 2, sizeof(ticks), ticks, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "bake_frame={} chunks={} gpu_ms={:.3f}", slot.batch, slot.chunks,
                      static_cast<double>(ticks[1] - ticks[0]) * bake.timestampNs / 1.0e6);
        slot.batch = 0;
    }
    float sun[4]{};
    note(bake.unavailable ? "unavailable" : !s.tlas ? "no_tlas" : !s.tlasProps ? "no_props" : "no_sun");
    if (bake.unavailable || !s.tlas || !s.tlasProps || !readMoverShadowSun(sun)) return;
    const std::array<uint64_t, 2> heightVersions{feed.heightVersion, fineHeights ? feed.visualHeightVersion : 0};
    const std::array<float, 4> direction{sun[0], sun[1], sun[2], sun[3]};
    const uint32_t side = (static_cast<uint32_t>(feed.mapSide) - 2) / kSunChunkQuads + 1;
    const uint32_t count = side * side;
    note("unavailable");
    if (!ensureSunVisibility(*ctx, bake, feed, heightVersions, direction)) return;
    note("complete");
    if (mc2::gate::get<"MC2_TREE_STORED_SHADOW">()) shareDiskStep(*ctx, bake, s, feed, direction, count);
    if (mc2::gate::get<"MC2_TREE_STORED_SHADOW">() && !mc2::gate::get<"MC2_TREE_SHARE_BAKE">() && bake.shareDirty.size() == count) {
        // a player's game: a tree that fell or burned drops the stored share of the chunks it touches; those chunks use the live tree ray again (no tracing)
        std::vector<uint32_t> drop;
        for (uint32_t c = 0; c < count; ++c) if (bake.shareDirty[c]) { drop.push_back(c); bake.shareDirty[c] = 0; bake.shareHave[c] = 0; }
        if (!drop.empty()) {
            const VkBuffer dst = bake.visibility.get();
            const uint32_t flag0 = static_cast<uint32_t>(kSunHeaderWords + count * (1ull + kSunChunkCells) + kSunChunkSamples * kSunChunkSamples);
            const bool ok = submitOneShot(*ctx, [&](VkCommandBuffer cb) {
                const uint32_t zero = 0;
                for (uint32_t c : drop) vkCmdUpdateBuffer(cb, dst, sizeof(uint32_t) * (flag0 + c), sizeof(zero), &zero);
                VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                m.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; m.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                m.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; m.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &m;
                ctx->cmdPipelineBarrier2(cb, dep);
            }, "tree share drop");
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share dropped for {} chunk(s) after a tree changed (live ray there), ok={}", drop.size(), ok ? 1 : 0);
        }
    }
    if (bake.asyncValue && ctx->asyncComputeCompleted() >= bake.asyncValue) {   // the async job finished: later graphics work waits on it
        ctx->graphicsWaitAsyncCompute(bake.asyncValue);
        {   // THE LIMITER (every tree bake submit goes through here): measured GPU time sets the next tile; over 50 ms halves it, the target is 15 ms
            const double ms = ctx->asyncComputeGpuMs(bake.asyncValue);
            if (ms >= 0.0) {
                ++bake.subs; bake.sumMs += ms;
                { const uint32_t st = bake.asyncStage & 3; bake.stageMs[st] += ms; bake.stageG[st] += bake.asyncG; ++bake.stageN[st];
                  double mk[16]; double total = 0.0;
                  if (const uint32_t n = ctx->asyncComputeMarks(bake.asyncValue, mk, &total); n >= 2) {
                      bake.stageStart[st] += mk[0]; bake.stageDisp[st] += mk[n - 1] - mk[0]; bake.stageTail[st] += total - mk[n - 1]; bake.stageDispN[st] += n - 1; ++bake.stageMarked[st];
                  } }
                uint32_t& t = bake.tile[bake.asyncStage];
                if (bake.subs % 200 == 1) MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake submit {}: {:.1f} ms for {} groups (stage {}), next tile {}", bake.subs, ms, bake.asyncG, bake.asyncStage, t);
                if (ms > bake.maxMs) {
                    bake.maxMs = ms;
                    if (ms > 20.0) MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake longest submit {:.1f} ms ({} groups, stage {}, submit {})", ms, bake.asyncG, bake.asyncStage, bake.subs);
                }
                if (ms > 30.0) {
                    ++bake.overs;
                    if (!bake.aborted) {
                        bake.aborted = true;
                        MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake STOPPED: one submit took {:.1f} ms (over the 30 ms hard limit; {} groups, stage {}, submit {}); no more bake submits", ms, bake.asyncG, bake.asyncStage, bake.subs);
                    }
                }
                // raw submit time, no floor (a floor made one stray 0.1 ms reading halve every later tile): grow 1.1x a submit while under 12 ms,
                // halve at 15 ms or more, quarter at 20 ms or more, so no step overshoots the 30 ms line.
                static const uint32_t kCeil[4] = {48, 256, 64, 32};   // worst measured cost 0.56 ms a coarse group (63 groups = 35.6 ms): 48 groups = 27 ms at that cost; sparse unmeasured, kept small
                const uint32_t ceil = kCeil[bake.asyncStage & 3];
                if (ms >= 20.0) t = std::max(1u, t / 4);
                else if (ms >= 15.0) t = std::max(1u, t / 2);
                else if (ms < 12.0) t = std::min(ceil, std::max(t + 1, static_cast<uint32_t>(t * 1.1)));
            }
        }
        if (bake.listMode && !bake.asyncFine && bake.asyncStage == 1 && bake.readback) {
            uint32_t n = 0;
            if (bake.readback.read(&n, sizeof(n))) bake.listSparseN = std::min(n, 16384u);
        }
        bake.asyncValue = 0;
        if (bake.asyncFine) {
            bake.fineGroup += bake.asyncG;
            if (bake.asyncLast) {
                MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake limiter: {} submits, mean {:.2f} ms, longest {:.1f} ms, {} over 30 ms, tiles {}/{}/{}/{}", bake.subs, bake.subs ? bake.sumMs / bake.subs : 0.0, bake.maxMs, bake.overs, bake.tile[0], bake.tile[1], bake.tile[2], bake.tile[3]);
                bake.fineDone = true;
                MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "fine tree share patch done on the async queue: {} cells a side, {:.0f} ms", fineSideCells(),
                          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bake.fineT0).count());
            }
        } else if (!bake.asyncStale && bake.asyncChunk == bake.shareChunk) {
            bake.shareGroup += bake.asyncG;
            if (bake.asyncLast) {
                bake.shareHave[bake.asyncChunk] = 1;
                bake.tile[0] = 32; bake.tile[1] = 16; bake.tile[2] = 32; bake.tile[3] = 32;   // every chunk starts from the small tiles again
                bake.shareDirty[bake.asyncChunk] = 0;
                bake.shareChunk = 0xFFFFFFFFu;
                bake.shareGroup = 0;
                if (bake.shareChunk == 0xFFFFFFFFu || true) MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake limiter: {} submits, mean {:.2f} ms, longest {:.1f} ms, {} over 30 ms, tiles {}/{}/{}/{}", bake.subs, bake.subs ? bake.sumMs / bake.subs : 0.0, bake.maxMs, bake.overs, bake.tile[0], bake.tile[1], bake.tile[2], bake.tile[3]);
                for (uint32_t st = 0; st < 3; ++st) if (bake.stageMarked[st])
                    MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake stage {} split over {} submits: start overhead {:.2f} ms, dispatches {:.2f} ms ({} dispatches), tail {:.2f} ms (per submit means)", st, bake.stageMarked[st],
                              bake.stageStart[st] / bake.stageMarked[st], bake.stageDisp[st] / bake.stageMarked[st], bake.stageDispN[st], bake.stageTail[st] / bake.stageMarked[st]);
                MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake per stage so far (submits, groups, GPU ms): coarse {} {:.0f} {:.0f} | find {} {:.0f} {:.0f} | sparse {} {:.0f} {:.0f}", bake.stageN[0], bake.stageG[0], bake.stageMs[0], bake.stageN[1], bake.stageG[1], bake.stageMs[1], bake.stageN[2], bake.stageG[2], bake.stageMs[2]);
                if (mc2::gate::get<"MC2_TREE_SHARE_ONLY">() >= 0) {   // tool test: dump the finished chunk (coarse bytes, its block table, counter, pool) for a bit for bit comparison
                    const uint32_t c = bake.asyncChunk;
                    const VkDeviceSize poolBytes = sizeof(uint32_t) * sparseSlots(count) * 64, total = kSunChunkCells + kSparseBlocks * 4 + 4 + poolBytes;
                    OwnedBuffer rb;
                    std::array<char, 1024> dir{};
                    if (rb.createHostWritable(ctx->allocator(), ctx->device(), total, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "rt_scene.tree_dump") && gos_GetUserDataDirectory(dir)) {
                        const bool okc = submitOneShot(*ctx, [&](VkCommandBuffer cb) {
                            const VkBufferCopy cp[4] = {{shareRegionOffset(count) + static_cast<VkDeviceSize>(c) * kSunChunkCells, 0, kSunChunkCells},
                                                        {sizeof(uint32_t) * (sparseTableWord(count) + static_cast<uint64_t>(c) * kSparseBlocks), kSunChunkCells, kSparseBlocks * 4},
                                                        {sizeof(uint32_t) * sparseBaseWord(count), kSunChunkCells + kSparseBlocks * 4, 4},
                                                        {sizeof(uint32_t) * sparsePoolWord(count), kSunChunkCells + kSparseBlocks * 4 + 4, poolBytes}};
                            vkCmdCopyBuffer(cb, bake.visibility.get(), rb.get(), 4, cp);
                        }, "tree chunk dump");
                        std::vector<uint8_t> bytes(total);
                        if (okc && rb.read(bytes.data(), total)) {
                            std::ofstream out(std::filesystem::path(dir.data()) / "cache" / "shadow" / ("chunk_" + std::to_string(c) + ".dump"), std::ios::binary);
                            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(total));
                            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree chunk {} dumped ({} bytes) for the comparison", c, total);
                        }
                    }
                }
                MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share chunk={} of {} done on the async queue, {:.0f} ms since the first tile", bake.asyncChunk, count,
                          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bake.shareT0).count());
            }
        }
        bake.asyncStale = false;
    }
    const bool first = bake.batch == 0;
    const bool sceneChanged = bake.snapshot != bake.published;
    const bool shareWork = mc2::gate::get<"MC2_TREE_STORED_SHADOW">() &&
        (std::any_of(bake.shareHave.begin(), bake.shareHave.end(), [](uint8_t v) { return v == 0; }) ||
         std::any_of(bake.shareDirty.begin(), bake.shareDirty.end(), [](uint8_t v) { return v != 0; })) ||
        (fineSideCells() != 0 && !bake.fineDone);
    if (!sceneChanged && !bake.firstGroup && !shareWork &&
        std::all_of(bake.ready.begin(), bake.ready.end(), [](uint8_t ready) { return ready != 0; })) return;
    note("cutouts");
    mc2_hitch2::Scope hitchSlot("sun.slotCutouts");
    if (!ensureSunBakeSlot(*ctx, bake, slot)) {
        bake.unavailable = true;
        return;
    }
    if (!writeSunCutouts(slot.set)) return;
    hitchSlot.end();
    slot.set.writeTlas(dev, 0, s.tlas.get());
    slot.set.writeBuffer(dev, 13, bake.visibility.get());
    slot.set.writeBuffer(dev, 14, heights);
    slot.set.writeBuffer(dev, 15, fineHeights ? fineHeights : heights);

    if (!slot.timings && mc2vkts::timestampsEnabled()) {
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(ctx->physicalDevice(), &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(ctx->physicalDevice(), &familyCount, families.data());
        if (families[ctx->graphicsFamily()].timestampValidBits != 0) {
            VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = 2;
            mc2vk::create(slot.timings, dev, [&](VkQueryPool* q) { return vkCreateQueryPool(dev, &qi, nullptr, q); });
        }
    }
    // Submit one bounded strip per frame. Terrain continues to trace live until
    // the last strip of its chunk has been queued.
    const bool missionReady = mc2_hitch2::stats().missionReady.load(std::memory_order_relaxed);
    const uint32_t groups = std::min(kSunChunkGroups - bake.firstGroup, missionReady ? kSunMissionGroups : kSunLoadGroups);
    const auto clear = sceneChanged ? invalidateSunChunks(s, feed.halfMap, side) : std::vector<uint32_t>{};
    if (sceneChanged) bake.shareTrust = false;
    const bool shareGate = mc2::gate::get<"MC2_TREE_STORED_SHADOW">();
    // FOLIAGE-LAB S: the share is traced on its own cursor, a few row groups a frame (the budget), nearest chunk first, never touching the sun bake's order.
    uint32_t shareCur = 0xFFFFFFFFu;
    if (shareGate) {
        const int32_t only = mc2::gate::get<"MC2_TREE_SHARE_ONLY">();
        auto need = [&](uint32_t c) { return !bake.aborted && mc2::gate::get<"MC2_TREE_SHARE_BAKE">() && (only < 0 || static_cast<int32_t>(c) == only) && (bake.shareHave[c] == 0 || bake.shareDirty[c] != 0); };
        if (bake.shareChunk != 0xFFFFFFFFu && need(bake.shareChunk)) shareCur = bake.shareChunk;
        else for (uint32_t i = 0; i < count; ++i) if (need(bake.order[i])) { shareCur = bake.order[i]; break; }
        if (shareCur != bake.shareChunk) { bake.shareChunk = shareCur; bake.shareGroup = 0; }
    }
    constexpr uint32_t kShareGroups = kSunCellGroups;
    const bool shareBake = mc2::gate::get<"MC2_TREE_SHARE_BAKE">();   // our tool action; a player without the file never traces
    const bool shareAsync = shareGate && shareBake && !bake.aborted && ctx->asyncComputeAvailable();
    if (shareGate && shareBake && !shareAsync) { static bool once = false; if (!once) { once = true; MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share tracing needs the async compute queue (MC2_ASYNC_COMPUTE and a compute-only family): not tracing"); } }
    const uint32_t shareTile = missionReady ? static_cast<uint32_t>(std::clamp(mc2::gate::get<"MC2_TREE_STORED_TILE">(), 1, 128)) : 32u;
    const uint32_t shareG = true ? 0u : std::min(kShareGroups - bake.shareGroup, missionReady ? static_cast<uint32_t>(std::clamp(mc2::gate::get<"MC2_TREE_STORED_TILE">(), 1, 128)) : 32u);
    const uint32_t shareRow0 = bake.shareGroup * 8;
    const bool shareDone = shareG != 0 && bake.shareGroup + shareG == kShareGroups;
    if (row) row->cleared = clear.size();
    if (!bake.firstGroup) {   // between chunks: the camera may have moved on, so the nearest unbaked chunk goes first
        const float chunkWorld = kSunChunkQuads * 128.0f;
        if (bake.orderCameraChunk[0] != static_cast<int32_t>(std::floor((feed.halfMap - feed.cameraPosMC2[0]) / chunkWorld)) ||
            bake.orderCameraChunk[1] != static_cast<int32_t>(std::floor((feed.halfMap - feed.cameraPosMC2[2]) / chunkWorld)))
            sortSunOrder(bake, feed, side);
    }
    // Continue the current strip, or rotate to the next dirty chunk. A
    // frequently modified chunk cannot repeatedly jump ahead of the others.
    for (uint32_t i = 0; i < count && bake.ready[bake.order[bake.next]]; ++i)
        bake.next = (bake.next + 1) % count;
    note("complete");
    const bool sunPending = !bake.ready[bake.order[bake.next]];
    const bool fineTurn = shareAsync && fineSideCells() != 0 && !bake.fineDone && bake.snapshot == bake.published;
    if (shareAsync && (shareCur != 0xFFFFFFFFu || fineTurn) && bake.asyncValue == 0 && s.tlas && ensureSunBakeSlot(*ctx, bake, bake.asyncSlot) && writeSunCutouts(bake.asyncSlot.set)) {
        // FOLIAGE-LAB S: the share tile runs on the async compute queue, one tile in flight; the main queue only polls it.
        auto& as = bake.asyncSlot;
        as.set.writeTlas(dev, 0, s.tlas.get());
        as.set.writeBuffer(dev, 13, bake.visibility.get());
        as.set.writeBuffer(dev, 14, heights);
        as.set.writeBuffer(dev, 15, fineHeights ? fineHeights : heights);
        const uint32_t fineN = fineSideCells();
        const uint32_t fineRays = static_cast<uint32_t>(std::clamp(mc2::gate::get<"MC2_TREE_FINE_RAYS">(), 1, 16));
        const uint32_t fineTotal = static_cast<uint32_t>(std::clamp(mc2::gate::get<"MC2_TREE_FINE_PASSES">(), 1, 16)) * 32u / fineRays * fineRays;
        const uint32_t finePasses = fineTotal / fineRays;
        // tile unit = one group of 32 x 8 cells; a pass is GX x GY groups, walked row by row; a tile is a run inside one row, or whole rows
        // a coarse chunk = three stages in one linear count of 32x8-cell groups: Ktot ray passes over the chunk (pass 2), the find-mixed pass (5, one
        // thread per 8x8 coarse block), then Ktot ray passes over the sparse fine blocks (6, one 8x8 thread group per block)
        const uint32_t coarseKtot = treeSunRadius100() > 0 ? 32u : 16u;
        if (!fineTurn && bake.shareGroup == 0) {   // a chunk's start: first bake = work lists (coarse groups a tree can shade, sparse blocks found on the GPU); a re-trace sweeps
            bake.listMode = !bake.shareHave[shareCur];
            bake.listActive = 0; bake.listSparseN = 0;
            if (bake.listMode) buildCoarseList(s, bake, shareCur, side, feed.halfMap, sun, bake.listIds);
            if (bake.listMode) bake.listActive = static_cast<uint32_t>(bake.listIds.size());
            if (bake.listMode && !bake.readback) bake.listMode = bake.readback.createHostWritable(ctx->allocator(), dev, 256, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "rt_scene.tree_list_rb");
        }
        const bool listMode = !fineTurn && bake.listMode;
        const uint32_t nCoarse = listMode ? std::max(1u, bake.listActive) : 32u * 128u, nSparse = listMode ? std::max(1u, bake.listSparseN) : 128u * 128u;
        constexpr uint32_t kFindGroups = 16u * 16u;
        const uint32_t doneGroups = fineTurn ? bake.fineGroup : bake.shareGroup;
        const uint32_t coarseEnd = nCoarse * coarseKtot, findEnd = coarseEnd + kFindGroups;
        const uint32_t stage = fineTurn ? 3u : (doneGroups < coarseEnd ? 0u : (doneGroups < findEnd ? 1u : 2u));   // 3 = the dense lab patch
        const uint32_t GX = stage == 3 ? fineN / 32 : (stage == 0 ? (listMode ? nCoarse : 32u) : (stage == 1 ? 16u : (listMode ? nSparse : 128u)));
        const uint32_t GY = stage == 3 ? fineN / 8 : (stage == 0 ? (listMode ? 1u : 128u) : (stage == 1 ? 16u : (listMode ? 1u : 128u)));
        const uint32_t groupsPerPass = GX * GY;
        const uint32_t totalGroups = fineTurn ? groupsPerPass * finePasses : findEnd + nSparse * coarseKtot;
        const uint32_t stageBase = stage == 2 ? findEnd : (stage == 1 ? coarseEnd : 0u);
        const uint32_t passIdx = stage == 1 ? 0u : (doneGroups - stageBase) / groupsPerPass;
        const uint32_t inPass = doneGroups - stageBase - passIdx * groupsPerPass;
        const uint32_t passWord = stage == 3 ? 3u : (stage == 0 ? (listMode ? 8u : 2u) : (stage == 1 ? 5u : (listMode ? 9u : 6u)));
        // one submit = a budget of groups, walked pass by pass (a pass never leaves its stage): a run inside one row, whole rows, then whole passes
        const uint32_t stageEnd = stage == 0 ? coarseEnd : (stage == 1 ? findEnd : totalGroups);
        struct Disp { SunChunkPush push; uint32_t gx, gy; };
        std::vector<Disp> disp;
        uint32_t used = 0, budget = bake.tile[stage], pos = doneGroups;
        const uint32_t tx = inPass % GX;   // first dispatch only; used for the diagnostics
        while (budget > 0 && pos < stageEnd) {
            const uint32_t pIdx = stage == 1 ? 0u : (pos - stageBase) / groupsPerPass;
            const uint32_t inP = pos - stageBase - pIdx * groupsPerPass;
            const uint32_t dtx = inP % GX, dty = inP / GX;
            const uint32_t dgx = dtx != 0 || budget < GX ? std::min(GX - dtx, budget) : GX;
            const uint32_t dgy = dgx == GX ? std::min(GY - dty, std::max(1u, budget / GX)) : 1u;
            const uint32_t pushChunk = fineTurn ? ((pIdx * fineRays) | (fineRays << 9) | (fineTotal << 15)) : shareCur;
            disp.push_back({SunChunkPush{{sun[0], sun[1], sun[2], sun[3]}, feed.halfMap, std::clamp(feed.visualDisplaceFar, 0.0f, 1.0f),
                            feed.mapSide, fineHeights ? feed.visualSide : 0, side, pushChunk, (listMode && (stage == 0 || stage == 2)) ? dtx : dty * 8,
                            passWord | (listMode ? 0u : (dtx << 8)) | (stage == 0 || stage == 2 ? pIdx << 16 : 0u)}, dgx, dgy});
            const uint32_t dg = dgx * dgy;
            used += dg; pos += dg; budget -= std::min(budget, dg);
        }
        const uint32_t g = used;
        const bool last = stage == 2 && doneGroups + g == totalGroups;
        const uint32_t chunk = fineTurn ? 0u : shareCur;
        const uint32_t fineWord = static_cast<uint32_t>(sparseBaseWord(count) + sparseWords(count));
        const uint32_t flagWord = fineTurn ? fineWord : kSunHeaderWords + count * (1u + kSunChunkCells) + kSunChunkSamples * kSunChunkSamples + chunk;
        const bool firstFine = fineTurn && bake.fineGroup == 0;
        (void)shareTile;
        const float fineHeader[4] = {feed.halfMap + static_cast<float>(mc2::gate::get<"MC2_TREE_FINE_CX">()) - 0.5f * static_cast<float>(fineN) * (static_cast<float>(mc2::gate::get<"MC2_TREE_FINE_MILLI">()) * 0.001f),
                                     feed.halfMap - static_cast<float>(mc2::gate::get<"MC2_TREE_FINE_CY">()) - 0.5f * static_cast<float>(fineN) * (static_cast<float>(mc2::gate::get<"MC2_TREE_FINE_MILLI">()) * 0.001f),
                                     static_cast<float>(mc2::gate::get<"MC2_TREE_FINE_MILLI">()) * 0.001f, 0.0f};
        const uint32_t fineHeaderN = fineN;
        const VkBuffer abuf = bake.visibility.get();
        const VkPipeline apipe = bake.pipeline.get();
        const VkDescriptorSet aset = as.set.set();
        const VkPipelineLayout alayout = as.set.pipelineLayout();
        const uint64_t v = ctx->submitAsyncCompute([&](VkCommandBuffer cb) {
            infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, apipe);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, alayout, 0, 1, &aset, 0, nullptr);
            {   // the previous submit's ray sums / block flags / probe results must be visible (same queue, other command buffer)
                VkMemoryBarrier2 pb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                pb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; pb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                pb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; pb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                VkDependencyInfo pd{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                pd.memoryBarrierCount = 1; pd.pMemoryBarriers = &pb;
                ctx->cmdPipelineBarrier2(cb, pd);
            }
            ctx->asyncMark(cb);   // mark 0: the submit's start overhead (command processor start + the cache-flushing barrier) ends here
            if (firstFine) {   // the patch header: flag 0, origin (wu, map space), cell wu, cells a side
                const uint32_t hw[5] = {0u, std::bit_cast<uint32_t>(fineHeader[0]), std::bit_cast<uint32_t>(fineHeader[1]), std::bit_cast<uint32_t>(fineHeader[2]), fineHeaderN};
                vkCmdUpdateBuffer(cb, abuf, sizeof(uint32_t) * flagWord, sizeof(hw), hw);
                VkMemoryBarrier2 hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                hb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; hb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                hb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; hb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
                VkDependencyInfo hd{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                hd.memoryBarrierCount = 1; hd.pMemoryBarriers = &hb;
                ctx->cmdPipelineBarrier2(cb, hd);
            }
            if (listMode && doneGroups == 0 && stage == 0) {   // the chunk's start: its bytes to 255 (lit), the coarse work list, the sparse list counter
                const VkDeviceSize chunkByte = shareRegionOffset(count) + static_cast<VkDeviceSize>(chunk) * kSunChunkCells;
                vkCmdFillBuffer(cb, abuf, chunkByte, kSunChunkCells, 0xFFFFFFFFu);
                std::vector<uint32_t> lw(1 + bake.listIds.size());
                lw[0] = static_cast<uint32_t>(bake.listIds.size());
                std::copy(bake.listIds.begin(), bake.listIds.end(), lw.begin() + 1);
                vkCmdUpdateBuffer(cb, abuf, sizeof(uint32_t) * listBaseWord(count), sizeof(uint32_t) * lw.size(), lw.data());
                const uint32_t zero = 0;
                vkCmdUpdateBuffer(cb, abuf, sizeof(uint32_t) * (listBaseWord(count) + 4097), sizeof(zero), &zero);
                VkMemoryBarrier2 hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                hb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; hb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                hb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; hb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                VkDependencyInfo hd{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                hd.memoryBarrierCount = 1; hd.pMemoryBarriers = &hb;
                ctx->cmdPipelineBarrier2(cb, hd);
            }
            for (size_t di = 0; di < disp.size(); ++di) {
                if (di > 0) {   // the next ray reads the last ray's sums
                    VkMemoryBarrier2 nb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                    nb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; nb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                    nb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; nb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                    VkDependencyInfo nd{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                    nd.memoryBarrierCount = 1; nd.pMemoryBarriers = &nb;
                    ctx->cmdPipelineBarrier2(cb, nd);
                }
                vkCmdPushConstants(cb, alayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SunChunkPush), &disp[di].push);
                vkCmdDispatch(cb, disp[di].gx, disp[di].gy, 1);
                ctx->asyncMark(cb);   // mark 1+di: that dispatch (and the barrier before it) is done
            }
            if (listMode && stage == 1) {   // the find pass listed the sparse blocks: bring their count to the CPU (the stage-2 size)
                VkMemoryBarrier2 rb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                rb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; rb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                rb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; rb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                VkDependencyInfo rd{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                rd.memoryBarrierCount = 1; rd.pMemoryBarriers = &rb;
                ctx->cmdPipelineBarrier2(cb, rd);
                VkBufferCopy cp{sizeof(uint32_t) * (listBaseWord(count) + 4097), 0, sizeof(uint32_t)};
                vkCmdCopyBuffer(cb, abuf, bake.readback.get(), 1, &cp);
            }
            if (last) {   // the chunk's rows are in: flag it valid on this same queue
                VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
                m.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; m.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
                m.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; m.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &m;
                ctx->cmdPipelineBarrier2(cb, dep);
                const uint32_t one = 1;
                vkCmdUpdateBuffer(cb, abuf, sizeof(uint32_t) * flagWord, sizeof(one), &one);
            }
            return true;
        });
        { static uint32_t n = 0, bad = 0; if (!v) ++bad; if (++n % 40 == 1 || (!v && bad % 200 == 1)) MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "async share submit n={} failed={} chunk={} group={} g={}", n, bad, chunk, bake.shareGroup, g); }
        if (v) {
            if (bake.shareT0 == std::chrono::steady_clock::time_point{} || (bake.shareGroup == 0 && !bake.shareHave.empty() &&
                std::none_of(bake.shareHave.begin(), bake.shareHave.end(), [](uint8_t h) { return h != 0; }))) bake.shareT0 = std::chrono::steady_clock::now();
            bake.asyncT0 = std::chrono::steady_clock::now();
            bake.asyncValue = v; bake.asyncChunk = chunk; bake.asyncG = g; bake.asyncLast = last; bake.asyncStale = false; bake.asyncFine = fineTurn; bake.asyncStage = stage;
            if (firstFine) bake.fineT0 = std::chrono::steady_clock::now();
        }
    }
    if (!sunPending && (shareCur == 0xFFFFFFFFu || shareAsync)) {
        bake.snapshot = bake.published;
        return;
    }
    const bool chunkReady = sunPending && bake.firstGroup + groups == kSunChunkGroups;
    const VkBuffer buffer = bake.visibility.get();
    const VkPipeline pipe = bake.pipeline.get();
    const VkDescriptorSet set = slot.set.set();
    const VkPipelineLayout layout = slot.set.pipelineLayout();
    const VkQueryPool query = slot.timings.get();
    // The footprint rule's tunable: the cache answers texels up to this many screen pixels wide (header word 6).
    static const float sunCachePx = std::clamp(mc2::gate::get<"MC2_VK_SUN_CACHE_PX">(), 0.5f, 1000.0f);
    SunChunkPush push{{sun[0], sun[1], sun[2], sun[3]}, feed.halfMap, std::clamp(feed.visualDisplaceFar, 0.0f, 1.0f),
                      feed.mapSide, fineHeights ? feed.visualSide : 0, side, bake.order[bake.next], bake.firstGroup * 8, 0};
    const bool shareAnyHave = std::any_of(bake.shareHave.begin(), bake.shareHave.end(), [](uint8_t v) { return v != 0; });
    const uint32_t shareFlagWord = kSunHeaderWords + count * (1u + kSunChunkCells) + kSunChunkSamples * kSunChunkSamples;
    auto record = [=](VkCommandBuffer cb) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cb, &begin) != VK_SUCCESS) return false;
        mc2vkts::GpuTimer::cmdReset(cb, query, 2);
        mc2vkts::GpuTimer::cmdWrite(cb, query, 2, 0);
        MC2_VK_GPU_SCOPE(scope, cb, "RT.TerrainSun.Bake");
        auto barrier = [&](VkPipelineStageFlags2 source, VkAccessFlags2 sourceAccess, VkPipelineStageFlags2 target, VkAccessFlags2 targetAccess) {
            VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
            memory.srcStageMask = source; memory.srcAccessMask = sourceAccess;
            memory.dstStageMask = target; memory.dstAccessMask = targetAccess;
            VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &memory;
            ctx->cmdPipelineBarrier2(cb, dep);
        };
        if (first) {
            const uint32_t header[]{std::bit_cast<uint32_t>(push.halfMap), push.side,
                std::bit_cast<uint32_t>(push.sun[0]), std::bit_cast<uint32_t>(push.sun[1]),
                std::bit_cast<uint32_t>(push.sun[2]), std::bit_cast<uint32_t>(push.sun[3]), std::bit_cast<uint32_t>(sunCachePx)};
            vkCmdUpdateBuffer(cb, buffer, 0, sizeof(header), header);
            vkCmdFillBuffer(cb, buffer, sizeof(header), sizeof(uint32_t) * count, 0);
            if (shareGate && !shareAnyHave) {
                vkCmdFillBuffer(cb, buffer, sizeof(uint32_t) * shareFlagWord, sizeof(uint32_t) * count, 0);
                vkCmdFillBuffer(cb, buffer, sizeof(uint32_t) * sparseBaseWord(count), sizeof(uint32_t) * (1 + count * kSparseBlocks), 0);   // the sparse slot counter and table
            }
        } else {
            barrier(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }
        for (uint32_t chunk : clear) {
            if (chunk == push.chunk && chunkReady) continue;
            const uint32_t dirty = 0;
            vkCmdUpdateBuffer(cb, buffer, sizeof(uint32_t) * (kSunHeaderWords + chunk), sizeof(dirty), &dirty);
        }
        infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        if (sunPending) vkCmdDispatch(cb, kSunChunkGroups, groups, 1);
        if (shareG) {   // FOLIAGE-LAB S: rows of the share chunk, traced through the real leaves (pass 2)
            SunChunkPush sharePush = push;
            sharePush.pass = 2;
            sharePush.chunk = shareCur;
            sharePush.firstRow = shareRow0;
            vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(sharePush), &sharePush);
            vkCmdDispatch(cb, kSunChunkSamples / 32, shareG, 1);
            vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            if (shareDone) {   // the last rows: the chunk's share is valid from here on
                barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                const uint32_t one = 1;
                vkCmdUpdateBuffer(cb, buffer, sizeof(uint32_t) * (shareFlagWord + shareCur), sizeof(one), &one);
            }
        }
        if (chunkReady) {   // the scratch chunk is complete: reduce it to cell words
            barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            SunChunkPush cells = push;
            cells.firstRow = 0;
            cells.pass = 1;
            vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cells), &cells);
            vkCmdDispatch(cb, kSunCellGroups, kSunCellGroups, 1);
            const uint32_t ready = 1;
            vkCmdUpdateBuffer(cb, buffer, sizeof(uint32_t) * (kSunHeaderWords + push.chunk), sizeof(ready), &ready);
        }
        barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        scope.end();
        mc2vkts::GpuTimer::cmdWrite(cb, query, 2, 1);
        return vkEndCommandBuffer(cb) == VK_SUCCESS;
    };
    auto done = [&bake](bool ok) { if (!ok) { bake.next = bake.batch = 0; bake.unavailable = true; } };
    if (ctx->submitRecorded(std::move(record), std::move(done), nullptr) != VK_SUCCESS) return;
    note("baked");
    bake.snapshot = bake.published;
    slot.chunks = chunkReady ? 1 : 0;
    ++bake.batch;
    if (query) slot.batch = bake.batch;
    if (shareG) {
        bake.shareGroup += shareG;
        if (shareDone) {
            bake.shareHave[shareCur] = 1;
            bake.shareDirty[shareCur] = 0;
            bake.shareChunk = 0xFFFFFFFFu;
            bake.shareGroup = 0;
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "stored tree share chunk={} of {} queued at bake batch {} missionReady={}", shareCur, count, bake.batch, missionReady ? 1 : 0);
        }
    }
    if (sunPending) bake.firstGroup = chunkReady ? 0 : bake.firstGroup + groups;
    if (chunkReady) {
        bake.ready[push.chunk] = 1;
        bake.next = (bake.next + 1) % count;
        if (std::all_of(bake.ready.begin(), bake.ready.end(), [](uint8_t ready) { return ready != 0; }))
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "bake_complete chunks={} frames={}", count, bake.batch);
    }
}

// TOOL DRAIN (MC2_TREE_SHARE_BAKE only; a player never gets here): the frame does not carry one submit a frame. While the bake runs it submits, WAITS for that one
// submit (never two in flight), reads its time and submits the next, for up to 40 ms of the frame. Stops, both final: a submit whose GPU time is over 30 ms (in the
// limiter above) and a whole submit (submit to done, CPU clock) over 50 ms (here).
// FOLIAGE-LAB S, tool only (MC2_TREE_SCENE_DUMP): everything the tree shadow ray sees, written once for the CPU baker (tools/tree_share_bake).
// Layout: "TSD1", mapSide, halfMap, sun[4], radius100, sway, treeTopZ, tetSlots, heights[mapSide^2], alpha planes, per type rows + triangles, tree instances.
static bool dumpTreeScene(State& s, const Mc2TerrainTier1Feed& feed, const float sun[4]) {
    const void* vbo = nullptr; const void* ibo = nullptr; uint64_t vboBytes = 0, iboBytes = 0;
    if (!mc2_static_prop_geometry_cpu(&vbo, &vboBytes, &ibo, &iboBytes) || !vbo || s.propStride < 32 || !feed.heightCpu || s.propRows.empty()) return false;
    std::array<char, 1024> dir{};
    if (!gos_GetUserDataDirectory(dir)) return false;
    const auto path = std::filesystem::path(dir.data()) / "cache" / "shadow" / "scene_dump.bin";
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    FILE* f = std::fopen(path.string().c_str(), "wb");
    if (!f) return false;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto wf = [&](float v) { std::fwrite(&v, 4, 1, f); };
    std::fwrite("TSD1", 4, 1, f);
    w32(static_cast<uint32_t>(feed.mapSide)); wf(feed.halfMap);
    for (int i = 0; i < 4; ++i) wf(sun[i]);
    const auto& clock = mc2::render_view::clock();
    const float sway = mc2::animationsFrozen() ? 0.0f : std::max(0.0f, clock.scenarioTime - (1.0f - clock.alpha) * mc2::sim::kTickSecondsF);
    w32(treeSunRadius100()); wf(sway); wf(treeTopZ(s)); w32(static_cast<uint32_t>(s.tetSlotOfType.size()));
    std::fwrite(feed.heightCpu, 4, static_cast<size_t>(feed.mapSide) * feed.mapSide, f);
    // Types (distinct first rows) of the tree instances; a type's rows run to the next type's first row.
    std::vector<uint32_t> bases = s.typeRowBase;
    bases.erase(std::remove(bases.begin(), bases.end(), kNoRow), bases.end());
    std::sort(bases.begin(), bases.end());
    std::set<uint32_t> used;
    for (const auto& inst : s.staticInst) if (inst.mask & kMaskTree) used.insert(inst.instanceShaderBindingTableRecordOffset - kPropRowBase);
    std::vector<uint32_t> firsts;   // every row's first index, to size a geometry
    for (const auto& r : s.propRows) firsts.push_back(r.firstIndex);
    std::sort(firsts.begin(), firsts.end());
    // alpha planes
    std::map<std::tuple<uint32_t, uint32_t, int32_t>, uint32_t> planeOf;
    std::vector<std::vector<uint8_t>> planes; std::vector<std::pair<uint32_t, uint32_t>> planeSize;
    auto planeFor = [&](const MaterialRow& r) -> int32_t {
        if (!(r.flags & kMatCutout) || r.albedoLayer < 0) return -1;
        const uint32_t group = (r.flags & kMatAlphaOn) ? 1u : 0u, bucket = mc2::prop_buckets::bucketOf(r.albedoLayer);
        const int32_t layer = mc2::prop_buckets::layerOf(r.albedoLayer);
        const auto key = std::make_tuple(group, bucket, layer);
        if (const auto it = planeOf.find(key); it != planeOf.end()) return static_cast<int32_t>(it->second);
        const auto& arrays = GpuStaticPropBatcher::instance().albedoArrays(group);
        if (bucket >= arrays.size()) return -2;
        const mc2tex::TextureArrayCpu& a = arrays[bucket];
        const size_t layerBytes = static_cast<size_t>(a.width) * a.height * 4u;
        if (a.vkFormat != mc2tex::kVkFormatRgba8Unorm || a.levels.empty() || layer >= static_cast<int32_t>(a.layers) || a.levels[0].size() < layerBytes * a.layers) return -3;
        std::vector<uint8_t> al(static_cast<size_t>(a.width) * a.height);
        for (size_t i = 0; i < al.size(); ++i) al[i] = a.levels[0][layerBytes * layer + i * 4 + 3];
        planes.push_back(std::move(al)); planeSize.push_back({a.width, a.height});
        planeOf[key] = static_cast<uint32_t>(planes.size() - 1);
        return static_cast<int32_t>(planes.size() - 1);
    };
    struct GeoOut { int32_t plane; const MaterialRow* row; uint32_t tris; };
    std::vector<std::pair<uint32_t, std::vector<GeoOut>>> typesOut;
    uint32_t noPlane = 0, cutoutGeos = 0; uint64_t triTotal = 0;
    for (uint32_t first : used) {
        const auto nx = std::upper_bound(bases.begin(), bases.end(), first);
        const uint32_t end = nx == bases.end() ? static_cast<uint32_t>(s.propRows.size()) : *nx;
        std::vector<GeoOut> geos;
        for (uint32_t r = first; r < end; ++r) {
            const MaterialRow& row = s.propRows[r];
            const auto after = std::upper_bound(firsts.begin(), firsts.end(), row.firstIndex);
            const uint32_t stop = after == firsts.end() ? static_cast<uint32_t>(s.uvIndices.size()) : *after;
            const int32_t plane = planeFor(row);
            if (row.flags & kMatCutout) { ++cutoutGeos; if (plane < 0 && row.albedoLayer >= 0) ++noPlane; }
            geos.push_back({plane, &row, (stop - row.firstIndex) / 3});
            triTotal += (stop - row.firstIndex) / 3;
        }
        typesOut.push_back({first, std::move(geos)});
    }
    w32(static_cast<uint32_t>(planes.size()));
    for (size_t i = 0; i < planes.size(); ++i) { w32(planeSize[i].first); w32(planeSize[i].second); std::fwrite(planes[i].data(), 1, planes[i].size(), f); }
    w32(static_cast<uint32_t>(typesOut.size()));
    for (auto& [first, geos] : typesOut) {
        w32(first); w32(static_cast<uint32_t>(geos.size()));
        for (const GeoOut& g : geos) {
            w32(static_cast<uint32_t>(g.plane)); w32(g.row->flags); wf(g.row->alphaCut); wf(g.row->uvScaleX); wf(g.row->uvScaleY);
            for (int i = 0; i < 3; ++i) wf(g.row->canopy[i]);
            w32(g.tris);
            for (uint32_t t = 0; t < g.tris; ++t)
                for (int j = 0; j < 3; ++j) {
                    const uint32_t v = s.uvIndices[g.row->firstIndex + 3 * t + j];
                    const uint8_t* p = static_cast<const uint8_t*>(vbo) + static_cast<size_t>(v) * s.propStride;
                    std::fwrite(p, 4, 3, f);        // position
                    std::fwrite(p + 24, 4, 2, f);   // uv
                }
        }
    }
    uint32_t n = 0;
    for (const auto& inst : s.staticInst) if (inst.mask & kMaskTree) ++n;
    w32(n);
    for (const auto& inst : s.staticInst) {
        if (!(inst.mask & kMaskTree)) continue;
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) wf(inst.transform.matrix[r][c]);
        w32(inst.instanceShaderBindingTableRecordOffset - kPropRowBase);
    }
    std::fclose(f);
    MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree scene dumped: {} instances, {} types, {} triangles, {} alpha planes, {} cutout geometries ({} without a plane), sway={:.3f} tet={} to {}",
              n, typesOut.size(), triTotal, planes.size(), cutoutGeos, noPlane, sway, s.tetSlotOfType.size(), path.string());
    return true;
}

void bakeTerrainSun(const Mc2TerrainTier1Feed& feed, VkBuffer heights, VkBuffer fineHeights) {
    if (mc2::gate::get<"MC2_TREE_SCENE_DUMP">() && State::exists()) {
        static bool done = false;
        State& ds = State::instance();
        float dsun[4]{};
        if (!done && ds.tlas && ds.tlasProps && readMoverShadowSun(dsun)) done = dumpTreeScene(ds, feed, dsun);
    }
    if (mc2::gate::get<"MC2_TREE_SHARE_BAKE">() && State::exists() && !State::instance().sunBake.aborted)
        if (VulkanContext* c0 = rayContext()) c0->waitGraphicsIdle();   // TOOL BAKE: no frame of ours in flight when a bake submit goes in
    bakeTerrainSunOnce(feed, heights, fineHeights);
    if (!mc2::gate::get<"MC2_TREE_SHARE_BAKE">() || !State::exists()) return;
    VulkanContext* ctx = rayContext();
    auto& bake = State::instance().sunBake;
    const auto t0 = std::chrono::steady_clock::now();
    while (ctx && !bake.aborted && bake.asyncValue != 0 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < 40.0) {
        ctx->waitAsyncCompute(bake.asyncValue, 2000000000ull);
        const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bake.asyncT0).count();
        if (wall > 50.0) {
            bake.aborted = true;
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "tree bake STOPPED: a whole submit took {:.1f} ms wall (over the 50 ms hard limit; {} groups, stage {}, submit {}); no more bake submits", wall, bake.asyncG, bake.asyncStage, bake.subs);
        }
        bakeTerrainSunOnce(feed, heights, fineHeights);
    }
}

bool sunMoversReady() {
    if (!State::exists()) return false;
    const State& s = State::instance();
    return s.moverTlas && !s.moverTlasDirty && s.moverTlasFrame == mc2vk::getOrCreateEngineVulkanContext().frameContext().frame;
}

void setConsumer(Consumer consumer, bool registered) {
    if (!consumers().set(consumer, registered)) return;
    invalidateProps();
    if (State::exists()) {
        // invalidateProps retains terrain BLASes, but may have retired their
        // only TLAS. Resample even an unchanged surface when demand returns.
        State& s = State::instance();
        s.terrainKeyLive = s.terrainKeyFailed = kNone;
    }
}

void noteTerrain(const TerrainSource& t) {
    if (!demanded()) return;
    if ((consumers().consumers & static_cast<uint32_t>(Consumer::SelfTest)) == 0) return;
    VulkanContext* ctx = rayContext();
    if (!ctx || !terrainUsable(t)) return;
    const uint64_t key = terrainKey(t);
    State& s = State::instance();
    if (key == s.terrainKeyLive || key == s.terrainKeyFailed) return;
    const auto t0 = std::chrono::steady_clock::now();

    const uint32_t per = terrainTilesPerSide(t);
    std::vector<float> pos, chunkPos;
    std::vector<uint32_t> idx, chunkIdx;
    struct Range {
        uint32_t firstVertex, vertexCount, firstIndex, indexCount;
    };
    std::vector<Range> ranges;
    for (uint32_t cy = 0; cy < per; ++cy)
        for (uint32_t cx = 0; cx < per; ++cx) {
            buildTerrainTile(t, cx, cy, chunkPos, chunkIdx);   // record ordinal == terrainTileId(t, cx, cy)
            ranges.push_back({static_cast<uint32_t>(pos.size() / 3), static_cast<uint32_t>(chunkPos.size() / 3), static_cast<uint32_t>(idx.size()),
                              static_cast<uint32_t>(chunkIdx.size())});
            pos.insert(pos.end(), chunkPos.begin(), chunkPos.end());
            idx.insert(idx.end(), chunkIdx.begin(), chunkIdx.end());
        }
    OwnedBuffer vb, ib;
    std::vector<AccelStructure> built;
    BuildStats st;
    bool ok = !pos.empty() && vb.createFilled(ctx->allocator(), ctx->device(), pos.data(), pos.size() * sizeof(float), kBuildInput, "rt_scene.terrain_vb") &&
              ib.createFilled(ctx->allocator(), ctx->device(), idx.data(), idx.size() * sizeof(uint32_t), kBuildInput, "rt_scene.terrain_ib");
    if (ok) {
        std::vector<std::vector<TriangleGeometry>> geos;
        for (const Range& r : ranges) {
            TriangleGeometry g;
            g.vertices = vb.deviceAddress() + static_cast<uint64_t>(r.firstVertex) * 12;
            g.vertexCount = r.vertexCount;
            g.indices = ib.deviceAddress() + static_cast<uint64_t>(r.firstIndex) * 4;
            g.triangleCount = r.indexCount / 3;
            geos.push_back(g.triangleCount ? std::vector<TriangleGeometry>{g} : std::vector<TriangleGeometry>{});
        }
        ok = buildStatic(*ctx, s, geos, "rt_scene.terrain", built, st);
    }
    if (vb) ctx->retire(std::move(vb));
    if (ib) ctx->retire(std::move(ib));
    uint32_t count = 0, props = 0, dropped = 0;
    std::optional<AccelStructure> tlas;
    if (ok) tlas = buildTlas(*ctx, s, built, {}, s.propRows, s.typeRowBase, s.uvIndices, count, props, dropped, s.tet, s.tetSlotOfType);
    if (!tlas) {
        retireEach(*ctx, built);
        s.terrainKeyFailed = key;
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "FAIL terrain build tiles={} key=0x{:x} stage={} why={}; keeping the last snapshot", ranges.size(), key, g_failStage, g_failWhy);
        return;
    }
    // Publish: the old TLAS retires before the BLASes it referenced.
    waitAsyncShare(*ctx, s.sunBake);
    if (s.tlas) ctx->retire(std::move(s.tlas));
    s.tlas = std::move(*tlas);
    s.sunBake.published = std::chrono::steady_clock::now();
    if (s.moverTlas) ctx->retire(std::move(s.moverTlas));   // it references the replaced BLASes; the next mover frame rebuilds it
    s.staticInst = std::move(s.pendingInst);
    s.treesPresent = std::any_of(s.staticInst.begin(), s.staticInst.end(), [](const auto& inst) { return (inst.mask & kMaskTree) != 0; });
    s.treeTopDirty = true;
    s.moverTlasDirty = true;
    publishMaterials(*ctx, s);
    if (treeControl()) publishTreeControl(*ctx, s);
    retireEach(*ctx, s.terrainBlas);
    s.terrainBlas = std::move(built);
    s.terrainKeyLive = key;
    s.terrainKeyFailed = kNone;
    s.tlasInstances = count;
    s.tlasProps = props;
    s.dropped = dropped;
    s.terrainProbe.clear();
    if (mc2::gate::get<"MC2_VK_RT_SELFTEST">()) {
        TerrainGrid& g = s.terrainGrid;
        g.side = static_cast<int32_t>(terrainGridSide(t));
        g.step = terrainUsesFine(t) ? 32.0f : 128.0f;
        g.halfMap = t.halfMap;
        g.h.resize(static_cast<size_t>(g.side) * static_cast<size_t>(g.side));
        for (int32_t gy = 0; gy < g.side; ++gy)
            for (int32_t gx = 0; gx < g.side; ++gx) g.h[static_cast<size_t>(gx) + static_cast<size_t>(gy) * static_cast<size_t>(g.side)] = terrainGridHeight(t, gx, gy);
    }
    const int32_t side = static_cast<int32_t>(terrainGridSide(t));
    const uint32_t tileCells = terrainTileCells(t);
    for (const auto& [fx, fy] : {std::pair{1, 1}, std::pair{1, 3}, std::pair{3, 1}, std::pair{3, 3}}) {
        const int32_t gx = side * fx / 4, gy = side * fy / 4;
        ProbePoint p{terrainGridX(t, gx), terrainGridY(t, gy), terrainGridHeight(t, gx, gy)};
        p.mx = 0.5f * (terrainGridX(t, gx) + terrainGridX(t, gx + 1));
        p.my = 0.5f * (terrainGridY(t, gy) + terrainGridY(t, gy + 1));
        p.tile = terrainTileId(t, std::clamp<uint32_t>(static_cast<uint32_t>(gx) / tileCells, 0u, per - 1), std::clamp<uint32_t>(static_cast<uint32_t>(gy) / tileCells, 0u, per - 1));
        s.terrainProbe.push_back(p);
    }
    s.probed = false;
    s.matProbed = false;
    s.matProbeWait = 0;
    logPublish(s, terrainUsesFine(t) ? "terrain_fine" : "terrain_coarse", st, msSince(t0));
    probe(*ctx, s);
    probeMaterials(*ctx, s);
}

static void updatePropsNow(uint64_t propVbo) {
    if (!demanded()) return;
    VulkanContext* ctx = rayContext();
    if (!ctx || propVbo == 0) return;
    State& s = State::instance();
    if (propVbo != s.propVbo) {   // a new map's VBO: every prop BLAS was built from the old one
        invalidateProps();
        s.propVbo = propVbo;
    }
    const uint64_t gen = rtPropGeneration();
    if ((gen == s.propGen || gen == s.propGenFailed) && s.liveTypesWanted.empty()) {
        if (!s.frameCmd) probeMaterials(*ctx, s);   // frame builds must be submitted before a blocking diagnostic trace
        return;
    }
    // After a refusal, a registry change alone does not rebuild every BLAS (a hitch per change): wait for the room the refused build needed.
    if (s.propNeedFailed != 0 && mc2vk::infra::headroom() < s.propNeedFailed) {
        s.propGenFailed = gen;
        return;
    }
    Mc2ShadowGeomFeed feed{};
    const void* vboCpu = nullptr;
    const void* iboCpu = nullptr;
    uint64_t vboBytes = 0, iboBytes = 0;
    if (!mc2_shadow_island_get_geometry_feed(&feed) || feed.vertexStride == 0 || !mc2_static_prop_geometry_cpu(&vboCpu, &vboBytes, &iboCpu, &iboBytes) ||
        iboCpu == nullptr || iboBytes != feed.iboBytes || vboBytes != feed.vboBytes)
        return;   // geometry not finalized yet: retried next frame
    const auto t0 = std::chrono::steady_clock::now();

    std::vector<GpuStaticPropInstance> inst;
    std::vector<int32_t> leafRecipe;
    { mc2_hitch2::Scope hs("rt.collect"); GpuStaticPropRegistry::getRtPropInstances(inst, leafRecipe); }   // per-leaf recipe: every node of a multi-node prop, not only node 0
    if (treeFelled()) {   // debug fell: drop the tree leaves of the area (keep inst and leafRecipe aligned)
        const float fx = static_cast<float>(mc2::gate::get<"MC2_TREE_FELL_X">()), fy = static_cast<float>(mc2::gate::get<"MC2_TREE_FELL_Y">()), fr = static_cast<float>(mc2::gate::get<"MC2_TREE_FELL_R">());
        size_t w = 0, gone = 0;
        for (size_t i = 0; i < inst.size(); ++i) {
            float canopy[3];
            const float dx = inst[i].modelMatrix[3] - fx, dy = inst[i].modelMatrix[11] - fy;   // shape space: x right, y up, z = world y
            if (mc2PeekStaticPropTreeCanopy(inst[i].typeID, canopy) && dx * dx + dy * dy <= fr * fr) { ++gone; continue; }
            inst[w] = inst[i]; leafRecipe[w] = leafRecipe[i]; ++w;
        }
        inst.resize(w); leafRecipe.resize(w);
        { static bool shown2 = false; if (!shown2) { shown2 = true; float best[4] = {1e9f,1e9f,1e9f,1e9f};
            for (const auto& g : inst) { float c[3]; if (!mc2PeekStaticPropTreeCanopy(g.typeID, c)) continue; const float x = g.modelMatrix[3], z = g.modelMatrix[11];
                const float d[4] = {std::hypot(x - fx, z + fy), std::hypot(x - fx, z - fy), std::hypot(x + fx, z + fy), std::hypot(x + fx, z - fy)}; for (int k = 0; k < 4; ++k) best[k] = std::min(best[k], d[k]); }
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "debug fell: nearest tree for (x,-y) {:.0f} (x,y) {:.0f} (-x,-y) {:.0f} (-x,y) {:.0f}", best[0], best[1], best[2], best[3]); } }
        { static bool shown = false; if (!shown) { shown = true; float lo[6] = {1e9f,1e9f,1e9f,1e9f,1e9f,1e9f}, hi[6] = {-1e9f,-1e9f,-1e9f,-1e9f,-1e9f,-1e9f}; const int el[6] = {3, 7, 11, 12, 13, 14};
            for (const auto& g : inst) { float c[3]; if (!mc2PeekStaticPropTreeCanopy(g.typeID, c)) continue; for (int k = 0; k < 6; ++k) { lo[k] = std::min(lo[k], g.modelMatrix[el[k]]); hi[k] = std::max(hi[k], g.modelMatrix[el[k]]); } }
            MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "debug fell: tree matrix ranges [3] {:.0f}..{:.0f} [7] {:.0f}..{:.0f} [11] {:.0f}..{:.0f} [12] {:.0f}..{:.0f} [13] {:.0f}..{:.0f} [14] {:.0f}..{:.0f}", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], lo[3], hi[3], lo[4], hi[4], lo[5], hi[5]); } }
        MC2_EVENT(Vk, "RT_TERRAIN_SUN", 1, "debug fell: {} tree leaves removed within {} wu of ({}, {})", gone, fr, fx, fy);
    }
    std::vector<GpuStaticPropInstance> warm;   // tree LODs a camera move may switch to: their BLASes are built now, so the switch republishes only the TLAS
    if (!s.warmSkip && !s.warmDone) GpuStaticPropRegistry::getRtPropWarmInstances(warm);   // once per map: every later LOD switch would copy them all again
    std::vector<uint32_t> ids(inst.size(), 0);
    for (size_t i = 0; i < inst.size(); ++i) {
        const int32_t recipe = leafRecipe[i];
        ids[i] = recipe >= 0 ? RenderWorld::objectIdRawForStaticPropRecipe(recipe) : kTerrainObjectId;   // 0 = no recipe: dropped by buildRecords
    }

    // The types that still need a BLAS: one combined rebased IBO, one BLAS per type with one geometry per non-empty packet over the shared VBO.
    if (s.propBlas.size() < feed.typeCount) {
        s.propBlas.resize(feed.typeCount);
        s.propTried.resize(feed.typeCount, 0);
        s.swayPadding.resize(feed.typeCount, 0.0f);
    }
    const uint32_t vertexCount = static_cast<uint32_t>(feed.vboBytes / feed.vertexStride);
    const std::span<const uint32_t> ibo(static_cast<const uint32_t*>(iboCpu), static_cast<size_t>(iboBytes / 4));
    std::vector<uint32_t> types, indices, firstIndex;
    std::vector<float> swayPadding(feed.typeCount);
    for (const auto* list : {&inst, &warm}) for (const GpuStaticPropInstance& g : *list) {
        if (g.typeID >= feed.typeCount || (g.flags & 6u) != 4u) continue;
        float canopy[3];
        if (!mc2PeekStaticPropTreeCanopy(g.typeID, canopy)) continue;
        // Rows of the inverse linear transform are cross products of the other two columns / det.
        // Expand in local coordinates by the worst of the three inverse rows applied to the sway bounds.
        float m[12];
        propTransform(g.modelMatrix, m);
        float cof[3][3];
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3, k = (i + 2) % 3;
            cof[i][0] = m[4 + j] * m[8 + k] - m[8 + j] * m[4 + k];
            cof[i][1] = m[8 + j] * m[k] - m[j] * m[8 + k];
            cof[i][2] = m[j] * m[4 + k] - m[4 + j] * m[k];
        }
        const float det = std::abs(m[0] * cof[0][0] + m[4] * cof[0][1] + m[8] * cof[0][2]);
        if (det <= 0.0f) continue;
        for (const auto& row : cof)
            swayPadding[g.typeID] = std::max(swayPadding[g.typeID], (1.5f * std::abs(row[0]) + 0.9f * std::abs(row[1])) / det);
    }
    bool warmAdded = false;   // the warm list put a type into this build: only then can dropping it make the build smaller
    for (const auto* list : {&inst, &warm}) for (const GpuStaticPropInstance& g : *list) {
        const uint32_t ty = g.typeID;
        if (ty >= feed.typeCount || (s.propTried[ty] && swayPadding[ty] <= s.swayPadding[ty]) ||
            std::find(types.begin(), types.end(), ty) != types.end()) continue;
        types.push_back(ty);
        warmAdded |= list == &warm;   // the scene's own instances come first: a type pushed from the warm list is one only the warm list asked for
    }
    for (uint32_t ty : s.liveTypesWanted)
        if (ty < feed.typeCount && !s.propTried[ty] && std::find(types.begin(), types.end(), ty) == types.end()) types.push_back(ty);
    bool sameInstances = ids == s.objectIds && inst.size() == s.instances.size();
    for (size_t i = 0; sameInstances && i < inst.size(); ++i)
        sameInstances = ((inst[i].flags ^ s.instances[i].flags) & (2u | 4u)) == 0 && samePlacement({inst[i].typeID, ids[i], inst[i].modelMatrix},
                                     {s.instances[i].typeID, s.objectIds[i], s.instances[i].modelMatrix});
    if (!updateNeeded(s.propGen != kNone, !types.empty() || !sameInstances)) {
        s.liveTypesWanted.clear();   // every wanted type was already tried or lies outside the feed
        s.propGen = gen;   // registry light/fog writes are irrelevant to RT
        s.propGenFailed = kNone;
        if (!s.frameCmd) probeMaterials(*ctx, s);
        return;
    }
    // Materials: the colour-prop island's packet routing (layer per packet, alpha class per type, uv crop). A new type waits a bounded number of calls
    // for it, then builds untextured (every geometry opaque).
    mc2_hitch2::Scope hsRows("rt.rows");
    Mc2ColorPropMaterialFeed mf{};
    const bool haveMat = mc2_color_prop_island_get_material_feed(&mf) && mf.packetAlbedoLayer && mf.typeAlphaClass && mf.packetCount > 0;
    if (!haveMat && !types.empty() && s.matWait < kMatWaitCalls) {
        ++s.matWait;
        return;
    }
    const std::vector<uint32_t> liveWanted = s.liveTypesWanted;   // a retry without the warm types asks for them again
    s.liveTypesWanted.clear();   // in this build; a refusal leaves them raster-cast (liveAsked) until the next map load
    auto packetMaterial = [&](uint32_t ty, uint32_t pk) {
        PacketMaterial m;
        m.alphaTest = mc2_static_prop_packet_alpha_test(pk);
        if (!haveMat || pk >= mf.packetCount || ty >= mf.typeCount) return m;
        (mf.typeAlphaClass[ty] == 1 ? m.layerOn : m.layerOff) = mf.packetAlbedoLayer[pk];
        if (mf.packetUvScaleX && mf.packetUvScaleY) {
            m.uvX = mf.packetUvScaleX[pk];
            m.uvY = mf.packetUvScaleY[pk];
        }
        if (mf.packetMaterialIds) m.materialId = mf.packetMaterialIds[pk];
        return m;
    };
    struct Geo {
        uint32_t firstIndex, triangles;
        bool opaque;
    };
    std::vector<MaterialRow> newRows;
    std::vector<uint32_t> newRowBase;
    if (!types.empty()) {
        newRows = s.propRows;
        newRowBase = s.typeRowBase;
        newRowBase.resize(feed.typeCount, kNoRow);
    }
    auto& rows = types.empty() ? s.propRows : newRows;
    auto& rowBase = types.empty() ? s.typeRowBase : newRowBase;
    const uint32_t uvBase = static_cast<uint32_t>(s.uvIndices.size());
    std::vector<std::vector<Geo>> perType(types.size());
    std::vector<std::array<std::vector<Target>, 2>> targets(types.size());
    std::vector<Target> allTris;
    const bool selftest = mc2::gate::get<"MC2_VK_RT_SELFTEST">();
    auto position = [&](uint32_t v, float* o) { std::memcpy(o, static_cast<const uint8_t*>(vboCpu) + static_cast<size_t>(v) * feed.vertexStride, 12); };
    // The packet's alpha plane (CPU copy of the array the sun ray samples at mip 0), or null when it cannot be proved the same texels: Potato drops the top
    // mip from the GPU copy, and a compressed or malformed array is not read here.
    std::map<std::tuple<uint32_t, uint32_t, int32_t>, AlphaCoverage> alphaCache;   // references stay valid across inserts
    std::set<std::tuple<uint32_t, uint32_t, int32_t>> alphaTried;
    std::vector<uint32_t> droppedIdx;
    uint64_t triOpaque = 0, triMixed = 0, triDropped = 0;
    auto alphaFor = [&](const MaterialRow& r) -> const AlphaCoverage* {
        if (r.albedoLayer < 0 || mc2::options::current().baseQuality == 0) return nullptr;
        const uint32_t group = (r.flags & kMatAlphaOn) ? 1u : 0u, bucket = mc2::prop_buckets::bucketOf(r.albedoLayer);
        const int32_t layer = mc2::prop_buckets::layerOf(r.albedoLayer);
        const auto key = std::make_tuple(group, bucket, layer);
        AlphaCoverage& cov = alphaCache[key];
        if (auto [pos, fresh] = alphaTried.insert(key); fresh) {
            const auto& arrays = GpuStaticPropBatcher::instance().albedoArrays(group);
            if (bucket < arrays.size()) {
                const mc2tex::TextureArrayCpu& a = arrays[bucket];
                const size_t layerBytes = static_cast<size_t>(a.width) * a.height * 4u;
                if (a.vkFormat == mc2tex::kVkFormatRgba8Unorm && !a.levels.empty() && layer < static_cast<int32_t>(a.layers) &&
                    a.levels[0].size() >= layerBytes * a.layers)
                    cov = AlphaCoverage(std::span<const uint8_t>(a.levels[0].data() + layerBytes * static_cast<size_t>(layer), layerBytes), a.width, a.height, r.alphaCut);
            }
        }
        return cov.valid() ? &cov : nullptr;
    };
    for (size_t k = 0; k < types.size(); ++k) {
        const uint32_t ty = types[k];
        float canopy[3]{};
        if (swayPadding[ty] > 0.0f) mc2PeekStaticPropTreeCanopy(ty, canopy);
        rowBase[ty] = static_cast<uint32_t>(rows.size());
        allTris.clear();
        const uint32_t first = feed.typeFirstPacket[ty], count = feed.typePacketCount[ty];
        for (uint32_t p = first; p < first + count && p < feed.packetCount; ++p) {
            const uint32_t at = static_cast<uint32_t>(indices.size());
            const PacketRange pr{feed.packets[p].firstIndex, feed.packets[p].indexCount, feed.packets[p].baseVertex};
            const uint32_t tris = appendRebasedIndices(ibo, std::span<const PacketRange>(&pr, 1), vertexCount, indices);
            if (tris == 0) continue;
            const MaterialRow row = propMaterialRow(packetMaterial(ty, p), uvBase + at, p);
            const bool cutout = (row.flags & kMatCutout) != 0;
            // Software opacity micromap: opaque triangles first (an OPAQUE geometry), then the mixed ones (NON-OPAQUE); transparent ones leave the BLAS.
            uint32_t opaqueTris = 0, mixedTris = tris;
            if (cutout) {
                // Off: the classes are proved for the nearest mip-0 read, but the sun ray now filters over the receiver footprint (mips, linear), where a triangle that is
                // all-pass or all-fail at mip 0 still lets a partial light through near a wire. Every cutout triangle stays NON-OPAQUE until the classes are
                // proved against the filtered test.
                constexpr bool kClassifyCutouts = false;
                const AlphaCoverage* alpha = kClassifyCutouts ? alphaFor(row) : nullptr;
                if (alpha) {
                    std::vector<uint32_t> opaqueIdx, mixedIdx;
                    for (uint32_t tri = 0; tri < tris; ++tri) {
                        float uv[6];
                        for (int j = 0; j < 3; ++j) std::memcpy(&uv[2 * j], static_cast<const uint8_t*>(vboCpu) + static_cast<size_t>(indices[at + 3 * tri + j]) * feed.vertexStride + 24, 8);
                        const CutoutClass c = classifyCutoutTriangle(*alpha, uv, row.uvScaleX, row.uvScaleY);
                        auto& dst = c == CutoutClass::Opaque ? opaqueIdx : c == CutoutClass::Mixed ? mixedIdx : droppedIdx;
                        dst.insert(dst.end(), indices.begin() + at + 3 * tri, indices.begin() + at + 3 * tri + 3);
                    }
                    indices.resize(at);
                    indices.insert(indices.end(), opaqueIdx.begin(), opaqueIdx.end());
                    indices.insert(indices.end(), mixedIdx.begin(), mixedIdx.end());
                    opaqueTris = static_cast<uint32_t>(opaqueIdx.size() / 3);
                    mixedTris = static_cast<uint32_t>(mixedIdx.size() / 3);
                    triOpaque += opaqueTris;
                    triMixed += mixedTris;
                    triDropped += static_cast<uint32_t>(droppedIdx.size() / 3);
                    droppedIdx.clear();
                } else {
                    triMixed += tris;
                }
            }
            // One geometry (and one material row, in geometry order) per non-empty part.
            const uint32_t partFirst[2] = {at, at + 3 * opaqueTris}, partTris[2] = {opaqueTris, mixedTris};
            for (uint32_t part = 0; part < 2; ++part) {
                if (partTris[part] == 0) continue;
                const bool opaquePart = !cutout || part == 0;
                MaterialRow partRow = row;
                std::copy_n(canopy, 3, partRow.canopy);
                partRow.firstIndex = uvBase + partFirst[part];
                if (opaquePart) partRow.flags &= ~kMatCutout;
                perType[k].push_back({partFirst[part], partTris[part], opaquePart});
                // MC2_VK_RT_SELFTEST targets: every triangle of the type, narrowed to candidates after the packet loop.
                for (uint32_t tri = 0; selftest && canopy[1] <= 0.0f && tri < partTris[part]; ++tri) {
                    float v[9];
                    for (int j = 0; j < 3; ++j) position(indices[partFirst[part] + 3 * tri + j], &v[3 * j]);
                    const float e1[3] = {v[3] - v[0], v[4] - v[1], v[5] - v[2]}, e2[3] = {v[6] - v[0], v[7] - v[1], v[8] - v[2]};
                    const float cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2], cz = e1[0] * e2[1] - e1[1] * e2[0];
                    const float area = 0.5f * std::sqrt(cx * cx + cy * cy + cz * cz);
                    if (area > 0.0f) {
                        Target tg;
                        std::memcpy(tg.v, v, sizeof(v));
                        tg.row = static_cast<uint32_t>(rows.size());
                        tg.prim = tri;
                        tg.area = area;
                        tg.cutout = !opaquePart;
                        tg.valid = true;
                        allTris.push_back(tg);
                    }
                }
                rows.push_back(partRow);
            }
        }
        if (!allTris.empty()) {
            targets[k][0] = pickCandidates(allTris, false);
            targets[k][1] = pickCandidates(allTris, true);
        }
    }
    std::vector<uint32_t> newUv;
    if (!indices.empty()) {
        newUv = s.uvIndices;
        newUv.insert(newUv.end(), indices.begin(), indices.end());
    }
    const auto& uv = indices.empty() ? s.uvIndices : newUv;
    // Headroom before any BLAS: the rebased IBO, the grown uv index and AS storage plus scratch (estimated at 64 bytes per triangle).
    const uint64_t need = indices.size() * 4ull + newUv.size() * 4ull + indices.size() / 3 * 64ull;
    auto refuse = [&](std::string_view why) {
        s.propNeedFailed = need;
        s.propGenFailed = gen;
        if (!s.propBackoffLogged) {
            s.propBackoffLogged = true;
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "prop build refused ({}) need={} headroom={} physical_budget={} types={}; retried only once the budget has room",
                      why, need, mc2vk::infra::headroom(), mc2vk::infra::physicalBudget(), types.size());
        }
    };
    // The speculative warm types are the first thing to give up under memory pressure: build only the types the scene draws, and keep the
    // warm ones off for the rest of this map (a refused build would otherwise leave the map without its props at all). True: the retry ran.
    auto retryWithoutWarm = [&]() {
        if (s.warmSkip || !warmAdded) return false;
        s.warmSkip = true;
        s.liveTypesWanted = liveWanted;
        updatePropsNow(propVbo);
        return true;
    };
    if (need > mc2vk::infra::headroom()) {
        hsRows.end();   // the retry opens its own spans: nested, this one would count the whole second build
        if (retryWithoutWarm()) return;
        refuse("headroom");
        return;
    }
    hsRows.end();
    mc2_hitch2::Scope hsBlas("rt.blas");
    OwnedBuffer ib;
    OwnedBuffer boundsBuffer;
    std::vector<VkAabbPositionsKHR> bounds;
    std::vector<std::vector<size_t>> boundsOffsets(types.size());
    std::vector<std::vector<TriangleGeometry>> restGeos;
    if (treeControl()) restGeos.resize(types.size());
    for (size_t i = 0; i < types.size(); ++i) {
        const float padding = swayPadding[types[i]];
        if (padding <= 0.0f) continue;
        for (const Geo& pg : perType[i]) {
            boundsOffsets[i].push_back(bounds.size());
            for (uint32_t t = 0; t < pg.triangles; ++t) {
                float v[3][3];
                for (uint32_t corner = 0; corner < 3; ++corner)
                    position(indices[pg.firstIndex + 3 * t + corner], v[corner]);
                const float pad = padding + 0.01f;
                bounds.push_back({std::min({v[0][0], v[1][0], v[2][0]}) - pad,
                                  std::min({v[0][1], v[1][1], v[2][1]}) - pad,
                                  std::min({v[0][2], v[1][2], v[2][2]}) - pad,
                                  std::max({v[0][0], v[1][0], v[2][0]}) + pad,
                                  std::max({v[0][1], v[1][1], v[2][1]}) + pad,
                                  std::max({v[0][2], v[1][2], v[2][2]}) + pad});
            }
        }
    }
    std::vector<AccelStructure> built;
    BuildStats st;
    bool ok = true;
    if (!indices.empty()) {
        ok = ib.createFilled(ctx->allocator(), ctx->device(), indices.data(), indices.size() * sizeof(uint32_t), kBuildInput, "rt_scene.prop_ib");
        VkDeviceAddress boundsAddress = 0;
        if (ok && !bounds.empty()) {
            constexpr VkDeviceSize alignment = 8;
            static_assert(sizeof(VkAabbPositionsKHR) % alignment == 0);
            ok = boundsBuffer.createFilled(ctx->allocator(), ctx->device(), bounds.data(), bounds.size() * sizeof(bounds[0]),
                                           kBuildInput, "rt_scene.tree_bounds", alignment);
            if (ok) {
                boundsAddress = boundsBuffer.deviceAddress();
                ok = boundsAddress != 0 && boundsAddress % alignment == 0;
            }
        }
        if (ok) {
            std::vector<std::vector<TriangleGeometry>> geos(types.size());
            for (size_t i = 0; i < types.size(); ++i)
                for (const Geo& pg : perType[i]) {
                    TriangleGeometry g;
                    g.vertices = propVbo;
                    g.vertexStride = feed.vertexStride;
                    g.vertexCount = vertexCount;
                    g.indices = ib.deviceAddress() + static_cast<uint64_t>(pg.firstIndex) * 4;
                    g.triangleCount = pg.triangles;
                    g.opaque = pg.opaque;
                    if (!boundsOffsets[i].empty()) {
                        // Same rebased indices, primitive order and per-part opacity as the material rows.
                        if (!restGeos.empty()) restGeos[i].push_back(g);
                        g.proceduralBounds = true;
                        g.vertices = boundsAddress + boundsOffsets[i][geos[i].size()] * sizeof(VkAabbPositionsKHR);
                    }
                    geos[i].push_back(g);
                }
            ok = buildStatic(*ctx, s, geos, "rt_scene.prop", built, st, &s.propPool);
        }
    }
    std::vector<AccelStructure> restBuilt;
    if (ok && !restGeos.empty() && !bounds.empty()) {
        ZoneScopedN("RT.Tree.RestBLAS");
        BuildStats restStats;
        // buildStatic ends with the scratch reuse barrier. Failure leaves empty
        // entries in treeRest so no procedural address can enter the triangle TLAS.
        buildStatic(*ctx, s, restGeos, "rt_scene.tree_rest", restBuilt, restStats);
        TracyPlot("RT.Tree.RestBLAS.BuiltBytes", static_cast<int64_t>(restStats.builtBytes));
    }
    if (ib) ctx->retire(std::move(ib));
    if (boundsBuffer) ctx->retire(std::move(boundsBuffer));
    std::vector<std::pair<uint32_t, AccelStructure>> added;
    for (size_t i = 0; i < built.size(); ++i) added.emplace_back(types[i], std::move(built[i]));

    hsBlas.end();
    // The TLAS reads the new snapshot; on failure the previous instances / records stay published.
    std::swap(s.instances, inst);
    std::swap(s.objectIds, ids);
    uint32_t count = 0, props = 0, dropped = 0;
    std::optional<AccelStructure> tlas;
    TetPlan tetPlan;
    if (ok) tetPlan = planTetProxies(*ctx, s, s.instances);
    if (ok) {
        mc2_hitch2::Scope hs("rt.buildTlas");
        tlas = buildTlas(*ctx, s, s.terrainBlas, added, rows, rowBase, uv, count, props, dropped, tetPlan.staged ? *tetPlan.staged : s.tet, tetPlan.slotOfType);
    }
    if (!tlas) {
        tet::publishStaged(s.tet, tetPlan.staged, false, [&](TetProxies&& t) { retireTet(*ctx, std::move(t)); });   // the live proxies stay whole with the old TLAS
        std::swap(s.instances, inst);
        std::swap(s.objectIds, ids);
        retireEach(*ctx, restBuilt);
        for (auto& [ty, a] : added)
            if (a) ctx->retire(std::move(a));
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "FAIL prop build gen={} types={} instances={} stage={} why={}; {}", gen, types.size(), inst.size(), g_failStage, g_failWhy,
                  s.warmSkip || !warmAdded ? "keeping the last snapshot" : "retrying without the warm types");
        if (retryWithoutWarm()) return;   // an allocation the headroom estimate did not see (fragmentation, scratch) failed: the warm types go first
        refuse("build");
        return;
    }
    waitAsyncShare(*ctx, s.sunBake);
    if (s.tlas) ctx->retire(std::move(s.tlas));
    s.tlas = std::move(*tlas);
    tet::publishStaged(s.tet, tetPlan.staged, true, [&](TetProxies&& t) { retireTet(*ctx, std::move(t)); });
    s.tetSlotOfType = std::move(tetPlan.slotOfType);
    s.sunBake.published = std::chrono::steady_clock::now();
    s.cutoutTrisOpaque += triOpaque;
    s.cutoutTrisMixed += triMixed;
    s.cutoutTrisDropped += triDropped;
    // The retained mover TLAS has the old membership, BLAS addresses and terrain row offsets.
    if (s.moverTlas)
        ctx->retire(std::move(s.moverTlas));
    s.staticInst = std::move(s.pendingInst);
    s.treesPresent = std::any_of(s.staticInst.begin(), s.staticInst.end(), [](const auto& inst) { return (inst.mask & kMaskTree) != 0; });
    {   // TT-0: what the tree instances are in the static TLAS (0x10 alone = swaying canopy, procedural leaf AABBs; 0x1C/0x14 = rigid trunks that the 0x0C ray also sees)
        uint32_t byMask[256] = {};
        for (const auto& inst : s.staticInst) ++byMask[inst.mask];
        uint32_t treeInst = 0, treeOnly = 0, treeAndProp = 0;
        for (uint32_t m = 0; m < 256; ++m)
            if (m & kMaskTree) { treeInst += byMask[m]; (m == kMaskTree ? treeOnly : treeAndProp) += byMask[m]; }
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "tree census tlas_instances={} tree_instances={} mask_0x10_only={} tree_and_prop_mask={} procedural_aabbs={} procedural_types={}",
                  s.staticInst.size(), treeInst, treeOnly, treeAndProp, bounds.size(),
                  static_cast<size_t>(std::count_if(boundsOffsets.begin(), boundsOffsets.end(), [](const auto& v) { return !v.empty(); })));
        for (uint32_t m = 0; m < 256; ++m)
            if (byMask[m]) MC2_EVENT(Vk, "VK_RT_SCENE", 1, "tree census mask=0x{:02x} instances={}", m, byMask[m]);
    }
    s.treeTopDirty = true;
    s.moverTlasDirty = true;
    { mc2_hitch2::Scope hs("rt.publishMat"); publishMaterials(*ctx, s); }
    if (treeControl()) {
        if (s.treeTlas) ctx->retire(std::move(s.treeTlas));
        for (size_t i = 0; i < added.size(); ++i) {
            auto& [ty, blas] = added[i];
            if (s.propBlas[ty]) {
                auto old = s.treeRest.extract(s.propBlas[ty].address());
                if (old && old.mapped()) ctx->retire(std::move(old.mapped()));
            }
            if (blas && !restGeos[i].empty()) {
                auto& entry = s.treeRest[blas.address()];
                if (!restBuilt.empty()) entry = std::move(restBuilt[i]);
            }
        }
    }
    for (auto& [ty, a] : added) {
        if (s.propBlas[ty]) {
            s.sunCasterBounds.erase(s.propBlas[ty].address());
            ctx->retire(std::move(s.propBlas[ty]));
        }
        if (a) {
            constexpr float inf = std::numeric_limits<float>::infinity();
            std::array<float, 6> bounds{inf, inf, inf, -inf, -inf, -inf};
            const auto k = static_cast<size_t>(std::find(types.begin(), types.end(), ty) - types.begin());
            for (const auto& geo : perType[k]) {
                for (uint32_t i = 0; i < 3 * geo.triangles; ++i) {
                    float p[3];
                    position(indices[geo.firstIndex + i], p);
                    for (int axis = 0; axis < 3; ++axis) {
                        bounds[axis] = std::min(bounds[axis], p[axis]);
                        bounds[axis + 3] = std::max(bounds[axis + 3], p[axis]);
                    }
                }
            }
            s.sunCasterBounds.emplace(a.address(), bounds);
        }
        s.propBlas[ty] = std::move(a);
    }
    if (!types.empty() && !haveMat) ++s.propsWithoutMaterial;
    if (!types.empty()) {
        s.propRows = std::move(newRows);
        s.typeRowBase = std::move(newRowBase);
    }
    if (!indices.empty()) s.uvIndices = std::move(newUv);
    s.propStride = feed.vertexStride;
    if (s.typeTarget.size() < feed.typeCount) s.typeTarget.resize(feed.typeCount);
    for (size_t k = 0; k < types.size(); ++k) s.typeTarget[types[k]] = targets[k];
    for (uint32_t ty : types) {
        s.propTried[ty] = 1;
        s.swayPadding[ty] = swayPadding[ty];
    }
    s.treeTopDirty = true;
    s.propGen = gen;
    s.propGenFailed = kNone;
    s.propNeedFailed = 0;
    if (!warm.empty()) s.warmDone = true;
    s.tlasInstances = count;
    s.tlasProps = props;
    s.dropped = dropped;
    s.probed = s.matProbed = false;
    if (treeControl()) publishTreeControl(*ctx, s);
    logPublish(s, haveMat || types.empty() ? "props" : "props_untextured", st, msSince(t0));
    if (!s.frameCmd) {
        probe(*ctx, s);
        probeMaterials(*ctx, s);
    }
}

void updateProps(uint64_t propVbo) {
    ZoneScopedN("RT.Scene.UpdateProps");
    if (!demanded() || !propVbo) return;
    State& s = State::instance();
    if (!deferPropBuild(s.propGen != kNone, propVbo == s.propVbo)) updatePropsNow(propVbo);
    else if (const uint64_t gen = rtPropGeneration(); (gen != s.propGen && gen != s.propGenFailed) || !s.liveTypesWanted.empty())
        s.queuedVbo = propVbo;
    else probeMaterials(*rayContext(), s);
}

// Called by the scene flush even when the mech island draws nothing. The pool belongs to the frame slot; no one-shot wait or private queue.
void recordFrame() {
    if (!demanded() || !State::exists()) return;
    auto& ctx = *rayContext();
    State& s = State::instance();
    const uint64_t gen = rtPropGeneration();
    if (((gen != s.propGen && gen != s.propGenFailed) || !s.liveTypesWanted.empty()) && s.propVbo) s.queuedVbo = s.propVbo;
    if (!s.queuedVbo) return;
    const VkCommandBuffer cmd = ctx.acquireRecordCommandBuffer();
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    { mc2_hitch2::Scope hs("rt.begin"); if (!cmd || vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return; }
    s.frameCmd = cmd;
    s.frameWork = false;
    recordBarrier(ctx, cmd, frameRebuildBarrier());
    { mc2_hitch2::Scope hs("rt.updatePropsNow"); updatePropsNow(s.queuedVbo); }
    s.queuedVbo = 0;
    s.frameCmd = VK_NULL_HANDLE;
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) { invalidateProps(); return; }
    if (!s.frameWork) return;   // raster-only registry writes need no submit
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    { mc2_hitch2::Scope hs("rt.submit"); if (ctx.submit(si, VK_NULL_HANDLE) != VK_SUCCESS) { invalidateProps(); return; } }
    { mc2_hitch2::Scope hs("rt.probe"); probe(ctx, s); }
    { mc2_hitch2::Scope hs("rt.probeMaterials"); probeMaterials(ctx, s); }
}

void invalidateProps() {
    if (!State::exists()) return;
    VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    State& s = State::instance();
    // The TLAS references the prop BLASes: it retires first. Terrain BLASes stay; the next updateProps (or noteTerrain) republishes a TLAS.
    s.queuedVbo = 0;
    waitAsyncShare(ctx, s.sunBake);
    s.sunBake.asyncValue = 0;
    if (s.sunBake.visibility) ctx.retire(std::move(s.sunBake.visibility));
    s.sunBake.next = s.sunBake.batch = 0;
    s.sunBake.unavailable = false;
    if (s.tlas) ctx.retire(std::move(s.tlas));
    dropAllMovers(ctx, s);   // the mover TLAS references the prop BLASes too; the mech geometry goes away with the map
    mc2::movers::hiddenKeys().clear();
    mc2::movers::movedOffscreenKeys().clear();
    s.staticInst.clear();
    s.pendingInst.clear();
    s.sunCasterBounds.clear();
    s.treeTopDirty = true;
    if (s.treeTlas) ctx.retire(std::move(s.treeTlas));
    for (auto& [source, rest] : s.treeRest)
        if (rest) ctx.retire(std::move(rest));
    s.treeRest.clear();
    retireEach(ctx, s.propBlas);
    retireTet(ctx, std::move(s.tet));
    s.tet = {};
    s.tetSlotOfType.clear();
    s.propPool.retireAll(ctx);   // every structure above holds its own reference to a pool buffer, so a pool outlives the GPU's use of its last structure
    s.propTried.clear();
    s.liveTypesWanted.clear();
    s.liveAsked.clear();
    s.swayPadding.clear();
    s.instances.clear();
    s.objectIds.clear();
    s.propVbo = 0;
    s.propGen = s.propGenFailed = kNone;
    s.propNeedFailed = 0;
    s.propBackoffLogged = false;
    s.warmSkip = s.warmDone = false;
    s.tlasInstances = s.tlasProps = s.dropped = 0;
    s.probed = false;
    // The material table references the prop rows: it goes with the TLAS.
    retirePending(ctx, s);
    if (s.materials) ctx.retire(std::move(s.materials));
    if (s.uvIndex) ctx.retire(std::move(s.uvIndex));
    s.materialBytes = 0;
    s.propRows.clear();
    s.cutoutTrisOpaque = s.cutoutTrisDropped = s.cutoutTrisMixed = 0;
    s.typeRowBase.clear();
    s.uvIndices.clear();
    s.typeTarget.clear();
    s.propStride = 0;
    s.sunParams.clear();
    s.liveProps.clear();
    s.matWait = s.matProbeWait = 0;
    s.matProbed = false;
}

void recordMovers(VkCommandBuffer_T* cb, uint32_t slot, std::span<const MoverGeometry> geos,
                  std::optional<std::span<const LiveProp>> placements) {
    if (!demanded()) return;
    if ((consumers().consumers & (static_cast<uint32_t>(Consumer::SelfTest) | static_cast<uint32_t>(Consumer::SunShadows))) == 0) return;
    VulkanContext* ctx = rayContext();
    if (!ctx || cb == nullptr) return;
    if (geos.empty() && (!placements || placements->empty()) && !State::exists()) return;
    State& s = State::instance();
    ZoneScopedN("RT.Scene.RecordMovers");
    const VulkanContext::FrameContext fc = ctx->frameContext();
    const uint64_t frame = fc.frame;
    if (placements || s.livePropsFrame != frame) {
        s.liveProps.clear();
        if (placements) s.liveProps.assign(placements->begin(), placements->end());
        s.livePropsFrame = frame;
    }
    const std::span<const LiveProp> props = s.liveProps;
    if (geos.empty() && s.movers.empty() && props.empty()) {
        s.liveHash = 0;
        if (s.moverTlas) ctx->retire(std::move(s.moverTlas));   // it may reference movers that left; the static snapshot serves the sun ray alone
        s.moverLive = s.moverLiveProps = 0;
        return;
    }
    VkCommandBuffer cmd = cb;

    // The self-test reads the TLAS published by an earlier frame, before this frame records its replacement.
    probeMovers(*ctx, s, frame);
    // The shadow island publishes placements. The mech island reuses them if a static publish forces a rebuild.
    if (!placements && s.moverTlas && !s.moverTlasDirty && s.moverTlasFrame == frame) return;

    // A mover the home team cannot see (no body drawn) leaves the TLAS now: off-screen movers keep their last pose, hidden ones must not.
    if (!mc2::movers::hiddenKeys().empty())
        for (size_t i = s.movers.size(); i-- > 0;)
            if (mc2::movers::hiddenKeys().contains(s.movers[i].key)) dropMover(*ctx, s, i, "hidden");
    // An undrawn mover that has walked away from the pose the TLAS holds would cast a shadow where it no longer stands: it leaves until drawn again.
    // The flag is published a frame behind the draw, so a mover with geometry this frame already holds its current pose and stays: dropping it
    // would only get it re-inserted below with a fresh BLAS every frame.
    if (!mc2::movers::movedOffscreenKeys().empty()) {
        std::vector<uint32_t> drawnNow;
        drawnNow.reserve(geos.size());
        for (const MoverGeometry& g : geos) drawnNow.push_back(g.key);
        std::sort(drawnNow.begin(), drawnNow.end());
        for (size_t i = s.movers.size(); i-- > 0;)
            if (mc2::movers::movedOffscreenKeys().contains(s.movers[i].key) &&
                !std::binary_search(drawnNow.begin(), drawnNow.end(), s.movers[i].key))
                dropMover(*ctx, s, i, "moved_offscreen");
    }

    // Group this frame's runs by actor (stable: the run order is the actor's geometry order).
    std::vector<size_t> order(geos.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return geos[a].key < geos[b].key; });
    struct Actor {
        uint32_t key;
        size_t start, count;   // into tris
        float anchor[3];
        bool vehicle;
        uint64_t pose;   // combined moverPoseId of the actor's runs (0 = unknown)
    };
    std::vector<TriangleGeometry> tris;
    std::vector<Actor> actors;
    tris.reserve(geos.size());
    for (size_t i : order) {
        const MoverGeometry& g = geos[i];
        if (g.key == 0 || g.vertices == 0 || g.indices == 0 || g.vertexCount == 0 || g.triangleCount == 0) continue;
        if (std::find(s.suppressed.begin(), s.suppressed.end(), g.key) != s.suppressed.end()) continue;
        if (mc2::movers::hiddenKeys().contains(g.key)) continue;
        if (actors.empty() || actors.back().key != g.key)
            actors.push_back({g.key, tris.size(), 0, {g.anchor[0], g.anchor[1], g.anchor[2]}, g.vehicle, 1469598103934665603ull});
        actors.back().pose = (actors.back().pose == 0 || g.pose == 0) ? 0 : (actors.back().pose ^ g.pose) * 1099511628211ull;
        TriangleGeometry t;
        t.vertices = g.vertices;
        t.vertexStride = g.vertexStride;
        t.vertexCount = g.vertexCount;
        t.indices = g.indices;
        t.triangleCount = g.triangleCount;
        tris.push_back(t);
        ++actors.back().count;
    }

    // Pass 1: membership (insertions keep `movers` sorted; no pointer into it is taken yet).
    for (const Actor& a : actors) {
        auto it = std::lower_bound(s.movers.begin(), s.movers.end(), a.key, [](const Mover& m, uint32_t k) { return m.key < k; });
        if (it != s.movers.end() && it->key == a.key) continue;
        uint32_t moverSlot = 0;
        if (!takeMoverSlot(s, moverSlot)) {
            ++s.moverDropped;
            continue;
        }
        Mover m;
        m.key = a.key;
        m.slot = moverSlot;
        if (s.movers.empty() && s.firstMoverFrame == 0) s.firstMoverFrame = frame;
        s.movers.insert(it, std::move(m));
    }

    // Leaves must be resolved before jobs take pointers into the mover vector.
    // Drawn actors stay even though lastSeen is updated by pass 2 below.
    if (frame >= s.lastLiveFrame + 30) {
        s.lastLiveFrame = frame;
        for (size_t i = s.movers.size(); i-- > 0;) {
            const Mover& m = s.movers[i];
            const auto drawn = std::lower_bound(actors.begin(), actors.end(), m.key, [](const Actor& a, uint32_t key) { return a.key < key; });
            if (drawn != actors.end() && drawn->key == m.key) continue;
            const bool handle = moverIsHandleKey(m.key);
            bool alive = false;
            if (handle) {
                RenderWorld::ObjectRecordView view;
                alive = RenderWorld::getObjectRecordView(RenderCore::RenderObjectHandle::make(m.key & 0xFFFFFu, m.key >> 20), &view) && view.valid;
            }
            if (moverLeaves(handle, alive, frame - m.lastSeen)) dropMover(*ctx, s, i, handle ? "handle_dead" : "unseen");
        }
    }

    // Pass 2: one job per drawn actor. Refit while the topology and flags hold and fewer than kRefitsBeforeRebuild refits ran; otherwise rebuild.
    std::vector<BlasJob> jobs;
    std::vector<Mover*> jobMover;
    std::vector<uint64_t> jobPose;
    static const bool poseSkip = mc2::gate::get<"MC2_PERF_AS_SKIP">();
    std::vector<GeometrySignature> sigs;
    jobs.reserve(actors.size());
    for (const Actor& a : actors) {
        auto it = std::lower_bound(s.movers.begin(), s.movers.end(), a.key, [](const Mover& m, uint32_t k) { return m.key < k; });
        if (it == s.movers.end() || it->key != a.key) continue;   // dropped: no slot
        Mover& m = *it;
        m.lastSeen = frame;
        m.vehicle = a.vehicle;
        std::copy(a.anchor, a.anchor + 3, m.anchor);
        const std::span<const TriangleGeometry> g(tris.data() + a.start, a.count);
        sigs.clear();
        for (const TriangleGeometry& t : g) sigs.push_back(signatureOf(t));
        const RefitAction act = refitAction(m.blas.signature(), m.blas ? m.blas.buildFlagBits() : 0u, sigs, kBuildAllowUpdate, m.refits);
        if (act == RefitAction::Refit && moverPoseUnchanged(poseSkip, static_cast<bool>(m.blas), m.pose, a.pose)) {   // same skin input as the last good build: the BLAS holds this pose
            ++s.moverPoseSkips;
            continue;
        }
        BlasJob j;
        j.geometries = g;
        j.blas = &m.blas;
        j.refit = act == RefitAction::Refit;
        if (!j.refit) {
            if (m.blas) {
                const VkDeviceSize bytes = m.blas.size();
                ctx->retire(std::move(m.blas), bytes);
                m.blas = AccelStructure{};
                ++s.moverRetired;
                ++s.moverRebuilds;
            } else {
                ++s.moverBuilds;
            }
            m.refits = 0;
        }
        jobs.push_back(j);
        jobMover.push_back(&m);
        jobPose.push_back(a.pose);
    }

    // Live rigid props: placed against their type's shared BLAS (built from the registry; a type without one casts raster-only this frame).
    uint64_t liveHash = 1469598103934665603ull;
    size_t liveCount = 0;
    s.liveOffered = static_cast<uint32_t>(props.size());
    s.liveSway = s.liveNoBlas = 0;
    for (const LiveProp& p : props) {
        const bool hasBlas = p.typeId < s.propBlas.size() && s.propBlas[p.typeId];
        if ((p.flags & 4u) != 0) ++s.liveSway;
        else if (!hasBlas) ++s.liveNoBlas;
        // A live-only type (a turret's leaves) never reaches the static snapshot, so nothing else builds its BLAS: ask the next prop update.
        if (s.liveAsked.size() <= p.typeId) s.liveAsked.resize(p.typeId + 1, 0);
        if (liveTypeWanted(p.flags, hasBlas, s.liveAsked[p.typeId] != 0)) {
            s.liveAsked[p.typeId] = 1;
            s.liveTypesWanted.push_back(p.typeId);
        }
        if (!liveLeafTraceable(p.flags, hasBlas)) continue;   // the raster mover map casts it (sway, or no BLAS yet)
        ++liveCount;
        liveHash = (liveHash ^ p.typeId) * 1099511628211ull;
        liveHash = (liveHash ^ p.flags) * 1099511628211ull;
        for (float f : p.model) liveHash = (liveHash ^ std::bit_cast<uint32_t>(f)) * 1099511628211ull;
    }
    // Nothing can be instanced (live props whose types have no BLAS, no mover holding one, no job): settle with no TLAS instead of
    // marking it dirty and failing the same empty build every frame.
    if (liveCount == 0 && jobs.empty() &&
        std::none_of(s.movers.begin(), s.movers.end(), [](const Mover& m) { return static_cast<bool>(m.blas); })) {
        if (s.moverTlas) ctx->retire(std::move(s.moverTlas));
        s.liveHash = liveHash;
        s.moverLive = s.moverLiveProps = 0;
        s.moverTlasDirty = false;
        logMoverLedger(*ctx, s, frame, 0);
        return;
    }
    if (!updateNeeded(static_cast<bool>(s.moverTlas), s.moverTlasDirty || !jobs.empty() || liveHash != s.liveHash)) {
        if (poseSkip && s.moverTlas && !s.moverTlasDirty) s.moverTlasFrame = frame;   // the retained TLAS is current for this frame (sunMoversReady)
        logMoverLedger(*ctx, s, frame, s.moverLive);   // the retained TLAS: its instance count, live props included
        return;
    }

    // This frame's skin writes, the previous frame's builds (WAW on the BLASes, scratch, TLAS) and its ray reads (WAR) -> this frame's builds.
    recordBarrier(*ctx, cmd, frameRebuildBarrier());
    if (!jobs.empty()) {
        ZoneScopedN("RT.Scene.MoverBlas");
        BuildFlags flags;
        flags.allowUpdate = true;          // refit every frame
        flags.allowCompaction = false;     // never compacted (and forbidden with ALLOW_UPDATE on AMD proprietary: compactionAllowed)
        flags.preferFastTrace = false;     // PREFER_FAST_BUILD
        MC2_VK_GPU_SCOPE(blasScope, cmd, "VKIsl.RT.MoverBLAS");
        if (!recordBlasJobs(*ctx, cmd, jobs, flags, "rt_scene.mover", s.moverScratch)) {
            ++s.moverFailed;
            if (s.moverFailed == 1) MC2_EVENT(Vk, "VK_RT_SCENE", 1, "FAIL mover scratch reserve jobs={}", jobs.size());
        }
        for (size_t i = 0; i < jobs.size(); ++i) {
            jobMover[i]->pose = jobs[i].ok ? jobPose[i] : 0;
            if (jobs[i].ok && jobs[i].refit) {
                ++jobMover[i]->refits;
                ++s.moverRefits;
            } else if (!jobs[i].ok) {
                ++s.moverFailed;
                jobMover[i]->refits = kRefitsBeforeRebuild;   // the held structure (if any) is stale for this pose: rebuild next frame
            }
        }
    }
    recordBarrier(*ctx, cmd, Phase::Blas, Phase::Tlas);

    // The movers-only TLAS: every mover holding a BLAS (off-screen movers keep their last pose); the static props live in their own TLAS, built once.
    ZoneNamedN(tlasZone, "RT.Scene.MoverTlas", true);
    s.instStage.clear();
    float xf[12];
    moverTransform(xf);
    for (const Mover& m : s.movers) {
        const std::optional<uint32_t> index = moverCustomIndex(m.slot);
        if (!m.blas || !index) continue;
        s.instStage.push_back(makeInstance(m.blas.address(), xf, *index,
                                          m.vehicle ? kMaskMover | kMaskLiveProp : kMaskMover));
    }
    s.liveHash = liveHash;
    const size_t mechInstances = s.instStage.size();
    if (liveCount != 0) {
        float lx[12];
        for (const LiveProp& p : props) {
            if (!liveLeafTraceable(p.flags, p.typeId < s.propBlas.size() && s.propBlas[p.typeId])) continue;
            propTransform(p.model, lx);
            const uint32_t sbt = (p.typeId < s.typeRowBase.size() && s.typeRowBase[p.typeId] != kNoRow) ? kPropRowBase + s.typeRowBase[p.typeId] : kMoverRow;
            s.instStage.push_back(makeInstance(s.propBlas[p.typeId].address(), lx, kMechIdLast + 1, kMaskLiveProp, sbt));
        }
    }
    s.moverLive = static_cast<uint32_t>(s.instStage.size());
    s.moverLiveProps = static_cast<uint32_t>(s.instStage.size() - mechInstances);
    const uint32_t count = static_cast<uint32_t>(s.instStage.size());
    if (s.moverInst.size() < fc.framesInFlight) {
        s.moverInst.resize(fc.framesInFlight);
        s.moverInstCap.resize(fc.framesInFlight, 0);
        s.moverInstFrame.resize(fc.framesInFlight, UINT64_MAX);
    }
    const uint32_t fs = slot % static_cast<uint32_t>(s.moverInst.size());
    bool ok = count > 0;
    if (ok && moverInstancesNeedFresh(s.moverInstCap[fs], count, s.moverInstFrame[fs], frame)) {
        if (s.moverInstFrame[fs] == frame && ++s.moverInstSameFrame <= 8)
            MC2_EVENT(Vk, "VK_RT_SCENE", 1, "mover instances same-frame rebuild frame={} slot={} count={} n={}", frame, fs, count, s.moverInstSameFrame);
        if (s.moverInst[fs]) ctx->retire(std::move(s.moverInst[fs]));
        const uint32_t cap = std::max<uint32_t>(count + count / 2, 64);
        s.moverInstCap[fs] = 0;
        // Allocated on a 16-byte address (kInstanceAddressAlignment): the driver reports 4 for a host buffer on the RX 7900 XTX.
        if (s.moverInst[fs].createHostWritable(ctx->allocator(), ctx->device(), static_cast<VkDeviceSize>(cap) * kInstanceBytes, kBuildInput,
                                               "rt_scene.mover_instances", -1, -1, kInstanceAddressAlignment))
            s.moverInstCap[fs] = cap;
        else
            ok = false;
    }
    const VkDeviceAddress instBase = ok ? s.moverInst[fs].deviceAddress() : 0;
    if (ok) ok = s.moverInst[fs].upload(s.instStage.data(), static_cast<VkDeviceSize>(count) * kInstanceBytes);
    if (ok) s.moverInstFrame[fs] = frame;
    if (ok) {
        MC2_VK_GPU_SCOPE(tlasScope, cmd, "VKIsl.RT.MoverTLAS");
        BuildFlags flags;
        flags.preferFastTrace = false;   // a handful of movers, rebuilt whenever a pose changed: build speed wins
        const uint32_t capacity = s.moverInstCap[fs];
        ok = recordTlasRebuild(*ctx, cmd, instBase, count, capacity, flags, "rt_scene.mover_tlas", s.moverTlas, s.moverScratch);
        if (!ok && s.moverTlas) {   // too small: a new one sized for the capacity
            ctx->retire(std::move(s.moverTlas));
            s.moverTlas = AccelStructure{};
            ok = recordTlasRebuild(*ctx, cmd, instBase, count, capacity, flags, "rt_scene.mover_tlas", s.moverTlas, s.moverScratch);
        }
        if (ok) recordBarrier(*ctx, cmd, Phase::Tlas, Phase::Consumer);
        tlasScope.end();
    }
    if (!ok && count > 0 && ++s.moverTlasFailed <= 3)
        MC2_EVENT(Vk, "VK_RT_SCENE", 1, "FAIL mover tlas count={} cap={} inst_addr=0x{:x} tlas_bytes={} scratch_bytes={}", count, s.moverInstCap[fs],
                  instBase, s.moverTlas ? s.moverTlas.size() : 0, s.moverScratch.capacity());
    if (!ok && s.moverTlas) ctx->retire(std::move(s.moverTlas));   // never leave a TLAS whose build was not recorded this frame
    s.moverTlasDirty = !ok;
    if (ok) s.moverTlasFrame = frame;
    s.moverScratch.retireStale(*ctx);
    logMoverLedger(*ctx, s, frame, ok ? count : 0);
}

}  // namespace mc2vk::rt::scene
