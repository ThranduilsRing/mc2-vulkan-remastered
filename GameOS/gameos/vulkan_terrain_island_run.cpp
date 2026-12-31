#include "../../mclib/camera.h"  // LightingState before the terrain headers introduce Windows min/max macros.
#include "Gates/own/MC2_TERRAIN_CLIFF_DISPLACE.h"
#include "Gates/own/MC2_TERRAIN_CLIFF_DISPLACE_AMP.h"
#include "Gates/own/MC2_GROUND_LAST.h"
namespace graphics { void pump_loading_events(); }
extern bool g_terrainAuthoredMaterialsOnly;
extern bool g_terrainAuthoredDetailNormal;
extern bool g_terrainBiomeNoTalusBlocks;   // mclib/terrain_init.cpp: biome TalusBlocks = 0
extern bool g_terrainBiomeArid;   // mclib/terrain_init.cpp: the mission biome asks for the desert cliff/talus/ripple material
extern bool g_terrainStonyEarth;   // mclib/terrain_init.cpp: the stony earth of GroundRockLook bit 1024 is laid on this ground
extern bool g_terrainSandGround;   // mclib/terrain_init.cpp: sand map, bit 1024 keeps the ground's own sand instead
#include "diagnostic_trace.h"
#include "Gates/gate_cold.h"
#include "vulkan_ground_last.h"
// VK terrain island: the extern C entry points: enabled / ready / prepare, the frame UBO and light-pool staging, and the per-frame run.
// Declared in the class headers; shared names in vulkan_terrain_island_internal.h.
#include "vulkan_terrain_island_internal.h"
#include "load_scope.h"
#include "terrain_field_store.h"
#include "../../mclib/terrain_normal_load.h"   // snowLayerBase
#include "vulkan_mover_shadow.h"
#include "../../RenderCore/TemporalInputs.h"
#include "hitch_stats.h"
#include "terrain_record_cache.h"
#include "vulkan_terrain_lean.h"
#include "Gates/own/MC2_TERRAIN_LEAN.h"
#include "Gates/own/MC2_TERRAIN_STONES.h"
#include "terrain_cliff_dense_mesh.h"
#include "gos_visual_capture.h"
#include "vk_render_pass_timer.h"
#include "vk_pipeline_warm.h"
#include "vk_gpu_profile.h"   // VK-GPU-ZONES: MC2_VK_GPU_SCOPE
#include "mc2fmt.h"
#include "gos_vegetation.h"
#include "Gates/render_options.h"
#include "Gates/ground_looks.h"
#include <algorithm>
#include <bit>
#include <numeric>
#include <unordered_map>
#include "../../mclib/battle_bench_wait.h"
#include "../../mclib/battle_bench_sink.h"
#include "vk_island_fail_policy.h"
#include "vk_rt_scene.h"
#include "../../RenderCore/EngineView.h"
#include "vk_dynamic_rendering.h"
#include "hud_mask.h"

#include "visual_tuning_profile.h"
#include "mission_environment_gpu.h"
#include "vk_water_planar.h"
#include "water_planar_terrain.h"
#include "gos_vegetation.h"
#include "../../RenderCore/AirfieldWear.h"   // mc2airfield::g_awSite


// ===========================================================================
// PUBLIC ENTRY POINTS.
// ===========================================================================

extern uint32_t g_mc2RenderFrame;   // mclib/tgl.cpp
float mc2SceneLightScale();   // mclib/camera.cpp: LOCAL-LIGHTS-4 mission night scale of the prelit ground
static uint32_t g_sceneClearedRenderFrame = 0;   // render frame + 1 of the last shared-scene clear (0 = never)

// The per-frame mission environment (EnvironmentUBO, binding 26 of set[par]): the one producer fills a frame-ring slice and the
// binding is re-pointed at it. A new revision follows, so props, mechs, vegetation and water re-copy it with the rest of the set.
// Call after the slot wait that retires set[par] (the same place as the mover shadow bind).
bool vk_terrain_detail::bind_environment(TerrainIsland* s, uint32_t par) {
    auto& rctx = mc2vk::getOrCreateEngineVulkanContext();
    const mc2vk::FrameAlloc slice = rctx.frameAlloc(sizeof(EnvironmentUBO));
    if (!slice) return false;
    EnvironmentUBO env;
    mc2::environment::fillGpu(visualTuning_environment(), mc2SceneLightScale(), env,
        eye ? eye->currentLighting() : mc2::lighting::LightingState{},
        eye ? eye->bakeReferenceLighting() : mc2::lighting::LightingState{});
    std::memcpy(slice.ptr, &env, sizeof(env));
    const VkDescriptorBufferInfo info{slice.buffer, slice.offset, sizeof(EnvironmentUBO)};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = s->set[par]; w.dstBinding = 26; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w.pBufferInfo = &info;
    vkUpdateDescriptorSets(s->device, 1, &w, 0, nullptr);
    mc2vk::noteDescWrites(1, 0);
    s->setRev[par] = mc2vk::nextDescRevision();
    return true;
}

// The visual mode a patch is actually drawn in. Single source for the draw loop and the feed receipt (the receipt used to report
// the requested mode, so a mode-1 patch that fell back showed as 0 or 2 inconsistently with what was drawn).
// TERRAIN-HIRES-NEAR-1: mode 1 (LOD0) draws a 4x-density mesh whose local offsets are in bake (fine) units; uint16 indices cap it
// at 255x255 verts, else it falls back to mode 2. No live bake -> mode 0.
static int32_t resolveVisualMode(const Mc2TerrainTier1Patch& pr, bool bakeLive) {
    int32_t mode = bakeLive ? pr.visualMode : 0;
    if (mode == 1 && (pr.lodStep != 1 || pr.quadCountX * 4 + 1 > 255 || pr.quadCountY * 4 + 1 > 255)) mode = 2;
    return mode;
}

// TERRAIN-CLIFF-DISPLACE S1 (gate MC2_TERRAIN_CLIFF_DISPLACE, default off, amplitude 60): LOD0 blocks near the camera that hold impassable cliff quads draw
// a dense mesh (visualMode 3, terrain_cliff_dense_mesh.h) that terrain_cliff_displace.slang pushes out along the macro normal. Render-only.
// The main view only: the reflection island keeps the fine mesh and amplitude 0.
constexpr float kCliffDisplaceRadius = 2500.0f;   // LOCKSTEP-MIRROR: CLIFF_DISPLACE_R (shaders/vulkan/terrain/terrain_cliff_displace.slang)
// The diagonal-fitted mode-1 meshes (and the dense cliff meshes built beside them) need the CPU visual-height bake and the shore cells.
static bool diag_meshes_live(const TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    return feed.visualHeightCpu && feed.visualSide > 1 && s->visualHeightReady
        && feed.waterShoreCellsCpu
        && static_cast<uint64_t>(feed.visualHeightBytes) >= static_cast<uint64_t>(feed.visualSide) * feed.visualSide * sizeof(float);
}
// concreteDetail: the frame UBO word fill_frame_ubo wrote (bit 2 = the cliff rock height is bound); cliffRockHasHeight: layer 2 alpha of that rock varies.
static float cliffDisplaceAmp(const TerrainIsland* s, const Mc2TerrainTier1Feed& feed, int32_t concreteDetail) {
    if (s->planar || !mc2::gate::get<"MC2_TERRAIN_CLIFF_DISPLACE">()) return 0.0f;
    return mc2terrain::cliffDisplaceFrameAmp(static_cast<float>(mc2::gate::get<"MC2_TERRAIN_CLIFF_DISPLACE_AMP">()),
                                             static_cast<uint32_t>(concreteDetail), s->cliffRockHasHeight, diag_meshes_live(s, feed));
}

// s->cliffRelief and s->cliffDense from the height snapshot and the keep-out upload: relief cells are the 32 wu cells of flagged cliff quads with
// nothing to stand on; a quad is dense when any of its 16 cells has relief. A change drops the dense meshes (device idle; rare: mission load or a crater).
static void refresh_cliff_dense(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    const auto* store = gos_TerrainFieldStore();
    const uint64_t keepVersion = store ? store->reliefKeepOutVersion() : 0;
    if ((s->cliffDenseHeightVersion == feed.heightVersion && s->cliffDenseKeepVersion == keepVersion) || !feed.heightCpu || feed.mapSide < 2) return;
    const auto side = static_cast<uint32_t>(feed.mapSide), quads = side - 1;
    if (feed.heightBytes < static_cast<uint64_t>(side) * side * sizeof(float)) return;
    std::vector<uint8_t> flags(static_cast<size_t>(quads) * quads, 0);
    for (uint32_t y = 0; y < quads; ++y)
        for (uint32_t x = 0; x < quads; ++x) flags[static_cast<size_t>(y) * quads + x] = mc2terrain::cliffQuadFlag(feed.heightCpu, side, x, y) ? 1 : 0;
    // No upload, or one of another map size: every flagged quad takes relief.
    std::span<const uint8_t> keepOut;
    if (store && store->reliefKeepOutSide() == static_cast<int>(quads) * 4) keepOut = std::span<const uint8_t>(store->reliefKeepOut());
    std::vector<uint8_t> relief = mc2terrain::reliefCells(flags, keepOut, static_cast<int>(quads));
    const int cellSide = static_cast<int>(quads) * 4;
    std::vector<uint8_t> dense(static_cast<size_t>(quads) * quads, 0);
    for (int y = 0; y < cellSide; ++y)
        for (int x = 0; x < cellSide; ++x)
            if (relief[static_cast<size_t>(y) * cellSide + x]) dense[static_cast<size_t>(y / 4) * quads + x / 4] = 1;
    if (dense != s->cliffDense || relief != s->cliffRelief) {
        if (!s->densePatchCache.empty()) { mc2vk::getOrCreateEngineVulkanContext().waitIdle("terrain_cliff_dense_rebuild"); s->densePatchCache.clear(); }
        s->cliffDense = std::move(dense);
        s->cliffRelief = std::move(relief);
        s->cliffReliefSide = cellSide;
    }
    s->cliffDenseHeightVersion = feed.heightVersion;
    s->cliffDenseKeepVersion = keepVersion;
}

// Per feed patch: 0, or the visualMode-3 word (mc2terrain::packCliffWord: 3 | D << 4 | four 6-bit corner weights of the relief) and its mesh. A block stays
// dense whatever its stitch, skirt or geomorph; its own detail level only fades the relief (the corner weights), so nothing flips at a level change.
// Returns a key of the whole selection for the record cache (0 when nothing is dense). Fills the log state: smallest corner weight of the dense blocks.
struct CliffDenseFrame {
    std::vector<int32_t> words; std::vector<const PatchMesh*> meshes; uint32_t blocks = 0; uint64_t tris = 0, fineTris = 0;
    uint64_t shape = 0; int minWeight = 63;
};
static uint64_t select_cliff_dense(TerrainIsland* s, const Mc2TerrainTier1Feed& feed, bool visualReady, CliffDenseFrame& out) {
    const uint32_t n = feed.patchCount;
    out.words.assign(n, 0); out.meshes.assign(n, nullptr); out.blocks = 0; out.tris = 0; out.fineTris = 0; out.shape = 0; out.minWeight = 63;
    const int quads = feed.mapSide - 1;
    if (quads <= 0 || s->cliffDense.size() != static_cast<size_t>(quads) * quads) return 0;
    const float camX = -feed.cameraPosMC2[0], camY = feed.cameraPosMC2[2];
    const float reach = kCliffDisplaceRadius + 128.0f;   // every point of a dense quad lies within 91 wu of its centre
    std::vector<mc2terrain::CliffBlock> blocks(n);
    std::vector<uint8_t> candidate(n, 0);
    for (uint32_t i = 0; i < n; ++i) {
        const Mc2TerrainTier1Patch& pr = feed.patches[i];
        const bool mode1 = resolveVisualMode(pr, visualReady) == 1;
        bool hasRelief = false, inReach = false;
        for (int qy = 0; qy < pr.quadCountY; ++qy)
            for (int qx = 0; qx < pr.quadCountX; ++qx) {
                const int x = pr.blockOriginX + qx, y = pr.blockOriginY + qy;
                if (x < 0 || y < 0 || x >= quads || y >= quads || !s->cliffDense[static_cast<size_t>(y) * quads + x]) continue;
                hasRelief = true;
                const float dx = (static_cast<float>(x) + 0.5f) * 128.0f - feed.halfMap - camX;
                const float dy = feed.halfMap - (static_cast<float>(y) + 0.5f) * 128.0f - camY;
                inReach = inReach || dx * dx + dy * dy < reach * reach;
            }
        // Reach does not enter f: it only decides which block builds a dense mesh (a far block keeps f = 1, its relief is out of range anyway).
        blocks[i] = {pr.blockOriginX, pr.blockOriginY, pr.quadCountX, pr.quadCountY, hasRelief,
                     mode1 ? mc2terrain::cliffOwnFraction(pr.ownMorph) : 0.0f};
        if (!mode1 || !inReach) continue;
        const PatchMesh* pm = getOrBuildDensePatch(s, pr.quadCountX, pr.quadCountY, pr.blockOriginX, pr.blockOriginY, feed.mapSide,
                                                   feed.visualHeightCpu, feed.visualSide);
        if (!pm) { blocks[i].f = 0.0f; continue; }   // no mesh could be made: the fine mesh draws, the shared corners go to 0
        out.meshes[i] = pm;
        candidate[i] = 1;
    }
    const std::vector<std::array<uint8_t, 4>> corners = mc2terrain::cliffCornerWeights(blocks);
    uint64_t h = 14695981039346656037ull ^ s->cliffDenseHeightVersion ^ (s->cliffDenseKeepVersion * 0x100000001B3ull);
    for (uint32_t i = 0; i < n; ++i) {
        if (!candidate[i]) continue;
        const Mc2TerrainTier1Patch& p = feed.patches[i];
        const auto& c = corners[i];
        if (c[0] == 0 && c[1] == 0 && c[2] == 0 && c[3] == 0) { out.meshes[i] = nullptr; continue; }   // no relief anywhere on it: the fine mesh
        const PatchMesh* pm = out.meshes[i];
        out.words[i] = mc2terrain::packCliffWord(pm->denseD, c[0], c[1], c[2], c[3]);
        ++out.blocks; out.tris += pm->indexCount / 3; out.fineTris += static_cast<uint64_t>(p.quadCountX) * p.quadCountY * 32u;
        for (int k = 0; k < 4; ++k) out.minWeight = std::min<int>(out.minWeight, c[k]);
        out.shape = (out.shape ^ ((static_cast<uint64_t>(i) << 8) | static_cast<uint64_t>(pm->denseD))) * 1099511628211ull;
        h = (h ^ ((static_cast<uint64_t>(i) << 32) | static_cast<uint32_t>(out.words[i]))) * 1099511628211ull;
    }
    if (out.blocks == 0) return 0;
    return h | 1u;
}

extern "C" int mc2_vk_terrain_island_enabled() {
    return 1;
}

extern "C" int mc2_vk_terrain_all_lods_enabled() {
    return terrainAllLodsRequested() ? 1 : 0;
}

extern "C" int mc2_vk_terrain_skirts_enabled() {
    return terrainSkirtsRequested() ? 1 : 0;
}


// ISLAND-READY predicate: true only when the island is in a state where run() is expected to write this frame's LOD0 patches
// (born, inited, not latched off by a per-frame error, SPIR-V and pipeline present). It does NOT birth the island (prepare does).
extern "C" int mc2_vk_terrain_island_ready() {
    const TerrainIsland* island = parkedIsland();
    if (!island) return 0;                   // not born yet
    if (island->disabled) return 0;          // latched off by a per-frame error
    if (!island->inited) return 0;
    if (!island->vert || !island->frag) return 0; // spv missing
    if (!island->pipe) return 0;                  // pipeline missing
    return 1;
}

static int32_t loadGroundMask = -1;
static uint64_t loadGroundSettings = 0;
// The options the ground mask is worked out from; a preset change inside a mission changes them.
static uint64_t groundSettings() {   // the look bits fill the low 32; the other switches sit above them
    const auto bit = [](bool on, int at) { return static_cast<uint64_t>(on) << at; };
    return static_cast<uint32_t>(mc2::options::groundLook()) | bit(mc2::options::snowLook(), 32)
        | bit(mc2::options::current().stockOverlayConcrete, 33) | bit(mc2::options::terrainLadder(8), 34)
        | bit(mc2::options::terrainImages(), 35) | bit(mc2::options::wornLook(), 36) | bit(mc2::options::roadLook(), 37);
}
// Birth/(re)init the island for the given scene target size, independent of any per-frame feed. Returns true when the parked island
// is live (inited, not disabled). Factored out of run() so the LOD loop can prepare the island before deciding to skip LOD0.
// Init failure follows vk_island_fail_policy.h: not ready yet -> retry next frame; a build failure -> fatal (one transient retry).
bool ensure_island_ready(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    // The looks are compiled per mission: after a graphics change the mask is worked out again and the island is built anew.
    if (const uint64_t settings = groundSettings(); loadGroundMask >= 0 && settings != loadGroundSettings) {
        loadGroundSettings = settings;
        if (const int32_t mask = missionGroundMask(g_terrainStonyEarth, g_terrainSandGround); mask >= 0 && mask != loadGroundMask) {
            loadGroundMask = mask;
            if (parkedIsland()) {
                slotCtx.retireIsland(mc2vk::IslandSlot::Water);
                slotCtx.retireIsland(mc2vk::IslandSlot::Terrain);
            }
        }
    }
    if (TerrainIsland* parked = parkedIsland(); parked && (parked->w != w || parked->h != h || parked->sceneGen != mc2SharedSceneColorGeneration())) {
        // Only the shared scene views depend on the size: a resize keeps the island with its resident images (concrete detail, colormap, ...)
        // and re-points the views; only a changed attachment format needs fresh pipelines (water owns planar views of the resident images).
        VkImageResource* const color = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
        VkImageResource* const normal = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
        VkImageResource* const depth = mc2SharedSceneDepthGetResource();
        if (color && normal && depth && color->format == parked->sceneFmts[0] && normal->format == parked->sceneFmts[1] && depth->format == parked->sceneFmts[2]) {
            parked->colorRes = color; parked->normalRes = normal; parked->depthRes = depth; parked->w = w; parked->h = h; parked->sceneGen = mc2SharedSceneColorGeneration();
        } else {
            slotCtx.retireIsland(mc2vk::IslandSlot::Water);
            slotCtx.retireIsland(mc2vk::IslandSlot::Terrain);
        }
    }
    if (!islandSlot()) {
        auto fresh = std::make_unique<TerrainIsland>();
        fresh->groundMask = loadGroundMask;
        (void)mc2vk::takeLastCreateFailure();
        if (!init_island(fresh.get(), w, h)) {
            slotCtx.waitIdle("terrain_init_failure");   // objects made before the failure may have been submitted
            fresh.reset();
            mc2vk::onIslandInitFailure(mc2vk::IslandKind::Terrain, g_terrainInitReachedBuild != 0, mc2vk::takeLastCreateFailure(),
                                       g_health.fallbackReason);   // fatal does not return
            return false;
        }
        mc2vk::islandInitFailures(mc2vk::IslandKind::Terrain).reset();
        islandSlot() = std::move(fresh);
    }
    const TerrainIsland* island = parkedIsland();
    return island && island->inited && !island->disabled;
}

// Prepare: the LOD loop calls this at loop-top so the island is born BEFORE the skip decision. Returns 1 iff the island is ready
// to write this frame.
extern "C" int mc2_vk_terrain_island_prepare(int w, int h) {
    return ensure_island_ready(w, h) ? 1 : 0;
}

// Builds the patch and skirt meshes the load feed's patches will draw (the same lookups as the record cache's resolve), so the first drawn frame
// finds them cached; it cost 10 ms there. A patch set that differs at the first frame just builds its own on demand.
static void warm_patch_meshes(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    if (!feed.patches || feed.patchCount == 0) return;
    const bool visualReady = s->visualHeightReady && feed.visualSide > 1;
    const bool diagLive = diag_meshes_live(s, feed);
    if (diagLive && s->diagPatchVersion != feed.visualHeightVersion) {
        if (!s->diagPatchCache.empty()) return;   // a rebake mid-load: leave the idle-wait rebuild to the draw path
        s->diagPatchVersion = feed.visualHeightVersion;
    }
    for (uint32_t i = 0; i < feed.patchCount; ++i) {
        const Mc2TerrainTier1Patch& pr = feed.patches[i];
        const int32_t mode = resolveVisualMode(pr, visualReady);
        const int32_t meshQX = mode == 1 ? pr.quadCountX * 4 : pr.quadCountX;
        const int32_t meshQY = mode == 1 ? pr.quadCountY * 4 : pr.quadCountY;
        const PatchMesh* pm = (mode == 1 && diagLive)
            ? getOrBuildPatch(s, meshQX, meshQY, pr.lodStep, feed.visualHeightCpu, feed.visualSide, pr.blockOriginX, pr.blockOriginY)
            : getOrBuildPatch(s, meshQX, meshQY, pr.lodStep);
        if (!pm || pm->indexCount == 0) continue;
        if (pr.skirtDepth > 0.0f && pr.skirtEdgeMask != 0u) (void)getOrBuildSkirtMesh(s, meshQX, meshQY, pr.lodStep);
    }
}

// The driver allocates a command buffer's backing memory at its first vkBeginCommandBuffer: 5-7 ms for each of the scene-clear buffers, which the first three
// frames (one per slot) paid on the render thread. An empty begin/end here makes it a load cost; the real record resets the pool first.
static bool record_scene_clear(mc2vk::VulkanContext& cctx, VkCommandBuffer cb, int w, int h, const VkImageResource* colorRes,
                               const VkImageResource* normalRes, const VkImageResource* depthRes);
// The scene clear's first use of each slot also costs ~3 ms of driver work on the shared images; submitting one real clear per slot pays it here.
static void warm_command_buffers(TerrainIsland* s, int w, int h) {
    // A reload reuses the parked island: its slot pools may still hold a pending submission from the previous mission's last frames
    // (VUID-vkResetCommandPool-commandPool-00040). Retire each slot's terrain, overlay and scene-clear tickets before resetting its pool.
    {
        mc2vk::VulkanContext& rctx = mc2vk::getOrCreateEngineVulkanContext();
        for (uint32_t i = 0; i < mc2vk::kMaxFramesInFlight; ++i) {
            const auto t = mc2vk::GpuTicket::both(mc2vk::GpuTicket::both(s->submitted[i], s->ovlSubmitted[i]), s->clearSubmitted[i]);
            if (!rctx.wait(t, 5000000000ull, "terrain prewarm pool retire")) {
                // A pool with a pending command buffer must not be reset or re-recorded: skip the warm-up (the first frames pay it instead).
                vlog("[VK_TERRAIN_ISLAND] LOUD: prewarm pool retire wait timed out (5 s) for slot %u; pools %u/%u; warm-up skipped", i, i, mc2vk::kMaxFramesInFlight + i);
                return;
            }
        }
    }
    for (uint32_t i = 0; i < 2 * mc2vk::kMaxFramesInFlight; ++i) {
        if (!s->cbuf[i] || !s->slotPool[i]) continue;
        vkResetCommandPool(s->device, s->slotPool[i].get(), 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(s->cbuf[i], &bi) == VK_SUCCESS) (void)vkEndCommandBuffer(s->cbuf[i]);
    }
    if (!s->colorRes || !s->normalRes || !s->depthRes) return;
    mc2vk::VulkanContext& cctx = mc2vk::getOrCreateEngineVulkanContext();
    bool any = false;
    for (uint32_t i = 0; i < mc2vk::kMaxFramesInFlight; ++i) {
        const uint32_t k = mc2vk::kMaxFramesInFlight + i;
        vkResetCommandPool(s->device, s->slotPool[k].get(), 0);
        if (!record_scene_clear(cctx, s->cbuf[k], w, h, s->colorRes, s->normalRes, s->depthRes)) continue;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &s->cbuf[k];
        any |= mc2vk::submitGraphics(si, VK_NULL_HANDLE) == VK_SUCCESS;
    }
    if (any) cctx.waitIdle("terrain_clear_warm");
}

extern "C" int mc2_vk_terrain_island_prewarm(int w, int h) {
    Mc2TerrainTier1Feed feed{};
    if (!mc2_terrain_tier1_get_load_feed(&feed)) return 0;
    loadGroundMask = missionGroundMask(g_terrainStonyEarth, g_terrainSandGround);
    loadGroundSettings = groundSettings();
    if (auto* old = parkedIsland(); old && old->groundMask != loadGroundMask) {
        auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
        ctx.retireIsland(mc2vk::IslandSlot::Water);
        ctx.retireIsland(mc2vk::IslandSlot::Terrain);
    }
    { MC2_LOAD_SCOPE("terrain.ensureIsland"); if (!ensure_island_ready(w, h)) return 0; }
    auto* s = parkedIsland();
    { MC2_LOAD_SCOPE("terrain.snapshotHeight"); if (!snapshot_height(s, feed)) return 0; }
    // Each import is its own wait on the GPU or the disk: pump between them so the loading screen keeps presenting.
    namespace g = graphics;
    { MC2_LOAD_SCOPE("terrain.importColormap"); import_colormap(s, feed); } g::pump_loading_events();
    import_cement(s, feed); g::pump_loading_events();
    snapshot_cement(s, feed);
    import_shore_mask(s, feed); g::pump_loading_events();
    { MC2_LOAD_SCOPE("terrain.importMaterials"); import_materials(s); } g::pump_loading_events();
    import_forest_mask(s);
    import_concrete_detail(s); g::pump_loading_events();
    import_grass_albedo(s);
    import_matnormal(s, feed); g::pump_loading_events();
    import_baked_detail(s); g::pump_loading_events();
    import_litter(s);
    if (feed.visualHeightCpu) snapshot_visual_height(s, feed);
    // The light-grid compute pipeline otherwise compiles inside the first drawn frame.
    if (mc2::gate::get<"MC2_LIGHT_GRID">()) (void)s->lightLists.prewarm(mc2vk::getOrCreateEngineVulkanContext());
    // Likewise the RT terrain-sun bake pipeline and descriptor sets (created in the first frame the bake runs).
    if (feed.shadowsEnabled) {
        (void)mc2vk::rt::scene::prewarmTerrainSun();
        mc2vk::rt::scene::prewarmTerrainSunVisibility(feed, s->visualHeightReady);
    }
    { MC2_LOAD_SCOPE("terrain.warmPatchMeshes"); warm_patch_meshes(s, feed); }
    { MC2_LOAD_SCOPE("terrain.warmCommandBuffers"); warm_command_buffers(s, w, h); mc2vk::getOrCreateEngineVulkanContext().warmRecordCommandBuffers(); }
    return 1;
}

// VK-PARITY-TERRAIN-2: stage this frame's light pool + grid into slot [par] (same
// per-frame cadence as GL's PackAndDispatch/BuildAndUploadLightGrid uploads). Any
// staging failure degrades to "no pools" (numPoolLights=0), never a hole.
// (Factored out of mc2_vk_terrain_island_run for VK-PARITY-OVERLAY-1 reuse.)
bool stage_light_pool(TerrainIsland* s, const Mc2TerrainTier1Feed& feed,
                             int32_t& vkPoolLights, int32_t& vkGridDim, mc2vk::FrameAlloc (&lp)[3]) {
    mc2vk::VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (vkPoolLights > 0 && feed.poolLights && mc2::gate::get<"MC2_LIGHT_GRID">()) {
        const char* failure = nullptr;
        if (s->lightLists.stage(ctx, feed.poolLights, static_cast<uint32_t>(vkPoolLights), feed.lightPoolMoverScale, lp, failure)) {
            vkGridDim = mc2vk::LightLists::kDim;
            return true;
        }
        // Local lighting is optional; the accelerator owns retry/backoff and diagnostics.
        vkGridDim = 0;
    }
    {
        ZoneScopedN("VKIsl.Terrain.LightPoolStage");
        auto stage = [&](int k, const void* src, VkDeviceSize bytes) -> bool {
            if (!src || bytes == 0) return true;
            lp[k] = ctx.frameAlloc(bytes);
            if (!lp[k]) return false;
            std::memcpy(lp[k].ptr, src, static_cast<size_t>(bytes));
            return true;
        };
        if (vkPoolLights > 0 && feed.poolLights) {
            if (!stage(0, feed.poolLights, static_cast<VkDeviceSize>(vkPoolLights) * 48u)) vkPoolLights = 0;
        } else {
            vkPoolLights = 0;
        }
        if (vkPoolLights > 0 && vkGridDim > 0 && feed.lightGridHeader && feed.lightGridIndices &&
            feed.lightGridHeaderWords >= static_cast<uint32_t>(vkGridDim) * static_cast<uint32_t>(vkGridDim) * 2u) {
            if (!stage(1, feed.lightGridHeader,  static_cast<VkDeviceSize>(feed.lightGridHeaderWords) * 4u) ||
                !stage(2, feed.lightGridIndices, static_cast<VkDeviceSize>(feed.lightGridIndexWords)  * 4u))
                vkGridDim = 0;   // linear loop over the staged pool (exact, slower)
        } else {
            vkGridDim = 0;
        }
    }
    // Bindings 11-13 are always bound: what this frame did not stage is a small placeholder (the shader reads them only when numPoolLights / gridDim say so).
    for (int k = 0; k < 3; ++k)
        if (!lp[k]) lp[k] = ctx.frameAlloc(256);
    return lp[0] && lp[1] && lp[2];
}

// Battle-bench light_grid row: due for a finite, positive cell width that moved more than 1.5 times since the
// last row, or for the first one. A grid stage() never built has minInv[2] == 0: a width of inf, which JSON cannot carry.
static bool light_grid_row_due(float cell, float lastCell) {
    if (!(cell > 0.0f && cell < 1.0e30f)) return false;   // NaN-safe
    return lastCell == 0.0f || cell > lastCell * 1.5f || lastCell > cell * 1.5f;
}

// Fill one TerrainFrameUBO slot from the frame feed + one patch record (shared MVP /
// lighting / shadow knobs; per-patch blockOrigin/lod fields). Factored out of
// mc2_vk_terrain_island_run for VK-PARITY-OVERLAY-1 reuse (the overlay pass fills slot 0).
void fill_frame_ubo(TerrainIsland* s, const Mc2TerrainTier1Feed& feed,
                           const Mc2TerrainTier1Patch& patch,
                           int32_t vkPoolLights, int32_t vkGridDim, TerrainFrameUBO& u) {
    std::memcpy(u.worldToClipGL, feed.worldToClipGL, sizeof(u.worldToClipGL));
    u._csmPad1 = s->cliffReady && s->cliffVisible ? s->cliffSurface : 0;
    u.mapSide      = feed.mapSide;
    u.halfMap      = feed.halfMap;
    u.blockOriginX = patch.blockOriginX;
    u.blockOriginY = patch.blockOriginY;
    u.atlasTopLeftX          = feed.atlasTopLeftX;
    u.atlasTopLeftY          = feed.atlasTopLeftY;
    u.atlasOneOverWorldUnits = feed.atlasOneOverWorldUnits;
    u.colormapReady          = s->colormapReady ? (s->colormapBreakup ? 2 : 1) : 0;
    // CEMENT: only enable the FS cement branch when the GL gate is on AND both
    // the VK cement atlas image and the cement-word snapshot are live (fail-soft
    // if only one of them is ready -> colormap base, no hole).
    u.useCement         = (feed.useCement && s->cementReady && s->cementWordsReady) ? 1 : 0;
    u.cementLayerCount  = feed.cementLayerCount;
    u.cementWUPT        = feed.cementWUPT;
    u.useTransitionMask = feed.useTransitionMask;
    u.cementDiagConnect = feed.cementDiagConnect;
    // VK-TERRAIN-LIGHTING: sun dir + static light-space matrix + toggles. The
    // shadow is only sampled when the gate is on AND a real GL map was copied
    // this frame (s->shadowReady) — else enableShadows=0 -> lit-only, no hole.
    std::memcpy(u.staticLightSpaceMatrix, feed.staticLightSpaceMatrix,
                sizeof(u.staticLightSpaceMatrix));
    mc2_vk_shadow_island_get_object_matrix(u.staticLightSpaceMatrix);
    u.lightingEnabled = feed.lightingEnabled ? 1 : 0;
    u.reserved220 = g_terrainAuthoredMaterialsOnly ? (g_terrainAuthoredDetailNormal ? 2.0f : 1.0f) : 0.0f;
    u.enableShadows   = (feed.lightingEnabled && feed.shadowsEnabled && s->shadowReady) ? 1 : 0;
    // VK-TERRAIN-DETAIL: normal perturbation. detailReady is only 1 once the GL
    // matNormalArray actually imported (else the FS uses the macro-slope-only
    // normal — still a big win over flat-up, and never a hole).
    // 24 EUs: skip POM, triplanar and detail samples rather than sampling dummy normals.
    // TerrainLadder (render_options.h) splits the Low-preset cut into its parts; bits 2 (detail normals) and 4 (parallax) are pipeline spec constants.
    const bool detail = mc2::options::terrainLadder(1);
    const bool concreteLadder = mc2::options::terrainLadder(8);
    u.detailEnabled  = (detail && feed.lightingEnabled && feed.detailEnabled) ? 1 : 0;
    // 0: not imported, 1: imported, 2: imported and carrying the cliff layer (layer 5), which the cliff material samples.
    u.detailReady    = !s->matNormalReady ? 0 : (s->matNormalLayers > 5u ? 2 : 1);
    u.nfhStrength    = feed.nfhStrength;
    u.groundRockLook = (mc2::options::groundLook() & (255 | 7680 | 32768 | 65536 | 262144 | 524288)) | (s->snowLook ? 256 : 0);   // bit 256: MC2_SNOW_LOOK on a snow map
    if (!s->snowLook || !mc2::terrain::snowMeltLayer) u.groundRockLook &= ~262144;
    // Bit 1024: stony earth where its layers are loaded, own sand on a sand map, else nothing.
    const bool stonyEarth = g_terrainStonyEarth && s->bakedDetailReady && s->bakedEarthBase >= 0;
    if (!stonyEarth && !g_terrainSandGround) u.groundRockLook &= ~1024;
    if (!g_terrainStonyEarth) u.groundRockLook &= ~(512 | 2048);   // flank darkening and side light: not on desert and moon sets
    if (!g_terrainStonyEarth || !s->litterTexture) u.groundRockLook &= ~32768;   // forest floor: not on those, not without its textures
    if (!g_terrainStonyEarth || s->snowLook) u.groundRockLook &= ~65536;   // soft relief: not on desert, moon and snow sets
    u.snowLayer = mc2::terrain::snowLayerBase;
    // Snow reads its layers from the detail array: without them on the card (a refused upload leaves the one-layer placeholder) the stock look stays.
    if (s->snowLook && (u.snowLayer < 0 || !s->matNormalReady ||
                        s->matNormalLayers < static_cast<uint32_t>(u.snowLayer + (mc2::terrain::snowMeltLayer ? 4 : 3)) ||
                        !mc2vk::getOrCreateEngineVulkanContext().textures().ready(s->matNormalTexture.get())))
        u.groundRockLook &= ~(256 | 262144);
    u.snowGround = s->snowGround;
    // TERRAIN-BAKE: bit per baked material (rock 1, grass 2, dirt 4, forest 8); from bit 8 the stony-earth base layer + 1.
    u.bakedDetail    = s->bakedDetailReady ? 15 | (stonyEarth ? (s->bakedEarthBase + 1) << 8 : 0) : 0;
    u.concreteDetail = (concreteLadder && !mc2::options::current().stockOverlayConcrete && s->concreteDetailReady && feed.lightingEnabled && feed.detailEnabled) ? 1 : 0;
    u.roadLayer = u.concreteDetail && u.detailEnabled && s->hasAsphalt && mc2::options::roadLook() ? s->roadLayer : -1;
    if (u.roadLayer >= 0) u.groundRockLook |= mc2::options::kRoadAsphalt;
    if (u.concreteDetail && s->cliffRockPresent) u.concreteDetail |= 2;   // TERRAIN-CLIFF-ROCK (bit 2: rock layers 2/3 bound)
    if (u.concreteDetail && (u.concreteDetail & 2) && g_terrainAuthoredMaterialsOnly && !s->concreteDetailRockKey.empty()) u.concreteDetail |= 8;   // TERRAIN-BIOME (bit 8: biome cliff rock on an authored-only mission)
    if (u.concreteDetail && g_terrainBiomeArid) u.concreteDetail |= 4;    // TERRAIN-BIOME (bit 4: arid cliff/talus/ripple material)
    if (u.concreteDetail && g_terrainBiomeArid && g_terrainBiomeNoTalusBlocks) u.concreteDetail |= 16;   // bit 16: no scattered talus lumps
    if (u.concreteDetail && s->cliffDisplacementFlat && mc2::gate::get<"MC2_TERRAIN_TAP_CULL">()) u.concreteDetail |= 32;   // bit 32: no cliff displacement reads
    if (u.concreteDetail && s->concreteDetailWorn) u.concreteDetail |= 64;   // AIRFIELD-WORN (bit 64: worn pad/road layers + edge table)
    if (u.concreteDetail & 64) u.concreteDetail |= mc2airfield::g_awSite << 7;   // bits 128..512: which mission's place the table lies over
    u.concreteDetailStrength = 0.15f;   // normal gain over the cooked 2K sets; tuned in a viewed RTS-zoom montage
    u.detailTiling   = feed.detailTiling;
    u.detailStrength = feed.detailStrength;
    // Same resolved profile (defaults, mission, session) as the CPU environment.
    static const auto normalDefaults = visualTuning_resolve("", {}).legacyTuning;
    const auto& resolved = visualTuning_environment().legacyTuning;
    const auto& normalTuning = resolved.empty() ? normalDefaults : resolved;
    u.normalFlatPeriod = normalTuning.at("terrainNormalFlatPeriod");
    u.normalFlatStrength = normalTuning.at("terrainNormalFlatStrength");
    u.normalSlopePeriod = normalTuning.at("terrainNormalSlopePeriod");
    u.normalSlopeStrength = normalTuning.at("terrainNormalSlopeStrength");
    u.normalCliffPeriod = normalTuning.at("terrainNormalCliffPeriod");
    u.normalCliffStrength = normalTuning.at("terrainNormalCliffStrength");
    u.normalCementPeriod = normalTuning.at("terrainNormalCementPeriod");
    u.normalCementStrength = normalTuning.at("terrainNormalCementStrength");
    // Ground AO: the player option scales both layers to zero; the shape layer is also off while its bake is the neutral dummy.
    const bool groundAo = mc2::options::current().groundAo && mc2::options::terrainLadder(32);
    u.groundAoShape = groundAo ? normalTuning.at("terrainGroundAoShape") : 0.0f;
    u.groundAoMaterial = groundAo ? normalTuning.at("terrainGroundAoMaterial") : 0.0f;
    const auto* aoFields = gos_TerrainFieldStore();
    u.groundAoSource = aoFields && aoFields->materialNormals().grassSourceAo ? normalTuning.at("terrainGroundAoSource") : 0.0f;
    // VK-TERRAIN-LODFADE: camera pos + gate, precondition-chained on detail
    // being enabled (fading an already-off detail term is a no-op).
    u.cameraPosMC2[0] = feed.cameraPosMC2[0];
    u.cameraPosMC2[1] = feed.cameraPosMC2[1];
    u.cameraPosMC2[2] = feed.cameraPosMC2[2];
    u.cameraPosMC2[3] = 0.0f;
    u.lodFadeEnabled  = (u.detailEnabled && feed.lodFadeEnabled) ? 1 : 0;
    // VK-TERRAIN-SKIRT (rung 4): per-patch skirt pull-down depth (0 = this
    // patch's skirt sub-gate was off at capture, or GL reported no skirt for
    // this block -- island draws no skirt strips for it, see the draw loop).
    u.skirtDepth = patch.skirtDepth;
    static const int kCsmDebugMode = std::atoi(mc2::gate::str<"MC2_SHADOW_DEBUG_MODE">().c_str());   // vk-present-instance 8: parsed once, not per patch
    u.csmDebugMode=kCsmDebugMode;
    // VK-TERRAIN-VISUALDISPLACE-FAR-1: mode-2 far-band Z-swap. Per-patch
    // visualMode (0 or 2, from the GL capture site) is only honored when the
    // bake snapshot is live AND the side is sane -- else forced 0 (VS draws
    // undisplaced; fail-soft, never a hole).
    u.visualSide        = feed.visualSide;
    u.visualDisplaceFar = feed.visualDisplaceFar;
    // TERRAIN-HIRES-NEAR-1: frame-level flag for the frag (fine shading normal from the bake).
    u.visualMode        = (s->visualHeightReady && feed.visualSide > 1) ? 2 : 0;
    u.edgeStitch        = static_cast<int32_t>(patch.edgeStitch);
    u.quadCountX        = patch.quadCountX;
    u.quadCountY        = patch.quadCountY;
    // VK-PARITY-TERRAIN-1: values pulled from the shared GL-side producers.
    u.ambientDayGate    = feed.ambientDayGate;
    {
        // The flat light only tints cement (pads, roads, runways). Keep its brightness but take out 60% of
        // its hue: a low orange sun (mc2_14) read as warm-tinted concrete at night. Grey suns are unchanged.
        const float* f = feed.missionFlatLight;
        const float lum = 0.2126f * f[0] + 0.7152f * f[1] + 0.0722f * f[2];
        u.missionFlatR = lum + 0.4f * (f[0] - lum);
        u.missionFlatG = lum + 0.4f * (f[1] - lum);
        u.missionFlatB = lum + 0.4f * (f[2] - lum);
    }
    // VK-PARITY-TERRAIN-2: pool/grid/pad-glow knobs from the shared producers.
    u.numPoolLights       = vkPoolLights;
    // _lightPad0 (the per-cell pool light cap) is read by no terrain shader, so it stays 0; _lightPad1 is the lean-preset flag the water shader reads.
    u._lightPad1          = mc2::options::lowCost() ? 1 : 0;
    u._lightPad0          = 0;
    u.lightGridDim        = vkGridDim;
    u.lightGridMinX       = feed.lightGridMin[0];
    u.lightGridMinY       = feed.lightGridMin[1];
    u.lightGridInvCellX   = feed.lightGridInvCell[0];
    u.lightGridInvCellY   = feed.lightGridInvCell[1];
    if (vkPoolLights > 0 && mc2::gate::get<"MC2_LIGHT_GRID">()) {
        u.lightGridMinX = s->lightLists.minInv[0]; u.lightGridMinY = s->lightLists.minInv[1];
        u.lightGridInvCellX = s->lightLists.minInv[2]; u.lightGridInvCellY = s->lightLists.minInv[3];
    }
    u.lightPoolSoft       = feed.lightPoolSoft;
    u.lightPoolMoverDim   = feed.lightPoolMoverDim;
    u.lightPoolMoverScale = feed.lightPoolMoverScale;
    u.lightPoolMoverMax   = feed.lightPoolMoverMax;
    u.lightPoolCompress   = feed.lightPoolCompress;
    u.moverContactShadow  = feed.moverContactShadow;
    // VK-PARITY-SHADOW-1: same knob values GL injects as MC2_SHADOW_* defines.
    u.shadowMinSunSin     = feed.shadowMinSunSin;
    // VK-PARITY-F3: legacy material tint (GL default-ON) from the shared producers.
    std::memcpy(u.tintRock,     feed.tintRock,     sizeof(u.tintRock));
    std::memcpy(u.tintGrass,    feed.tintGrass,    sizeof(u.tintGrass));
    std::memcpy(u.tintDirt,     feed.tintDirt,     sizeof(u.tintDirt));
    std::memcpy(u.tintConcrete, feed.tintConcrete, sizeof(u.tintConcrete));
    std::memcpy(u.tintSnow,     feed.tintSnow,     sizeof(u.tintSnow));
    u.tintStrengthScale    = feed.tintStrengthScale;
    u.snowBrightnessDampen = feed.snowBrightnessDampen;
    u.groundMottleOn = GosVegetation::groundMottleWanted() && GosVegetation::instanceCount() != 0 ? 1 : 0;
    u.edgeFeatherStrength  = feed.edgeFeatherStrength;
    u.vegetationEnabled     = GosVegetation::groundMottleWanted() ? 1 : 0;   // the green ground mottle is vegetation: off with it
    // Preserve zero/off and one/current; 2..4 carry the same look as water f3.w.
    u.shorelineOn           = feed.shorelineOn ? 1 + mc2::options::current().shorelineLook : 0;
    u.shorelineHasMask      = s->shoreMaskReady ? 1 : 0;
    u.shorelineWaterElev    = feed.shorelineWaterElev;
    u.shorelineTime         = feed.shorelineTime;
    u.shorelineStrength     = feed.shorelineStrength;
    u.shorelineFoamStrength = feed.shorelineFoamStrength;
    u.shorelineWetRun       = feed.shorelineWetRun;
    if (mc2::options::current().shorelineLook != 0) u.shorelineWetRun = 85.0f;
    u.shorelineFoamRun      = feed.shorelineFoamRun;
    u.shorelineEdgeJitter   = feed.shorelineEdgeJitter;
    u.shoreSwashSpeed = feed.shoreSwashSpeed; u.shoreSwashRun = feed.shoreSwashRun; u.shoreSwashRunAmp = feed.shoreSwashRunAmp;
    u.shorelineBoundsX = feed.shorelineBounds[0]; u.shorelineBoundsY = feed.shorelineBounds[1];
    u.shorelineBoundsW = feed.shorelineBounds[2]; u.shorelineBoundsH = feed.shorelineBounds[3];
    // SHORE-FIELD-1: coastal colormap follows the water's smooth shore field.
    u.shoreFieldOn = 0; // coast-color repair is baked on the CPU
    u.shoreFieldIsSdf = feed.shoreFieldIsSdf;
    u.shoreFieldBoundsX = feed.shoreFieldBounds[0]; u.shoreFieldBoundsY = feed.shoreFieldBounds[1];
    u.shoreFieldBoundsW = feed.shoreFieldBounds[2]; u.shoreFieldBoundsH = feed.shoreFieldBounds[3];
    {   // One line per 240th terrain frame UBO: every lighting input of the terrain pass, to diff a mission against the toy scene.
        static unsigned s_dumpCount = 0;
        if (mc2_diag::tagRequested("TERRAIN_LIGHT_DUMP") && (++s_dumpCount == 5 || s_dumpCount % 240 == 100)) {
            mc2::fmt::print_err("[TERRAIN_LIGHT_DUMP v1] n={:d} light={:d} shadows={:d} shadowReady={:d} detail={:d} detailReady={:d} concrete={:d} lowCost={:d} colormapReady={:d} groundAo={:.3f}/{:.3f}/{:.3f} lodFade={:d} dayGate={:.3f} flat=({:.3f},{:.3f},{:.3f}) tintRock=({:.3f},{:.3f},{:.3f}) tintGrass=({:.3f},{:.3f},{:.3f}) tintStrength={:.3f} veg={:d} mottle={:d} authored={:.0f} dir=({:.3f},{:.3f},{:.3f}) pool={:d}\n",
                mc2::fmt::as_u64(s_dumpCount), mc2::fmt::as_i32(u.lightingEnabled), mc2::fmt::as_i32(u.enableShadows), mc2::fmt::as_i32(s->shadowReady ? 1 : 0),
                mc2::fmt::as_i32(u.detailEnabled), mc2::fmt::as_i32(u.detailReady), mc2::fmt::as_i32(u.concreteDetail), mc2::fmt::as_i32(mc2::options::lowCost() ? 1 : 0),
                mc2::fmt::as_i32(u.colormapReady), u.groundAoShape, u.groundAoMaterial, u.groundAoSource, mc2::fmt::as_i32(u.lodFadeEnabled), u.ambientDayGate,
                u.missionFlatR, u.missionFlatG, u.missionFlatB, u.tintRock[0], u.tintRock[1], u.tintRock[2], u.tintGrass[0], u.tintGrass[1], u.tintGrass[2],
                u.tintStrengthScale, mc2::fmt::as_i32(u.vegetationEnabled), mc2::fmt::as_i32(u.groundMottleOn), u.reserved220,
                feed.terrainLightDir[0], feed.terrainLightDir[1], feed.terrainLightDir[2], mc2::fmt::as_i32(u.numPoolLights));
        }
    }
}

// GPU-FRONTIER-1: pure command recording for the terrain pass. Mesh lookups, the distance sort and the dynamic offsets are prepared by
// mc2_vk_terrain_island_run on the main thread; this touches only the command buffer and the island timers.
struct TerrainDraw { TerrainPatchConstants patch; const PatchMesh* pm; const SkirtMesh* sm; uint32_t skirtMask; };
struct TerrainCmd { uint32_t indexCount, instanceCount, firstIndex; int32_t baseVertex; uint32_t firstInstance; };
struct TerrainRun { const void* mesh; uint32_t firstRec, count; };
// H8: the island's cached terrain records. `cache` re-resolves only changed patches and bumps its generation only when the ordered
// draws change; recs/cmds/runs are rebuilt on a new generation and each engine slot re-uploads only when its copy is older.
struct TerrainRecordState {
    mc2::terrain::RecordCache<Mc2TerrainTier1Patch, TerrainDraw> cache;
    uint64_t builtGen = UINT64_MAX;
    std::vector<TerrainPatchConstants> recs;           // patches, then skirt edges
    std::vector<TerrainCmd> cmds;                      // same indexing as recs
    std::vector<TerrainRun> patchRuns, skirtRuns;
    uint32_t patchN = 0;
    unsigned long skirtN = 0;
    // MC2_TERRAIN_LEAN: per quad the removable parts (ground data, trees, static casters), and per patch its indices sorted by class in one
    // append-only arena (a re-sorted patch gets a new region, so frames in flight keep reading the old one).
    struct LeanPatch {
        uint32_t first[lean::kClassCount], count[lean::kClassCount]; std::vector<uint8_t> cls; std::vector<uint32_t> row[lean::kClassCount];
        uint32_t base = 0, total = 0;            // the patch's whole index set in the arena, any order: what the full shader draws until it is sorted
        int ox = 0, oy = 0, qw = 0, qh = 0;      // its map quads
        lean::MeshCopy from;                     // the mesh those indices were copied from
        bool ready = false;                      // the classes are for the present ground and casters
    };
    // What the ground data allows per map quad (kUnknown until a patch asked for it) and what the casters leave of it. Both survive the frame:
    // a patch is sorted again only when one of them changed under it.
    static constexpr uint8_t kUnknown = 0xFF;
    std::vector<uint8_t> leanGround, leanTrees, leanCasters, leanCastersNext;
    std::array<uint64_t, 6> leanGroundKey{}; std::array<uint64_t, 2> leanCasterKey{UINT64_MAX, UINT64_MAX}; bool leanKnown = false, leanRayed = true;
    float leanFloorZ = 0.0f; uint64_t leanFloorVersion = UINT64_MAX; double leanMaxUs = 0.0;
    std::unordered_map<uint64_t, LeanPatch> leanPatches; mc2vk::OwnedBuffer leanArena; uint32_t leanUsed = 0, leanCap = 0, leanSorts = 0;
    double leanCpuUs = 0.0; uint32_t leanFrames = 0;
    uint64_t uploadedGen[mc2vk::kMaxFramesInFlight] = {UINT64_MAX, UINT64_MAX, UINT64_MAX};
};
// The scene pass: CLEAR+STORE on color0, normal and depth (+ stencil), clear values as the GL frame-entry clear plus clearGBuffer1 sentinel
// (FAR-BAND-BLACK-1: terrain is the first writer of scene depth, so it clears to reverse-Z far instead of loading). The memory barrier is the
// external dependency of the VkRenderPass this replaced (previous frame's attachment writes -> this pass's attachment reads/writes).
static void terrain_begin_scene_pass(mc2vk::VulkanContext& ctx, VkCommandBuffer cb, int w, int h, const float (&clearColor)[4], VkImageView colorView,
                                     VkImageView normalView, VkImageView depthView, VkFormat depthFormat, bool loadDepth = false) {
    namespace dr = mc2vk::dynrender;
    VkClearValue clears[3]{};
    for (int k = 0; k < 4; ++k) clears[0].color.float32[k] = clearColor[k];
    clears[1].color.float32[0] = 0.5f; clears[1].color.float32[1] = 0.5f; clears[1].color.float32[2] = 1.0f; clears[1].color.float32[3] = 0.0f;
    clears[2].depthStencil = {0.0f, 0u};
    dr::memoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    dr::Pass p;
    p.area = {{0, 0}, {static_cast<uint32_t>(w), static_cast<uint32_t>(h)}};
    p.colorCount = 2;
    p.color[0] = dr::attachment(colorView, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                VK_ATTACHMENT_STORE_OP_STORE, &clears[0]);
    p.color[1] = dr::attachment(normalView, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                VK_ATTACHMENT_STORE_OP_STORE, &clears[1]);
    p.setDepth(dr::attachment(depthView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, loadDepth ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
                              VK_ATTACHMENT_STORE_OP_STORE, &clears[2]), depthFormat);
    dr::begin(ctx, cb, p);
}
static void terrain_begin_scene_pass(TerrainIsland* s, mc2vk::VulkanContext& ctx, VkCommandBuffer cb, int w, int h) {
    terrain_begin_scene_pass(ctx, cb, w, h, g_prefixClearColor, s->colorRes->view.get(), s->normalRes->view.get(), s->depthRes->view.get(),
                             s->depthRes->format);
}

// Zeroes the object-id image (0 = invalid handle = background) and returns it to the attachment layout the later LOAD passes expect. Pure vkCmd, outside
// a render pass: runs on a worker from the recording plan or in the scene clear. One of the two runs per frame (the scene-clear marker orders them).
static void record_object_id_clear(VkCommandBuffer cb, VkImage image) {
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = image;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ib.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    VkClearColorValue zero{}; // uint32 zeros
    vkCmdClearColorImage(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &ib.subresourceRange);
    ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; ib.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; ib.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
}

#include "vulkan_terrain_stones_pass.inl"   // TERRAIN-STONES
struct TerrainRecPlan {
    std::vector<mc2::hud_mask::Rect> hudRects;   // MC2_HUD_SKIP, main view: pixels the HUD hides wholly
    VkImage objectIdImage = VK_NULL_HANDLE;   // main view only: the object-id image this pass zeroes before the scene pass (null: none, or a reflection)
    VkRect2D scissor{};
    bool embedded = false;
    bool mirrorWaits = false;   // the mirror pass only clears: no ground until its specialised pipeline is ready (Metal)
    struct Run { VkBuffer vb, ib; uint32_t firstRec, count; };
    // MC2_TERRAIN_LEAN (colour pass of the patches only): one pass per class over the runs, from the sorted arena.
    VkPipeline leanPipe[lean::kClassCount] = {}; VkBuffer leanIb = VK_NULL_HANDLE, leanCmd = VK_NULL_HANDLE;
    uint32_t leanN = 0; bool leanAny[lean::kClassCount * 3] = {};   // per class: above a mover band, below it, the band (full shader)
    mc2vk::VulkanContext* ctx = nullptr;   // const entry-point table only (cmdBeginRendering/cmdEndRendering/cmdPipelineBarrier2)
    VkImageView colorView = VK_NULL_HANDLE, normalView = VK_NULL_HANDLE, depthView = VK_NULL_HANDLE; VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkPipeline pipe = VK_NULL_HANDLE, skirtPipe = VK_NULL_HANDLE;
    VkPipeline depthPipe = VK_NULL_HANDLE, skirtDepthPipe = VK_NULL_HANDLE;   // PERF-54 A1: set only with MC2_TERRAIN_DEPTH_PREPASS on the main view
    VkPipelineLayout playout = VK_NULL_HANDLE; VkDescriptorSet set = VK_NULL_HANDLE, sunSet = VK_NULL_HANDLE; uint32_t dynOffs[4]{};
    int w = 0, h = 0; float jx = 0, jy = 0, clearColor[4]{};
    VkBuffer drawBuf = VK_NULL_HANDLE; VkDeviceAddress recBase = 0; VkDeviceSize cmdBase = 0;
    std::vector<Run> patchRuns, skirtRuns;
    StoneDraws stones;   // TERRAIN-STONES
    VkBuffer cliff = VK_NULL_HANDLE;
    VkPipeline cliffDepth = VK_NULL_HANDLE, cliffPipe = VK_NULL_HANDLE, cliffStripPipe = VK_NULL_HANDLE;   // the headland colour pass: the cliff shader, then the ground shader for the join strip
    VkDeviceAddress cliffRec = 0;
    VkDeviceSize cliffCmd = 0, cliffIndex = 0, cliffStripDelta = 0;   // the strip's commands lie this far behind the full ones
    bool cliffHead = true;   // the headland's own 18 meshes are in view
    std::vector<uint32_t> cliffExtra; VkDeviceAddress cliffBase = 0; VkDeviceSize cliffCmdBase = 0;   // further assets: one draw per record
    mc2vk::LightLists::Pending lightLists;
    TerrainCacheBake cacheBake;   // TERRAIN-CACHE-PROTO: tiles drawn before the terrain pass
    VkQueryPool timerPool = VK_NULL_HANDLE; uint32_t timerCount = 0;
    bool colourWaits = false;   // MC2_GROUND_LAST: this recording draws the depth only, record_ground_late has the colour
};
// Pure vkCmd half of the terrain pass; runs on a Render-pool worker via VulkanContext::submitRecorded.
// The ground's draws: patches, then skirts. One function for the depth pass (colour false) and for the colour pass, early or late, so their order
// and pipeline pairs cannot drift apart. The caller has bound the pass's patch pipeline. `stats`: pipeline statistics queries around the patches;
// false inside another pass's statistics scope (they must not nest).
static void record_ground_draws(const TerrainRecPlan& p, VkCommandBuffer cb, bool colour, bool stats) {
    // One record (TerrainPatchConstants, read through buffer device address by gl_DrawID) and one VkDrawIndexedIndirectCommand per draw; a run of
    // consecutive draws that share a mesh is one vkCmdDrawIndexedIndirect. All patches draw first, then all skirt strips.
    const auto drawHeadland = [&](bool census) {
        if (p.cliff) {
            vkCmdBindIndexBuffer(cb, p.cliff, p.cliffIndex, VK_INDEX_TYPE_UINT16);
            if (census) mc2::battlebench::add(mc2::battlebench::DrawTerrain);
            const auto meshes = [&](VkDeviceSize delta) {
                if (p.cliffHead) {
                    vkCmdPushConstants(cb, p.playout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(p.cliffRec), &p.cliffRec);
                    vkCmdDrawIndexedIndirect(cb, p.cliff, p.cliffCmd + delta, mc2::cliff::meshes, sizeof(VkDrawIndexedIndirectCommand));
                }
                for (const uint32_t record : p.cliffExtra) {
                    const VkDeviceAddress at = p.cliffBase + record*sizeof(TerrainPatchConstants);
                    vkCmdPushConstants(cb, p.playout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(at), &at);
                    vkCmdDrawIndexedIndirect(cb, p.cliff, p.cliffCmdBase + delta + record*sizeof(VkDrawIndexedIndirectCommand), 1, sizeof(VkDrawIndexedIndirectCommand));
                }
            };
            {
                ::mc2vk::gpuprof::Scope scanScope(cb, p.embedded ? "VKIsl.Headland.Reflection" :
                    census ? "VKIsl.Headland.Color" : "VKIsl.Headland.Depth", __FILE__, static_cast<uint32_t>(__LINE__), stats);
                mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, census ? p.cliffPipe : p.cliffDepth);
                meshes(0);
            }
            if (census) {
                ::mc2vk::gpuprof::Scope stripScope(cb, "VKIsl.Headland.Strip", __FILE__, static_cast<uint32_t>(__LINE__), stats);
                mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.cliffStripPipe);
                meshes(p.cliffStripDelta);
            }
            mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, census ? p.pipe : p.depthPipe);
        }
    };
    const auto drawRuns = [&](const std::vector<TerrainRecPlan::Run>& runs, bool census = true) {
        for (const TerrainRecPlan::Run& r : runs) {
            const VkDeviceSize vboOff = 0;
            vkCmdBindVertexBuffers(cb, 0, 1, &r.vb, &vboOff);
            vkCmdBindIndexBuffer(cb, r.ib, 0, VK_INDEX_TYPE_UINT16);
            for (uint32_t done = 0; done < r.count;) {
                const uint32_t n = std::min<uint32_t>(r.count - done, 65535u);   // multiDrawIndirect guarantees at least 65535 per call
                const uint64_t addr = p.recBase + static_cast<uint64_t>(r.firstRec + done) * sizeof(TerrainPatchConstants);
                vkCmdPushConstants(cb, p.playout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(addr), &addr);
                if (census) mc2::battlebench::add(mc2::battlebench::DrawTerrain);
                vkCmdDrawIndexedIndirect(cb, p.drawBuf, p.cmdBase + static_cast<VkDeviceSize>(r.firstRec + done) * sizeof(TerrainCmd), n, sizeof(TerrainCmd));
                done += n;
            }
        }
    };
    const auto drawClasses = [&] {   // the patches' colour draw by class; its place in the frame is the caller's
        VkPipeline bound = p.pipe;
        for (uint32_t slot = 0; slot < lean::kClassCount * 3; ++slot) {
            if (!p.leanAny[slot]) continue;
            const uint32_t c = slot / 3;
            const VkPipeline want = slot % 3 != 2 && p.leanPipe[c] ? p.leanPipe[c] : p.pipe;   // band or not compiled yet: the full shader, same picture
            if (want != bound) { bound = want; mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, bound); }
            for (const TerrainRecPlan::Run& r : p.patchRuns) {
                const VkDeviceSize vboOff = 0;
                vkCmdBindVertexBuffers(cb, 0, 1, &r.vb, &vboOff);
                vkCmdBindIndexBuffer(cb, p.leanIb, 0, VK_INDEX_TYPE_UINT16);
                const uint64_t addr = p.recBase + static_cast<uint64_t>(r.firstRec) * sizeof(TerrainPatchConstants);
                vkCmdPushConstants(cb, p.playout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(addr), &addr);
                mc2::battlebench::add(mc2::battlebench::DrawTerrain);
                vkCmdDrawIndexedIndirect(cb, p.leanCmd, static_cast<VkDeviceSize>(slot * p.leanN + r.firstRec) * sizeof(TerrainCmd), r.count, sizeof(TerrainCmd));
            }
        }
        if (bound != p.pipe) mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipe);
    };
    drawHeadland(colour); // Pipeline statistics queries must be siblings.
    if (!colour) {
        drawRuns(p.patchRuns, false);
        if (!p.skirtRuns.empty()) { mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.skirtDepthPipe); drawRuns(p.skirtRuns, false); }
        return;
    }
    {
        ::mc2vk::gpuprof::Scope patchScope(cb, p.embedded ? "VKIsl.Terrain.Refl.Patches" : "VKIsl.Terrain.Patches", __FILE__, static_cast<uint32_t>(__LINE__), stats);
        if (p.leanIb) drawClasses(); else drawRuns(p.patchRuns);
    }
    if (!p.skirtRuns.empty()) {
        MC2_VK_GPU_SCOPE(skirtScope, cb, "VKIsl.Terrain.Skirts");
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.skirtPipe);
        drawRuns(p.skirtRuns);
    }
}
// MC2_GROUND_LAST: the ground's colour alone, over the depth the frame has by now (EQUAL, stencil 0: nothing else owns the pixel).
static void record_ground_late(const TerrainRecPlan& p, VkCommandBuffer cb) {
    namespace dr = mc2vk::dynrender;
    MC2_VK_GPU_SCOPE(lateScope, cb, "VKIsl.Terrain.Late");
    dr::beginSceneLoad(*p.ctx, cb, p.w, p.h, p.colorView, p.normalView, p.depthView, p.depthFormat);
    VkViewport vp{p.jx, p.jy, static_cast<float>(p.w), static_cast<float>(p.h), 0.0f, 1.0f};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &p.scissor);
    mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.playout, 0, 1, &p.set, 4, p.dynOffs);
    if (p.sunSet) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.playout, 1, 1, &p.sunSet, 0, nullptr);
    record_ground_draws(p, cb, true, false);
    stoneRecord(cb, p.stones);   // TERRAIN-STONES
    dr::end(*p.ctx, cb);
}
static bool record_terrain_cmds(const TerrainRecPlan& p, VkCommandBuffer cb) {
    ZoneScopedN("VKIsl.Terrain.Record");
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!p.embedded && vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
    if (p.lightLists) {
        MC2_VK_GPU_SCOPE(listsScope, cb, "VKIsl.LightLists");
        p.lightLists.recordCmds(cb);
    }
    if (p.cacheBake) terrainCacheRecord(*p.ctx, cb, p.cacheBake, p.playout, p.set, p.dynOffs);
    if (!p.embedded) vk_render_pass_timer::Begin(cb, gos_render_pass_timer::Pass_TerrainChunk);

    // The ground pass is the frame's first owner of the shared scene, and mc2_vk_scene_clear (which zeroes the image) returns early after it.
    if (p.objectIdImage) record_object_id_clear(cb, p.objectIdImage);

    // VK-DRAW-PERF-1: reset the query pool (outside the render pass) + stamp pass-start.
    mc2vkts::GpuTimer::cmdReset(cb, p.timerPool, p.timerCount);
    mc2vkts::GpuTimer::cmdWrite(cb, p.timerPool, p.timerCount, 0);

    // FAR-BAND-BLACK-1 FIX: attachment 2 clears to reverse-Z far. The native prefix
    // clear path also clears color0 and normal here, matching the GL frame-entry
    // clear plus clearGBuffer1 sentinel before terrain draws into the shared GBuffer.
    MC2_VK_GPU_SCOPE(gpuScope, cb, p.embedded ? "VKIsl.Terrain.Refl" : "VKIsl.Terrain");
    terrain_begin_scene_pass(*p.ctx, cb, p.w, p.h, p.clearColor, p.colorView, p.normalView, p.depthView, p.depthFormat, p.embedded);
    if (!p.hudRects.empty()) {   // MC2_HUD_SKIP: right after the stencil clear, before any depth writer
        // The marked pixels get depth but no ground colour, so their normal would stay the clear one (alpha 0), which the screen shadow resolve reads as
        // an object and traces. Alpha 0.75 is "shadow already handled" to the resolve and no receiver to the soften pass.
        VkClearAttachment mark[2]{};
        mark[0].aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT; mark[0].clearValue.depthStencil = {0.0f, mc2::hud_mask::kStencil};
        mark[1].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; mark[1].colorAttachment = 1; mark[1].clearValue.color = {{0.5f, 0.5f, 1.0f, 0.75f}};
        std::vector<VkClearRect> rects;
        rects.reserve(p.hudRects.size());
        for (const auto& r : p.hudRects)
            rects.push_back({{{r.x, r.y}, {static_cast<uint32_t>(r.w), static_cast<uint32_t>(r.h)}}, 0, 1});
        vkCmdClearAttachments(cb, 2, mark, static_cast<uint32_t>(rects.size()), rects.data());
    }

    VkViewport vp{p.jx, p.jy, static_cast<float>(p.w), static_cast<float>(p.h), 0.0f, 1.0f};
    VkRect2D scissor = p.scissor;
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &scissor);
    mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.depthPipe ? p.depthPipe : p.pipe);

    // VK-DRAW-PERF-1: stamp draws-start (gap 0->1 = setup + clear/load).
    mc2vkts::GpuTimer::cmdWrite(cb, p.timerPool, p.timerCount, 1);

    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.playout, 0, 1, &p.set, 4, p.dynOffs);
    if (p.sunSet) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.playout, 1, 1, &p.sunSet, 0, nullptr);

    if (p.depthPipe) {   // PERF-54 A1: depth-only over the same runs (patches, then skirts), then the colour pass below at depth EQUAL
        MC2_VK_GPU_SCOPE(prepassScope, cb, "VKIsl.Terrain.DepthPrepass");
        record_ground_draws(p, cb, false, true);
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipe);
    }
    if (!p.colourWaits && !p.mirrorWaits) { record_ground_draws(p, cb, true, true); stoneRecord(cb, p.stones); }   // TERRAIN-STONES: after the colour, early or late

    mc2vk::dynrender::end(*p.ctx, cb);
    gpuScope.end();
    // VK-DRAW-PERF-1: stamp pass-end (gap 1->2 = all patch/skirt draws).
    mc2vkts::GpuTimer::cmdWrite(cb, p.timerPool, p.timerCount, 2);
    if (!p.embedded) vk_render_pass_timer::End(cb, gos_render_pass_timer::Pass_TerrainChunk);
    return p.embedded || vkEndCommandBuffer(cb) == VK_SUCCESS;
}
static bool g_groundLastOpen = false;   // MC2_GROUND_LAST: a scheduler has promised to drain (vulkan_ground_last.h)
static uint32_t g_groundHeld = 0;       // frames whose ground colour really waited

// MC2_TERRAIN_LEAN: bring the quad masks up to date, sort the patches whose classes changed, and write this frame's class commands. False (with
// nothing changed in the plan) keeps the ordinary full-shader draw.
static bool lean_prepare(TerrainIsland* s, const Mc2TerrainTier1Feed& feed, TerrainRecordState& st, TerrainRecPlan& plan, uint32_t par) {
    const std::vector<TerrainDraw>& draws = st.cache.draws();
    const auto* fields = gos_TerrainFieldStore();
    bool any = false;
    for (VkPipeline pipe : s->leanSelected) any |= pipe != VK_NULL_HANDLE;
    if (!any || !fields || !feed.heightCpu || feed.mapSide < 2 || draws.empty()) return false;
    for (const TerrainDraw& d : draws)
        if (d.pm->idx.empty()) return false;   // dense cliff meshes are not sorted
    const auto t0 = std::chrono::steady_clock::now();
    const int quads = feed.mapSide - 1;
    if (st.leanFloorVersion != feed.heightVersion) {
        st.leanFloorZ = *std::min_element(feed.heightCpu, feed.heightCpu + static_cast<size_t>(feed.mapSide) * feed.mapSide);
        st.leanFloorVersion = feed.heightVersion;
    }
    static std::vector<std::array<float, 4>> movers;
    mc2vk::rt::scene::SunCasterReach casters;
    const bool known = lean::leanMoversKnown(mc2vk::rt::scene::sunReachRects(st.leanFloorZ, casters, movers), mc2_vk_shadow_island_raster_casters() != 0);
    const auto bits = [](float f) { return static_cast<uint64_t>(std::bit_cast<uint32_t>(f)); };
    // The height above the water up to which the ground shader still has shore code to run (look 1, cached ground: the wet sand's run-up,
    // 2.6 + 0.8 + 0.6 * 0.75 = 3.85 wu; foam ends at 1 wu). Look 0 reaches 0.4 of its wet run; the surf variety 17 wu; the live ground's
    // coast mottle 300 wu.
    const int look = mc2::options::current().shorelineLook;
    const bool cached = s->materialCache && terrainCacheMode() != 0 && !g_terrainAuthoredMaterialsOnly;
    float band = 4.0f;
    if (look == 0) band = std::max(band, 0.4f * (std::max(feed.shorelineWetRun, feed.shorelineFoamRun) + std::abs(feed.shorelineEdgeJitter)));
    if (feed.shoreSwashRunAmp < 0.0f) band = std::max(band, 17.0f);
    if (!cached) band = 310.0f;
    lean::Inputs in;
    in.heights = feed.heightCpu; in.side = feed.mapSide; in.halfMap = feed.halfMap;
    if (feed.visualHeightCpu && feed.visualSide == quads * 4 + 1) { in.visual = feed.visualHeightCpu; in.visSide = feed.visualSide; }
    in.waterZ = feed.shorelineWaterElev; in.shoreBand = band; in.shoreOn = feed.shorelineOn != 0;
    const std::array<uint64_t, 6> groundKey{feed.heightVersion, feed.visualHeightVersion, bits(feed.shorelineWaterElev) | (bits(band) << 32),
        feed.shorelineOn ? 1u : 0u, static_cast<uint64_t>(feed.mapSide) | (static_cast<uint64_t>(in.visSide) << 32), bits(feed.halfMap)};
    const std::array<uint64_t, 2> casterKey{fields->treeVersion(), casters.version};
    const bool newGround = groundKey != st.leanGroundKey || st.leanGround.size() != static_cast<size_t>(quads) * quads;
    if (newGround) {
        st.leanGroundKey = groundKey;
        st.leanGround.assign(static_cast<size_t>(quads) * quads, TerrainRecordState::kUnknown);
    }
    if (newGround || known != st.leanKnown || s->leanRayed != st.leanRayed) {
        st.leanKnown = known; st.leanRayed = s->leanRayed;
        for (auto& [id, e] : st.leanPatches) e.ready = false;
    }
    const bool newCasters = newGround || casterKey != st.leanCasterKey;
    if (newCasters) {   // only the patches under a changed quad are sorted again
        if (newGround || casterKey[0] != st.leanCasterKey[0]) lean::treeMask(st.leanTrees, quads, feed.halfMap, fields->treePositions());
        st.leanCasterKey = casterKey;
        st.leanCastersNext = st.leanTrees;
        lean::addCasters(st.leanCastersNext, quads, feed.halfMap, *casters.statics);
        for (auto& [id, e] : st.leanPatches)
            if (e.ready && lean::windowDiffers(st.leanCasters, st.leanCastersNext, quads, e.ox, e.oy, e.qw, e.qh)) e.ready = false;
        st.leanCasters.swap(st.leanCastersNext);
    }
    // Work per frame, in quads of new ground data: a changed map is sorted over several frames, each patch full until it is done. A frame that
    // has just rebuilt the casters sorts nothing.
    int budget = newCasters ? 0 : 256;
    const uint32_t n = static_cast<uint32_t>(draws.size());
    static std::vector<TerrainCmd> cmds;
    cmds.assign(static_cast<size_t>(n) * lean::kClassCount * 3, TerrainCmd{0, 1, 0, 0, 0});
    bool used[lean::kClassCount * 3] = {};
    static std::vector<uint8_t> cls, allow;
    static std::vector<uint16_t> sorted;
    uint32_t moverPatches = 0, pending = 0, classIndices[lean::kClassCount] = {};
    for (uint32_t i = 0; i < n; ++i) {
        const TerrainPatchConstants& pc = draws[i].patch;
        const PatchMesh& pm = *draws[i].pm;
        const uint64_t id = static_cast<uint64_t>(pc.blockOriginX & 0xFFFF) | (static_cast<uint64_t>(pc.blockOriginY & 0xFFFF) << 16) |
            (static_cast<uint64_t>(pm.mx & 0xFFFF) << 32) | (static_cast<uint64_t>(pm.my & 0xFFFF) << 48);
        const uint32_t count = static_cast<uint32_t>(pm.idx.size());
        const auto room = [&]() -> bool {   // false: a new arena, every region is written again
            if (st.leanArena && st.leanUsed + count <= st.leanCap) return true;
            const uint32_t cap = std::max<uint32_t>(2u * count * std::max<uint32_t>(n, 32u), 1u << 20);
            if (!replace_host_buffer(s, st.leanArena, static_cast<VkDeviceSize>(cap) * sizeof(uint16_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, "terrain.leanArena")) return false;
            st.leanCap = cap; st.leanUsed = 0;
            st.leanPatches.clear();
            return false;   // this frame draws full; the next one starts over in the new arena
        };
        auto& e = st.leanPatches[id];
        if (!e.from.of(pm.build, count)) {
            if (!room()) return false;
            if (!st.leanArena.upload(pm.idx.data(), count * sizeof(uint16_t), static_cast<VkDeviceSize>(st.leanUsed) * sizeof(uint16_t))) return false;
            e.base = st.leanUsed; e.total = count; st.leanUsed += count; e.ready = false; e.cls.clear();
            e.from = {pm.build, count};
        }
        const int qw = pc.quadCountX, qh = pc.quadCountY;
        e.ox = pc.blockOriginX; e.oy = pc.blockOriginY; e.qw = qw; e.qh = qh;
        if (!e.ready && budget > 0) {
            allow.resize(static_cast<size_t>(qw) * qh);
            int q = 0;
            for (; q < qw * qh; ++q) {
                const int x = e.ox + q % qw, y = e.oy + q / qw, cx = std::clamp(x, 0, quads - 1), cy = std::clamp(y, 0, quads - 1);
                uint8_t& ground = st.leanGround[static_cast<size_t>(cy) * quads + cx];
                if (ground == TerrainRecordState::kUnknown) {
                    if (budget <= 0) break;   // what is computed stays: the next frame goes on from here
                    ground = static_cast<uint8_t>(lean::allowedByGround(cx, cy, in));
                    --budget;
                }
                uint8_t a = ground;
                if (x >= 0 && x < quads && y >= 0 && y < quads) a &= st.leanCasters[static_cast<size_t>(y) * quads + x];
                if (!known) a &= static_cast<uint8_t>(~(lean::kRaysStatic | lean::kRaysMover));
                allow[q] = a;
            }
            if (q == qw * qh) {
                budget -= qw * qh / 16;
                cls.assign(static_cast<size_t>(pm.mx) * pm.my, 0);
                for (int j = 0; j < pm.my; ++j)
                    for (int k = 0; k < pm.mx; ++k) {
                        uint32_t a = 255u;
                        for (int y = j * qh / pm.my; y <= ((j + 1) * qh - 1) / pm.my; ++y)
                            for (int x = k * qw / pm.mx; x <= ((k + 1) * qw - 1) / pm.mx; ++x) a &= allow[static_cast<size_t>(y) * qw + x];
                        cls[static_cast<size_t>(j) * pm.mx + k] = lean::classOf(a, st.leanRayed);
                    }
                if (e.cls != cls) {
                    if (!room()) return false;
                    sorted.clear();
                    for (uint32_t c = 0; c < lean::kClassCount; ++c) {
                        e.first[c] = st.leanUsed + static_cast<uint32_t>(sorted.size());
                        e.row[c].assign(static_cast<size_t>(pm.my) + 1, 0);
                        for (size_t i6 = 0; i6 < cls.size(); ++i6) {   // row order within a class: the vertex order of the original strip of quads
                            if (i6 % pm.mx == 0) e.row[c][i6 / pm.mx] = st.leanUsed + static_cast<uint32_t>(sorted.size());
                            if (cls[i6] == c) sorted.insert(sorted.end(), pm.idx.begin() + i6 * 6, pm.idx.begin() + i6 * 6 + 6);
                        }
                        e.row[c][pm.my] = st.leanUsed + static_cast<uint32_t>(sorted.size());
                        e.count[c] = st.leanUsed + static_cast<uint32_t>(sorted.size()) - e.first[c];
                    }
                    if (!st.leanArena.upload(sorted.data(), sorted.size() * sizeof(uint16_t), static_cast<VkDeviceSize>(st.leanUsed) * sizeof(uint16_t))) return false;
                    e.base = st.leanUsed; e.total = static_cast<uint32_t>(sorted.size());
                    st.leanUsed += static_cast<uint32_t>(sorted.size());
                    e.cls = cls;
                    ++st.leanSorts;
                    budget -= static_cast<int>(sorted.size() / 64);
                }
                e.ready = true;
            }
        }
        // The quad rows a mover's shadow can reach draw with the full shader: within a class they are one index range (no re-sort).
        const float x0 = (pc.blockOriginX - 1) * 128.0f - feed.halfMap, x1 = (pc.blockOriginX + pc.quadCountX + 1) * 128.0f - feed.halfMap;
        const float rowStep = 128.0f * pc.quadCountY / pm.my, top = feed.halfMap - pc.blockOriginY * 128.0f;
        int r0 = pm.my, r1 = 0;   // half-open mesh-row band
        for (const auto& r : movers) {
            if (r[2] < x0 || r[0] > x1) continue;
            const int a = std::max(static_cast<int>(std::floor((top - r[3] - 128.0f) / rowStep)), 0);
            const int b = std::min(static_cast<int>(std::ceil((top - r[1] + 128.0f) / rowStep)), pm.my);
            if (a < b) { r0 = std::min(r0, a); r1 = std::max(r1, b); }
        }
        if (r0 >= r1) r0 = r1 = pm.my;
        moverPatches += r0 < r1;
        const auto put = [&](uint32_t c, uint32_t v, uint32_t from, uint32_t to) {
            if (to <= from) return;
            cmds[static_cast<size_t>(c * 3 + v) * n + i] = TerrainCmd{to - from, 1, from, 0, 0};
            used[c * 3 + v] = true;
            classIndices[v == 2 ? 0 : c] += to - from;
        };
        if (!e.ready) { put(0, 0, e.base, e.base + e.total); ++pending; continue; }
        put(0, 0, e.first[0], e.first[0] + e.count[0]);
        for (uint32_t c = 1; c < lean::kClassCount; ++c) {
            put(c, 0, e.row[c][0], e.row[c][r0]);
            put(c, 1, e.row[c][r1], e.row[c][pm.my]);
            put(c, 2, e.row[c][r0], e.row[c][r1]);
        }
    }
    const VkDeviceSize bytes = cmds.size() * sizeof(TerrainCmd);
    auto& cb = s->leanCmdBuf[par];
    if (!cb || s->leanCmdCap[par] < bytes) {
        if (!replace_host_buffer(s, cb, bytes * 2, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, "terrain.leanCmds")) return false;
        s->leanCmdCap[par] = bytes * 2;
    }
    if (!cb.upload(cmds.data(), bytes, 0)) return false;
    plan.leanIb = st.leanArena.get(); plan.leanCmd = cb.get(); plan.leanN = n;
    uint32_t draws_ = 0;
    for (uint32_t c = 0; c < lean::kClassCount; ++c) plan.leanPipe[c] = c ? s->leanSelected[c - 1] : VK_NULL_HANDLE;
    for (uint32_t k = 0; k < lean::kClassCount * 3; ++k) {
        plan.leanAny[k] = used[k];
        if (used[k]) draws_ += static_cast<uint32_t>(st.patchRuns.size());
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    st.leanCpuUs += us; st.leanMaxUs = std::max(st.leanMaxUs, us);
    if (++st.leanFrames % 120 == 1) {
        vlog("[TERRAIN_LEAN] frame=%llu patches=%u runs=%zu class_draws=%u tris full=%u lean1=%u lean2=%u mover_patches=%u statics=%zu movers=%zu sorts=%u cpu_us=%.1f max_us=%.1f pending=%u",
             static_cast<unsigned long long>(g_mc2RenderFrame), n, st.patchRuns.size(), draws_, classIndices[0] / 3, classIndices[1] / 3, classIndices[2] / 3,
             moverPatches, casters.statics->size(), movers.size(), st.leanSorts, st.leanCpuUs / (st.leanFrames == 1 ? 1.0 : 120.0), st.leanMaxUs, pending);
        st.leanCpuUs = 0.0; st.leanMaxUs = 0.0;
    }
    return true;
}
static bool record_terrain(TerrainIsland* s, mc2vk::VulkanContext& rctx, uint32_t par, int w, int h,
                           const uint32_t (&dynOffs)[4], TerrainRecordState& st,
                           unsigned long& drawnOut, unsigned long& skirtDrawnOut, mc2vk::VulkanContext::RecordFn& recordOut,
                           const mc2::waterplanar::Target* reflected = nullptr, TerrainCacheBake cacheBake = {}, const Mc2TerrainTier1Feed* leanFeed = nullptr) {
    // Prepare half (main): the record cache, the draw-buffer growth and upload, the light-list descriptors and the gpu-timer pool claim. The recording is
    // returned as a callback over copied handles (VulkanContext::submitRecorded): it touches nothing of the island.
    TerrainRecPlan plan;
    plan.cacheBake = std::move(cacheBake);
    if (!reflected && leanFeed) plan.stones = stonePrepare(s, *leanFeed, par, w);   // TERRAIN-STONES
    if (s->cliffReady && s->cliffVisible) {
        const unsigned start = s->cliffLevel * mc2::cliff::meshes;
        plan.cliff = s->cliffBuffer.get();
        plan.cliffRec = s->cliffBuffer.deviceAddress() + start*sizeof(TerrainPatchConstants);
        plan.cliffCmd = s->cliffCommands + start*sizeof(VkDrawIndexedIndirectCommand);
        plan.cliffIndex = s->cliffIndices;
        plan.cliffHead = s->cliffHead; plan.cliffExtra = s->cliffExtra;
        plan.cliffBase = s->cliffBuffer.deviceAddress(); plan.cliffCmdBase = s->cliffCommands;
        plan.cliffDepth = s->scans.depth.get();
        plan.cliffPipe = s->scans.rock[s->cliffList].get();
        plan.cliffStripPipe = s->scans.strip[s->cliffList].get();
        plan.cliffStripDelta = s->cliffStripCommands - s->cliffCommands;
        if (s->stripSelected) plan.cliffStripPipe = s->stripSelected;
    }
    { mc2_hitch2::Scope c("terrain.rt.lightLists"); plan.lightLists = s->lightLists.claim(rctx, par); }
    if (!reflected) { plan.timerCount = s->gpuTimer.count; plan.timerPool = s->gpuTimer.claim(); }
    // A scene clear that already ran this frame (first ground frame after one without ground) zeroed the image: not twice.
    if (!reflected && g_sceneClearedRenderFrame != g_mc2RenderFrame + 1u) {
        const VkImageResource* idRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_OBJECT_ID);   // absent with MC2_OBJECT_ID_BUFFER off
        if (idRes && idRes->image) plan.objectIdImage = idRes->image.get();
    }
    std::copy_n(g_prefixClearColor, 4, plan.clearColor);
    { float jpx[2]; RenderCore::temporal::sceneJitterPixels(g_mc2RenderFrame, jpx); plan.jx = jpx[0]; plan.jy = jpx[1]; }   // temporal AA: sub-pixel viewport offset, zero with no consumer
    plan.ctx = &rctx; plan.colorView = s->colorRes->view.get(); plan.normalView = s->normalRes->view.get(); plan.depthView = s->depthRes->view.get();
    plan.depthFormat = s->depthRes->format;
    plan.pipe = s->specSelected; plan.skirtPipe = s->skirtPipe.get();
    if (!reflected && terrainPrepassActive(static_cast<bool>(s->depthPipe),
            !RenderCore::sceneCategoryVisible(RenderCore::kSceneTerrain))) {
        plan.depthPipe = plan.cliff ? s->scans.cutDepth[s->cliffList].get() : s->depthPipe.get();
        plan.skirtDepthPipe = plan.cliff ? s->scans.cutSkirtDepth[s->cliffList].get() : s->skirtDepthPipe.get();
    } else if (plan.cliff && !reflected && !s->depthPipe) plan.skirtPipe = s->scans.skirt.get();
    plan.sunSet = s->sunSet;
    plan.playout = s->playout.get(); plan.set = s->set[par]; plan.w = w; plan.h = h;
    if (!reflected && mc2vk::dynrender::formatHasStencil(plan.depthFormat)) plan.hudRects = mc2::hud_mask::take(w, h);
    plan.scissor={{0,0},{static_cast<uint32_t>(w),static_cast<uint32_t>(h)}};
    std::copy_n(dynOffs, 4, plan.dynOffs);
    if (reflected) {
        plan.embedded = true;
        // Metal draws the generic mirror pipeline as screen-tile blocks of garbage (KosmicKrisp, M1); the specialised one is right. Until it is
        // compiled (about 10 s on a first start) the sea mirrors sky and objects only.
        const VkDriverId driver = rctx.driverId();
        plan.mirrorWaits = (plan.pipe == s->planarPipe.get() || plan.pipe == s->scans.ground[0].get()) && (driver == VK_DRIVER_ID_MESA_KOSMICKRISP || driver == VK_DRIVER_ID_MOLTENVK);
        plan.w = (w + reflected->divisor - 1) / reflected->divisor; plan.h = (h + reflected->divisor - 1) / reflected->divisor;
        if (reflected->scissor.extent.width) plan.scissor=reflected->scissor;
        plan.colorView = reflected->color; plan.normalView = VK_NULL_HANDLE; plan.depthView = reflected->depth;
        plan.depthFormat = VK_FORMAT_D32_SFLOAT;
        plan.skirtPipe = VK_NULL_HANDLE;
        plan.jx = plan.jy = 0; // spatial reflection, independent of any main-view jitter
        std::fill_n(plan.clearColor, 4, 0.0f); // alpha zero means no reflected geometry (sky fallback)
        plan.timerPool = VK_NULL_HANDLE; plan.timerCount = 0;
    }

    // Opaque patches write depth. Submit the nearest chunks first so the early
    // depth test rejects hidden terrain before running the material shader.
    drawnOut = 0; skirtDrawnOut = 0;
    // One record (TerrainPatchConstants, read through buffer device address by gl_DrawID) and one VkDrawIndexedIndirectCommand per draw. Draws
    // stay in distance order; a run of consecutive draws that share a mesh is one vkCmdDrawIndexedIndirect (the vertex/index buffers are bound
    // per run, the push constant carries the run's first record). All patches draw first, then all skirt strips: they are opaque, depth-tested
    // and write depth, so the order between the two kinds only moves early-Z efficiency.
    // H8: records, commands and runs are rebuilt only when the cached draw sequence changed (a new generation); each engine slot
    // re-uploads only when its copy is older than the cached records.
    if (st.builtGen != st.cache.generation()) {
        mc2_hitch2::Scope c("terrain.rt.rebuildRuns");
        const std::vector<TerrainDraw>& draws = st.cache.draws();
        std::vector<const SkirtMesh*> skirtMeshOf;         // per skirt record
        st.recs.clear(); st.cmds.clear(); st.patchRuns.clear(); st.skirtRuns.clear();
        st.recs.reserve(draws.size() * 2); st.cmds.reserve(draws.size() * 2);
        for (const TerrainDraw& d : draws) { st.recs.push_back(d.patch); st.cmds.push_back({d.pm->indexCount, 1, 0, 0, 0}); }
        st.patchN = static_cast<uint32_t>(st.recs.size());
        for (const TerrainDraw& d : draws) {
            if (!d.sm) continue;
            for (int e = 0; e < 4; ++e) {
                if (((d.skirtMask >> e) & 1u) == 0u || d.sm->edgeCount[e] == 0) continue;
                TerrainPatchConstants skirtRec = d.patch;
                if ((skirtRec.visualMode & 15) == 3) skirtRec.visualMode = 1;   // a dense block's skirt strips are fine-mesh strips (mode 1)
                st.recs.push_back(skirtRec); st.cmds.push_back({d.sm->edgeCount[e], 1, d.sm->edgeOffset[e], 0, 0});
                skirtMeshOf.push_back(d.sm);
            }
        }
        st.skirtN = static_cast<unsigned long>(skirtMeshOf.size());
        uint32_t i = 0;
        for (const TerrainDraw& d : draws) {
            if (!st.patchRuns.empty() && st.patchRuns.back().mesh == d.pm) ++st.patchRuns.back().count; else st.patchRuns.push_back({d.pm, i, 1});
            ++i;
        }
        for (uint32_t k = 0; k < static_cast<uint32_t>(skirtMeshOf.size()); ++k) {
            if (!st.skirtRuns.empty() && st.skirtRuns.back().mesh == skirtMeshOf[k]) ++st.skirtRuns.back().count;
            else st.skirtRuns.push_back({skirtMeshOf[k], st.patchN + k, 1});
        }
        st.builtGen = st.cache.generation();
    }
    const uint32_t patchN = st.patchN;
    const uint32_t totalN = static_cast<uint32_t>(st.recs.size());
    if (totalN != 0) {
        const VkDeviceSize recBytes = static_cast<VkDeviceSize>(totalN) * sizeof(TerrainPatchConstants);
        const VkDeviceSize need = recBytes + static_cast<VkDeviceSize>(totalN) * sizeof(TerrainCmd);
        if (s->drawBufCap[par] < need || !s->drawBuf[par]) {
            const VkDeviceSize cp = std::max<VkDeviceSize>(need + need / 2, 4096);
            mc2_hitch2::Scope c("terrain.rt.drawBufMake");
            s->drawBuf[par].reset();
            st.uploadedGen[par] = UINT64_MAX;
            if (!make_buffer(s, s->drawBuf[par], cp, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, true, "terrain.drawRecs", static_cast<int>(par))) return false;
            s->drawBufCap[par] = cp;
        }
        if (st.uploadedGen[par] != st.builtGen) {
            mc2_hitch2::Scope c("terrain.rt.drawBufUpload");
            if (!s->drawBuf[par].upload(st.recs.data(), recBytes, 0) || !s->drawBuf[par].upload(st.cmds.data(), totalN * sizeof(TerrainCmd), recBytes)) return false;
            st.uploadedGen[par] = st.builtGen;
        }
    }
    plan.drawBuf = s->drawBuf[par].get();
    plan.recBase = s->drawBuf[par].deviceAddress();
    plan.cmdBase = static_cast<VkDeviceSize>(totalN) * sizeof(TerrainPatchConstants);
    // One run = one mesh's vertex/index buffers + a record range; the handles are resolved here, so the worker never reads the mesh caches.
    const auto resolveRuns = [](const std::vector<TerrainRun>& runs, bool skirt, std::vector<TerrainRecPlan::Run>& out) {
        out.reserve(runs.size());
        for (const TerrainRun& r : runs) {
            const PatchMesh* pm = skirt ? nullptr : static_cast<const PatchMesh*>(r.mesh);
            const SkirtMesh* sm = skirt ? static_cast<const SkirtMesh*>(r.mesh) : nullptr;
            out.push_back({skirt ? sm->vbo.get() : pm->vbo.get(), skirt ? sm->ibo.get() : pm->ibo.get(), r.firstRec, r.count});
        }
    };
    resolveRuns(st.patchRuns, false, plan.patchRuns);
    // Only the full colour pipeline cuts the footprint without a depth pass.
    if (!reflected && leanFeed && mc2::gate::get<"MC2_TERRAIN_LEAN">() != 0 && !(plan.cliff && !plan.depthPipe))
        lean_prepare(s, *leanFeed, st, plan, par);
    resolveRuns(st.skirtRuns, true, plan.skirtRuns);
    drawnOut = patchN;
    skirtDrawnOut = st.skirtN;
    static bool s_logged = false;
    if (!s_logged && patchN != 0) {
        s_logged = true;
        vlog("terrain indirect draws (first frame): patches=%u skirtEdges=%lu (was %lu vkCmdDrawIndexed) -> %zu patch runs + %zu skirt runs.",
             patchN, skirtDrawnOut, patchN + skirtDrawnOut, st.patchRuns.size(), st.skirtRuns.size());
    }
    if (gos::visual_capture::active()) {
        vlog("[TERRAIN_SPEC_DRAW] frame=%llu view=%s key=%llu pipeline=%llu specialized=%d patches=%u",
            static_cast<unsigned long long>(g_mc2RenderFrame), s->planar ? "reflection" : "main", static_cast<unsigned long long>(s->specLoggedKey),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(plan.pipe)),
            plan.pipe != (s->planar ? s->planarPipe.get() : s->pipe.get()), patchN);
    }
    // MC2_GROUND_LAST: only behind the scheduler's promise, with the depth-only pass in front (the colour pipelines then test EQUAL and write no
    // depth) and a stencil to keep exact depth ties with whoever drew first. Otherwise the colour stays here.
    if (!reflected) {
        if (g_groundLastOpen && plan.depthPipe && plan.pipe && mc2vk::dynrender::formatHasStencil(plan.depthFormat)) {
            auto late = std::make_shared<const TerrainRecPlan>(plan);   // the slot's buffers it names stay until s->submitted[par] is past (submitted())
            s->groundLast[par].hold(rctx.frameContext().frame, [late](VkCommandBuffer cb) { record_ground_late(*late, cb); });
            plan.colourWaits = true;
            ++g_groundHeld;
        }
    }
    recordOut = [plan = std::move(plan)](VkCommandBuffer cb) -> bool { return record_terrain_cmds(plan, cb); };
    return true;
}

// Resident references keep the exact main-view images alive through planar submissions.
static bool borrow_terrain_images(TerrainIsland* s) {
    const auto* main = parkedIsland();
    if (!main || !main->inited || main->disabled) return false;
    auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
    const auto borrow = [&](auto& dst, const auto& src) {
        if (dst.get() != src.get()) { dst = textures.retain(src.get()); write_descriptors(s); }
    };
    borrow(s->colormapTexture, main->colormapTexture);
    borrow(s->macroGradientTexture, main->macroGradientTexture);
    borrow(s->cementTexture, main->cementTexture);
    borrow(s->shoreMaskTexture, main->shoreMaskTexture);
    borrow(s->materialTexture, main->materialTexture);
    s->snowLook = main->snowLook;       // the mirrored bank carries the same snow as the bank
    s->snowGround = main->snowGround;
    borrow(s->forestMaskTexture, main->forestMaskTexture);
    borrow(s->matNormalTexture, main->matNormalTexture);
    borrow(s->bakedDetailTexture, main->bakedDetailTexture);
    borrow(s->litterTexture, main->litterTexture);
    s->bakedDetailReady = main->bakedDetailReady;
    s->bakedEarthBase = main->bakedEarthBase;
    borrow(s->concreteDetailTexture, main->concreteDetailTexture);
    borrow(s->airfieldCracksTexture, main->airfieldCracksTexture);
    borrow(s->grassAlbedoTexture, main->grassAlbedoTexture);
    borrow(s->shoreFoamTexture, main->shoreFoamTexture);
    s->colormapReady = main->colormapReady;
    s->colormapBreakup = main->colormapBreakup;
    s->colormapCookParams = main->colormapCookParams;
    s->cementReady = main->cementReady;
    s->shoreMaskReady = main->shoreMaskReady;
    s->matNormalReady = main->matNormalReady;
    s->matNormalLayers = main->matNormalLayers;
    s->concreteDetailReady = main->concreteDetailReady;
    s->concreteDetailWorn = main->concreteDetailWorn;
    s->roadLayer = main->roadLayer;
    s->cliffRockPresent = main->cliffRockPresent;
    s->cliffRockHasHeight = main->cliffRockHasHeight;
    return true;
}

static int run_terrain(int w, int h, TerrainIsland* supplied = nullptr,
                       const Mc2TerrainTier1Feed* reflectedFeed = nullptr, mc2::waterplanar::Target* target = nullptr,
                       mc2vk::VulkanContext::RecordFn* reflectedRecord = nullptr) {
    ZoneScopedN("VK-terrain-island");   // VK-FLIP-FIELD-REPORT-1 coarse region zone
    mc2_hitch2::Scope hitchTotal("terrain.island");
    if (w <= 0 || h <= 0) return 0;
    if (!target) mc2::ground_last::drain();   // a second ground of the same frame: the first one's colour goes out before its buffers are rewritten

    using clk = std::chrono::steady_clock;
    auto usSince = [](clk::time_point t0){ return std::chrono::duration<double, std::micro>(clk::now() - t0).count(); };
    const clk::time_point tTotal0 = clk::now();
    const bool perf = terrainPerfGateRequested();
    double us_fence_wait = 0.0;   // deferred retire (beginFrame wait) OR inline wait under the killswitch

    // Pull this frame's LOD0 patch list + shared params from the GL terrain path.
    Mc2TerrainTier1Feed feed{};
    bool gotFeed;
    { ZoneScopedN("VKIsl.Terrain.GetFrameFeed"); mc2_hitch2::Scope hs("terrain.feed");
      if (reflectedFeed) { feed = *reflectedFeed; gotFeed = true; }
      else gotFeed = mc2_terrain_tier1_get_frame_feed(&feed); }
    if (!gotFeed) { setFallback("no_terrain_feed"); return 0; }
    if (!target && mc2vk::rt::scene::demanded()) {   // sample the current surface only when a ray consumer needs it
        mc2vk::rt::scene::TerrainSource rt;
        rt.mapSide = feed.mapSide;
        rt.halfMap = feed.halfMap;
        rt.heights = feed.heightCpu;
        rt.fine = feed.visualSide > 0 ? feed.visualHeightCpu : nullptr;
        rt.visualSide = feed.visualSide;
        rt.displaceFar = feed.visualDisplaceFar;
        rt.heightVersion = feed.heightVersion;
        rt.visualVersion = feed.visualHeightVersion;
        mc2vk::rt::scene::noteTerrain(rt);
    }
    if (!target && (!feed.patches || feed.patchCount == 0)) { setFallback("no_lod0_patches"); return 0; }
    if (feed.mapSide <= 0) { setFallback("bad_mapside"); return 0; }

    bool islandReady;
    { ZoneScopedN("VKIsl.Terrain.EnsureReady"); mc2_hitch2::Scope hs("terrain.ensure_ready"); islandReady = supplied || ensure_island_ready(w, h); }
    if (!islandReady) return 0;
    TerrainIsland* s = supplied ? supplied : parkedIsland();
    if (!s || s->disabled || !s->inited) return 0;

    const unsigned long f0b = g_forbidden.glGetTexImage;
    const unsigned long f0c = g_forbidden.glReadPixels;

    const clk::time_point tStage0 = clk::now();

    // Snapshot the height field (only re-copies when the feed version changes).
    { ZoneScopedN("VK-terrain-interop-height");   // VK-FLIP-FIELD-REPORT-1: GL->VK height copy
    mc2_hitch2::Scope hs("terrain.height");
    if (!snapshot_height(s, feed)) { setFallback("height_snapshot_failed"); return 0; } }
    mc2_hitch2::Scope copiesScope("terrain.copies");

    // VK-FLIP-FIELD-REPORT-1: atlas + per-frame shadow-map interop copies grouped in
    // one coarse zone (colormap/cement copy-once; static copy-once-per-generation since
    // VK-SHADOW-COPY-ONCE-1; dyn shadow copy-per-frame).
    // VK-TERRAIN-STAGING-PERF-1: per-step sub-timers inside the copies zone.
    {
    ZoneScopedN("VK-terrain-interop-copies");
    // COLORMAP-BASE: copy-once import of the GL colormap atlas (no-op once imported;
    // no-op while the atlas isn't built -> FS falls back to olive). Must run while the
    // GL context is current (this entry point is called on the GL/render thread).
    mc2_hitch2::Scope hsImp("copies.imports");
    if (s->planar) {
        if (!borrow_terrain_images(s)) return 0;
    } else {
        import_colormap(s, feed);
        import_cement(s, feed);
        import_shore_mask(s, feed);
        import_materials(s);
        import_forest_mask(s);
        import_concrete_detail(s);
        import_grass_albedo(s);
        import_matnormal(s, feed);
        import_baked_detail(s);
        import_litter(s);
    }
    snapshot_cement(s, feed);

    // VK-TERRAIN-VISUALDISPLACE-FAR-1: version-gated mission-load snapshot of the 4x
    // visual-height bake (no-op unless the sub-gate armed the feed fields AND the bake
    // version changed). Fail-soft: not-ready -> UBO visualMode forced 0 (undisplaced).
    hsImp.end();
    if (!s->cliffLayout && feed.visualHeightCpu) {
        mc2_hitch2::Scope hsVis("copies.visualHeight");
        snapshot_visual_height(s, feed);
    }

    { mc2_hitch2::Scope hsBss("copies.bindStaticShadow"); bind_static_shadow(s,feed); }
    mc2_hitch2::Scope hsMask("copies.maskDescriptors");
    const auto mask=s->staticVisibilityExternalView;
    const auto treeFree = reinterpret_cast<VkImageView>(mc2_vk_shadow_island_get_tree_free_mask_view());
    if (mask!=s->staticVisibilityBoundView || treeFree!=s->treeFreeVisibilityBoundView) {
        s->staticVisibilityBoundView=mask;
        s->treeFreeVisibilityBoundView=treeFree;
        write_descriptors(s);
    }
    // LOCAL-LIGHTS-2: the local-light shadow atlas appears once per session (binding 19).
    if (const auto atlas=reinterpret_cast<VkImageView>(mc2_vk_shadow_island_get_local_atlas_view()); atlas!=s->localShadowBoundView) {
        s->localShadowBoundView=atlas;
        write_descriptors(s);
    }

    hsMask.end();
    } // texture imports and shadow-mask binding
    copiesScope.end();

    // CPU staging cost so far (copies + snapshots); the per-parity UBO fill below is
    // added after the beginFrame wait so stageUs never absorbs the deferred retire.
    const double usStagePre = usSince(tStage0);

    // Per-frame data goes into the engine frame ring BEFORE beginFrame (a ring failure after it could strand the fence; the ring slot belongs to the
    // frame, not to the parity, so staging here races nothing): the per-patch dynamic UBO and the light pool + grid spans.
    mc2vk::VulkanContext& rctx = mc2vk::getOrCreateEngineVulkanContext();
    const uint32_t patchCount = feed.patchCount;
    const mc2vk::FrameAlloc uboSpan = rctx.frameAlloc(sizeof(TerrainFrameUBO));
    int32_t vkPoolLights = feed.numPoolLights;
    int32_t vkGridDim    = feed.lightGridDim;
    mc2vk::FrameAlloc lpSpans[3];
    if (!uboSpan || !stage_light_pool(s, feed, vkPoolLights, vkGridDim, lpSpans)) { setFallback("frame_ring_alloc_failed"); return 0; }
    // With the gate on, vkGridDim == kDim means stage() built the GPU grid this frame; with it off, it is the CPU grid's dim and minInv is stale or 0.
    if (!target && mc2::battlebench::output && vkGridDim == mc2vk::LightLists::kDim && mc2::gate::get<"MC2_LIGHT_GRID">()) {
        static float lastCell = 0.0f;
        const float cell = 1.0f / s->lightLists.minInv[2];
        if (light_grid_row_due(cell, lastCell)) {
            char line[160];
            const int len = std::snprintf(line, sizeof line,
                "{\"type\":\"light_grid\",\"frame\":%llu,\"cell\":%.9g,\"lights\":%d}\n",
                static_cast<unsigned long long>(mc2::battlebench::frame), cell, vkPoolLights);
            if (len > 0 && len < static_cast<int>(sizeof line)) {
                std::fputs(line, mc2::battlebench::output);
                lastCell = cell;
            }
        }
    }


    // VK-TERRAIN-FENCE-DEFER-1 (water-pilot template): begin the shared-slot frame
    // BEFORE the per-frame UBO staging. The slot-fence wait inside beginFrame IS the
    // deferred retire of the submit that last used this parity slot, and it protects
    // everything indexed [par] below: the dynamic UBO, the descriptor set, and the
    // command buffer.
    const clk::time_point tFence0 = clk::now();
    // GPU-FRONTIER-1: engine frame slot; the wait covers the previous terrain run AND the previous overlay at this slot (both draw through set[par],
    // which is rewritten below). The scene clear and the overlay keep their own tickets.
    const uint32_t par = rctx.frameContext().slot;
    // Both submits signal the graphics timeline: the later ticket covers the earlier one, including repeated calls in this frame.
    const auto slotTicket = mc2vk::GpuTicket::both(s->submitted[par], s->ovlSubmitted[par]);
    { ZoneScopedN("VKIsl.Terrain.FenceWait"); mc2::battlebench::WaitScope gpuWait1(mc2::battlebench::WaitGpuMainNs);   // VK-ISLAND-TRACY-1: deferred retire of the slot
      if (!vk_island_util::waitStrike(s->waitStrikes, s->disabled,
              rctx.wait(slotTicket, 5000000000ull, "terrain submission slot"), "VK_TERRAIN_ISLAND")) {
          setFallback("submission_slot_timeout"); vlog("[VK_TERRAIN_ISLAND] LOUD: submission slot wait timed out (5 s); skipping this frame, will retry next frame."); return 0;
      } }
    us_fence_wait = usSince(tFence0);
    refresh_biased_samplers(s);
    if (s->cliffLayout) snapshot_visual_height(s, feed);
    s->setBoundFrame[par] = rctx.frameContext().frame;
    bool moverBound;
    { ZoneScopedN("VKIsl.Terrain.BindMoverShadow"); mc2_hitch2::Scope hs("terrain.bind_mover_shadow"); moverBound = mc2vk::bindMoverShadowDescriptors(s->device,s->set[par],&s->moverStamp[par]); }
    if (!moverBound) { setFallback("mover_receiver_unavailable"); s->disabled=true; return 0; }
    if (!bind_environment(s,par)) { setFallback("environment_slice_unavailable"); s->disabled=true; return 0; }
    const auto views = watchedViews(s);
    if (s->descriptorsDirty[par] || s->boundTextures[par]!=views) {
        ZoneScopedN("VKIsl.Terrain.WriteDescriptors"); mc2_hitch2::Scope hs("terrain.write_descriptors");
        write_descriptors(s,static_cast<int>(par)); s->boundTextures[par]=views;
    }

    const clk::time_point tUboFill0 = clk::now();

    // Common frame data is staged once; only vertex patch constants vary per draw.
    TerrainFrameUBO common{};
    fill_frame_ubo(s, feed, Mc2TerrainTier1Patch{}, vkPoolLights, vkGridDim, common);
    // TERRAIN-CLIFF-DISPLACE S1: the amplitude rides in the unused _csmPad0 word (float bits; 0 = off: the fine mesh and POM unchanged).
    // 0 also when the rock height is not bound (fallback, pending upload, Low preset) or no dense mesh can draw (the POM share would drop).
    const float cliffAmp = target ? 0.0f : cliffDisplaceAmp(s, feed, common.concreteDetail);
    common._csmPad0 = std::bit_cast<int32_t>(cliffAmp);
    std::memcpy(uboSpan.ptr, &common, sizeof(common));
    // Resolve on the render owner, before record_terrain copies a deferred plan.
    // A miss uses generic immediately, even when readiness changes mid-compile.
    const auto specBegin = std::chrono::steady_clock::now();
    mc2_hitch2::Scope specScope("terrain.spec");
    auto specKey = mc2::terrain::terrainSpecKey(common, target != nullptr,
        {static_cast<uint32_t>(s->colorRes->format), static_cast<uint32_t>(s->normalRes->format), static_cast<uint32_t>(s->depthRes->format)},
        RenderCore::sceneDebugShaderActive());
    specKey.groundMask = s->groundMask;
    const auto sunTlas = target ? nullptr : mc2vk::rt::scene::sunShadowTlas();
    if (sunTlas && s->sunPipe && feed.shadowsEnabled) {
        mc2_hitch2::Scope bakeSunScope("terrain.bakeSun");
        mc2vk::rt::scene::bakeTerrainSun(feed, s->heightBuf.get(), s->visualHeightReady ? s->visualHeightBuf.get() : VK_NULL_HANDLE);
    }
    const bool useSun = sunTlas && s->sunPipe && mc2vk::rt::scene::writeSunCutouts(s->sunSets[par]);
    s->sunSet = VK_NULL_HANDLE;
    if (useSun) {
        s->sunSets[par].writeTlas(s->device, 0, sunTlas);
        s->sunSet = s->sunSets[par].set();
    }
    const bool cut = s->cliffReady && s->cliffVisible && !s->depthPipe;
    const auto frag = cut ? s->scans.cutFrag[useSun].get() : useSun ? s->sunFrag.get() : s->frag.get();
    const TerrainPipelineRecipe specRecipe{s->device, s->vert.get(), frag, s->playout.get(),
        s->colorRes->format, s->normalRes->format, s->depthRes->format, common.csmDebugMode, target != nullptr, false, rctx.tracker().frameNo(),
        s->materialCache != nullptr, false, target == nullptr && static_cast<bool>(s->depthPipe), rctx.driverId(), s->groundMask};
    auto& variants = cut ? s->cutVariants[useSun] : useSun ? s->sunVariants : s->specVariants;
    const auto launch = [](auto work) {
        // Use the affinity-limited, below-normal replay pool. Independent
        // async tasks for main and reflection would bypass its CPU reserve.
        std::packaged_task task(std::move(work));
        auto future = task.get_future();
        if (!mc2vk::warm::trySpecialization(std::packaged_task<void()>(std::move(task))))
            return decltype(future){};
        return future;
    };
    const auto* variant = variants.select(specKey, mc2::gate::get<"MC2_TERRAIN_SPEC">(),
        [specRecipe, specKey] {
            const auto begin = std::chrono::steady_clock::now();
            auto pipe = build_terrain_pipeline(specRecipe, &specKey);
            vlog("[TERRAIN_SPEC] compile view=%s key=%llu cache=%d ok=%d ms=%.3f", specRecipe.planar ? "reflection" : "main",
                static_cast<unsigned long long>(specKey.bits), static_cast<int>(specRecipe.cache), static_cast<bool>(pipe), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
            return pipe;
        }, [&rctx](mc2vk::OwnedPipeline&& pipe) { rctx.retire(std::move(pipe)); },
        launch);
    // A baked reflection is kept: recorded while Metal still waits for the specialised pipeline, it would stay without terrain.
    if (target && target->useTargetView && !variant &&
        (rctx.driverId() == VK_DRIVER_ID_MESA_KOSMICKRISP || rctx.driverId() == VK_DRIVER_ID_MOLTENVK))
        return 0;
    s->specSelected = variant ? variant->get() : cut ? s->scans.ground[useSun].get() : (useSun ? s->sunPipe.get() : target ? s->planarPipe.get() : s->pipe.get());
    // MC2_TERRAIN_LEAN: one pipeline per ground class (spec constant 41), selected like the full one; null until compiled (the full shader draws meanwhile).
    for (auto& pipe : s->leanSelected) pipe = VK_NULL_HANDLE;
    if (const int leanMode = mc2::gate::get<"MC2_TERRAIN_LEAN">(); leanMode != 0 && !target && !cut && specKey.valid() && variant) {
        s->leanRayed = mc2vk::rt::scene::sunMoversDemanded();
        const lean::Classes& classes = lean::classes(s->leanRayed);
        for (uint32_t c = 0; c < classes.size(); ++c) {
            const auto leanKey = specKey.asLean(static_cast<int>(classes[c] | (leanMode == 2 ? lean::kTint : 0u)));
            const auto* lv = (useSun ? s->leanSunVariants : s->leanVariants)[c].select(leanKey, true,
                [specRecipe, leanKey] {
                    auto pipe = build_terrain_pipeline(specRecipe, &leanKey);
                    vlog("[TERRAIN_LEAN] compile key=%llu lean=%d ok=%d", static_cast<unsigned long long>(leanKey.bits), leanKey.lean(), static_cast<bool>(pipe));
                    return pipe;
                }, [&rctx](mc2vk::OwnedPipeline&& pipe) { rctx.retire(std::move(pipe)); }, launch);
            if (lv) s->leanSelected[c] = lv->get();
        }
    }
    s->stripSelected = VK_NULL_HANDLE;
    if (s->cliffReady && s->cliffVisible) {
        const bool list = s->cliffList;
        auto recipe = specRecipe;
        recipe.headland = true;   // the join band keeps the full ground shader (no TRIM), like the unspecialised strip
        recipe.vert = s->scans.vert.get();
        recipe.frag = s->scans.stripFrag[list].get();
        const auto* strip = s->stripVariants[list].select(specKey, mc2::gate::get<"MC2_TERRAIN_SPEC">(),
            [recipe, specKey] { return build_terrain_pipeline(recipe, &specKey); },
            [&rctx](mc2vk::OwnedPipeline&& pipe) { rctx.retire(std::move(pipe)); }, launch);
        if (strip) s->stripSelected = strip->get();
    }
    // Fable 12-16 (perf-3ms review section 5): the log read specVariants.compiling() even when the sun table was selected.
    if (s->specLoggedKey != specKey.bits || s->specLoggedPipe != s->specSelected || s->specLoggedCompiling != variants.compiling()) {
        vlog("[TERRAIN_SPEC] select frame=%llu view=%s key=%llu formats=%u,%u,%u pipeline=%llu specialized=%d compiling=%d select_us=%.3f",
            static_cast<unsigned long long>(g_mc2RenderFrame), s->planar ? "reflection" : "main", static_cast<unsigned long long>(specKey.bits),
            static_cast<unsigned>(s->colorRes->format), static_cast<unsigned>(s->normalRes->format), static_cast<unsigned>(s->depthRes->format),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(s->specSelected)), variant != nullptr, variants.compiling(),
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - specBegin).count());
        s->specLoggedKey = specKey.bits; s->specLoggedPipe = s->specSelected;
        s->specLoggedCompiling = variants.compiling();
    }
    // PERF-54 residual (plans/PERF-54-mission-start-terrain-state-1217.md): a terrain-only +1.8 ms state at the SAME drawn camera at mission
    // start, ended only by a camera cut. One bench row per main-view frame with the pipeline choice and the cull/LOD inputs, so a slow and a
    // fast launch can be diffed frame by frame. Diagnostic only (MC2_DIAG_TAGS=TERRAIN_STATE); nothing reads it back.
    static const bool stateRow = mc2_diag::tagRequested("TERRAIN_STATE");
    if (stateRow && !target && mc2::battlebench::output) {
        uint32_t lod[4] = {}, skirts = 0, morphs = 0, stitched = 0, displaced = 0;
        uint64_t quads = 0;
        for (uint32_t i = 0; i < patchCount; ++i) {
            const auto& p = feed.patches[i];
            ++lod[p.lodStep <= 1 ? 0 : p.lodStep <= 2 ? 1 : p.lodStep <= 4 ? 2 : 3];
            quads += static_cast<uint64_t>(p.quadCountX) * static_cast<uint64_t>(p.quadCountY);
            skirts += p.skirtDepth > 0.0f && p.skirtEdgeMask != 0;
            morphs += p.morph != 0;
            stitched += p.edgeStitch != 0;
            displaced += p.visualMode != 0;
        }
        char line[512];
        const int len = std::snprintf(line, sizeof line,
            "{\"type\":\"terrain_state\",\"frame\":%llu,\"key\":%llu,\"sun\":%d,\"matcache\":%d,\"specialized\":%d,\"compiling\":%d,\"patches\":%u,"
            "\"lod\":[%u,%u,%u,%u],\"quads\":%llu,\"skirts\":%u,\"morph\":%u,\"stitch\":%u,\"displaced\":%u,\"cam\":[%.1f,%.1f,%.1f]}\n",
            static_cast<unsigned long long>(mc2::battlebench::frame), static_cast<unsigned long long>(specKey.bits), useSun ? 1 : 0, s->materialCache != nullptr ? 1 : 0,
            variant != nullptr ? 1 : 0, static_cast<int>(variants.compiling()), patchCount, lod[0], lod[1], lod[2], lod[3],
            static_cast<unsigned long long>(quads), skirts, morphs, stitched, displaced,
            feed.cameraPosMC2[0], feed.cameraPosMC2[1], feed.cameraPosMC2[2]);
        if (len > 0 && len < static_cast<int>(sizeof line)) std::fputs(line, mc2::battlebench::output);   // one fputs: shared stream
    }

    specScope.end();
    { mc2_hitch2::Scope syncScope("terrain.syncRing");
    sync_ring_bindings(s, par, uboSpan, common, lpSpans); }
    if (mc2_terrain_feed_observation_enabled()) {
        // Preserve the observation boundary's expanded legacy feed for exact A/B.
        std::vector<TerrainFrameUBO> expanded(patchCount, common);
        for (uint32_t i = 0; i < patchCount; ++i) {
            const auto& p = feed.patches[i];
            auto& u = expanded[i];
            u.blockOriginX = p.blockOriginX; u.blockOriginY = p.blockOriginY;
            u.quadCountX = p.quadCountX; u.quadCountY = p.quadCountY;
            u.edgeStitch = static_cast<int32_t>(p.edgeStitch);
            u.visualMode = resolveVisualMode(p, s->visualHeightReady && feed.visualSide > 1);
            u.skirtDepth = p.skirtDepth;
        }
        const uint64_t imported[] = {s->heightVersionCopied, s->cementVersionCopied, s->visualHeightVersionCopied,
            s->colormapVersionImported, s->cementVersionImported, s->shoreMaskVersionImported,
            s->materialSurfaceVersion, s->matNormalVersionImported};
        mc2_terrain_feed_dump_consumed(&feed, g_mc2RenderFrame, w, h, {reinterpret_cast<const uint8_t*>(expanded.data()),
            expanded.size() * sizeof(TerrainFrameUBO)}, vkPoolLights, vkGridDim, imported);
    }
    g_health.stageUs = usStagePre + usSince(tUboFill0);
    g_health.patchRecords = patchCount;

    // ---- Item-4: terrain is the native first owner — no GL->VK semaphore handoff.
    // BeginFrame on color0 only supplies the cb parity + submit fence (CPU ordering);
    // normal/depth need no per-frame sync object (this pass CLEARs and writes them,
    // downstream native islands chain Vulkan-owned). The old hybrid arm
    // (BeginFrame x3 + glInteropSignalToVk x3 + vk2gl signal sems + glInteropWaitFromVk)
    // was deleted. VK-TERRAIN-FENCE-DEFER-1: beginFrame is HOISTED above the UBO fill.
    TerrainCacheBake cacheBake;
    if (!target && s->materialCache) cacheBake = terrainCacheUpdate(s, feed, common, par);
    // Quiet: this frame baked no tile and no cache input moved since the last one; only then is the ground what the look change asked for.
    static uint64_t s_lastInputChanges = 0;
    const uint64_t inputChanges = terrainCacheInputChanges(s);
    const bool cacheQuiet = !cacheBake && inputChanges == s_lastInputChanges;
    if (!target) s_lastInputChanges = inputChanges;
    const clk::time_point tRender0 = clk::now();
    ZoneNamedN(zTerrRec, "VK-terrain-record-submit", true);   // VK-FLIP-FIELD-REPORT-1: CPU record+queue-submit (to fn return)
    // TERRAIN-HIRES-NEAR-DIAG: diagonal-fitted mode-1 meshes are keyed to one bake; a rebake (rare) drops them.
    const bool diagLive = diag_meshes_live(s, feed);
    if (diagLive && s->diagPatchVersion != feed.visualHeightVersion) {
        if (!s->diagPatchCache.empty() || !s->densePatchCache.empty()) {
            mc2vk::getOrCreateEngineVulkanContext().waitIdle("terrain_diag_patch_rebake");
            s->diagPatchCache.clear(); s->densePatchCache.clear();
        }
        s->diagPatchVersion = feed.visualHeightVersion;
    }
    // H8: cached per-patch records. A patch is re-resolved only when its feed record changed or the external key below changed
    // (the inputs resolveVisualMode and the mesh lookups read besides the patch itself); the order is rebuilt only when the camera
    // or a patch changed. (distance, index) is a strict total order, so the result equals a full rebuild.
    if (!s->recordCache) s->recordCache = std::make_shared<TerrainRecordState>();
    TerrainRecordState& rec = *static_cast<TerrainRecordState*>(s->recordCache.get());
    const bool visualReady = s->visualHeightReady && feed.visualSide > 1;
    uint64_t cacheKey = (visualReady ? 1ull : 0ull) | (diagLive ? 2ull : 0ull)
        | (diagLive ? (static_cast<uint64_t>(feed.visualHeightVersion) << 2) : 0ull);
    // TERRAIN-CLIFF-DISPLACE S1: the dense selection moves with the camera; its key re-resolves the patches when it changes.
    static thread_local CliffDenseFrame cliff;
    cliff.words.clear();
    if (cliffAmp > 0.0f && diagLive) {
        mc2_hitch2::Scope cliffScope("terrain.cliffDense");
        refresh_cliff_dense(s, feed);
        if (const uint64_t cliffKey = select_cliff_dense(s, feed, visualReady, cliff)) {
            cacheKey ^= cliffKey * 0x9E3779B97F4A7C15ull;
            // The log has its own key: which blocks are dense and whether the smallest corner weight is 0, between, or 63 (the corner weights move every frame).
            const uint64_t logKey = (cliff.shape * 4 + (cliff.minWeight == 0 ? 0u : cliff.minWeight >= 63 ? 2u : 1u)) | 1u;
            if (logKey != s->cliffDenseLoggedKey) {
                s->cliffDenseLoggedKey = logKey;
                vlog("TERRAIN-CLIFF-DISPLACE: %u dense LOD0 blocks, %llu triangles (the fine mesh draws %llu there), amp %.1f wu, smallest corner weight %d of 63.", cliff.blocks,
                     static_cast<unsigned long long>(cliff.tris), static_cast<unsigned long long>(cliff.fineTris), cliffAmp, cliff.minWeight);
            }
        }
    }
    {
        ZoneScopedN("VKIsl.Terrain.RecordCache");
        mc2_hitch2::Scope recCacheScope("terrain.recordCache");
        rec.cache.update(std::span<const Mc2TerrainTier1Patch>(feed.patches, patchCount), cacheKey, feed.cameraPosMC2[0], feed.cameraPosMC2[2],
            [&](const Mc2TerrainTier1Patch& pr, TerrainDraw& d) {
                // TERRAIN-HIRES-NEAR-1: mode 1 (LOD0) draws a 4x-density mesh whose local offsets are
                // in bake (fine) units; uint16 indices cap it at 255x255 verts, else fall back to mode 2.
                mc2_hitch2::Scope patchScope("terrain.patchMesh");
                const size_t idx = static_cast<size_t>(&pr - feed.patches);
                if (idx < cliff.words.size() && cliff.words[idx] != 0) {   // TERRAIN-CLIFF-DISPLACE S1: the dense mesh, with the block's own stitch, morph and skirt
                    d = TerrainDraw{};
                    d.patch = TerrainPatchConstants{pr.blockOriginX, pr.blockOriginY, pr.quadCountX, pr.quadCountY,
                        static_cast<int32_t>(pr.edgeStitch), cliff.words[idx], pr.skirtDepth, static_cast<int32_t>(pr.morph)};
                    d.pm = cliff.meshes[idx];
                    if (pr.skirtDepth > 0.0f && pr.skirtEdgeMask != 0u) { d.sm = getOrBuildSkirtMesh(s, pr.quadCountX * 4, pr.quadCountY * 4, pr.lodStep); d.skirtMask = pr.skirtEdgeMask; }
                    return true;
                }
                const int32_t mode = resolveVisualMode(pr, visualReady);
                const int32_t meshQX = mode == 1 ? pr.quadCountX * 4 : pr.quadCountX;
                const int32_t meshQY = mode == 1 ? pr.quadCountY * 4 : pr.quadCountY;
                const PatchMesh* pm = (mode == 1 && diagLive)
                    ? getOrBuildPatch(s, meshQX, meshQY, pr.lodStep, feed.visualHeightCpu, feed.visualSide, pr.blockOriginX, pr.blockOriginY)
                    : getOrBuildPatch(s, meshQX, meshQY, pr.lodStep);
                if (!pm || pm->indexCount == 0) return false;
                d = TerrainDraw{};
                d.patch = TerrainPatchConstants{pr.blockOriginX, pr.blockOriginY, pr.quadCountX, pr.quadCountY,
                    static_cast<int32_t>(pr.edgeStitch), mode, pr.skirtDepth, static_cast<int32_t>(pr.morph)};
                d.pm = pm;
                if (pr.skirtDepth > 0.0f && pr.skirtEdgeMask != 0u) { d.sm = getOrBuildSkirtMesh(s, meshQX, meshQY, pr.lodStep); d.skirtMask = pr.skirtEdgeMask; }
                return true;
            },
            [&](const Mc2TerrainTier1Patch& p) {
                const float x = (p.blockOriginX + p.quadCountX * 0.5f) * 128.0f - feed.halfMap + feed.cameraPosMC2[0];
                const float y = feed.halfMap - (p.blockOriginY + p.quadCountY * 0.5f) * 128.0f - feed.cameraPosMC2[2];
                return x * x + y * y;
            });
    }
    const uint32_t dynOffs[4] = {static_cast<uint32_t>(uboSpan.offset), static_cast<uint32_t>(lpSpans[0].offset),
                                 static_cast<uint32_t>(lpSpans[1].offset), static_cast<uint32_t>(lpSpans[2].offset)};
    unsigned long drawn = 0, skirtDrawn = 0;
    mc2vk::VulkanContext::RecordFn record;
    { mc2_hitch2::Scope recordScope("terrain.recordTerrain");
    if (!record_terrain(s, rctx, par, w, h, dynOffs, rec, drawn, skirtDrawn, record, target, std::move(cacheBake), &feed)) { setFallback("record_failed"); s->disabled = true; return 0; } }
    if (!target) g_sceneClearedRenderFrame = g_mc2RenderFrame + 1u;   // main-view clear only; set after record_terrain, which reads it
    if (target) {
        target->ground = s->groundFrame;
        *reflectedRecord = std::move(record);
        return 1;
    }

    // Item-4: no GL<->VK semaphores. The recording runs at the next flush on a worker with the frame's other recorded islands; done() runs in reserved
    // order. Downstream native islands (prop/mech/water/post) chain Vulkan-owned resources in the same batch order.
    auto done = [s](bool ok) {
        if (ok) return;
        vk_render_pass_timer::Cancel(gos_render_pass_timer::Pass_TerrainChunk);
        setFallback("record_failed"); s->disabled = true;
    };
    { ZoneScopedN("VKIsl.Terrain.Submit");   // the reservation in the deferred submit batch
      if (rctx.submitRecorded(std::move(record), std::move(done), nullptr) != VK_SUCCESS) {
          s->groundLast[par].consume();   // no depth, no colour
          return 0;
      } }   // done(false) already disabled the island
    s->submitted[par] = rctx.tracker().now();

    // VK-TERRAIN-FENCE-DEFER-1: the inline retire wait is GONE — the submit's fence
    // (the shared parity-slot fence) is waited at the slot's next
    // vkImageResourceBeginFrame, i.e. the deferred retire that beginFrame above the
    // UBO fill already timed into us_fence_wait. Everything this frame's submit uses
    // is per-parity ([par]), write-once, or rare-write device-idle-guarded, so
    // nothing is rewritten before that wait. GPU-side ordering against downstream
    // islands/post/composite never depended on this CPU wait (same-queue submission
    // order + their command buffers' entry barriers).
    g_health.drawUs = usSince(tRender0);
    // VK-DRAW-PERF-1: resolve() is non-blocking (ring of pools, read >= 2 frames late, no WAIT_BIT).
    s->gpuTimer.resolve();

    // HARD assert: no COLOR-side readback fired on the co-write path (the height
    // snapshot uses glGetBufferSubData on an SSBO — that is NOT a color/tex readback
    // and does not touch these counters).
    const bool readbackFired =
        (g_forbidden.glGetTexImage != f0b) || (g_forbidden.glReadPixels != f0c);
    if (readbackFired) {
        vlog("FATAL: a color readback fired on the co-write path — failing frame + disabling.");
        setFallback("interop_did_readback"); s->disabled = true; return 0;
    }

    g_health.vkDraws = drawn + skirtDrawn;  // VK-TERRAIN-SKIRT: include skirt edge-strip draws
    ++g_health.usedVulkan;
    g_health.totalUs = usSince(tTotal0);
    static bool s_firstOk = false;
    if (!s_firstOk) {
        vlog("first TIER-1 in-place terrain GBuffer co-write: lod0Patches=%u drawn=%lu skirtDrawn=%lu "
             "(color(MRT0)+normal(MRT1 a=1.0)+depth co-written; no composite).",
             patchCount, drawn, skirtDrawn);
        s_firstOk = true;
    }
    // The test channel answers a look change once the rebuilt ground has been drawn on its settled pipeline for several distinct frames. Settled
    // also means no specialized pipeline is coming (switched off, key not specializable, compile failed); a frame cap ends the wait on a busy pool.
    namespace tl = mc2::options::tunelook;
    if (static uint32_t s_awaitFrame = ~0u; !supplied && !target && tl::g_awaitFrames > 0 && s_awaitFrame != g_mc2RenderFrame) {
        s_awaitFrame = g_mc2RenderFrame;
        const bool settled = cacheQuiet && !variants.compiling() && (variant || variants.failed() || !specKey.valid() || !mc2::gate::get<"MC2_TERRAIN_SPEC">());
        if (settled) --tl::g_awaitFrames;
        else tl::g_awaitFrames = tl::kSettleFrames;   // the frames must follow each other
        if (--tl::g_awaitCap <= 0) { tl::g_awaitFrames = 0; tl::g_awaitExpired = true; }
    }
    if (perf) {
        // [VK_TERRAIN_PERF] — water-style per-frame us breakdown (MC2_VK_TERRAIN_PERF).
        // record_submit_us = record + submit (+ inline fence wait under the killswitch);
        // fence_wait_us = the deferred retire (beginFrame wait) or the inline wait.
        mc2::fmt::print_err("[VK_TERRAIN_PERF] tier1=1 patches={:d} stage_us={:.1f} record_submit_us={:.1f} fence_wait_us={:.1f} island_total_us={:.1f}\n",
            mc2::fmt::as_u32(patchCount), g_health.stageUs, g_health.drawUs, us_fence_wait, g_health.totalUs);
        std::fflush(stderr);
    }
    return 1;
}

namespace mc2::ground_last {
static Order g_order;
static bool g_nextLast = false, g_behindAtStart = false;
static bool cardBehind() {   // still at work on the frame before
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    const uint64_t frame = ctx.tracker().frameNo();
    return frame > 1 && !ctx.isCompleteNow(ctx.tracker().frameTicket(frame - 1));
}
void open() {
    const int mode = mc2::gate::get<"MC2_GROUND_LAST">();   // 0 never, 1 while the card is behind, 2 always
    g_groundLastOpen = mode == 2 || (mode == 1 && g_nextLast);
    g_behindAtStart = mode == 1 && cardBehind();
}
// At close() the props of this frame are recorded. If the card has finished the frame before by now, it would have waited for them.
void close() {
    drain();
    g_groundLastOpen = false;
    const int mode = mc2::gate::get<"MC2_GROUND_LAST">();
    const uint64_t frame = mc2vk::getOrCreateEngineVulkanContext().tracker().frameNo();
    if (mode == 2) {
        static uint32_t frames = 0;
        if (++frames % 100 == 0) vlog("[GROUND_LAST] mode=2 frame=%llu ground colour waited for the props in %u of %u frames", static_cast<unsigned long long>(frame), g_groundHeld, frames);
        return;
    }
    if (mode != 1) return;
    static uint32_t told = 0, n = 0, late = 0;
    ++n; late += g_nextLast;
    const bool next = g_order.next(g_behindAtStart, cardBehind());
    if ((next != g_nextLast && told++ < 12) || n % 1024 == 0)
        vlog("[GROUND_LAST] frame=%llu next frame draws the ground %s; last in %u of %u frames", static_cast<unsigned long long>(frame), next ? "last" : "first", late, n);
    g_nextLast = next;
}
std::function<void(VkCommandBuffer)> peek() {
    TerrainIsland* s = parkedIsland();
    if (!s) return {};
    const auto frame = mc2vk::getOrCreateEngineVulkanContext().frameContext();
    return s->groundLast[frame.slot].peek(frame.frame);
}
void submitted() {
    TerrainIsland* s = parkedIsland();
    if (!s) return;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    const auto frame = ctx.frameContext();
    if (!s->groundLast[frame.slot].pending(frame.frame)) return;
    s->groundLast[frame.slot].consume();
    s->submitted[frame.slot] = ctx.tracker().now();   // the slot's draw buffer and set are in use up to here
}
void drain() {
    auto draws = peek();
    if (!draws) return;
    auto record = [draws](VkCommandBuffer cb) -> bool {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
        draws(cb);
        return vkEndCommandBuffer(cb) == VK_SUCCESS;
    };
    auto done = [](bool ok) { if (!ok) setFallback("ground_last_failed"); };   // costs this frame its ground colour; the terrain stays on
    if (mc2vk::getOrCreateEngineVulkanContext().submitRecorded(std::move(record), std::move(done), nullptr) == VK_SUCCESS) submitted();
}
bool attach(std::function<void(VkCommandBuffer)> more) {
    TerrainIsland* s = parkedIsland();
    if (!s) return false;
    const auto frame = mc2vk::getOrCreateEngineVulkanContext().frameContext();
    return s->groundLast[frame.slot].attach(frame.frame, std::move(more));
}
}  // namespace mc2::ground_last

extern "C" int mc2_vk_terrain_island_run(int w, int h) { return run_terrain(w, h); }
extern "C" int mc2_vk_terrain_island_run_feed(int w, int h, const Mc2TerrainTier1Feed* feed) {
    return feed ? run_terrain(w, h, nullptr, feed) : 0;
}

namespace mc2::waterplanar {
struct PlanarTerrain : TerrainIsland { TerrainView view; };
bool prewarmTerrain(std::unique_ptr<mc2vk::IslandState>& state, int w, int h) {
    if (!state) {
        auto fresh = std::make_unique<PlanarTerrain>();
        fresh->planar = true;
        fresh->groundMask = loadGroundMask;
        if (!init_island(fresh.get(), w, h)) { vlog("[VK_TERRAIN_ISLAND] planar prewarm: init_island failed (%dx%d); the reflection pipeline is built in the first frame", w, h); return false; }
        state = std::move(fresh);
    }
    Mc2TerrainTier1Feed feed{};
    if (!mc2_terrain_tier1_get_load_feed(&feed)) { vlog("[VK_TERRAIN_ISLAND] planar prewarm: no load feed"); return false; }
    auto* s = static_cast<PlanarTerrain*>(state.get());
    if (!snapshot_height(s, feed)) { vlog("[VK_TERRAIN_ISLAND] planar prewarm: height snapshot failed"); return false; }
    // The reflection view owns its own copies of these; their first run copied the visual-height bake (3 ms) in the first frame with water.
    snapshot_cement(s, feed);
    if (feed.visualHeightCpu) snapshot_visual_height(s, feed);
    return true;
}
bool prepareTerrain(std::unique_ptr<mc2vk::IslandState>& state, Target& target, mc2vk::VulkanContext::RecordFn& record) {
    if (!prewarmTerrain(state, target.w, target.h)) return false;
    auto* s = static_cast<PlanarTerrain*>(state.get());
    // This island never goes through ensure_island_ready: after a render scale change its scene pointers name freed resources (the pipeline
    // formats are read from them). Same formats: re-point; else decline, the caller rebuilds the reflection owners.
    if (s->sceneGen != mc2SharedSceneColorGeneration()) {
        VkImageResource* const color = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
        VkImageResource* const normal = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
        VkImageResource* const depth = mc2SharedSceneDepthGetResource();
        if (!color || !normal || !depth || color->format != s->sceneFmts[0] || normal->format != s->sceneFmts[1] || depth->format != s->sceneFmts[2]) return false;
        s->colorRes = color; s->normalRes = normal; s->depthRes = depth; s->sceneGen = mc2SharedSceneColorGeneration();
    }
    const auto rect = target.scissorNdc();
    if (!prepareTerrainView(s->view, target.mainWorldToClip, target.water, rect ? &*rect : nullptr)) return false;
    auto feed = s->view.feed();
    if (target.useTargetView) { feed.lightPoolMoverMax = 0; feed.lightPoolMoverDim = 0; }
    if (target.cameraPos) std::copy_n(target.cameraPos, 3, feed.cameraPosMC2);
    feed.shorelineWaterElev = target.water;
    return run_terrain(target.w, target.h, s, &feed, &target, &record) != 0;
}
}

// The shared scene's own clear. The terrain pass is the normal clear (CLEAR loadOps), but it does not run when the frame has no terrain (menu,
// loading, mech bay) or when it declines before recording, and every later island LOADs: without this the composite would show the previous frame.
// `g_sceneClearedRenderFrame` holds the render frame (plus one) of the last clear, so a frame the terrain pass already cleared is not cleared twice.
// Callers: the frame start when the last frame had no terrain, and the point right after the terrain flush (before any prop / mech draw).
// Records the clear of the shared scene (object-id zero, then the scene pass with no draws) into `cb`, ended. The terrain island and the
// pre-island path below share it.
static bool record_scene_clear(mc2vk::VulkanContext& cctx, VkCommandBuffer cb, int w, int h, const VkImageResource* colorRes,
                               const VkImageResource* normalRes, const VkImageResource* depthRes) {
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    { mc2_hitch2::Scope hs("clear.begin"); if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false; }

    // OBJECT-ID-1: the terrain island is the first owner of the shared scene images, so it zeroes the object-id image
    // (0 = invalid handle = background) once per frame; the prop island then writes real handles over it (LOAD pass).
    if (const VkImageResource* idRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_OBJECT_ID); idRes && idRes->image) {
        mc2_hitch2::Scope hsId("clear.idImage");
        record_object_id_clear(cb, idRes->image.get());
    }

    MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.SceneClear");
    { mc2_hitch2::Scope hs("clear.pass");
    terrain_begin_scene_pass(cctx, cb, w, h, g_prefixClearColor, colorRes->view.get(), normalRes->view.get(), depthRes->view.get(), depthRes->format);
    mc2vk::dynrender::end(cctx, cb); }
    gpuScope.end();
    mc2_hitch2::Scope hsEnd("clear.end");
    return vkEndCommandBuffer(cb) == VK_SUCCESS;
}

// The scene clear for a frame with no terrain before the terrain island exists (the intro movie and the main menu). It needs only the shared
// scene images and a command buffer, so the island, whose birth compiles every terrain pipeline (seconds on a cold pipeline cache), waits
// for the first terrain frame instead of delaying the first thing the player sees.
static int pre_island_scene_clear(int w, int h) {
    struct PreIslandClear : mc2vk::IslandState {
        mc2vk::OwnedCommandPool pool[mc2vk::kMaxFramesInFlight];
        VkCommandBuffer cb[mc2vk::kMaxFramesInFlight]{};
        mc2vk::GpuTicket submitted[mc2vk::kMaxFramesInFlight];
        int waitStrikes = 0;
        bool disabled = false, built = false;
    };
    if (!mc2vk::ensureEngineVulkanContext()) return 0;
    mc2vk::VulkanContext& cctx = mc2vk::getOrCreateEngineVulkanContext();
    // Parked in the context's slot, not a static: the context destroys it (after a device idle) ahead of the device, so the pools are
    // freed cleanly at shutdown and validation sees no leaked command pool.
    auto& slot = cctx.islandSlot(mc2vk::IslandSlot::PreIslandClear);
    if (!slot) slot = std::make_unique<PreIslandClear>();
    PreIslandClear& e = static_cast<PreIslandClear&>(*slot);
    if (e.disabled) return 0;
    if (!cctx.valid()) return 0;
    const VkImageResource* colorRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
    const VkImageResource* normalRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
    const VkImageResource* depthRes = mc2SharedSceneDepthGetResource();
    if (!colorRes || !normalRes || !depthRes) return 0;
    const VkDevice device = cctx.device();
    if (!e.built) {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.queueFamilyIndex = cctx.graphicsFamily();
        for (uint32_t i = 0; i < mc2vk::kMaxFramesInFlight; ++i) {
            if (!mc2vk::create(e.pool[i], device, [&](auto* h) { return vkCreateCommandPool(device, &pci, nullptr, h); })) { e.disabled = true; return 0; }
            VkCommandBufferAllocateInfo cai{};
            cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cai.commandPool = e.pool[i].get(); cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(device, &cai, &e.cb[i]) != VK_SUCCESS) { e.disabled = true; return 0; }
            mc2vk::nameCommandPoolAndBuffer(device, e.pool[i].get(), e.cb[i], "terrain.ext" + std::to_string(i));
        }
        e.built = true;
    }
    const uint32_t par = cctx.frameContext().slot;
    bool noDisable = false;   // the pre-island path never disables the scene; a stuck slot just skips this frame
    if (!vk_island_util::waitStrike(e.waitStrikes, noDisable, cctx.wait(e.submitted[par], 5000000000ull, "pre-island scene clear slot"), "VK_PRE_ISLAND_CLEAR")) return 0;
    vkResetCommandPool(device, e.pool[par].get(), 0);
    if (!record_scene_clear(cctx, e.cb[par], w, h, colorRes, normalRes, depthRes)) { e.disabled = true; return 0; }
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &e.cb[par];
    if (mc2vk::submitGraphics(si, VK_NULL_HANDLE) != VK_SUCCESS) { e.disabled = true; return 0; }
    e.submitted[par] = cctx.tracker().now();
    g_sceneClearedRenderFrame = g_mc2RenderFrame + 1u;
    return 1;
}

extern "C" int mc2_vk_scene_clear(int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    if (g_sceneClearedRenderFrame == g_mc2RenderFrame + 1u) return 1;
    if (!islandSlot()) { mc2_hitch2::Scope hs("clear.preIsland"); return pre_island_scene_clear(w, h); }
    { mc2_hitch2::Scope hs("clear.ensureReady"); if (!ensure_island_ready(w, h)) return 0; }
    TerrainIsland* s = parkedIsland();
    if (!s || s->disabled || !s->inited) return 0;

    mc2vk::VulkanContext& cctx = mc2vk::getOrCreateEngineVulkanContext();
    const uint32_t par = cctx.frameContext().slot;
    { mc2_hitch2::Scope hs("clear.wait");
    if (!vk_island_util::waitStrike(s->waitStrikes, s->disabled, cctx.wait(s->clearSubmitted[par], 5000000000ull, "scene clear slot"), "VK_TERRAIN_ISLAND")) { setFallback("clear_slot_timeout"); vlog("[VK_TERRAIN_ISLAND] LOUD: scene clear slot wait timed out (5 s); skipping this frame, will retry next frame."); return 0; } }
    VkCommandBuffer cb = s->cbuf[mc2vk::kMaxFramesInFlight + par];
    vkResetCommandPool(s->device, s->slotPool[mc2vk::kMaxFramesInFlight + par].get(), 0);
    { mc2_hitch2::Scope hs("clear.record");
    if (!record_scene_clear(cctx, cb, w, h, s->colorRes, s->normalRes, s->depthRes)) { setFallback("clear_record_failed"); s->disabled = true; return 0; } }
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    mc2_hitch2::Scope hsSubmit("clear.submit");
    if (mc2vk::submitGraphics(si, VK_NULL_HANDLE) != VK_SUCCESS) { setFallback("clear_submit_failed"); s->disabled = true; return 0; }
    s->clearSubmitted[par] = cctx.tracker().now();
    g_sceneClearedRenderFrame = g_mc2RenderFrame + 1u;
    return 1;
}

extern "C" void mc2_render_backend_terrain_region_health(
    int* vulkanAvailable, int* buildEnabled, const char** deviceName,
    unsigned long* attempted, unsigned long* usedVulkan, const char** fallbackReason,
    unsigned long* vkDraws,
    unsigned long* patchRecords, unsigned long* heightSnapshots,
    unsigned long* forbiddenGetTexImage, unsigned long* forbiddenReadPixels,
    double* stageUs, double* drawUs, double* totalUs) {
    if (vulkanAvailable)  *vulkanAvailable  = g_health.vulkanAvailable;
    if (buildEnabled)     *buildEnabled     = g_health.buildEnabled;
    if (deviceName)       *deviceName       = g_health.deviceName;
    if (attempted)        *attempted        = g_health.attempted;
    if (usedVulkan)       *usedVulkan       = g_health.usedVulkan;
    if (fallbackReason)   *fallbackReason   = g_health.fallbackReason;
    if (vkDraws)          *vkDraws          = g_health.vkDraws;
    if (patchRecords)     *patchRecords     = g_health.patchRecords;
    if (heightSnapshots)  *heightSnapshots  = g_health.heightSnapshots;
    if (forbiddenGetTexImage) *forbiddenGetTexImage = g_forbidden.glGetTexImage;
    if (forbiddenReadPixels)  *forbiddenReadPixels  = g_forbidden.glReadPixels;
    if (stageUs)          *stageUs          = g_health.stageUs;
    if (drawUs)           *drawUs           = g_health.drawUs;
    if (totalUs)          *totalUs          = g_health.totalUs;
}

