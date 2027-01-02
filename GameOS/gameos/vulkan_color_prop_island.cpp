// vulkan_color_prop_island.cpp — VK-P11 STATIC-PROP COLOR: the FIRST VK-native COLOR
// GEOMETRY region rendering REAL static-prop triangle geometry.
// Renders static props in Vulkan directly into the shared scene GBuffer.
// Shape:
//   - Borrows the shared engine VulkanContext; no private device.
//   - Uses the shared scene color0/normal/depth exportable images.
//   - Copies static-prop geometry once per map and stages visible instances per frame.
//   - Optional material/light feeds extend parity without changing the public health ABI.
//
// Built with the Vulkan renderer.
// =============================================================================



#include "gos_render.h"   // graphics::pump_loading_events
#include "load_scope.h"
#include <span>
#include <string_view>
#include <bit>
#include "../../mclib/battle_bench_wait.h"
#include "../../RenderCore/TemporalInputs.h"
#include "../../RenderCore/PropListRoute.h"
#include "../../RenderCore/TreeSmallTriTable.h"
#include "../../RenderCore/PropCullPlan.h"
#include "Gates/own/MC2_GROUND_LAST.h"
extern uint32_t g_mc2RenderFrame;   // mclib/tgl.cpp
#include <optional>
#include <volk.h>
#include "Gates/gate_cold.h"   // gate::get<>() and str<>()
#include "hitch_stats.h"
#include "vk_render_pass_timer.h"
#include "vk_gpu_profile.h"   // VK-GPU-ZONES: MC2_VK_GPU_SCOPE
#include "vk_water_planar.h"
#include "water_planar_props.h"

#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

#include "../../RenderCore/gpu_abi/GpuStaticPropInstance.h"  // single-source 112B instance record
#include "../../RenderCore/gpu_abi/GpuObjectLights.h"  // single-source per-object light record
#include "../../RenderCore/gpu_abi/GpuColorFrameUBO.h"  // single-source per-frame UBO
#include "gos_terrain_lighting.h"
#include "../../RenderCore/PropMaterialGpu.h"
#include "../../RenderCore/PropMaterialRows.h"
#include "../../RenderCore/PropRecordCache.h"
#include "vk_image_resource.h"
#include "vk_island_util.h"
#include "gos_visual_capture.h"      // mc2CaptureGaitFreezeActive() (extern "C")
#include "vk_one_shot.h"
#include "vulkan_context.h"
#include "vk_dynamic_rendering.h"
#include "vk_barrier_batch_vk.h"
#include "vulkan_shadow_island_live.h"   // geometry and color feed contracts
#include "gos_postprocess.h"
#include "gos_static_prop_registry.h"   // OBJECT-ID-1: getRecipeIndexForType
#include "gos_static_prop_batcher.h"
#include "../../RenderCore/TreeCanopy.h"
#include "../../code/job_system.h"
#include "meshoptimizer.h"
#include <array>
#include "../../shaders/include/canopy_math.hglsl"   // canopyDrawn
#include "Gates/canopy_status.h"
#include "Gates/preferences_values.h"   // runtimePreferences().useShadows
#include "Platform/DataPath.hpp"
#include "../../RenderWorld/RenderWorld.h"   // OBJECT-ID-1: IsObjectIdBufferEnabled, objectIdRawForStaticPropRecipe
#include "vulkan_color_prop_island.h"
#include "prop_lit_core.h"   // WINDOWS-1221: packFringeGlass
#include "../../mclib/anim_freeze.h"   // MC2_SMOKE_FREEZE_ANIM: tree sway holds still for pixel self-floors
#include "vk_rt_scene.h"
#include "ground_last.h"
#include "vulkan_ground_last.h"
#include "vk_rt_descriptors.h"
#include "vk_pipeline_registry.h"   // PERF-32: the props island enumerates its main-set pipelines at device init
#include "texture_decode.h"
#include "vk_texture_residency.h"
#include "vk_texture_pending.h"
#include "vk_vegetation_ground.h"
#include "vulkan_mover_shadow.h"
#include "Gates/render_options.h"
#include "../include/gameos.hpp"
#include "../../code/render_view.h"
#include "../../code/sim_tick_clock.h"
#include "vk_shared_gbuffer_gate.h"      // VK-P14 GATE-CONSOLIDATION-1 umbrella resolver
#include "vk_shared_light_feed.h"        // VK-LIGHTFEED-DEDUP-1: shared per-frame LightsData SSBO
#define MC2_VULKAN_SHARED_SCENE_COLOR_IMPL_ISLAND
#include "vulkan_shared_scene_color.h"   // TIER-1: fetch shared scene color/normal images
#define MC2_VULKAN_SHARED_SCENE_DEPTH_IMPL_ISLAND
#include "vulkan_shared_scene_depth.h"   // TIER-1: fetch shared scene depth (island accessors)

extern const float* gos_GetTerrainMVPMat4();   // live camera matrix (matrix diag only)
float mc2NightLightFactor();   // mclib/camera.cpp: 0 day/evening .. 1 full night

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cstdint>
#include <cstddef>   // offsetof (M2 layout asserts)
#include <vector>
#include <string>
#include <chrono>
#include <algorithm>
#include <tracy/Tracy.hpp>   // VK-FLIP-FIELD-REPORT-1: coarse per-region frame zones
#include "mc2fmt.h"
#include "vk_island_fail_policy.h"
#include "prop_array_buckets.h"
#include "../../RenderCore/EngineView.h"
const float* gos_GetObjectFixBMVPMat4();


namespace {

// Flips to 1 once init passes the context/shared-GBuffer readiness gates: a later failure is a build failure
// (vk_island_fail_policy.h), an earlier one retries next frame.
int g_propInitReachedBuild = 0;

// ---------------------------------------------------------------------------
// Health snapshot (mirrors the shadow island's).
// ---------------------------------------------------------------------------
struct ColorPropIslandHealth {
    int   vulkanAvailable = 0;
    int   buildEnabled    = 1;
    char  deviceName[256] = {0};
    unsigned long validationErrors = 0;
    unsigned long attempted   = 0;
    unsigned long usedVulkan  = 0;
    char  fallbackReason[256] = {0};
    unsigned long vkDraws     = 0;
    unsigned long instRecords = 0;   // color instances fed this frame
    unsigned long typeRuns    = 0;   // per-type instanced draws this frame
    unsigned long geomVerts   = 0;   // shared VBO verts copied once
    double stageInstUs = 0.0, drawUs = 0.0, totalUs = 0.0;
};
ColorPropIslandHealth g_health;

void setFallback(const char* reason) {
    std::strncpy(g_health.fallbackReason, reason ? reason : "",
                 sizeof(g_health.fallbackReason) - 1);
    g_health.fallbackReason[sizeof(g_health.fallbackReason) - 1] = '\0';
}

// Forbidden COLOR-readback counters (zero-copy invariant on the color surface).
struct InteropForbidden {
    unsigned long vkCmdCopyImageToBuffer = 0;  // color readback   (must be 0)
    unsigned long glGetTexImage          = 0;  // color CPU pull   (must be 0)
    unsigned long glReadPixels           = 0;  // color CPU pull   (must be 0)
};
InteropForbidden g_forbidden;

void vlog(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vk_island_util::vlogv("[VK_COLOR_PROP_ISLAND] ", fmt, ap);
    va_end(ap);
}

// MC2_VK_PROP_PERF — per-frame microsecond breakdown receipt ([VK_PROPS_PERF]
// line: stage/record-submit/fence-wait/total). Same class as MC2_VK_WATER_PERF.
bool propPerfGateRequested() {
    static int state = -1;
    if (state == -1) {
        state = mc2::gate::get<"MC2_VK_PROP_PERF">();
    }
    return state == 1;
}

std::string spv_dir() { return vk_island_util::spvDir(); }

VkShaderModule load_spv(VkDevice device, std::string_view path) {
    return vk_island_util::loadSpv(device, path, vlog);
}


// The per-frame std140 UBO (ColorFrameUBO) is single-sourced in
// RenderCore/gpu_abi/GpuColorFrameUBO.h; its generated block feeds both prop shaders.

const VkFormat kColorFmt = VK_FORMAT_R16G16B16A16_SFLOAT; // MainColor-compatible
const VkFormat kDepthFmt = VK_FORMAT_D32_SFLOAT;          // VK-owned (non-exported)
// Night light-pool SSBO: GpuTerrainLight is 48 B; 256 is the GL object pool cap.
const int          kMaxPoolLights = gos_terrain_lighting::kObjectPoolLights;

// Per-type packet (subset of GpuStaticPropPacket the draw loop needs).
struct TypeRun {
    uint32_t typeID;
    uint32_t firstPacket;
    uint32_t packetCount;
};

// GPU-driven props, CPU mirrors of the shader tables (color_prop_cull.comp.slang, prop_packet_vk.glsl). One packet row and one indirect command exist per
// (type run, packet, list); the compute pass writes each command's instanceCount.
struct PropPacketRow {
    int32_t layerOff, layerOn; float uvScaleX, uvScaleY; int32_t alphaTest, fringe, materialId, objectId;
};
static_assert(sizeof(PropPacketRow) == 32);
// The vertex+fragment push block (prop_packet_vk.glsl): the packet-row buffer's device address and the first row of the list one indirect call draws.
struct PropPacketPush { uint64_t rows; uint32_t base; uint32_t directIndex; };   // directIndex != 0: compaction skipped, slot = gl_InstanceIndex
static_assert(sizeof(PropPacketPush) == 16);
// Draw lists, in command-buffer order: opaque core (no-discard pipeline, early Z), alpha core, fringe, late fringe; each stage has a single-sided
// list (CULL_BACK, front-face lighting only) followed by a double-sided one (cull none, back-face lighting; the packet's material has kDoubleSided).
constexpr uint32_t kListOpaque = PropList::kOpaque, kListCore = PropList::kCore, kListFringe = PropList::kFringe, kListLate = PropList::kLate, kListDouble = PropList::kDouble, kListCount = PropList::kCount;   // layout lives in RenderCore/PropListRoute.h
struct PropRunRow { uint32_t first, count; uint32_t range[kListCount][2]; struct { uint32_t typeId, hasLeaves; } metadata; };   // range[list] = {start, n}
static_assert(sizeof(PropRunRow) == 80);
struct PropDrawCmd { uint32_t indexCount, instanceCount, firstIndex; int32_t baseVertex; uint32_t firstInstance; };
static_assert(sizeof(PropDrawCmd) == 20);
// tree_smalltri_cull.comp.slang push block: the viewport in pixels, the smallest triangle bound kept (pixels) and the HZB-active flag.
struct TriFilterPush { float viewW, viewH, minPx; uint32_t hzb; };
static_assert(sizeof(TriFilterPush) == 16);
constexpr float kTriFilterMinPx = 0.5f;
constexpr VkDeviceSize kPropCmdHeader = kListCount * 4;   // the list counts precede the commands

struct CanopyPass;
struct ColorPropIsland : mc2vk::IslandState {
    std::unique_ptr<CanopyPass> canopy;
    mc2vk::OwnedQueryPool coreStats[mc2vk::kMaxFramesInFlight];
    bool coreStatsRecorded[mc2vk::kMaxFramesInFlight]{};
    const ColorPropIsland* imageSource = nullptr; // main island; planar retires with it on resize
    bool disabled = false;
    int  waitStrikes = 0;
    bool inited   = false;
    bool useInterop = false;
    bool tier1    = false;   // TIER-1 in-place shared-GBuffer co-write
    bool t1_haveId = false;  // OBJECT-ID-1: the render pass carries the shared object-id attachment

    // ---- TIER-1: shared-GBuffer co-write objects (built over the SAME shared
    // color/normal/depth images the GL scene renders terrain into). ----
    // Borrowed (NOT owned) shared-image resources/views, fetched per-frame from the
    // shared-scene-color/-depth registries. Cached at init for the framebuffer build.
    struct VkImageResource* t1_colorRes  = nullptr;
    struct VkImageResource* t1_normalRes = nullptr;
    struct VkImageResource* t1_depthRes  = nullptr;
    struct VkImageResource* t1_idRes     = nullptr;   // OBJECT-ID-1: shared R32_UINT object-id image (MRT2); null when MC2_OBJECT_ID_BUFFER is off
    // VK-RUNG8-ITEM5: shared scene is VK-only (no GL interop view). Prop co-writes
    // direct-chain-native only; the former t1_*View handoff handles are deleted.

    int w = 0, h = 0;

    // Borrowed from the shared engine context (NOT owned).
    VkInstance       instance  = VK_NULL_HANDLE;
    VkPhysicalDevice phys      = VK_NULL_HANDLE;
    VkDevice         device    = VK_NULL_HANDLE;
    uint32_t         gfxFamily = UINT32_MAX;
    VkQueue          queue     = VK_NULL_HANDLE;
    VmaAllocator     allocator = VK_NULL_HANDLE;

    // Caster/color geometry (VK-owned copies of the shared static-prop VBO/IBO).
    uint32_t      vertexStride = 0;
    bool          geomUploaded = false;
    bool          canopyWaitsForSun = false;   // geometry went up without the canopy pass only because ray traced sun shadows were off
    bool          bufferRefused = false;   // a per-frame buffer was refused (device budget): the frame skips the draw, the island stays enabled

    std::vector<Mc2ShadowPacket> packets;
    std::vector<TypeRun>         typeRuns;
    // VK-FLIP-FIELD-REPORT-2 BLACK-FENCE FIX: per-packet (not per-type) albedo layer,
    // group-relative (same array as typeAlbedoLayer/typeAlbedoLayerOn). Indexed by
    // global packet index (same indexing as `packets` above). -1 = no texture.
    std::vector<int32_t>        packetLayerOff;
    std::vector<int32_t>        packetLayerOn;
    std::vector<int32_t>        packetMaterialIds;
    std::vector<uint8_t>        packetDoubleSided;   // per packet: its material has kDoubleSided (parallel to packetMaterialIds)
    bool authoredReady = false;
    unsigned authoredRetry = 0;
    std::array<uint32_t, 2> materialFeedKeys{};
    mc2::prop_buckets::GroupRetry retryOff, retryOn;   // a bucket whose upload failed or was dropped is imported again a few times per map, never every frame
    bool packetMaterialsReady = false;
    // FENCE-UVSCALE-1: per-packet UV sub-region scale, same indexing as
    // packetLayerOff/On above. Default 1.0 (no crop) until the feed populates
    // it -- matches GL's PerDrawEntry.uvScaleX/Y default (gos_static_prop_batcher.cpp
    // uvScaleXByPacket/uvScaleYByPacket init).
    std::vector<float>          packetUvScaleX;
    std::vector<float>          packetUvScaleY;

    // VK-PROP-FENCE-DEFER-1 (per-parity staging audit): the per-frame CPU-written
    // buffers the submit consumes are the instance SSBO, the frame UBO and the
    // LightsData SSBO — all become PER-PARITY-SLOT pairs, staged [par] AFTER the
    // hoisted beginFrame. Geometry vbo/ibo are upload-once (fresh buffers, latched);
    // layer tables + albedo arrays are map-load writes that run right after a
    // cp_end_oneshot inline fence wait (which retires ALL earlier submission-order
    // work on the queue) — safe by construction.
    // Per-frame data (UBO, instance rows, LightsData) lives in the engine frame ring; set[par] binds it with dynamic offsets (bindings 0, 1,
    // 4). ringBound[par][binding] = the ring buffer that binding of set[par] currently points at; a frame whose spans came from another buffer
    // (the ring grew), or a set rewritten by write_descriptors, is re-pointed after beginFrame retired the parity.
    VkBuffer      ringBound[mc2vk::kMaxFramesInFlight][9] = {};

    // VK-PROP-AMBIENT-IBL-1: per-frame copy of the live GL LightsData SSBO (binding 4,
    // Tier-1 only) so the vert shader's calc_light-style ambient sum reads the same
    // ObjectLights[] the GL prop VS does. wantLighting = tier1 (no separate gate --
    // this is a parity FIX, not a new opt-in feature).
    bool          wantLighting  = false;
    bool          lightingReady = false;   // LightsData copied this frame

    // VK-P11 STATIC-PROP MATERIAL: copy-once albedo 2D_ARRAY import + per-type layer
    // table + terrain sun. All optional (Tier-1 + MC2_VK_PROP_MATERIAL); fail-soft to
    // teal when unavailable (materialReady stays false).
    bool          wantMaterial   = false;   // MC2_VK_PROP_MATERIAL armed
    bool          materialReady  = false;   // albedo array imported this map
    uint32_t      albedoGlTexImported = 0;  // GL name last imported (re-import guard)
    uint32_t      albedoLayers = 0;
    VkDeviceSize  layerCapBytes = 0;
    VkDeviceSize  hotCapBytes = 0;
    uint32_t      mapGeneration = 0;        // bumped at every map change; consumers of the albedo arrays rebind on a change
    uint64_t alphaContentHash = 0;
    std::span<const float> hotCpu; // borrowed map table, also identifies profiled tree groups
    bool          hotReady = false;         // the hot-colour table was uploaded for the current map (cleared at a map change)

    // VK-P11 STATIC-PROP MATERIAL alpha-ON (class 1): second copy-once array import +
    // second per-type layer SSBO. Class-1 types (alpha-MIXED buildings) sample this
    // array with a 0.5 alpha-test discard (matches GL static_prop.frag). Fail-soft to
    // teal when unavailable (materialReadyOn stays false).
    bool          materialReadyOn = false;  // alpha-ON array imported this map
    uint32_t      albedoOnGlTexImported = 0;
    uint32_t      albedoOnLayers = 0;
    VkDeviceSize  layerOnCapBytes = 0;

    VkDescriptorSet   set[mc2vk::kMaxFramesInFlight] = {VK_NULL_HANDLE, VK_NULL_HANDLE};   // per parity slot (VK-PROP-FENCE-DEFER-1); set[i] binds ubo/inst/light[i]
    VkCommandBuffer   cbuf[mc2vk::kMaxFramesInFlight] = {VK_NULL_HANDLE, VK_NULL_HANDLE};   // allocated from `cpool`, freed with it
    VkCommandBuffer lateCbuf[mc2vk::kMaxFramesInFlight] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    mc2vk::GpuTicket lateSubmitted[mc2vk::kMaxFramesInFlight];   // timeline ticket of the slot's late-coverage submit (replaces the per-slot fence)
    mc2vk::GpuTicket submitted[mc2vk::kMaxFramesInFlight];   // per engine frame slot: the last core submit that used cbuf[slot], set[slot] and the slot's inputs
    // GPU-driven props: per parity slot, the packet rows (binding 15), the run table (16), the compacted instance slots (17) and the three indirect
    // draw lists with their counts (18). A slot's buffers are rewritten only after its submit and late-fringe fences were waited.
    struct PropGpu {
        mc2vk::OwnedBuffer pkt, run, compact, cmd;
        bool cmdsDispatched = false;   // the slot's commands were last overwritten by a compaction dispatch (PropList::decideCull)
        VkDeviceSize pktCap = 0, runCap = 0, compactCap = 0, cmdCap = 0;
        mc2vk::OwnedBuffer instances;
        VkDeviceSize instanceCap = 0;
        std::vector<uint8_t> instanceSnapshot;
        uint64_t instanceGeneration = 0;
        std::optional<PropRecordCacheKey> uploaded;
    };
    PropGpu gpu[mc2vk::kMaxFramesInFlight];
    PropTypeGeneration typeSource;
    uint64_t materialGeneration = 0, resourceGeneration = 0;
    PropRecordCacheKey recordKey{};
    std::optional<PropRecordCacheKey> recorded;
    uint64_t recordedTopology = 0;
    uint32_t listStart[kListCount + 1]{}, listCounts[kListCount]{};
    unsigned long cachedTypeRuns = 0;
    uint32_t planarRecordDiagnostics = 0;
    uint64_t cachedLeaves = 0;
    std::vector<PropPacketRow> pktScratch[kListCount];   // rows parallel to cmdScratch
    std::vector<PropRunRow> runScratch;
    std::vector<PropDrawCmd> cmdScratch[kListCount];   // indexed by kList*
    uint32_t drawIndirectLimit = 0xFFFFFFFFu; // device maxDrawIndirectCount; maxDrawCount is clamped to it
    // The late (alphaTest == 2) fringe draws, issued by the late pass after the main submit: the list's first row/command and its size.
    uint32_t lateStart[2] = {0, 0}, lateCount[2] = {0, 0};   // [0] single-sided, [1] double-sided
    bool lateDirect = false;   // the main pass of lateParity skipped compaction (its late draws read gl_InstanceIndex)
    uint32_t lateParity = 0, lateDynCount = 0, lateOffsets[4]{}, lateGroundOffsets[4]{};
    mc2vk::OwnedShaderModule cullShader;
    mc2vk::OwnedPipelineLayout cullLayout;
    mc2vk::OwnedPipeline cullPipe;
    mc2vk::OwnedShaderModule triFilterShader;   // PERF-TREES S5 (MC2_TREE_SMALLTRI_CULL): shortens tree packets' indirect index counts
    mc2vk::OwnedPipelineLayout triFilterLayout;
    mc2vk::OwnedPipeline triFilterPipe;
    mc2vk::OwnedBuffer triTable;   // uint2 per index-buffer triangle (see tree_smalltri_cull.comp.slang); main island only
    VkBuffer triTableBound[mc2vk::kMaxFramesInFlight] = {};
    uint64_t triFilterTris = 0, triFilterPackets = 0;

    // Owned objects are declared in creation order and released in reverse by the destructor, while the device is alive (the engine context releases the
    // parked island ahead of the device). An image is declared before its view so the view is released first.
    mc2vk::OwnedBuffer vbo, ibo;
    VkFormat t1_fmts[3]{VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};   // dynamic rendering: colour0, normal, object id (UNDEFINED when the id buffer is off)
    VkFormat t1_depthFmt = VK_FORMAT_UNDEFINED;
    mc2vk::OwnedPipeline planarCorePipe, planarOpaquePipe, planarFringePipe;
    mc2vk::OwnedPipeline planarCoreDblPipe, planarOpaqueDblPipe, planarFringeDblPipe;   // double-sided (cull none) variants
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    // PROP-ARRAY-BUCKETS: the alpha-OFF group's size buckets (binding 3 is an array of kMaxBuckets; an unused slot names bucket 0).
    std::array<mc2vk::ResidentTextureRef, mc2::prop_buckets::kMaxBuckets> albedoTexture;
    uint32_t albedoOffBuckets = 1;
    uint32_t albedoMemLoggedMap = ~0u;   // mapGeneration whose resident albedo bytes were logged
    bool descriptorsDirty[mc2vk::kMaxFramesInFlight]={};
    float boundAlbedoExtent[mc2vk::kMaxFramesInFlight][mc2::prop_buckets::kMaxBuckets][4]{};
    std::array<VkImageView,2 * mc2::prop_buckets::kMaxBuckets> boundTextures[mc2vk::kMaxFramesInFlight]{};   // binding 3[], binding 6[]
    struct MaskBinding {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkDescriptorBufferInfo info{};
        uint64_t generation = 0;
        uint32_t mapGeneration = 0;
    };
    MaskBinding boundMask[mc2vk::kMaxFramesInFlight]{};
    VkImageView boundObjectView[mc2vk::kMaxFramesInFlight]{};   // binding 14 last written with this view (null: copied from 24 or never written)
    uint32_t boundObjectViewMap[mc2vk::kMaxFramesInFlight]{};
    mc2vk::DescWriteStamp moverStamp[mc2vk::kMaxFramesInFlight]{};   // binding 24 of set[i]
    mc2vk::DescWriteStamp copy14Stamp[mc2vk::kMaxFramesInFlight]{};  // binding 14 copied from 24 (no object view)
    mc2vk::OwnedSampler albedoSamp;
    mc2vk::OwnedBuffer  layerBuf;         // per-type int layer SSBO
    // PROP-ARRAY-BUCKETS: the alpha-ON group's size buckets (binding 6 is an array of kMaxBuckets; an unused slot names bucket 0).
    std::array<mc2vk::ResidentTextureRef, mc2::prop_buckets::kMaxBuckets> albedoOnTexture;
    uint32_t albedoOnBuckets = 1;   // buckets of this map's alpha-ON group (slot 0 is the dummy before the import)
    mc2vk::OwnedSampler albedoOnSamp;
    mc2vk::OwnedBuffer  layerOnBuf;       // per-type int layer SSBO (class 1)
    mc2vk::OwnedBuffer  hotBuf;           // per-type hot-colour night emission colours (3 vec4 per type)
    mc2vk::ResidentTextureRef normalTexture, ormTexture;
    std::vector<mc2vk::ResidentTextureRef> propTextures;   // per-object maps, index = uPropTex[] slot
    uint32_t propTexSlots = 1;   // uPropTex[] length; 1 = per-object maps off (lowCost, or a device with tight sampler limits)
    mc2vk::OwnedSampler detailSampler, treeShadowSampler;
    float sampBias = 0.0f;   // mip bias the albedo / albedoOn / detail samplers were built with
    mc2veg::GroundLighting groundLighting;
    std::optional<Mc2GroundLightingFrame> lastGround;   // last terrain frame's offsets; see the run path
    bool groundMissing = false;
    uint32_t groundMissingFrames = 0;       // consecutive frames without a live terrain frame; stale offsets/copies are dropped past a short grace
    bool groundCopied[mc2vk::kMaxFramesInFlight] = {false, false};   // this parity's own ground-lighting set holds a copy from a live terrain frame
    mc2vk::OwnedBuffer materialBuf;
    mc2vk::OwnedShaderModule t1_vert, t1_frag, t1_sunFrag;
    // Trees receive the movers' ray traced sun shadow (mechs are RT-only): the colour pipelines again with color_prop_tier1_rt.frag and the sun TLAS set 2.
    // Index: 0 opaque, 1 opaque double-sided, 2 core, 3 core double-sided, 4 fringe, 5 fringe double-sided.
    mc2vk::OwnedPipeline t1_sunPipes[6];
    mc2vk::rt::RayQuerySet sunSets[mc2vk::kMaxFramesInFlight];
    bool sunReady = false;
    VkDescriptorSet sunSetNow = VK_NULL_HANDLE;   // this frame's TLAS + cutout set, or null (the plain pipelines draw)
    mc2vk::OwnedPipelineLayout playout;
    mc2vk::OwnedPipeline t1_pipe;         // colour pass at depth EQUAL, no depth write (after the core depth pre-pass), 2 outputs, no blend
    bool debugViewBuilt = false;   // a scene debug view was active when the tier-1 pipelines were built (color_prop_tier1.frag kDebugViewSpec)
    mc2vk::OwnedPipeline t1_opaquePipe;   // t1_pipe with the FS discards compiled out (kOpaqueOnly), so early Z runs
    mc2vk::OwnedPipeline t1_fringePipe;   // PROP-COVERAGE-1: depth test only, MRT0 alpha-blended, MRT1 masked
    mc2vk::OwnedPipeline t1_opaqueDepthPipe, t1_opaqueDepthDblPipe;   // opaque (bark) depth pre-pass; t1_opaquePipe/t1_opaqueDblPipe are the colour pass at depth EQUAL
    mc2vk::OwnedPipeline t1_depthPipe, t1_depthDblPipe;   // core depth pre-pass (kDepthOnly: colour masked, depth write); t1_pipe/t1_dblPipe are the colour pass at depth EQUAL
    mc2vk::OwnedPipeline t1_dblPipe, t1_opaqueDblPipe, t1_fringeDblPipe;   // the three above with cull none and back-face lighting (kTwoSided)
    mc2vk::OwnedCommandPool cpool;   // one-shot command buffers only (allocated and freed per use)
    mc2vk::OwnedCommandPool slotPool[mc2vk::kMaxFramesInFlight];   // per-slot pools for cbuf: vkResetCommandPool instead of per-cb reset
    mc2vk::OwnedCommandPool latePool[mc2vk::kMaxFramesInFlight];   // per-slot pools for lateCbuf
};

// The island lives in the engine context's slot: the context releases it ahead of the device whatever path ends the process.
std::unique_ptr<mc2vk::IslandState>& islandSlot() {
    return mc2vk::getOrCreateEngineVulkanContext().islandSlot(mc2vk::IslandSlot::ColorProp);
}
ColorPropIsland* parkedIsland() { return static_cast<ColorPropIsland*>(islandSlot().get()); }


// gpuReadHeavy: a host-written buffer the GPU reads many times per frame (the night pool, walked by every prop fragment) is written
// sequentially so VMA can place it in device-local, host-visible memory instead of system memory read across the bus.
bool make_buffer(ColorPropIsland* s, mc2vk::OwnedBuffer& out, VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible,
                 std::string_view name, int i0 = -1, int i1 = -1, bool gpuReadHeavy = false) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size ? size : 16; bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = hostVisible ? VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE : VMA_MEMORY_USAGE_AUTO;   // every host-visible buffer here is CPU-written and GPU-read
    aci.flags = hostVisible ? VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT : 0;
    if (hostVisible) aci.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;   // callers write with map+memcpy and no flush
    (void)gpuReadHeavy;
    if (!out.create(s->allocator, s->device, bci, aci, name, i0, i1)) {
        vlog("buffer creation failed (%.*s).", static_cast<int>(name.size()), name.data()); return false;
    }
    return true;
}

constexpr VkDeviceSize kFrameUboRange = sizeof(ColorFrameUBO);
constexpr uint32_t kPropTextureSlots = 1024;   // uPropTex[] maximum in prop_material_vk.glsl (spec constant 1)

// Binding 4 (LightsData) is declared when tier1 && wantLighting.
void write_ring_bindings(ColorPropIsland* s, VkDescriptorSet set) {
    if (set == VK_NULL_HANDLE) return;
    const VkBuffer ring = mc2vk::getOrCreateEngineVulkanContext().frameRingBuffer();
    if (ring == VK_NULL_HANDLE) return;
    const VkDeviceSize range = mc2vk::getOrCreateEngineVulkanContext().frameRingRange();
    mc2vk::writeDynamicBinding(s->device, set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, ring, kFrameUboRange);
    mc2vk::writeDynamicBinding(s->device, set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, ring, range);
    if (s->tier1 && s->wantLighting) mc2vk::writeDynamicBinding(s->device, set, 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, ring, range);
}

// Re-point set[par]'s ring bindings at the buffers this frame's spans live in (after beginFrame retired the parity). A binding already there is skipped.
void sync_ring_bindings(ColorPropIsland* s, uint32_t par, const mc2vk::FrameAlloc& mainSpan, const mc2vk::FrameAlloc& lightSpan) {
    struct Want { uint32_t binding; VkDescriptorType type; VkBuffer buf; VkDeviceSize range; bool on; };
    const VkBuffer mainBuf = mainSpan.buffer;
    const VkBuffer lightBuf = lightSpan ? lightSpan.buffer : mainSpan.buffer;
    const VkDeviceSize lightRange = lightSpan ? lightSpan.range : mainSpan.range;
    const Want want[3] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, mainBuf, kFrameUboRange, true},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, s->gpu[par].instances.get(), s->gpu[par].instanceCap, true},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, lightBuf, lightRange, s->tier1 && s->wantLighting},
    };
    for (const Want& w : want) {
        if (!w.on || w.buf == VK_NULL_HANDLE || s->ringBound[par][w.binding] == w.buf) continue;
        mc2vk::writeDynamicBinding(s->device, s->set[par], w.binding, w.type, w.buf, w.range);
        s->ringBound[par][w.binding] = w.buf;
    }
}

// Unused descriptor slots in either group bind that group's bucket 0.
const mc2vk::ResidentTextureRef& cp_alpha_on_bucket(const ColorPropIsland* s, uint32_t b) {
    return s->albedoOnTexture[b < s->albedoOnBuckets && s->albedoOnTexture[b] ? b : 0];
}
const mc2vk::ResidentTextureRef& cp_alpha_off_bucket(const ColorPropIsland* s, uint32_t b) {
    return s->albedoTexture[b < s->albedoOffBuckets && s->albedoTexture[b] ? b : 0];
}

void write_descriptors(ColorPropIsland* s, int parity = -1) {
    if (parity<0) { for (auto& dirty : s->descriptorsDirty) dirty = true; return; }
    for (int i=parity;i<=parity;++i) {
    s->descriptorsDirty[i]=false;
    s->boundMask[i] = {};
    s->boundObjectView[i] = VK_NULL_HANDLE;
    if (s->set[i] == VK_NULL_HANDLE) continue;
    // The ring bindings (0 UBO, 1 instances, 4 LightsData) at the frame ring's current buffer; the next frame of this parity re-points them at
    // the buffer its spans live in (ringBound is cleared).
    write_ring_bindings(s, s->set[i]);
    for (VkBuffer& b : s->ringBound[i]) b = VK_NULL_HANDLE;
    VkWriteDescriptorSet w[2]{};
    uint32_t n = 0;
    // VK-P11 STATIC-PROP MATERIAL: binding2 layer SSBO (VS) + binding3 albedo array (FS).
    // Only written when the layout declared them (wantMaterial) AND the objects exist
    // (dummy or real). A valid descriptor is required for binding3 even pre-import.
    VkDescriptorBufferInfo layerInfo{};
    VkDescriptorImageInfo  albInfo[mc2::prop_buckets::kMaxBuckets]{};
    VkDescriptorBufferInfo layerOnInfo{};
    VkDescriptorImageInfo  albOnInfo[mc2::prop_buckets::kMaxBuckets]{};
    VkDescriptorBufferInfo hotInfo{};
    VkWriteDescriptorSet   wm[5]{};   // alpha-OFF (2/3) + alpha-ON (5/6) material writes
    uint32_t m = 0;
    if (s->wantMaterial && s->tier1 && s->layerBuf &&
        s->albedoTexture[0] && s->albedoSamp &&
        s->layerOnBuf &&
        s->albedoOnTexture[0] && s->albedoOnSamp) {
        layerInfo = VkDescriptorBufferInfo{ s->layerBuf.get(), 0, VK_WHOLE_SIZE };
        wm[m].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wm[m].dstSet = s->set[i];
        wm[m].dstBinding = 2; wm[m].descriptorCount = 1;
        wm[m].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wm[m].pBufferInfo = &layerInfo; ++m;
        for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) {
            const auto& texture = cp_alpha_off_bucket(s, b);
            albInfo[b] = {s->albedoSamp.get(), texture.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const auto [width, height] = texture.extent();
            s->boundAlbedoExtent[i][b][0] = static_cast<float>(width);
            s->boundAlbedoExtent[i][b][1] = static_cast<float>(height);
        }
        wm[m].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wm[m].dstSet = s->set[i];
        wm[m].dstBinding = 3; wm[m].descriptorCount = mc2::prop_buckets::kMaxBuckets;   // PROP-ARRAY-BUCKETS
        wm[m].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wm[m].pImageInfo = albInfo; ++m;
        // alpha-ON group: binding5 layer SSBO (VS) + binding6 albedo array (FS).
        layerOnInfo = VkDescriptorBufferInfo{ s->layerOnBuf.get(), 0, VK_WHOLE_SIZE };
        wm[m].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wm[m].dstSet = s->set[i];
        wm[m].dstBinding = 5; wm[m].descriptorCount = 1;
        wm[m].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wm[m].pBufferInfo = &layerOnInfo; ++m;
        for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) {
            const auto& texture = cp_alpha_on_bucket(s, b);
            albOnInfo[b] = {s->albedoOnSamp.get(), texture.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const auto [width, height] = texture.extent();
            s->boundAlbedoExtent[i][b][2] = static_cast<float>(width);
            s->boundAlbedoExtent[i][b][3] = static_cast<float>(height);
        }
        wm[m].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wm[m].dstSet = s->set[i];
        wm[m].dstBinding = 6; wm[m].descriptorCount = mc2::prop_buckets::kMaxBuckets;
        wm[m].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wm[m].pImageInfo = albOnInfo; ++m;
    }
    // Hot-colour table (binding 7, VS): declared in every tier-1 layout, bound to a one-entry placeholder until the real table lands.
    if (s->tier1 && s->hotBuf) {
        hotInfo = VkDescriptorBufferInfo{ s->hotBuf.get(), 0, VK_WHOLE_SIZE };
        w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[n].dstSet = s->set[i];
        w[n].dstBinding = 7; w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[n].pBufferInfo = &hotInfo; ++n;
    }
    if (n) vkUpdateDescriptorSets(s->device, n, w, 0, nullptr);
    if (m) vkUpdateDescriptorSets(s->device, m, wm, 0, nullptr);
    if (s->normalTexture && s->ormTexture && s->detailSampler && s->materialBuf) {
        VkDescriptorImageInfo detail[2] = {
            {s->detailSampler.get(), s->normalTexture.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {s->detailSampler.get(), s->ormTexture.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkDescriptorBufferInfo table{s->materialBuf.get(), 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet writes[3]{};
        for (uint32_t j = 0; j < 3; ++j) {
            writes[j].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[j].dstSet = s->set[i]; writes[j].dstBinding = 10 + j;
            writes[j].descriptorCount = 1;
            writes[j].descriptorType = j < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (j < 2) writes[j].pImageInfo = &detail[j]; else writes[j].pBufferInfo = &table;
        }
        vkUpdateDescriptorSets(s->device, 3, writes, 0, nullptr);
    }
    if (!s->propTextures.empty() && s->detailSampler) {
        std::vector<VkDescriptorImageInfo> infos(s->propTextures.size());
        for (size_t k = 0; k < infos.size(); ++k)
            infos[k] = {s->detailSampler.get(), s->propTextures[k].view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet tw{};
        tw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; tw.dstSet = s->set[i]; tw.dstBinding = 13;
        tw.descriptorCount = static_cast<uint32_t>(infos.size());
        tw.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; tw.pImageInfo = infos.data();
        vkUpdateDescriptorSets(s->device, 1, &tw, 0, nullptr);
    }
    }   // per-parity set loop
}

// ADJUDICATION-1 WASHOUT-RECON (extracted as a helper for VK-LIGHTFEED-DEDUP-1
// so it probes whichever bytes the VK vert shader will actually read this
// frame -- the shared ring copy's CPU source, or the island's own just-copied
// buffer): one-shot CPU-side replica of the vert shader's ambientTerm/sunColor
// scan. If this ever disagrees with a live GL-side dump of the SAME
// ObjectLights[idx] taken at GL's own draw time, the copy is stale/racing GL's
// write. Probes entries 0..7 plus the real per-instance lightDataIndex values
// actually used this frame.
void prop_light_vertex_probe(const uint8_t* base, VkDeviceSize lbytes,
                             const Mc2ColorPropFeed& feed) {
    if (!mc2::gate::get<"MC2_VK_PROP_LIGHT_VERTEX_PROBE">()) return;
    static bool s_vtx_dumped = false;
    if (s_vtx_dumped) return;
    s_vtx_dumped = true;
    const size_t stride = sizeof(GpuObjectLights);
    const size_t maxEntries = static_cast<size_t>(lbytes) / stride;
    auto scanEntry = [&](size_t idx) {
        if (idx >= maxEntries) return;
        const GpuObjectLights* ld = reinterpret_cast<const GpuObjectLights*>((base + idx * stride));
        float ambient[3] = {0, 0, 0};
        float sunColor[3] = {0, 0, 0};
        bool sunFound = false;
        int n = ld->numLights_;
        n = std::clamp(n, 0, 32);
        for (int i = 0; i < n; ++i) {
            int lt = static_cast<int>(ld->lightDir[i][3]);
            if (lt == 0) { // TG_LIGHT_AMBIENT
                ambient[0] += ld->lightColor[i][0];
                ambient[1] += ld->lightColor[i][1];
                ambient[2] += ld->lightColor[i][2];
            } else if (!sunFound && (lt == 1 || lt == 2)) {
                sunColor[0] = ld->lightColor[i][0];
                sunColor[1] = ld->lightColor[i][1];
                sunColor[2] = ld->lightColor[i][2];
                sunFound = true;
            }
        }
        mc2::fmt::print_err("[PROP_LIGHT_VERTEX_PROBE v1] idx={:d} numLights={:d} ambient=({:.4f},{:.4f},{:.4f}) sunColor=({:.4f},{:.4f},{:.4f}) sunFound={:d}\n",
            mc2::fmt::as_size(idx), mc2::fmt::as_i32(n), ambient[0], ambient[1], ambient[2],
            sunColor[0], sunColor[1], sunColor[2], mc2::fmt::as_i32(sunFound ? 1 : 0));
    };
    // Real per-instance lightDataIndex values actually used this
    // frame (first few real props), instead of a blind 0..7 scan.
    {
        const GpuStaticPropInstance* insts =
            reinterpret_cast<const GpuStaticPropInstance*>(feed.instances112);
        mc2::fmt::print_err("[PROP_LIGHT_VERTEX_PROBE v1] real inst.lightDataIndex sample: ");
        for (uint32_t ii = 0; ii < feed.count && ii < 12; ++ii) {
            mc2::fmt::print_err("[{:d}]={:d} typeID={:d} ", mc2::fmt::as_u32(ii), mc2::fmt::as_u32(insts[ii].lightDataIndex), mc2::fmt::as_u32(insts[ii].typeID));
        }
        mc2::fmt::print_err("\n");
        std::fflush(stderr);
        // Scan the ACTUAL indices these instances use (dedup small set).
        uint32_t seen[12]; int seenCount = 0;
        for (uint32_t ii = 0; ii < feed.count && ii < 200; ++ii) {
            uint32_t li = insts[ii].lightDataIndex;
            bool dup = false;
            for (int k = 0; k < seenCount; ++k) if (seen[k] == li) { dup = true; break; }
            if (!dup && seenCount < 12) { seen[seenCount++] = li; scanEntry(static_cast<size_t>(li)); }
        }
    }
    for (size_t idx = 0; idx < maxEntries && idx < 8; ++idx) scanEntry(idx);
    std::fflush(stderr);
}

// VK-P11 STATIC-PROP MATERIAL ------------------------------------------------
// Copy-once import of the GL alpha-OFF albedo GL_TEXTURE_2D_ARRAY into a VK sampled
// array image (all layers, full mips), + a LINEAR_MIPMAP_LINEAR / CLAMP_TO_EDGE
// sampler matching the GL static-prop array. Generalizes the terrain island's
// single-layer/single-mip upload_sampled_image to arrayLayers=N + mipLevels=M:
// glGetTexImage(GL_TEXTURE_2D_ARRAY) / glGetCompressedTexImage return ALL layers of a
// level contiguously, so one vkCmdCopyBufferToImage per mip with layerCount=N copies
// the whole level. This is a ONCE-PER-MAP material import (like the terrain colormap),
// NOT the per-frame zero-copy color surface — so it does NOT touch g_forbidden.

VkCommandBuffer cp_begin_oneshot(ColorPropIsland* s) {
    VkCommandBufferAllocateInfo cbi{};
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = s->cpool.get(); cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbi.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(s->device, &cbi, &cb) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}
void cp_end_oneshot(ColorPropIsland* s, VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si{}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    mc2vk::submitAndWait(mc2vk::getOrCreateEngineVulkanContext(), si, 5ull * 1000 * 1000 * 1000, "prop copy-once");
    vkFreeCommandBuffers(s->device, s->cpool.get(), 1, &cb);
}

// VK-P11 STATIC-PROP MATERIAL: a single array-import target (alpha-OFF or alpha-ON).
// Both albedo groups share the same import code via this indirection.
struct AlbedoTarget {
    mc2vk::ResidentTextureRef* texture;
    mc2vk::OwnedSampler*   samp;
    uint32_t*      layers;
    uint32_t*      importedGlName;
    bool*          ready;
    const char*    tag;   // "alpha-OFF" / "alpha-ON" for logs
};
AlbedoTarget cp_target_off(ColorPropIsland* s, uint32_t bucket = 0) {
    return AlbedoTarget{ &s->albedoTexture[bucket], &s->albedoSamp,
                         &s->albedoLayers, &s->albedoGlTexImported, &s->materialReady, "alpha-OFF" };
}
AlbedoTarget cp_target_on(ColorPropIsland* s, uint32_t bucket = 0) {
    return AlbedoTarget{ &s->albedoOnTexture[bucket], &s->albedoOnSamp,
                         &s->albedoOnLayers, &s->albedoOnGlTexImported, &s->materialReadyOn, "alpha-ON" };
}

bool cp_make_albedo_sampler(ColorPropIsland* s, mc2vk::OwnedSampler* samp, uint32_t mipLevels) {
    (void)mipLevels;
    return *samp || mc2vk::infra::makeMaterialSampler(s->device, *samp, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, s->sampBias, mc2vk::infra::SamplerClass::Props);
}

// FSR/AA resolve state changed: rebuild the biased samplers and rewrite every parity's sets once.
void cp_refresh_samplers(ColorPropIsland* s) {
    ZoneScopedN("VKIsl.Props.RefreshSamplers");
    const auto albedo = [s](mc2vk::OwnedSampler* p) { return [s, p] { return cp_make_albedo_sampler(s, p, 0); }; };
    const auto detail = [s] { return mc2vk::infra::makeMaterialSampler(s->device, s->detailSampler, VK_SAMPLER_ADDRESS_MODE_REPEAT, s->sampBias, mc2vk::infra::SamplerClass::Props); };
    if (!mc2vk::infra::refreshSamplers(s->sampBias, {{&s->albedoSamp, albedo(&s->albedoSamp)}, {&s->albedoOnSamp, albedo(&s->albedoOnSamp)}, {&s->detailSampler, detail}})) return;
    mc2vk::bumpDescEpoch();
    write_descriptors(s, -1);
}

// Build a VK sampled 2D_ARRAY image from a contiguous byte blob laid out
// mip-major then layer-major-per-mip is NOT how GL returns it; GL returns, per mip
// level, all layers contiguously. `regions` carries one VkBufferImageCopy per mip
// (layerCount = layers, correct bufferOffset). The caller hands over a fully assembled image (pixels + mipByteOffsets); it is moved, not copied.
bool cp_upload_albedo_array(ColorPropIsland* s, const AlbedoTarget& tgt,
                            VkFormat fmt, uint32_t w, uint32_t h,
                            uint32_t layers, uint32_t mips, RenderCore::KtxImage&& image) {
    uint64_t hash=1469598103934665603ull;
    for (uint8_t byte : image.pixels) { hash^=byte; hash*=1099511628211ull; }
    RenderCore::TextureKey key;
    key.source="prop-array:"+std::to_string(hash)+":"+std::to_string(w)+":"+std::to_string(h)+":"+std::to_string(layers);
    key.format=static_cast<uint32_t>(fmt); key.hints=mips>1 ? gosHint_MipmapFilter0 : 0;
    auto texture=mc2vk::getOrCreateEngineVulkanContext().textures().acquire(key,std::make_shared<const RenderCore::KtxImage>(std::move(image)),{w,h,w,h},layers,true);
    if (!texture) return false;
    if (tgt.texture >= &s->albedoOnTexture.front() && tgt.texture <= &s->albedoOnTexture.back()) {
        // Bytes plus their interpretation identify the actual alpha-ON upload across installs/mods; the buckets are
        // imported in order, so bucket 0 restarts the hash and every later bucket folds into it.
        const uint32_t shape[] = {static_cast<uint32_t>(fmt), w, h, layers, mips};
        for (uint32_t v : shape) { hash ^= v; hash *= 1099511628211ull; }
        s->alphaContentHash = tgt.texture == &s->albedoOnTexture[0] ? hash : (s->alphaContentHash ^ hash) * 1099511628211ull;
    }
    *tgt.texture=std::move(texture); *tgt.layers=layers;
    return true;
}

// A 1x1 RGBA8 single-mip image for the neutral/placeholder arrays.
RenderCore::KtxImage cp_texel_image(const uint8_t* px) {
    RenderCore::KtxImage image; image.width=1; image.height=1; image.mipCount=1;
    image.vkFormat=static_cast<uint32_t>(VK_FORMAT_R8G8B8A8_UNORM); image.isCompressed=false; image.blockSizeBytes=0;
    image.pixels.assign(px,px+4); image.mipByteOffsets={0};
    return image;
}

// Bind a 1x1 opaque-magenta placeholder array so binding3 is a VALID descriptor even
// when the real albedo import fails/isn't ready. materialReady stays false -> the FS
// keeps flat teal (never samples the dummy).
bool cp_ensure_dummy_albedo(ColorPropIsland* s, const AlbedoTarget& tgt) {
    if (!cp_make_albedo_sampler(s, tgt.samp, 1)) return false;
    if (*tgt.texture) return true;
    if (const auto* main = s->imageSource) {
        const auto& source = tgt.texture == &s->albedoTexture[0] ? main->albedoTexture[0] : main->albedoOnTexture[0];
        *tgt.texture = mc2vk::getOrCreateEngineVulkanContext().textures().retain(source.get());
        return static_cast<bool>(*tgt.texture);
    }
    const uint8_t px[4] = {255, 0, 255, 255};
    return cp_upload_albedo_array(s, tgt, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, 1, cp_texel_image(px));
}

// Copy-once import of one albedo group array from the batcher's CPU copy (every level, as GL uploaded it). `changeKey` is the GL
// array's name, used only to notice a rebuilt array (a new map). Sets *tgt.ready on success; a malformed copy is rejected with a log
// line and leaves the dummy bound (the FS keeps teal). Returns true if a NEW import landed.
bool cp_import_albedo_array(ColorPropIsland* s, const AlbedoTarget& tgt, uint32_t changeKey, const mc2tex::TextureArrayCpu* a) {
    if (changeKey == 0 || !a) return false;
    if (changeKey == *tgt.importedGlName && *tgt.ready) return false; // already
    if (const auto* main = s->imageSource) {
        for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) {
            const bool on = tgt.texture == &s->albedoOnTexture[b];
            if (!on && tgt.texture != &s->albedoTexture[b]) continue;
            if (!(on ? main->materialReadyOn : main->materialReady) ||
                changeKey != (on ? main->albedoOnGlTexImported : main->albedoGlTexImported)) return false;
            const auto& source = on ? main->albedoOnTexture[b] : main->albedoTexture[b];
            *tgt.texture = mc2vk::getOrCreateEngineVulkanContext().textures().retain(source.get());
            if (!*tgt.texture || !cp_make_albedo_sampler(s, tgt.samp, 0)) return false;
            *tgt.layers = on ? main->albedoOnLayers : main->albedoLayers;
            *tgt.importedGlName = changeKey; *tgt.ready = true;
            s->alphaContentHash = main->alphaContentHash;
            ++s->materialGeneration;
            return true;
        }
        return false;
    }
    const bool compressed = a->vkFormat == 141u || a->vkFormat == mc2tex::kVkFormatBc7Unorm || a->vkFormat == mc2tex::kVkFormatBc7Srgb;
    if (a->width == 0 || a->height == 0 || a->layers == 0 || a->levels.empty() || (!compressed && a->vkFormat != mc2tex::kVkFormatRgba8Unorm)) {
        vlog("%s albedo array rejected: %ux%u layers=%u levels=%zu format=%u.", tgt.tag, a->width, a->height, a->layers, a->levels.size(), a->vkFormat);
        return false;
    }
    // Potato omits the top mip from residency and staging, not just sampling.
    const uint32_t firstMip = mc2::options::current().baseQuality == 0 && a->levels.size() > 1 ? 1u : 0u;
    const uint32_t mips = static_cast<uint32_t>(a->levels.size()) - firstMip;
    const uint32_t width = mc2tex::mipExtent(a->width, firstMip), height = mc2tex::mipExtent(a->height, firstMip);
    RenderCore::KtxImage image;
    image.width = static_cast<int>(width); image.height = static_cast<int>(height); image.mipCount = static_cast<int>(mips);
    image.vkFormat = a->vkFormat; image.isCompressed = compressed; image.blockSizeBytes = compressed ? 16 : 0;
    size_t blobBytes = 0;
    for (uint32_t m = firstMip; m < a->levels.size(); ++m) blobBytes += a->levels[m].size();
    image.pixels.reserve(blobBytes);
    image.mipByteOffsets.reserve(mips);
    for (uint32_t m = 0; m < mips; ++m) {
        const uint32_t sourceMip = m + firstMip;
        const size_t want = mc2tex::textureArrayLevelBytes(*a, sourceMip);
        if (want == 0 || a->levels[sourceMip].size() != want) {
            vlog("%s albedo array rejected: level %u holds %zu bytes, %zu expected.", tgt.tag, sourceMip, a->levels[sourceMip].size(), want);
            return false;
        }
        image.mipByteOffsets.push_back(image.pixels.size());
        image.pixels.insert(image.pixels.end(), a->levels[sourceMip].begin(), a->levels[sourceMip].end());
    }
    const VkFormat vkFmt = static_cast<VkFormat>(a->vkFormat);

    // (Re)create sampler with the real mip count.
    if (!cp_make_albedo_sampler(s, tgt.samp, mips)) return false;

    if (!cp_upload_albedo_array(s, tgt, vkFmt, width, height, a->layers,
                                mips, std::move(image))) {
        return false;
    }
    *tgt.importedGlName = changeKey;
    *tgt.ready = true;
    ++s->materialGeneration;
    vlog("%s albedo 2D_ARRAY imported: %ux%u layers=%u mips=%u fmt=%s (%zu B).",
         tgt.tag, width, height, a->layers, mips, a->vkFormat == 141u ? "BC5" : compressed ? "BC7" : "RGBA8", blobBytes);
    return true;
}

// Old textures/tables retire on the open-frame ticket; descriptor writes remain
// deferred to each retired parity slot.
bool cp_import_authored(ColorPropIsland* s, const Mc2ColorPropMaterialFeed* feed) {
    const bool have = feed && feed->materialCount && feed->materials && feed->packetMaterialIds;
    auto upload = [&](mc2vk::ResidentTextureRef& texture, const mc2tex::TextureArrayCpu* array,
                      const uint8_t neutral[4]) {
        uint32_t layers = 0, key = 0; bool ready = false;
        AlbedoTarget target{&texture, &s->detailSampler, &layers, &key, &ready, "authored-detail"};
        if (!mc2::options::lowCost() && array && array->layers) return cp_import_albedo_array(s, target, s->mapGeneration + 1, array);
        return cp_upload_albedo_array(s, target, VK_FORMAT_R8G8B8A8_UNORM, 1,1,1,1, cp_texel_image(neutral));
    };
    if (!feed && !s->imageSource) mc2vk::getOrCreateEngineVulkanContext().waitIdle("color_prop_authored_materials");
    if (!s->detailSampler && !mc2vk::infra::makeMaterialSampler(s->device, s->detailSampler, VK_SAMPLER_ADDRESS_MODE_REPEAT, s->sampBias, mc2vk::infra::SamplerClass::Props)) return false;
    const uint8_t normal[4] = {128,128,255,255}, orm[4] = {255,255,0,255};
    mc2vk::ResidentTextureRef nextNormal, nextOrm;
    mc2vk::OwnedBuffer nextTable;
    if (const auto* main = s->imageSource) {
        auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
        nextNormal = textures.retain(main->normalTexture.get());
        nextOrm = textures.retain(main->ormTexture.get());
        if (!nextNormal || !nextOrm) return false;
    } else if (!upload(nextNormal, have ? feed->normal : nullptr, normal) ||
               !upload(nextOrm, have ? feed->orm : nullptr, orm)) return false;
    RenderCore::PropMaterialGpu neutral{};
    const auto bytes = static_cast<VkDeviceSize>(have ? feed->materialCount : 1u) * sizeof(neutral);
    if (!make_buffer(s, nextTable, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, "colorprop.materials")) return false;
    void* mapped = nextTable.map();
    if (!mapped) return false;
    std::memcpy(mapped, have ? feed->materials : &neutral, static_cast<size_t>(bytes));
    std::vector<mc2vk::ResidentTextureRef> nextTextures;
    const bool texResident = have && feed->textureCount && s->propTexSlots > 1 && feed->textureCount <= s->propTexSlots;
    if (have && !texResident) {
        // Per-object rows index a texture table that is not resident here (one slot on Low/Potato, or more maps than the device has slots):
        // clear the flag and indices so the shader never reads them as detail-array layers or unbound descriptors.
        const size_t dropped = RenderCore::dropPerTextureRows(std::span<RenderCore::PropMaterialGpu>(static_cast<RenderCore::PropMaterialGpu*>(mapped), feed->materialCount));
        if (dropped) vlog("per-object textures not resident (%u maps, %u slots): %zu material rows fall back to class scalars.",
                          feed->textureCount, s->propTexSlots, dropped);
    }
    std::vector<uint8_t> nextDouble;
    if (have) {
        const auto* table = static_cast<const RenderCore::PropMaterialGpu*>(mapped);
        nextDouble.assign(feed->packetCount, 0);
        for (uint32_t pk = 0; pk < feed->packetCount; ++pk) {
            const int32_t id = feed->packetMaterialIds[pk];
            nextDouble[pk] = id >= 0 && static_cast<uint32_t>(id) < feed->materialCount &&
                             (table[id].material.flags & RenderCore::MaterialFlags::kDoubleSided) != 0u ? 1u : 0u;
        }
    }
    nextTable.unmap();
    if (texResident && s->imageSource) {
        for (const auto& texture : s->imageSource->propTextures)
            nextTextures.push_back(mc2vk::getOrCreateEngineVulkanContext().textures().retain(texture.get()));
        if (nextTextures.size() != feed->textureCount) return false;
    } else if (texResident) {
        // Each map is its own image with its own mip chain. Potato drops the top mip from residency and staging.
        const uint32_t drop = mc2::options::current().baseQuality == 0 ? 1u : 0u;
        for (uint32_t ti = 0; ti < feed->textureCount; ++ti) {
            const RenderCore::KtxImage& src = feed->textures[ti];
            RenderCore::KtxImage image = src;
            uint32_t w = static_cast<uint32_t>(image.width), h = static_cast<uint32_t>(image.height);
            if (drop && image.mipCount > 1) {
                const uint64_t base = image.mipByteOffsets[1];
                image.pixels.erase(image.pixels.begin(), image.pixels.begin() + static_cast<ptrdiff_t>(base));
                image.mipByteOffsets.erase(image.mipByteOffsets.begin());
                for (auto& o : image.mipByteOffsets) o -= base;
                --image.mipCount; w = mc2tex::mipExtent(w, 1); h = mc2tex::mipExtent(h, 1);
                image.width = static_cast<int>(w); image.height = static_cast<int>(h);
            }
            uint64_t hash = 1469598103934665603ull;
            for (uint8_t byte : image.pixels) { hash ^= byte; hash *= 1099511628211ull; }
            RenderCore::TextureKey key;
            key.source = "prop-tex:" + std::to_string(hash) + ":" + std::to_string(w) + ":" + std::to_string(h) + ":" + std::to_string(image.vkFormat);
            key.format = image.vkFormat; key.hints = image.mipCount > 1 ? gosHint_MipmapFilter0 : 0;
            auto texture = mc2vk::getOrCreateEngineVulkanContext().textures().acquire(key, std::make_shared<const RenderCore::KtxImage>(std::move(image)), {w, h, w, h}, 1, true);
            if (!texture) { vlog("per-object texture upload failed (%ux%u fmt=%u).", w, h, key.format); return false; }
            nextTextures.push_back(std::move(texture));
        }
        if (!nextTextures.empty()) vlog("per-object textures resident: %zu.", nextTextures.size());
    }
    // Old maps release through TextureResidency::release; the table needs the same open-frame lifetime.
    s->propTextures = std::move(nextTextures);
    s->normalTexture = std::move(nextNormal);
    s->ormTexture = std::move(nextOrm);
    if (s->materialBuf) mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->materialBuf));
    s->materialBuf = std::move(nextTable);
    s->packetMaterialIds.clear();
    if (have) s->packetMaterialIds.assign(feed->packetMaterialIds, feed->packetMaterialIds + feed->packetCount);
    s->packetDoubleSided = std::move(nextDouble);
    s->authoredReady = feed != nullptr;
    ++s->materialGeneration;
    write_descriptors(s);
    return true;
}

// Upload the per-type albedo-layer table (int32 per type) into a layer SSBO
// (alpha-OFF binding2, or alpha-ON binding5).
static bool cp_replace_buffer(ColorPropIsland* s, mc2vk::OwnedBuffer& buf, VkDeviceSize size, std::string_view name) {
    mc2vk::OwnedBuffer fresh;
    if (!make_buffer(s, fresh, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, name)) return false;
    if (buf) mc2vk::getOrCreateEngineVulkanContext().retire(std::move(buf), size);
    buf = std::move(fresh);
    return true;
}
bool cp_upload_layer_table_into(ColorPropIsland* s, mc2vk::OwnedBuffer& buf,
                                VkDeviceSize* capBytes, const int32_t* layers, uint32_t count) {
    const VkDeviceSize bytes = static_cast<VkDeviceSize>((count ? count : 1)) * sizeof(int32_t);
    if (!buf || bytes > *capBytes) {
        // Growth retires the old table on the open-frame ticket (an in-flight submit may still read it); the descriptors repoint lazily per parity.
        const VkDeviceSize cap = std::bit_ceil(static_cast<uint64_t>(bytes < 64 ? 64 : bytes));
        if (!cp_replace_buffer(s, buf, cap, "colorprop.layerTable")) return false;
        *capBytes = cap;
        if (s->inited) write_descriptors(s);
    }
    void* p = buf.map();
    if (!p) return false;
    // The binding is VK_WHOLE_SIZE and the shader bounds on .length(): zero the pow2 slack so stale entries never read as valid types.
    std::memset(p, 0, static_cast<size_t>(*capBytes));
    if (count && layers) std::memcpy(p, layers, static_cast<size_t>(count) * sizeof(int32_t));
    else { int32_t neg = -1; std::memcpy(p, &neg, sizeof(neg)); }
    buf.unmap();
    return true;
}
bool cp_upload_layer_table(ColorPropIsland* s, const int32_t* layers, uint32_t count) {
    return cp_upload_layer_table_into(s, s->layerBuf, &s->layerCapBytes, layers, count);
}
bool cp_upload_layer_table_on(ColorPropIsland* s, const int32_t* layers, uint32_t count) {
    return cp_upload_layer_table_into(s, s->layerOnBuf, &s->layerOnCapBytes, layers, count);
}

// Uploads the per-type hot-colour table (12 floats per type); a null table with count 0 binds one zeroed entry, so the descriptor is always valid and an
// unfed type simply has no night emission.
bool cp_upload_hot_table(ColorPropIsland* s, std::span<const float> colours) {
    const size_t n = colours.empty() ? 12u : colours.size();   // one zeroed entry when there is no table
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(n * sizeof(float));
    bool rebound = false;
    if (!s->hotBuf || bytes > s->hotCapBytes) {
        // The placeholder grows into the real table on the first upload; the old table retires on the open-frame ticket.
        const VkDeviceSize cap = std::bit_ceil(static_cast<uint64_t>(bytes < 64 ? 64 : bytes));
        if (!cp_replace_buffer(s, s->hotBuf, cap, "colorprop.hotColors")) return false;
        s->hotCapBytes = cap;
        rebound = true;
    }
    void* p = s->hotBuf.map();
    if (!p) return false;
    // Zero the pow2 slack too: the binding is VK_WHOLE_SIZE and the shader bounds on .length().
    std::memset(p, 0, static_cast<size_t>(s->hotCapBytes));
    if (!colours.empty()) std::memcpy(p, colours.data(), static_cast<size_t>(bytes));
    s->hotBuf.unmap();
    s->hotCpu = colours;
    if (rebound && s->inited) write_descriptors(s);
    return true;
}

// One-time init.

// ---- PERF-32 slice 2: the tier-1 props descriptions, written once for init_island and the pipeline registry (vk_pipeline_registry.h). ----
// uPropTex[] length on this device: non-update-after-bind layouts must fit maxPerStageDescriptorSamplers (HD 630: 64); Low/Potato never upload per-object maps.
uint32_t prop_tex_slots(VkPhysicalDevice phys, uint32_t* drawIndirectLimit) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(phys, &props);
    if (drawIndirectLimit) *drawIndirectLimit = props.limits.maxDrawIndirectCount;
    const uint32_t room = std::min(props.limits.maxPerStageDescriptorSamplers, props.limits.maxPerStageDescriptorSampledImages);
    uint32_t slots = mc2::options::lowCost() ? 1u : std::clamp(room > 32u ? room - 32u : 1u, 1u, kPropTextureSlots);
    // Test knob: force a small slot count to exercise the more-maps-than-slots path (0 = off). Never raises the device-derived count.
    const int forced = static_cast<int>(mc2::gate::get<"MC2_VK_PROP_TEX_SLOTS">());
    if (forced > 0) slots = std::min(slots, static_cast<uint32_t>(forced));
    return slots;
}

// The set-0 layout (owning its arrays; lci points into this struct, so it is not copied).
struct PropSetLayoutDesc {
    VkDescriptorSetLayoutBinding b[32]{};
    VkDescriptorBindingFlags flags[20]{};
    uint32_t nb = 0;
    VkDescriptorSetLayoutBindingFlagsCreateInfo bfi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    PropSetLayoutDesc() = default;
    PropSetLayoutDesc(const PropSetLayoutDesc&) = delete;
    PropSetLayoutDesc& operator=(const PropSetLayoutDesc&) = delete;
};
void prop_set_layout(PropSetLayoutDesc& d, bool tier1, bool materialBindings, bool lightBinding, uint32_t texSlots) {
    VkDescriptorSetLayoutBinding* b = d.b;
    uint32_t nb = 0;
    b[nb].binding = 0; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    const bool triFilter = tier1 && mc2::gate::get<"MC2_TREE_SMALLTRI_CULL">();   // PERF-TREES S5: the filter pass reads the frame UBO and the instances too
    const VkShaderStageFlags filterStage = triFilter ? VK_SHADER_STAGE_COMPUTE_BIT : 0;
    b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT; ++nb;   // compute: canopy_leaf and the small-triangle filter
    b[nb].binding = 1; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | filterStage; ++nb;
    if (materialBindings) {
        b[nb].binding = 2; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT; ++nb;
        b[nb].binding = 3; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[nb].descriptorCount = mc2::prop_buckets::kMaxBuckets; b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;   // PROP-ARRAY-BUCKETS
    }
    if (lightBinding) {
        b[nb].binding = 4; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT; ++nb;
    }
    if (materialBindings) {
        b[nb].binding = 5; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT; ++nb;
        b[nb].binding = 6; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[nb].descriptorCount = mc2::prop_buckets::kMaxBuckets; b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;   // PROP-ARRAY-BUCKETS
    }
    if (tier1) {   // the hot-colour table is read by the tier-1 vertex shader in every mode
        b[nb].binding = 7; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT; ++nb;
    }
    b[nb].binding = 9; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; ++nb;   // the HZB visibility words feed the compaction pass
    if (tier1) {   // GPU-driven props: run table, compacted slots, indirect commands (the packet rows are read by device address, no binding)
        b[nb].binding = 16; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; ++nb;
        b[nb].binding = 17; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT; ++nb;
        b[nb].binding = 18; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; ++nb;
        if (triFilter) {   // the small-triangle table (edge bound per triangle of the tree packets), written once the map's geometry is up
            b[nb].binding = 19; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; ++nb;
        }
    }
    b[nb].binding = 10; b[nb].descriptorCount = 1;
    b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    b[nb].binding = 11; b[nb].descriptorCount = 1;
    b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    b[nb].binding = 12; b[nb].descriptorCount = 1;
    b[nb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    b[nb].binding = 14; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    b[nb].binding = 24; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    b[nb].binding = 25; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    // Per-object texture table (binding 13): descriptor-indexing array, only the slots a map uses are written.
    const uint32_t kTexBinding = 13;
    b[nb].binding = kTexBinding; b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[nb].descriptorCount = texSlots; b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; ++nb;
    for (uint32_t k = 0; k < nb; ++k)
        if (b[k].binding == kTexBinding) d.flags[k] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
    d.nb = nb;
    d.bfi.bindingCount = nb; d.bfi.pBindingFlags = d.flags;
    d.lci.pNext = &d.bfi;
    d.lci.bindingCount = nb; d.lci.pBindings = d.b;
}

// One tier-1 main-set pipeline. The variants are the colour pass's phases: opaque (FS discards compiled out), the core depth pre-pass, the
// core colour pass (EQUAL, no write) and the coverage fringe; each single-sided (cull back) or double-sided (cull none, kTwoSided).
enum class PropVariant : uint8_t { OpaqueDepth, OpaqueDepthDbl, Opaque, OpaqueDbl, Depth, DepthDbl, Core, CoreDbl, Fringe, FringeDbl };
struct PropPipelineRecipe {
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkFormat fmts[3]{VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};   // colour0, normal, object id (UNDEFINED when the id buffer is off)
    VkFormat depthFmt = VK_FORMAT_UNDEFINED;
    bool haveId = false;
    uint32_t texSlots = 1;
    bool debugView = false;
};
// The complete create info, owning every nested struct. Zeroed whole (padding included): a recipe key hashes these bytes.
struct PropPipelineBuild {
    PropPipelineBuild() { std::memset(static_cast<void*>(this), 0, sizeof *this); }
    PropPipelineBuild(const PropPipelineBuild&) = delete;
    PropPipelineBuild& operator=(const PropPipelineBuild&) = delete;
    VkVertexInputBindingDescription vib;
    VkVertexInputAttributeDescription via[5];
    VkPipelineVertexInputStateCreateInfo vin;
    VkPipelineInputAssemblyStateCreateInfo ia;
    VkPipelineViewportStateCreateInfo vps;
    VkPipelineRasterizationStateCreateInfo rs;
    VkPipelineMultisampleStateCreateInfo ms;
    VkPipelineDepthStencilStateCreateInfo ds;
    VkPipelineColorBlendAttachmentState cba[3];
    VkPipelineColorBlendStateCreateInfo cb;
    VkDynamicState dyn[2];
    VkPipelineDynamicStateCreateInfo dsci;
    VkPipelineShaderStageCreateInfo stages[2];
    int specData[8];
    VkSpecializationMapEntry entries[8];
    VkSpecializationInfo spec;
    VkPipelineRenderingCreateInfo rendering;
    VkGraphicsPipelineCreateInfo gp;
};
// Fills `b` exactly as init_island's main-set sequence left its locals for this variant (same state, same specialization bytes).
void prop_fill_pipeline(PropPipelineBuild& b, const PropPipelineRecipe& r, PropVariant v) {
    const bool dbl = v == PropVariant::OpaqueDbl || v == PropVariant::OpaqueDepthDbl || v == PropVariant::DepthDbl || v == PropVariant::CoreDbl || v == PropVariant::FringeDbl;
    const bool opaqueColor = v == PropVariant::Opaque || v == PropVariant::OpaqueDbl;   // colour pass at depth EQUAL after the opaque depth pre-pass
    const bool opaque = opaqueColor || v == PropVariant::OpaqueDepth || v == PropVariant::OpaqueDepthDbl;
    const bool depthOnly = v == PropVariant::Depth || v == PropVariant::DepthDbl || v == PropVariant::OpaqueDepth || v == PropVariant::OpaqueDepthDbl;
    const bool core = v == PropVariant::Core || v == PropVariant::CoreDbl;
    const bool fringe = v == PropVariant::Fringe || v == PropVariant::FringeDbl;
    b.vib.binding = 0;
    b.vib.stride = mc2_static_prop_vertex_stride();   // batcher's kVertexStride (pipeline is baked before upload)
    b.vib.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    b.via[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    b.via[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12};
    b.via[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, 24};
    b.via[3] = {3, 0, VK_FORMAT_R32_UINT, 32};
    b.via[4] = {4, 0, VK_FORMAT_R32_UINT, 36};
    b.vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    b.vin.vertexBindingDescriptionCount = 1; b.vin.pVertexBindingDescriptions = &b.vib;
    b.vin.vertexAttributeDescriptionCount = 5; b.vin.pVertexAttributeDescriptions = b.via;
    b.ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    b.ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    b.vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    b.vps.viewportCount = 1; b.vps.scissorCount = 1;
    b.rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    b.rs.polygonMode = VK_POLYGON_MODE_FILL;
    b.rs.cullMode = dbl ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    b.rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    b.rs.lineWidth = 1.0f;
    b.ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    b.ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    b.ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    b.ds.depthTestEnable = VK_TRUE;
    b.ds.depthWriteEnable = (core || fringe || opaqueColor) ? VK_FALSE : VK_TRUE;   // the fringe follows the core pass, which turned the write off
    b.ds.depthCompareOp = (core || opaqueColor) ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_GREATER_OR_EQUAL;
    // MC2_GROUND_LAST: whoever writes depth after the ground's depth marks the pixel (2; the plants' own 1 comes from the canopy pass).
    if (b.ds.depthWriteEnable && mc2vk::dynrender::formatHasStencil(r.depthFmt) && mc2::gate::get<"MC2_GROUND_LAST">()) {
        b.ds.stencilTestEnable = VK_TRUE;
        b.ds.front = b.ds.back = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xffu, 3u, 2u};
    }
    const VkColorComponentFlags all = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    for (auto& a : b.cba) { a.blendEnable = VK_FALSE; a.colorWriteMask = all; }
    if (!r.haveId) b.cba[2].colorWriteMask = 0;
    if (depthOnly) for (auto& a : b.cba) a.colorWriteMask = 0;
    if (fringe) {
        b.cba[0].blendEnable = VK_TRUE;
        b.cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        b.cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        b.cba[0].colorBlendOp = VK_BLEND_OP_ADD;
        b.cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        b.cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        b.cba[0].alphaBlendOp = VK_BLEND_OP_ADD;
        b.cba[1].blendEnable = VK_FALSE;
        b.cba[1].colorWriteMask = 0;
        b.cba[2].colorWriteMask = 0;
    }
    b.cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    b.cb.attachmentCount = 3; b.cb.pAttachments = b.cba;
    b.dyn[0] = VK_DYNAMIC_STATE_VIEWPORT; b.dyn[1] = VK_DYNAMIC_STATE_SCISSOR;
    b.dsci.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    b.dsci.dynamicStateCount = 2; b.dsci.pDynamicStates = b.dyn;
    // Constant 0 quality, 1 uPropTex[] length, 2 kOpaqueOnly, 11 kTwoSided, 15 kDepthOnly, 20 kDebugViewSpec, 21 kTreeSunRay, 22 kTreeSunNear.
    const int quality = mc2::options::lowCost() ? (mc2::options::current().baseQuality == 0 ? 0 : 1) : 2;
    const int treeSun = static_cast<int>(mc2::gate::get<"MC2_TREE_SUN_RAY">());   // mode = value % 10, near radius (world units) = value / 10
    const int data[8] = {quality, static_cast<int>(r.texSlots), opaque ? 1 : 0, dbl ? 1 : 0, depthOnly ? 1 : 0, r.debugView ? 1 : 0, treeSun % 10, treeSun / 10};
    std::memcpy(b.specData, data, sizeof data);
    const VkSpecializationMapEntry entries[8] = {{0, 0, sizeof(int)}, {1, sizeof(int), sizeof(int)}, {2, 2 * sizeof(int), sizeof(int)}, {11, 3 * sizeof(int), sizeof(int)}, {15, 4 * sizeof(int), sizeof(int)}, {20, 5 * sizeof(int), sizeof(int)}, {21, 6 * sizeof(int), sizeof(int)}, {22, 7 * sizeof(int), sizeof(int)}};
    std::memcpy(b.entries, entries, sizeof entries);
    b.spec = {8, b.entries, sizeof(b.specData), b.specData};
    b.stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    b.stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; b.stages[0].module = r.vert; b.stages[0].pName = "main"; b.stages[0].pSpecializationInfo = &b.spec;
    b.stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    b.stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; b.stages[1].module = r.frag; b.stages[1].pName = "main"; b.stages[1].pSpecializationInfo = &b.spec;
    b.rendering = mc2vk::dynrender::pipelineInfo(3, r.fmts, r.depthFmt);
    b.gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    b.gp.pNext = &b.rendering;
    b.gp.stageCount = 2; b.gp.pStages = b.stages;
    b.gp.pVertexInputState = &b.vin; b.gp.pInputAssemblyState = &b.ia;
    b.gp.pViewportState = &b.vps; b.gp.pRasterizationState = &b.rs;
    b.gp.pMultisampleState = &b.ms; b.gp.pDepthStencilState = &b.ds; b.gp.pColorBlendState = &b.cb;
    b.gp.pDynamicState = &b.dsci;
    b.gp.layout = r.layout; b.gp.renderPass = VK_NULL_HANDLE; b.gp.subpass = 0;
}

// The reflection island's planar set: the main set's shaders and layout, reverse front faces, one RGBA16F colour target, depth GREATER (masked dry
// pixels have depth 1.0), the reflection RGB premultiplied by the fringe blend. Spec constants 0 quality, 1 uPropTex[] length, 2 kOpaqueOnly, 10 and
// 11 kTwoSided. Built on prop_fill_pipeline, then stepped to the state init_island's planar sequence left its locals in.
enum class PlanarKind : uint8_t { Fringe, Core, Opaque };
void prop_fill_planar_pipeline(PropPipelineBuild& b, const PropPipelineRecipe& r, PlanarKind kind, bool dbl) {
    prop_fill_pipeline(b, r, PropVariant::Opaque);
    b.rs.cullMode = dbl ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    b.rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    b.ds.depthWriteEnable = kind == PlanarKind::Fringe ? VK_FALSE : VK_TRUE;
    b.ds.depthCompareOp = VK_COMPARE_OP_GREATER;
    b.cba[0] = {};
    b.cba[0].blendEnable = kind == PlanarKind::Fringe ? VK_TRUE : VK_FALSE;   // the blend factors stay set for the later core and opaque pipelines
    b.cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    b.cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    b.cba[0].colorBlendOp = VK_BLEND_OP_ADD;
    b.cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    b.cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    b.cba[0].alphaBlendOp = VK_BLEND_OP_ADD;
    b.cba[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    b.cba[1] = {}; b.cba[2] = {};   // normal and id are write-masked, not blended
    const int quality = b.specData[0];
    const int data[5] = {quality, static_cast<int>(r.texSlots), kind == PlanarKind::Opaque ? 1 : 0, 1, dbl ? 1 : 0};
    std::memset(b.specData, 0, sizeof b.specData); std::memcpy(b.specData, data, sizeof data);
    const VkSpecializationMapEntry entries[5] = {{0, 0, sizeof(int)}, {1, sizeof(int), sizeof(int)}, {2, 2 * sizeof(int), sizeof(int)}, {10, 3 * sizeof(int), sizeof(int)}, {11, 4 * sizeof(int), sizeof(int)}};
    std::memset(b.entries, 0, sizeof b.entries); std::memcpy(b.entries, entries, sizeof entries);
    b.spec = {5, b.entries, 5 * sizeof(int), b.specData};
}

// The compaction compute pipeline: set 0 only, push = the HZB-active flag.
void prop_fill_cull_pipeline(VkComputePipelineCreateInfo& cpi, VkShaderModule shader, VkPipelineLayout layout) {
    cpi = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cpi.stage.module = shader; cpi.stage.pName = "main"; cpi.layout = layout;
}

bool init_island(ColorPropIsland* s, int w, int h) {
    s->w = w; s->h = h;
    ++g_health.attempted;
    g_propInitReachedBuild = 0;

    if (!mc2vk::ensureEngineVulkanContext()) {
        setFallback("engine_vk_context_birth_failed"); return false;
    }
    mc2vk::VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (!ctx.valid()) { setFallback("engine_vk_context_not_valid"); return false; }
    s->instance  = ctx.instance();
    s->phys      = ctx.physicalDevice();
    s->device    = ctx.device();
    s->queue     = ctx.graphicsQueue();
    s->gfxFamily = ctx.graphicsFamily();
    s->allocator = ctx.allocator();
    if (s->device == VK_NULL_HANDLE || s->allocator == VK_NULL_HANDLE) {
        setFallback("engine_vk_device_or_allocator_null"); return false;
    }
    g_health.vulkanAvailable = 1;
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(s->phys, &props);
        std::strncpy(g_health.deviceName, props.deviceName, sizeof(g_health.deviceName) - 1);
        g_health.deviceName[sizeof(g_health.deviceName) - 1] = '\0';
    }

    // Tier-1 is the only live Vulkan prop color path.

    // VK-RUNG8-ITEM5: fire the one-shot MC2_VK_PROP_DIRECT_CHAIN deprecation note if
    // the retired gate was explicitly set (result ignored — always direct-chain-native).

    s->tier1 = true;
    s->wantMaterial = true;
    // VK-PROP-AMBIENT-IBL-1: real ambient/IBL feed also requires Tier-1.
    // Not a separate opt-in gate --
    // this closes a documented parity gap in the same tier the washout fix landed in.
    s->wantLighting = s->tier1;
    if (!s->tier1) { setFallback("gate_off"); return false; }

    if (s->tier1) {
        // ---- TIER-1: fetch the SHARED scene color/normal/depth exportable images the
        // GL scene renders terrain into (built by the postprocess seams; the island
        // co-writes props into these SAME images in-place). Any missing => not ready yet,
        // retry next frame. ----
        s->t1_colorRes  = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
        s->t1_normalRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
        s->t1_depthRes  = mc2SharedSceneDepthGetResource();
        s->t1_idRes     = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_OBJECT_ID);
        if (!s->t1_idRes && RenderWorld::IsObjectIdBufferEnabled()) {
            setFallback("tier1_object_id_not_ready");   // the id image is realised a frame or two after the colour; retry
            return false;
        }
        // VK-RUNG8-ITEM5: direct-chain-native only. The shared GBuffer is VK-only and
        // left Vulkan-owned by the terrain first-owner; only the VkImageResources are
        // required (no GL interop view, no GL<->VK semaphore handoff).
        if (!s->t1_colorRes || !s->t1_normalRes || !s->t1_depthRes) {
            setFallback("tier1_shared_gbuffer_not_ready");
            return false;
        }
        // VK-FIELD-ORACLE-1 / crash-C0000005-at-0x20 FIX: the pointers above can be
        // non-null while the underlying shared images have NOT been created yet (the
        // struct exists but view==VK_NULL_HANDLE, format==VK_FORMAT_UNDEFINED). That
        // happens at frame 1 in the field env (boot/warmup race): the postprocess
        // seam allocates the shared color/normal/depth images a few frames after the
        // renderLists prop pass first fires. Building the renderpass with an UNDEFINED
        // format + a framebuffer with NULL views yields a malformed pipeline that the
        // AMD ICD dereferences (crash at vkCreateGraphicsPipelines), and the
        // non-crashing variant (stale/empty target) is exactly why props were
        // INVISIBLE under the field env. Decline until every shared attachment is
        // fully realized; run() leaves g_island null so we retry next frame (the
        // established decline+retry pattern), and once ready we init against VALID
        // views so props actually co-write into the composited shared color.
        {
            VkImageResource* cR = reinterpret_cast<VkImageResource*>(s->t1_colorRes);
            VkImageResource* nR = reinterpret_cast<VkImageResource*>(s->t1_normalRes);
            VkImageResource* dR = reinterpret_cast<VkImageResource*>(s->t1_depthRes);
            const bool ready =
                cR->view.get() != VK_NULL_HANDLE && cR->format != VK_FORMAT_UNDEFINED &&
                nR->view.get() != VK_NULL_HANDLE && nR->format != VK_FORMAT_UNDEFINED &&
                dR->view.get() != VK_NULL_HANDLE && dR->format != VK_FORMAT_UNDEFINED &&
                cR->w > 0 && cR->h > 0;
            if (!ready) {
                setFallback("tier1_shared_gbuffer_images_not_realized");
                return false;
            }
            // Dynamic rendering still requires realized attachments at the requested extent.
            // run_props refreshes these borrowed resources after scene-target replacement.
            if (static_cast<int>(cR->w) != w || static_cast<int>(cR->h) != h) {
                setFallback("tier1_shared_gbuffer_size_mismatch");
                return false;
            }
        }
        g_propInitReachedBuild = 1;
        s->useInterop = false;
        vlog("TIER-1 shared-GBuffer co-write ACTIVE — in-place RGBA16F color(MRT0)+normal(MRT1) "
             "+ shared D32S8 depth (direct-chain native, no interop).");
    }
    if (s->tier1) {
        VkImageResource* colorRes  = reinterpret_cast<VkImageResource*>(s->t1_colorRes);
        VkImageResource* normalRes = reinterpret_cast<VkImageResource*>(s->t1_normalRes);
        VkImageResource* depthRes  = reinterpret_cast<VkImageResource*>(s->t1_depthRes);

        VkImageResource* idRes = reinterpret_cast<VkImageResource*>(s->t1_idRes);
        const bool haveId = idRes && idRes->view.get() != VK_NULL_HANDLE;
        s->t1_haveId = haveId;   // OBJECT-ID-1: MRT2 = shared R32_UINT object id (LOAD, STORE); with the id buffer off the slot is unused and the pipelines mask it
        s->t1_fmts[0] = colorRes->format; s->t1_fmts[1] = normalRes->format; s->t1_fmts[2] = haveId ? idRes->format : VK_FORMAT_UNDEFINED;
        s->t1_depthFmt = depthRes->format;   // the pass itself is recorded by t1_begin_pass (dynamic rendering, no VkRenderPass/VkFramebuffer)
    }

    // ---- Descriptor layout/pool/set (UBO binding0 VS, instance SSBO binding1 VS).
    // VK-P11 STATIC-PROP MATERIAL (tier1 only): binding2 = per-type albedo-layer SSBO
    // (VS), binding3 = albedo sampler2DArray (FS). Declared on the tier1 layout even
    // when material isn't ready (dummy layer SSBO + dummy 1x1 array bound) so the
    // Tier-1 shaders can always reference them; the shader gates real sampling on
    // uFrame.materialReady. base descriptor set keeps exactly 2 bindings when optional feeds are off. ----
    const bool materialBindings = s->tier1 && s->wantMaterial;
    // VK-PROP-AMBIENT-IBL-1: binding4 LightsData SSBO, declared whenever tier1 (not
    // gated on wantMaterial -- ambient/IBL parity is independent of the albedo import).
    const bool lightBinding = s->tier1 && s->wantLighting;
    {
        // Base bindings 0(UBO),1(inst SSBO); optional +4(LightsData SSBO, VS). Material
        // (tier1 + MC2_VK_PROP_MATERIAL): +2(alpha-OFF layer SSBO VS), 3(alpha-OFF albedo
        // FS), 5(alpha-ON layer SSBO VS), 6(alpha-ON albedo FS).
        s->propTexSlots = prop_tex_slots(s->phys, &s->drawIndirectLimit);
        PropSetLayoutDesc layoutDesc;
        prop_set_layout(layoutDesc, s->tier1, materialBindings, lightBinding, s->propTexSlots);
        const VkDescriptorSetLayoutCreateInfo& lci = layoutDesc.lci;
        if (!mc2vk::create(s->dsl, s->device, [&](VkDescriptorSetLayout* h) { return vkCreateDescriptorSetLayout(s->device, &lci, nullptr, h); })) {
            vlog("vkCreateDescriptorSetLayout failed."); return false;
        }
        // VK-PROP-FENCE-DEFER-1: TWO sets (one per parity slot), so pool sizes double.
        // Dynamic: 0 UBO; 1 + 4 (lights) SSBO. Static SSBOs: layer tables (2, 5) and the hot-colour table (7).
        VkDescriptorPoolSize sizes[5]{};
        uint32_t nsz = 0;
        sizes[nsz++] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, mc2vk::kMaxFramesInFlight};
        sizes[nsz++] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, mc2vk::kMaxFramesInFlight * (1u + (lightBinding ? 1u : 0u))};
        sizes[nsz++] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, mc2vk::kMaxFramesInFlight * ((materialBindings ? 2u : 0u) + (s->tier1 ? 5u : 0u) + (s->tier1 && mc2::gate::get<"MC2_TREE_SMALLTRI_CULL">() ? 1u : 0u) + 2u)};
        sizes[nsz++] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, mc2vk::kMaxFramesInFlight * ((materialBindings ? 2u * mc2::prop_buckets::kMaxBuckets : 0u) + 4u + s->propTexSlots)};
        sizes[nsz++] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, mc2vk::kMaxFramesInFlight};
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = mc2vk::kMaxFramesInFlight; pci.poolSizeCount = nsz; pci.pPoolSizes = sizes;
        if (!mc2vk::create(s->pool, s->device, [&](VkDescriptorPool* h) { return vkCreateDescriptorPool(s->device, &pci, nullptr, h); })) {
            vlog("vkCreateDescriptorPool failed."); return false;
        }
        VkDescriptorSetLayout layouts[mc2vk::kMaxFramesInFlight]; for (auto& layout : layouts) layout = s->dsl.get();
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = s->pool.get(); dsai.descriptorSetCount = mc2vk::kMaxFramesInFlight; dsai.pSetLayouts = layouts;
        if (MC2_VK_ALLOC_SETS(s->device, &dsai, s->set) != VK_SUCCESS) {
            vlog("vkAllocateDescriptorSets failed."); return false;
        }
        if (s->tier1 && !cp_upload_hot_table(s, {})) { setFallback("hot_buf_failed"); return false; }
        if (!cp_import_authored(s, nullptr)) { setFallback("authored_material_dummy_failed"); return false; }
        write_descriptors(s);
    }

    // ---- TIER-1 Pipeline: same 40B vertex stream, but emits TWO GBuffer outputs
    // (loc0 lit color, loc1 GBuffer1 normal+0.25), reverse-Z GEQUAL depth-test+WRITE,
    // cull NONE, and NO blend on either attachment (opaque in-place overwrite — a
    // winning prop fragment fully replaces the terrain GBuffer pixel, matching GL). ----
    if (s->tier1) {
        s->t1_vert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "color_prop_tier1.vert.spv"));
        s->t1_frag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "color_prop_tier1.frag.spv"));
        if (!s->t1_vert || !s->t1_frag) { setFallback("tier1_spv_load_failed"); return false; }
        {
            auto& rtCtx = mc2vk::getOrCreateEngineVulkanContext();
            if (rtCtx.rt().rayQuery) {
                s->t1_sunFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "color_prop_tier1_rt.frag.spv"));
                s->sunReady = static_cast<bool>(s->t1_sunFrag);
                for (auto& sunSet : s->sunSets)
                    if (!sunSet.create(rtCtx, mc2vk::rt::kSunShadowBindings, 0, VK_SHADER_STAGE_FRAGMENT_BIT)) s->sunReady = false;
            }
        }

        // VK-FLIP-FIELD-REPORT-2 BLACK-FENCE FIX: per-PACKET albedo layer push constant
        // (2x int32 = layerOff, layerOn). GL's coalesce path samples texArrayLayer per
        // DRAW (PerDrawEntry), not per typeID — a multi-packet type (e.g. a fence type
        // with separate "post"/"arch" sub-mesh packets) can have DIFFERENT textures per
        // packet. The prior per-type SSBO lookup (by inst.typeID) forced every packet
        // of a type to reuse one ("first-valid-wins") layer, so non-first packets
        // sampled the WRONG BC7 layer/UV combination — this is what produced solid-black
        // fragments (wrong layer decodes to a black margin block, alpha>=0.5 so no
        // alpha-test discard masked it). Fixed here: each vkCmdDrawIndexed for a packet
        // now pushes THAT packet's own layer, consumed directly by vert/frag instead of
        // the SSBO-by-typeID path.
        // FENCE-UVSCALE-1: widened 8 -> 16 bytes (2x int32 layer + 2x float
        // uvScale). Well inside the Vulkan-guaranteed minimum
        // maxPushConstantsSize of 128 bytes (spec table 32.1) -- no need to
        // pack into half floats or move to the per-instance SSBO path.
        // GPU-driven props: the per-packet data moved to the packet-row buffer, indexed by packetBase + gl_DrawID; the push is that buffer's device
        // address plus the first row of the list the indirect call draws (PropPacketPush; read by both stages).
        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pcr.offset = 0; pcr.size = sizeof(PropPacketPush);

        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        if (!s->groundLighting.init(s->device)) return false;
        VkSamplerCreateInfo treeSampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        treeSampler.magFilter = treeSampler.minFilter = VK_FILTER_NEAREST;
        treeSampler.addressModeU = treeSampler.addressModeV = treeSampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        treeSampler.compareEnable = VK_TRUE; treeSampler.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        if (!mc2vk::create(s->treeShadowSampler, s->device, [&](VkSampler* out) { return vkCreateSampler(s->device, &treeSampler, nullptr, out); })) return false;
        const VkDescriptorSetLayout propLayouts[]{s->dsl.get(), s->groundLighting.layout(), s->sunReady ? s->sunSets[0].setLayout() : VK_NULL_HANDLE};
        plci.setLayoutCount = s->sunReady ? 3 : 2; plci.pSetLayouts = propLayouts;
        plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
        if (!mc2vk::create(s->playout, s->device, [&](VkPipelineLayout* h) { return vkCreatePipelineLayout(s->device, &plci, nullptr, h); })) {
            vlog("TIER-1 vkCreatePipelineLayout failed."); return false;
        }
        {   // The compaction pass: set 0 only (same layout, bound with the same dynamic offsets); the push is the HZB-active flag.
            s->cullShader = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "color_prop_cull.comp.spv"));
            if (!s->cullShader) { setFallback("tier1_cull_spv_load_failed"); return false; }
            const VkPushConstantRange cpcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
            const VkDescriptorSetLayout cullSetLayout = s->dsl.get();
            VkPipelineLayoutCreateInfo cli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            cli.setLayoutCount = 1; cli.pSetLayouts = &cullSetLayout; cli.pushConstantRangeCount = 1; cli.pPushConstantRanges = &cpcr;
            if (!mc2vk::create(s->cullLayout, s->device, [&](VkPipelineLayout* h) { return vkCreatePipelineLayout(s->device, &cli, nullptr, h); })) {
                vlog("TIER-1 cull vkCreatePipelineLayout failed."); return false;
            }
            VkComputePipelineCreateInfo cpi;
            prop_fill_cull_pipeline(cpi, s->cullShader.get(), s->cullLayout.get());
            if (!mc2vk::create(s->cullPipe, s->device, [&](VkPipeline* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &cpi, nullptr, h); })) {
                vlog("TIER-1 cull compute pipeline failed."); return false;
            }
        }
        if (mc2::gate::get<"MC2_TREE_SMALLTRI_CULL">()) {   // PERF-TREES S5: the filter is an extra pass; a failure to build it leaves the props unfiltered
            s->triFilterShader = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "tree_smalltri_cull.comp.spv"));
            const VkPushConstantRange fpcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(TriFilterPush)};
            const VkDescriptorSetLayout filterSetLayout = s->dsl.get();
            VkPipelineLayoutCreateInfo fli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            fli.setLayoutCount = 1; fli.pSetLayouts = &filterSetLayout; fli.pushConstantRangeCount = 1; fli.pPushConstantRanges = &fpcr;
            VkComputePipelineCreateInfo fpi;
            if (s->triFilterShader && mc2vk::create(s->triFilterLayout, s->device, [&](VkPipelineLayout* h) { return vkCreatePipelineLayout(s->device, &fli, nullptr, h); })) {
                prop_fill_cull_pipeline(fpi, s->triFilterShader.get(), s->triFilterLayout.get());
                if (!mc2vk::create(s->triFilterPipe, s->device, [&](VkPipeline* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &fpi, nullptr, h); }))
                    vlog("TIER-1 small-triangle filter pipeline failed; props stay unfiltered.");
            } else vlog("TIER-1 small-triangle filter shader or layout failed; props stay unfiltered.");
        }

        VkVertexInputBindingDescription vib{};
        vib.binding   = 0;
        // VK-FIELD-ORACLE-1 PROPS-INVISIBLE ROOT CAUSE: vib.stride was left 0.
        // With stride 0 every vertex index fetches byte offset 0 (vertex 0), so
        // ALL triangles collapse to a degenerate point -> the prop draws execute
        // (used_vulkan>0, 991 instances, 69 typeRuns) but rasterize ZERO fragments
        // -> props invisible under BOTH the field and strict VK envs, while the
        // shadow island (its OWN correctly-strided pipeline + light-view transform)
        // still cast prop shadows -- which is exactly the "shadows visible, geometry
        // absent" symptom. The shared prop geometry feed is a tightly-packed 40-byte
        // vertex (pos vec3 @0, normal vec3 @12, uv vec2 @24, colorSeed u32 @32,
        // typeAux u32 @36 == 40B), matching the hardcoded attribute offsets below
        // and the feed's stride=40 (asserted post-upload in upload_geometry_once).
        vib.stride    = mc2_static_prop_vertex_stride();  // batcher's kVertexStride (pipeline is baked before upload)
        vib.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        VkVertexInputAttributeDescription via[5]{};
        via[0].location = 0; via[0].binding = 0; via[0].format = VK_FORMAT_R32G32B32_SFLOAT; via[0].offset = 0;
        via[1].location = 1; via[1].binding = 0; via[1].format = VK_FORMAT_R32G32B32_SFLOAT; via[1].offset = 12;
        via[2].location = 2; via[2].binding = 0; via[2].format = VK_FORMAT_R32G32_SFLOAT;    via[2].offset = 24;
        via[3].location = 3; via[3].binding = 0; via[3].format = VK_FORMAT_R32_UINT;         via[3].offset = 32;
        via[4].location = 4; via[4].binding = 0; via[4].format = VK_FORMAT_R32_UINT;         via[4].offset = 36;
        VkPipelineVertexInputStateCreateInfo vin{};
        vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &vib;
        vin.vertexAttributeDescriptionCount = 5; vin.pVertexAttributeDescriptions = via;

        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vps{};
        vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vps.viewportCount = 1; vps.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        // GL's StaticPropOpaque / StaticPropAlphaTest pipelines cull back faces (CCW front); the props were drawn double-sided here, so faces GL
        // culls (the inner panels of the hex lattice props) covered the faces behind them. The island projects with GL's
        // clip matrix into an unflipped viewport, which mirrors window y, so GL's CCW front arrives here clockwise.
        rs.cullMode = VK_CULL_MODE_BACK_BIT;   // single-sided lists; the double-sided variants below switch to cull none
        rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        // Reverse-Z GEQUAL, test+WRITE on (matches GL StaticPropOpaque; props occlude
        // vs the SHARED scene depth GL authored — the point of Tier-1).
        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        // NO blend on EITHER attachment: opaque in-place overwrite. GBuffer1 is NOT
        // alpha-blendable (premult-over would corrupt the normal+class encoding), and
        // the color pass is opaque, so a winning fragment writes rgba directly.
        VkPipelineColorBlendAttachmentState cba[3]{};
        for (int k = 0; k < 3; ++k) {
            cba[k].blendEnable = VK_FALSE;
            cba[k].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        }
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        if (!s->t1_haveId) cba[2].colorWriteMask = 0;
        cb.attachmentCount = 3; cb.pAttachments = cba;

        VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dsci{};
        dsci.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dsci.dynamicStateCount = 2; dsci.pDynamicStates = dyn;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = s->t1_vert.get(); stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = s->t1_frag.get(); stages[1].pName = "main";
        // Compile the small-EU preset without material detail/specular and long light walks.
        // Constant 2 (kOpaqueOnly) is 0 here; the opaque pipeline below sets it to 1.
        // Constant 11 (kTwoSided) is 0 for the single-sided pipelines, 1 for the double-sided variants; both stages read it.
        s->debugViewBuilt = RenderCore::sceneDebugShaderActive();
        const int treeSun = static_cast<int>(mc2::gate::get<"MC2_TREE_SUN_RAY">());
        int specData[8] = {mc2::options::lowCost() ? (mc2::options::current().baseQuality == 0 ? 0 : 1) : 2,
                           static_cast<int>(s->propTexSlots), 0, 0, 0, s->debugViewBuilt ? 1 : 0, treeSun % 10, treeSun / 10};
        // Constant 15 (kDepthOnly) is 1 only for the core depth pre-pass pipelines.
        // Constant 20 (kDebugViewSpec) is 1 only while a scene debug view is active; a change rebuilds the island (acquire).
        const VkSpecializationMapEntry qualityEntry[8] = {{0, 0, sizeof(int)}, {1, sizeof(int), sizeof(int)}, {2, 2 * sizeof(int), sizeof(int)}, {11, 3 * sizeof(int), sizeof(int)}, {15, 4 * sizeof(int), sizeof(int)}, {20, 5 * sizeof(int), sizeof(int)}, {21, 6 * sizeof(int), sizeof(int)}, {22, 7 * sizeof(int), sizeof(int)}};
        const VkSpecializationInfo qualityInfo{8, qualityEntry, sizeof(specData), specData};
        stages[0].pSpecializationInfo = &qualityInfo;
        stages[1].pSpecializationInfo = &qualityInfo;
        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2; gp.pStages = stages;
        gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vps; gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb;
        gp.pDynamicState = &dsci;
        const VkPipelineRenderingCreateInfo t1Rendering = mc2vk::dynrender::pipelineInfo(3, s->t1_fmts, s->t1_depthFmt);
        gp.pNext = &t1Rendering;
        gp.layout = s->playout.get(); gp.renderPass = VK_NULL_HANDLE; gp.subpass = 0;
        // opaque = FS discards compiled out (kOpaqueOnly) so early Z runs; dbl = cull none + back-face lighting (kTwoSided).
        // PERF-32 slice 2: the main set is described by prop_fill_pipeline, the function the pipeline registry enumerates with, so what the
        // workers prewarm is what is built here. The locals above stay the planar set's starting state (rs/ds/cba are still stepped below).
        PropPipelineRecipe mainRecipe;
        mainRecipe.vert = s->t1_vert.get(); mainRecipe.frag = s->t1_frag.get(); mainRecipe.layout = s->playout.get();
        std::memcpy(mainRecipe.fmts, s->t1_fmts, sizeof mainRecipe.fmts); mainRecipe.depthFmt = s->t1_depthFmt;
        mainRecipe.haveId = s->t1_haveId; mainRecipe.texSlots = s->propTexSlots; mainRecipe.debugView = s->debugViewBuilt;
        auto makePipe = [&](mc2vk::OwnedPipeline& dst, std::string_view name, PropVariant variant, bool opaque, bool dbl, bool depthOnly = false, int sunIdx = -1) {
            if (s->imageSource) return true;   // the reflection island records only the planar set below; the main set is the main island's
            rs.cullMode = dbl ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
            specData[2] = opaque ? 1 : 0; specData[3] = dbl ? 1 : 0; specData[4] = depthOnly ? 1 : 0;
            PropPipelineBuild build;
            prop_fill_pipeline(build, mainRecipe, variant);
            if (!mc2vk::create(dst, s->device, [&](VkPipeline* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &build.gp, nullptr, h); })) {
                vlog("TIER-1 %s vkCreateGraphicsPipelines failed.", name.data()); setFallback("tier1_pipeline_failed"); return false;
            }
            mc2vk::nameObject(s->device, dst.get(), name.data());
            if (sunIdx >= 0 && s->sunReady) {
                build.stages[1].module = s->t1_sunFrag.get();
                const bool ok = mc2vk::create(s->t1_sunPipes[sunIdx], s->device, [&](VkPipeline* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &build.gp, nullptr, h); });
                if (!ok) { vlog("TIER-1 %s sun variant failed.", name.data()); setFallback("tier1_pipeline_failed"); return false; }
            }
            return true;
        };
        if (!makePipe(s->t1_opaqueDepthPipe, "colorprop.tier1OpaqueDepthPipe", PropVariant::OpaqueDepth, true, false, true) || !makePipe(s->t1_opaqueDepthDblPipe, "colorprop.tier1OpaqueDepthDblPipe", PropVariant::OpaqueDepthDbl, true, true, true)) return false;
        if (!makePipe(s->t1_opaquePipe, "colorprop.tier1OpaquePipe", PropVariant::Opaque, true, false, false, 0) || !makePipe(s->t1_opaqueDblPipe, "colorprop.tier1OpaqueDblPipe", PropVariant::OpaqueDbl, true, true, false, 1)) return false;
        {   // Core depth pre-pass: the colour pass's discards and coverage cut, depth written, every colour output masked.
            const VkColorComponentFlags masks[3] = {cba[0].colorWriteMask, cba[1].colorWriteMask, cba[2].colorWriteMask};
            for (auto& a : cba) a.colorWriteMask = 0;
            const bool ok = makePipe(s->t1_depthPipe, "colorprop.tier1DepthPipe", PropVariant::Depth, false, false, true) && makePipe(s->t1_depthDblPipe, "colorprop.tier1DepthDblPipe", PropVariant::DepthDbl, false, true, true);
            for (int k = 0; k < 3; ++k) cba[k].colorWriteMask = masks[k];
            if (!ok) return false;
        }
        // Core colour pass: only the fragment that won the pre-pass depth (EQUAL, no write); the same discards, so a cut fragment never shades.
        ds.depthWriteEnable = VK_FALSE; ds.depthCompareOp = VK_COMPARE_OP_EQUAL;
        if (!makePipe(s->t1_pipe, "colorprop.tier1Pipe", PropVariant::Core, false, false, false, 2) || !makePipe(s->t1_dblPipe, "colorprop.tier1DblPipe", PropVariant::CoreDbl, false, true, false, 3)) return false;
        ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

        // PROP-COVERAGE-1 fringe pipeline: the second pass over the alpha-tested packets that
        // blends the coverage the core pass cut (see color_prop_tier1.frag). Same shaders and
        // layout; depth TEST only (a fringe never hides what is behind it), MRT0 straight-alpha
        // over with the destination alpha kept, MRT1 (normal + shadow class, not blendable)
        // write-masked. Per-attachment state relies on independentBlend, which the device
        // profile requires.
        cba[0].blendEnable = VK_TRUE;
        cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba[0].colorBlendOp = VK_BLEND_OP_ADD;
        cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba[0].alphaBlendOp = VK_BLEND_OP_ADD;
        cba[1].blendEnable = VK_FALSE;
        cba[1].colorWriteMask = 0;
        cba[2].colorWriteMask = 0;   // a fringe blends coverage the core pass cut; it never owns the pixel id
        if (!makePipe(s->t1_fringePipe, "colorprop.tier1FringePipe", PropVariant::Fringe, false, false, false, 4) || !makePipe(s->t1_fringeDblPipe, "colorprop.tier1FringeDblPipe", PropVariant::FringeDbl, false, true, false, 5)) return false;
        specData[2] = 0; specData[3] = 0;

        // Mirrored view (the reflection island's set): see prop_fill_planar_pipeline.
        PropPipelineRecipe planarRecipe = mainRecipe;
        planarRecipe.fmts[0] = VK_FORMAT_R16G16B16A16_SFLOAT; planarRecipe.fmts[1] = planarRecipe.fmts[2] = VK_FORMAT_UNDEFINED; planarRecipe.depthFmt = VK_FORMAT_D32_SFLOAT;
        auto makePlanar = [&](mc2vk::OwnedPipeline& dst, PlanarKind kind, bool dbl) {
            if (!s->imageSource) return true;   // the main island never records the planar (reflection) set
            PropPipelineBuild build;
            prop_fill_planar_pipeline(build, planarRecipe, kind, dbl);
            return mc2vk::create(dst, s->device, [&](VkPipeline* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &build.gp, nullptr, h); });
        };
        if (!makePlanar(s->planarFringePipe, PlanarKind::Fringe, false) || !makePlanar(s->planarFringeDblPipe, PlanarKind::Fringe, true)) return false;
        if (!makePlanar(s->planarCorePipe, PlanarKind::Core, false) || !makePlanar(s->planarCoreDblPipe, PlanarKind::Core, true)) return false;
        if (!makePlanar(s->planarOpaquePipe, PlanarKind::Opaque, false) || !makePlanar(s->planarOpaqueDblPipe, PlanarKind::Opaque, true)) return false;
    }

    // ---- Command pool + 2 command buffers (per parity). ----
    {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = 0;
        pci.queueFamilyIndex = s->gfxFamily;
        if (!mc2vk::create(s->cpool, s->device, [&](VkCommandPool* h) { return vkCreateCommandPool(s->device, &pci, nullptr, h); })) {
            vlog("vkCreateCommandPool failed."); return false;
        }
        for (uint32_t i = 0; i < mc2vk::kMaxFramesInFlight; ++i) {
            VkCommandBufferAllocateInfo cai{};
            cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
            if (!mc2vk::create(s->slotPool[i], s->device, [&](VkCommandPool* h) { return vkCreateCommandPool(s->device, &pci, nullptr, h); })) {
                vlog("vkCreateCommandPool failed."); return false;
            }
            cai.commandPool = s->slotPool[i].get();
            if (vkAllocateCommandBuffers(s->device, &cai, &s->cbuf[i]) != VK_SUCCESS) {
                vlog("vkAllocateCommandBuffers failed."); return false;
            }
            if (!mc2vk::create(s->latePool[i], s->device, [&](VkCommandPool* h) { return vkCreateCommandPool(s->device, &pci, nullptr, h); })) return false;
            cai.commandPool = s->latePool[i].get();
            if (vkAllocateCommandBuffers(s->device, &cai, &s->lateCbuf[i]) != VK_SUCCESS) return false;
        }
    }

    // VK-P11 STATIC-PROP MATERIAL: bind a valid dummy albedo array + layer SSBO now
    // (needs the command pool above for the one-shot upload) so binding3 is a valid
    // descriptor before the first frame. The REAL array is imported once geometry is
    // finalized (cp_import_albedo_array in run()); materialReady gates FS sampling.
    if (s->wantMaterial && s->tier1) {
        if (!cp_ensure_dummy_albedo(s, cp_target_off(s))) { setFallback("material_dummy_failed"); return false; }
        // VK-P11 STATIC-PROP MATERIAL alpha-ON: dummy alpha-ON array + layer SSBO so
        // bindings 5+6 are valid before the first frame (materialReadyOn gates sampling).
        if (!cp_ensure_dummy_albedo(s, cp_target_on(s))) { setFallback("material_on_dummy_failed"); return false; }
        int32_t neg = -1;
        if (!cp_upload_layer_table(s, &neg, 1))    { setFallback("material_layer_buf_failed"); return false; }
        if (!cp_upload_layer_table_on(s, &neg, 1)) { setFallback("material_on_layer_buf_failed"); return false; }
        write_descriptors(s);  // now writes bindings 2/3 (alpha-OFF) + 5/6 (alpha-ON) dummies too
    }

    s->inited = true;
    setFallback("");
    vlog("island initialized kind=%s %dx%d (borrowed shared device; Tier-1 shared-GBuffer prop co-write).", s->imageSource ? "planar" : "main", w, h);
    return true;
}

#include "vulkan_canopy_pass.inl"

static const ColorPropIsland& geometrySource(const ColorPropIsland* s) {
    return s->imageSource ? *s->imageSource : *s;
}

// Keep a single copy of the map geometry for the main and reflected views.
static bool upload_geometry_impl(ColorPropIsland* s) {
    if (s->imageSource && !s->imageSource->geomUploaded) return false;
    if (s->geomUploaded) return true;
    Mc2ShadowGeomFeed feed{};
    if (!mc2_shadow_island_get_geometry_feed(&feed)) return false;
    // The vertex / index bytes come from the batcher's CPU copy (the bytes the GL buffers were created from).
    const void* vboCpu = nullptr; const void* iboCpu = nullptr;
    uint64_t vboBytes = 0, iboBytes = 0;
    if (!mc2_static_prop_geometry_cpu(&vboCpu, &vboBytes, &iboCpu, &iboBytes)) return false;
    // The accessor never reports empty staging; a size that differs from the feed means the two describe different maps.
    if (vboBytes != feed.vboBytes || iboBytes != feed.iboBytes) {
        vlog("geometry declined: the CPU copy (%llu / %llu bytes) does not match the feed (%llu / %llu).",
             static_cast<unsigned long long>(vboBytes), static_cast<unsigned long long>(iboBytes), static_cast<unsigned long long>(feed.vboBytes),
             static_cast<unsigned long long>(feed.iboBytes));
        return false;
    }
    if (!s->imageSource) {
        // Static geometry is read every frame. Keep the identical bytes in device
        // memory rather than the CPU-writable allocation createFilled() provides.
        mc2vk::OwnedBuffer stageVertices, stageIndices, stageTable;
        // PERF-TREES S5: with the filter gate on, the island's own index copy has each tree LOD0/LOD1 packet's triangles sorted by size and a table
        // of those sizes sits beside it (the shared batcher copy, the shadow island and the RT scene keep the authored order).
        std::vector<uint32_t> filterIndices;
        std::vector<TreeSmallTri::Slot> filterTable;
        if (mc2::gate::get<"MC2_TREE_SMALLTRI_CULL">() && s->triFilterPipe) {
            filterIndices.assign(static_cast<const uint32_t*>(iboCpu), static_cast<const uint32_t*>(iboCpu) + iboBytes / sizeof(uint32_t));
            filterTable.assign(filterIndices.size() / 3u, TreeSmallTri::Slot{0u, 0u});
            std::vector<uint8_t> done(feed.packetCount, 0);
            uint64_t tris = 0, packets = 0;
            for (uint32_t t = 0; t < feed.typeCount; ++t) {
                const auto tier = mc2_static_prop_tree_lod_tier(t);
                if (!tier || *tier > 1) continue;
                for (uint32_t p = 0; p < feed.typePacketCount[t]; ++p) {
                    const uint32_t pk = feed.typeFirstPacket[t] + p;
                    if (pk >= feed.packetCount || done[pk]) continue;
                    done[pk] = 1;
                    const Mc2ShadowPacket& pkt = feed.packets[pk];
                    if (TreeSmallTri::buildPacket(filterIndices, filterTable, static_cast<const uint8_t*>(vboCpu), vboBytes, feed.vertexStride,
                                                  pkt.firstIndex, pkt.indexCount, pkt.baseVertex)) { tris += pkt.indexCount / 3u; ++packets; }
                }
            }
            s->triFilterTris = tris; s->triFilterPackets = packets;
            if (packets == 0) { filterIndices.clear(); filterTable.clear(); }
            vlog("small-triangle filter table: %llu packets, %llu triangles sorted.", static_cast<unsigned long long>(packets), static_cast<unsigned long long>(tris));
        }
        const void* iboUpload = filterIndices.empty() ? iboCpu : filterIndices.data();
        const uint64_t tableBytes = filterIndices.empty() ? 0 : filterTable.size() * sizeof(TreeSmallTri::Slot);
        // The RT scene (vk_rt_scene.h) builds the static-prop BLASes straight from this VBO.
        const VkBufferUsageFlags rtBuildInput = mc2vk::getOrCreateEngineVulkanContext().rt().accel
            ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0;
        const VkBufferUsageFlags pull=canDrawCanopy(s,feed) ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0;
        if (!stageVertices.createFilled(s->allocator, s->device, vboCpu, vboBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "colorprop.stage.vertices") ||
            !stageIndices.createFilled(s->allocator, s->device, iboUpload, iboBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "colorprop.stage.indices") ||
            !s->vbo.createDeviceLocal(s->allocator, s->device, vboBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | rtBuildInput | pull,
                                      "colorprop.vbo") ||
            !s->ibo.createDeviceLocal(s->allocator, s->device, iboBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | pull, "colorprop.ibo") ||
            (tableBytes && (!stageTable.createFilled(s->allocator, s->device, filterTable.data(), tableBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "colorprop.stage.trifilter") ||
                            !s->triTable.createDeviceLocal(s->allocator, s->device, tableBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, "colorprop.trifilter")))) {
            vlog("geometry upload failed (buffer creation or map); retrying next frame.");
            s->vbo.reset();
            s->ibo.reset();
            s->triTable.reset();
            return false;
        }
        auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
        if (!mc2vk::submitOneShot(ctx, [&](VkCommandBuffer cb) {
            const VkBufferCopy vertices{0, 0, vboBytes}, indices{0, 0, iboBytes};
            vkCmdCopyBuffer(cb, stageVertices.get(), s->vbo.get(), 1, &vertices);
            vkCmdCopyBuffer(cb, stageIndices.get(), s->ibo.get(), 1, &indices);
            if (tableBytes) {
                const VkBufferCopy table{0, 0, tableBytes};
                vkCmdCopyBuffer(cb, stageTable.get(), s->triTable.get(), 1, &table);
                mc2vk::sync::cmdMemoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            }
            mc2vk::sync::cmdMemoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                          VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT |
                                          (pull ? VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : 0),
                                          VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                                          (pull ? VK_ACCESS_2_SHADER_STORAGE_READ_BIT : 0));
        }, "colorprop_geometry_upload")) {
            vlog("geometry upload failed (copy submit); retrying next frame.");
            s->vbo.reset();
            s->ibo.reset();
            s->triTable.reset();
            return false;
        }

        // The copy above has completed: the staging buffers must not count against the budget the canopy stream needs.
        stageVertices.reset(); stageIndices.reset(); stageTable.reset();
        if (pull) s->canopy=makeCanopy(s,feed,vboCpu,iboCpu);
        s->canopyWaitsForSun = !pull && !mc2::options::current().rtSunShadows && canDrawCanopy(s, feed, true);
        if (mc2::canopy::available && mc2::options::current().restoredLeaves && mc2::options::current().updatedTrees) {
            using namespace mc2::canopy;
            const auto types=canopyTypes();
            const bool content=std::any_of(types.begin(),types.end(),[](auto& t){ return t.canopyLeaves; });
            status = !content ? State::Missing : !pull ? State::Incompatible :
                     !s->canopy ? State::Resources : State::Ordinary;
            vlog("restored leaves: %s",reason(status.load()));
        }
    }

    s->packets.assign(feed.packets, feed.packets + feed.packetCount);
    s->typeRuns.clear();
    s->typeRuns.resize(feed.typeCount);
    for (uint32_t t = 0; t < feed.typeCount; ++t) {
        s->typeRuns[t].typeID      = t;
        s->typeRuns[t].firstPacket = feed.typeFirstPacket[t];
        s->typeRuns[t].packetCount = feed.typePacketCount[t];
    }
    g_health.geomVerts = static_cast<unsigned long>((feed.vboBytes / (feed.vertexStride ? feed.vertexStride : 1)));
    // VK-FIELD-ORACLE-1: the color pipeline hardcodes a 40-byte vertex binding
    // stride (init_island via[]/vib.stride). If the shared geometry feed ever
    // changes its packed stride, the pipeline's fetch would misalign and props
    // would garble/vanish -- surface it loudly rather than silently.
    if (feed.vertexStride != mc2_static_prop_vertex_stride()) {
        vlog("ERROR: prop geometry stride=%u != pipeline binding stride %u -- "
             "props will misrender; update vib.stride/attributes in init_island.",
             feed.vertexStride, mc2_static_prop_vertex_stride());
    }
    s->geomUploaded = true;
    ++s->resourceGeneration;
    vlog(s->imageSource ? "prop geometry borrowed: vbo=%llu B ibo=%llu B stride=%u packets=%u types=%u kind=planar."
                        : "prop geometry uploaded once: vbo=%llu B ibo=%llu B stride=%u packets=%u types=%u kind=main.",
         static_cast<unsigned long long>(feed.vboBytes), static_cast<unsigned long long>(feed.iboBytes),
         feed.vertexStride, feed.packetCount, feed.typeCount);
    return true;
}

bool upload_geometry_once(ColorPropIsland* s) {
    if (!(s->geomUploaded && s->canopyWaitsForSun && !s->canopy && mc2::options::current().rtSunShadows))
        return upload_geometry_impl(s);
    // Live re-enable: the buffers lack the storage-read usage the pass needs, so the map geometry goes up once more.
    // The working copy stays in use until the new one is complete; one try, then the ordinary drawing stays.
    s->canopyWaitsForSun = false;
    auto vbo = std::move(s->vbo); auto ibo = std::move(s->ibo); auto table = std::move(s->triTable);
    VkBuffer bound[mc2vk::kMaxFramesInFlight];
    std::copy(std::begin(s->triTableBound), std::end(s->triTableBound), bound);
    s->geomUploaded = false;
    if (upload_geometry_impl(s)) {
        auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
        if (vbo) ctx.retire(std::move(vbo));
        if (ibo) ctx.retire(std::move(ibo));
        if (table) ctx.retire(std::move(table));
        for (VkBuffer& b : s->triTableBound) b = VK_NULL_HANDLE;
        s->recorded.reset();
        return true;
    }
    s->vbo = std::move(vbo); s->ibo = std::move(ibo); s->triTable = std::move(table);
    std::copy(std::begin(bound), std::end(bound), s->triTableBound);
    s->geomUploaded = true;
    return true;
}

// currently-bound draw FBO (MainColor at flush() time). Reused water-island shape.
extern "C" void mc2_vk_color_prop_island_invalidate_geometry() {
    mc2vk::rt::scene::invalidateProps();   // the prop BLASes and the TLAS over them go with the map
    ColorPropIsland* s = parkedIsland();
    if (!s) return;
    // The map's geometry retires on the open-frame ticket: in-flight submits may still draw it.
    if (s->vbo) mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->vbo));
    if (s->ibo) mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->ibo));
    if (s->triTable) { mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->triTable)); for (VkBuffer& b : s->triTableBound) b = VK_NULL_HANDLE; }
    if (s->canopy) {
        mc2::canopy::status=mc2::canopy::State::Waiting;
        mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->canopy));
    }
    s->geomUploaded = false;
    s->packets.clear();
    s->lateCount[0] = s->lateCount[1] = 0;
    s->typeRuns.clear();
    // The albedo arrays and the hot-colour table belong to the map too: the next map's feed imports its own (the island itself outlives the map).
    // The previous map's two albedo arrays stay allocated until that import replaces them: the per-parity descriptor sets still name their views, and a set
    // naming a destroyed view must not be bound by a draw before the rewrite, so the GPU memory is retained across a menu stay rather than released here.
    s->materialReady = false;
    s->materialReadyOn = false;
    s->hotReady = false;
    s->hotCpu = {};
    s->authoredReady = false;
    s->authoredRetry = 0;
    s->materialFeedKeys = {};
    s->retryOff = s->retryOn = {};
    s->packetMaterialsReady = false;
    s->packetMaterialIds.clear();
    s->packetDoubleSided.clear();
    ++s->mapGeneration;
    ++s->resourceGeneration;
    mc2vk::bumpDescEpoch();   // map change: every descriptor write cache rewrites once
}

extern "C" uint64_t mc2_color_prop_island_alpha_content_hash() {
    const auto* s = parkedIsland();
    return s && s->materialReadyOn ? s->alphaContentHash : 0;
}

extern "C" int mc2_color_prop_island_get_alpha_arrays(void** views, uint32_t* generation) {
    const ColorPropIsland* s = parkedIsland();
    if (!views || !generation || !s || !s->materialReadyOn || !s->albedoOnTexture[0]) return 0;
    auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
    for (uint32_t b = 0; b < s->albedoOnBuckets; ++b)
        if (!s->albedoOnTexture[b] || !textures.ready(s->albedoOnTexture[b].get())) return 0;
    for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) views[b] = reinterpret_cast<void*>(cp_alpha_on_bucket(s, b).view());
    *generation = s->mapGeneration;
    return 1;
}

extern "C" int mc2_color_prop_island_get_albedo_off_arrays(void** views, uint32_t* generation) {
    const ColorPropIsland* s = parkedIsland();
    if (!views || !generation || !s || !s->materialReady || !s->albedoTexture[0]) return 0;
    auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
    for (uint32_t b = 0; b < s->albedoOffBuckets; ++b)
        if (!s->albedoTexture[b] || !textures.ready(s->albedoTexture[b].get())) return 0;
    for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) views[b] = reinterpret_cast<void*>(cp_alpha_off_bucket(s, b).view());
    *generation = s->mapGeneration;
    return 1;
}

// The raster's PropMaterialGpu table (PropMaterialGpu.h, 64-byte rows, indexed by packetMaterialIds) for a read-only binding. The buffer retires through the
// context's frame fence when the next map replaces it, so a caller reads it within the frame it asked in. 0 until the table is uploaded.
extern "C" int mc2_color_prop_island_get_material_table(uint64_t* buffer, uint32_t* generation) {
    const ColorPropIsland* s = parkedIsland();
    if (!buffer || !generation || !s || !s->materialBuf) return 0;
    *buffer = reinterpret_cast<uint64_t>(s->materialBuf.get());
    *generation = s->mapGeneration;
    return 1;
}

extern "C" int mc2_vk_color_prop_island_enabled() {
    return 1;
}

static bool prepare_mission_resources(ColorPropIsland* s) {
    ZoneScopedN("VKIsl.Props.MissionResources");
    if (s->imageSource && !s->imageSource->geomUploaded) return false;
    { MC2_LOAD_SCOPE("props.geometry"); if (!upload_geometry_once(s)) { setFallback("geometry_not_ready"); return false; } }
    ::graphics::pump_loading_events();

    // VK-P11 STATIC-PROP MATERIAL: copy-once import the alpha-OFF albedo 2D_ARRAY +
    // per-type layer table once geometry is finalized. Fail-soft: any miss (feed not
    // ready, BC7-bucketed, import failure) leaves materialReady=false -> FS keeps teal.
    if (s->wantMaterial && s->tier1) {
        Mc2ColorPropMaterialFeed mf{};
        if (mc2_color_prop_island_get_material_feed(&mf) && mf.arrayKeyOff != 0 && !mf.bucketed) {
            const std::array<uint32_t, 2> keys{mf.arrayKeyOff, mf.arrayKeyOn};
            if (s->materialFeedKeys != keys) {
                s->materialFeedKeys = keys;
                s->retryOff = s->retryOn = {};
                s->authoredReady = false;
                s->authoredRetry = 0;
                s->packetMaterialsReady = false;
            }
            if (s->authoredRetry) {
                --s->authoredRetry;
            } else if (!s->authoredReady && !cp_import_authored(s, &mf)) {
                s->authoredRetry = 60;
                vlog("authored material upload failed; keeping legacy packet routing.");
            }
            auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
            const auto bucketsHeld = [&textures](const auto& list, uint32_t count) {
                for (uint32_t b = 0; b < count; ++b)
                    if (!list[b] || mc2vk::residentTextureLost(list[b], [&](auto h) { return textures.contains(h); })) return false;
                return true;
            };
            bool offHeld = bucketsHeld(s->albedoTexture, s->albedoOffBuckets);
            bool onHeld = bucketsHeld(s->albedoOnTexture, s->albedoOnBuckets);
            // Each group has its own retry budget. A spent budget stops advertising that group's lost arrays
            // (flat-teal fail-soft, no stale hash/RT views) and leaves the other group alone.
            const bool offLostSpent = s->materialReady && !offHeld && s->retryOff.fail();
            const bool onLostSpent = s->materialReadyOn && !onHeld && s->retryOn.fail();
            if (offLostSpent) { s->materialReady = false; s->albedoGlTexImported = 0; }
            if (onLostSpent) { s->materialReadyOn = false; s->albedoOnGlTexImported = 0; }
            if (offLostSpent || onLostSpent) write_descriptors(s);
            const bool offSettled = s->retryOff.spent() || (s->materialReady && s->albedoGlTexImported == mf.arrayKeyOff && offHeld);
            const bool onSettled = s->retryOn.spent() || (s->materialReadyOn && s->albedoOnGlTexImported == mf.arrayKeyOn && onHeld);
            if (offSettled && onSettled) return true;
            bool changed = false;
            // The night emission colours of the type table, once per map (like the material arrays).
            if (!s->hotReady && mf.typeHotColors && mf.typeCount > 0) {
                if (cp_upload_hot_table(s, std::span<const float>(mf.typeHotColors, static_cast<size_t>(mf.typeCount) * 12u))) {
                    s->hotReady = true;
                    changed = true;
                    vlog("hot-colour table active: %u types.", mf.typeCount);
                }
            }
            // ---- alpha-OFF (class 0): textured layer per type -> s_texArrayOff. ----
            if (!s->retryOff.spent() && (!s->materialReady || s->albedoGlTexImported != mf.arrayKeyOff || !offHeld)) {
                std::vector<int32_t> layerTbl(mf.typeCount, -1);
                for (uint32_t t = 0; t < mf.typeCount; ++t) {
                    if (mf.typeAlphaClass[t] == 0 && mf.typeAlbedoLayer[t] >= 0)
                        layerTbl[t] = mf.typeAlbedoLayer[t];
                }
                // PROP-ARRAY-BUCKETS: every size bucket lands before the group is ready (as alpha-ON below).
                const uint32_t buckets = std::min(mf.albedoOff ? mf.albedoOffCount : 0u, mc2::prop_buckets::kMaxBuckets);
                bool imported = buckets > 0;
                for (uint32_t b = 0; imported && b < buckets; ++b) {
                    s->materialReady = false;
                    ::graphics::pump_loading_events();
                    imported = cp_import_albedo_array(s, cp_target_off(s, b), mf.arrayKeyOff, &mf.albedoOff[b]);
                }
                s->materialReady = imported;
                if (imported) {
                    s->albedoOffBuckets = buckets;
                    for (uint32_t b = buckets; b < mc2::prop_buckets::kMaxBuckets; ++b) s->albedoTexture[b] = {};
                    cp_upload_layer_table(s, layerTbl.data(), mf.typeCount);
                    changed = true;
                    vlog("material feed active: alpha-OFF %u types textured.", mf.typeCount);
                }
            }
            // VK-FLIP-FIELD-REPORT-2 BLACK-FENCE FIX: snapshot the per-packet layer
            // tables (both groups) once the packet feed is available, regardless of
            // which group's SSBO import just ran — the push-constant draw path reads
            // these every frame, not gated by materialReady/materialReadyOn latches.
            if (!s->packetMaterialsReady && mf.packetAlbedoLayer && mf.packetCount > 0) {
                ++s->materialGeneration;
                s->packetMaterialsReady = true;
                s->packetLayerOff.assign(mf.packetCount, -1);
                s->packetLayerOn.assign(mf.packetCount, -1);
                // FENCE-UVSCALE-1: default 1.0 (no crop) so any packet the feed
                // doesn't cover (or a stale/mismatched feed) behaves exactly as
                // before this change -- fail-soft to the old full-layer sample.
                s->packetUvScaleX.assign(mf.packetCount, 1.0f);
                s->packetUvScaleY.assign(mf.packetCount, 1.0f);
                for (uint32_t t = 0; t < mf.typeCount && t < s->typeRuns.size(); ++t) {
                    const TypeRun& tr = s->typeRuns[t];
                    const bool isOn = (mf.typeAlphaClass[t] == 1);
                    for (uint32_t p = 0; p < tr.packetCount; ++p) {
                        const uint32_t pk = tr.firstPacket + p;
                        if (pk >= mf.packetCount) break;
                        const int32_t layer = mf.packetAlbedoLayer[pk];
                        if (isOn) s->packetLayerOn[pk]  = layer;
                        else      s->packetLayerOff[pk] = layer;
                        if (mf.packetUvScaleX && mf.packetUvScaleY) {
                            s->packetUvScaleX[pk] = mf.packetUvScaleX[pk];
                            s->packetUvScaleY[pk] = mf.packetUvScaleY[pk];
                        }
                    }
                }
            }
            // ---- alpha-ON (class 1): the alpha-MIXED buildings. typeAlbedoLayer[t] is
            // ALREADY group-relative into s_texArrayOn for class-1 types, so the same
            // table shape works with the alpha-ON array + a 0.5 alpha-test in the FS. ----
            if (!s->retryOn.spent() && (!s->materialReadyOn || s->albedoOnGlTexImported != mf.arrayKeyOn || !onHeld) && mf.arrayKeyOn != 0) {
                std::vector<int32_t> layerOnTbl(mf.typeCount, -1);
                for (uint32_t t = 0; t < mf.typeCount; ++t) {
                    if (mf.typeAlphaClass[t] == 1 && mf.typeAlbedoLayer[t] >= 0)
                        layerOnTbl[t] = mf.typeAlbedoLayer[t];
                }
                // PROP-ARRAY-BUCKETS: every size bucket must land before the group is ready (each import marks it
                // ready and keyed, so clear the latch between buckets).
                const uint32_t buckets = std::min(mf.albedoOn ? mf.albedoOnCount : 0u, mc2::prop_buckets::kMaxBuckets);
                bool imported = buckets > 0;
                for (uint32_t b = 0; imported && b < buckets; ++b) {
                    s->materialReadyOn = false;
                    ::graphics::pump_loading_events();
                    imported = cp_import_albedo_array(s, cp_target_on(s, b), mf.arrayKeyOn, &mf.albedoOn[b]);
                }
                s->materialReadyOn = imported;
                if (imported) {
                    s->albedoOnBuckets = buckets;
                    for (uint32_t b = buckets; b < mc2::prop_buckets::kMaxBuckets; ++b) s->albedoOnTexture[b] = {};
                    cp_upload_layer_table_on(s, layerOnTbl.data(), mf.typeCount);
                    changed = true;
                    vlog("material feed active: alpha-ON %u types textured (alpha-test 0.5).",
                         mf.typeCount);
                }
            }
            if (changed) write_descriptors(s);  // rebind real arrays (3/6) + layer SSBOs (2/5)
        } else if (mf.bucketed) {
            static bool warned = false;
            if (!warned) { vlog("material feed is BC7-bucketed — DEFERRED; props keep flat teal."); warned = true; }
        }
    }

    return true;
}

enum class ParkedFit { Fits, Missing, Retire };
// A parked island keeps borrowed scene attachments across missions and resizes. Re-resolve them from the live
// shared scene before anything reads their usage or extent: prewarm (the canopy test) and every prop frame.
static ParkedFit reconcile_parked(ColorPropIsland* parked, int w, int h) {
    bool incompatible = false;
    if (parked->tier1) {
        // Scene resize deletes the old resource objects. Resolve live attachments without
        // dereferencing those borrowed pointers; command recording snapshots their views.
        auto* color = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
        auto* normal = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
        auto* depth = mc2SharedSceneDepthGetResource();
        auto* id = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_OBJECT_ID);
        if (!color || !normal || !depth || !color->view || !normal->view || !depth->view ||
            color->w != static_cast<uint32_t>(w) || color->h != static_cast<uint32_t>(h)) return ParkedFit::Missing;
        const bool haveId = id && id->view;
        incompatible = color->format != parked->t1_fmts[0] || normal->format != parked->t1_fmts[1] ||
            depth->format != parked->t1_depthFmt || haveId != parked->t1_haveId ||
            (haveId && id->format != parked->t1_fmts[2]);
        parked->t1_colorRes = color;
        parked->t1_normalRes = normal;
        parked->t1_depthRes = depth;
        parked->t1_idRes = id;
    } else {
        incompatible = parked->w != w || parked->h != h;
    }
    if (parked->canopy && (parked->w!=w || parked->h!=h)) incompatible=true;
    if (parked->debugViewBuilt != RenderCore::sceneDebugShaderActive()) incompatible = true;   // debug view toggled: rebuild the specialized pipelines
    if (incompatible) return ParkedFit::Retire;
    if (parked->w != w || parked->h != h) {
        parked->w = w;
        parked->h = h;
        vlog("viewport resized: %dx%d; mission resources retained.", w, h);
    }
    return ParkedFit::Fits;
}

extern "C" int mc2_vk_color_prop_island_prewarm(int w,int h) {
    auto& ctx=mc2vk::getOrCreateEngineVulkanContext();
    if(!ctx.valid() || w<=0 || h<=0) return 0;
    auto& slot=ctx.islandSlot(mc2vk::IslandSlot::ColorProp);
    if(slot) {
        auto* parked=static_cast<ColorPropIsland*>(slot.get());
        const ParkedFit fit=reconcile_parked(parked,w,h);
        if(fit==ParkedFit::Retire) {
            ctx.retireIsland(mc2vk::IslandSlot::Water);
            ctx.retireIsland(mc2vk::IslandSlot::ColorProp);
        } else if(fit==ParkedFit::Missing) {
            parked->t1_depthRes=nullptr;   // never leave a freed depth image for the canopy test below
        }
    }
    if(!slot) {
        auto fresh=std::make_unique<ColorPropIsland>();
        if(!init_island(fresh.get(),w,h)) { ctx.waitIdle("color_prop_prewarm_failure"); return 0; }
        slot=std::move(fresh);
    }
    auto* s = static_cast<ColorPropIsland*>(slot.get());
    { MC2_LOAD_SCOPE("props.resources"); if (!prepare_mission_resources(s)) return 0; }
    ::graphics::pump_loading_events();
    // Build the initial RT scene behind the load barrier, after geometry and
    // material routing are resident, rather than blocking the first prop frame.
    { MC2_LOAD_SCOPE("props.rtScene"); mc2vk::rt::scene::updateProps(s->vbo.deviceAddress()); }
    ::graphics::pump_loading_events();
    { MC2_LOAD_SCOPE("props.hzb"); if (auto* post = getGosPostProcess()) post->prewarmVkHzb(s->mapGeneration); }
    { MC2_LOAD_SCOPE("props.lightFeed"); Mc2ColorPropLightFeed lf{}; if (mc2_color_prop_island_get_light_feed(&lf) && lf.lights.data) mc2vkSharedLightFeedPrewarm(lf.lights); }
    return 1;
}

// Props pass, prepare half (main thread): builds the cached packet lists, the per-parity prop buffers, their descriptor writes and uploads, and the late-fringe range,
// then returns the recording as a callback over copied values (recordOut). The callback is the pure vkCmd half and runs on a Render-pool worker via
// VulkanContext::submitRecorded; it touches nothing of the island.
struct PropRecordIn {
    ColorPropIsland* s; VkCommandBuffer cb; int w, h; uint32_t par;
    uint32_t nDyn; const uint32_t* dynOffsets; const Mc2GroundLightingFrame* ground;
    bool hzbCulled; uint32_t instanceCount; std::span<const PropInstanceRun> runs; const float* clip;
    const GpuStaticPropInstance* instances;
};
// The props LOAD pass: colour0 + normal + object id (a NULL view while the id buffer is off) + shared depth/stencil, all LOAD then STORE. The
// memory barrier is the external dependency of the VkRenderPass this replaced. Both the main pass and the late fringe pass use it. The views
// overload is what the recording worker calls (it never touches the island); the island overload resolves them.
static void t1_begin_pass(const VkImageView (&views)[3], VkImageView depthView, VkFormat depthFmt, VkCommandBuffer cb, uint32_t w, uint32_t h) {
    mc2vk::VulkanContext& dctx = mc2vk::engineVulkanContextNoWait();   // may run on a recording worker: no wait/owner assert
    mc2vk::dynrender::sceneLoadBarrier(dctx, cb);
    mc2vk::dynrender::beginLoad(dctx, cb, w, h, 3, views, depthView, depthFmt);
}
static void t1_begin_pass(ColorPropIsland* s, VkCommandBuffer cb, uint32_t w, uint32_t h) {
    const VkImageView views[3] = {reinterpret_cast<VkImageResource*>(s->t1_colorRes)->view.get(),
                                  reinterpret_cast<VkImageResource*>(s->t1_normalRes)->view.get(),
                                  s->t1_haveId ? reinterpret_cast<VkImageResource*>(s->t1_idRes)->view.get() : VK_NULL_HANDLE};
    t1_begin_pass(views, reinterpret_cast<VkImageResource*>(s->t1_depthRes)->view.get(), s->t1_depthFmt, cb, w, h);
}
// Prepared view-local draw state. A reflected view must supply its own descriptors,
// compaction buffers, attachments and compatible pipelines; never reuse main-view HZB results.
struct PropRecPlan {
    CanopyPlan canopy;
    VkQueryPool coreStats = VK_NULL_HANDLE;
    VkRect2D scissor{};
    bool embedded = false;
    bool logPlanarRecord = false;
    uint64_t frame = 0;
    uint32_t mapGeneration = 0;
    VkImageView views[3], depthView; VkFormat depthFmt; VkPipeline cullPipe, opaquePipe, corePipe, fringePipe, opaqueDblPipe, coreDblPipe, fringeDblPipe, depthPipe = VK_NULL_HANDLE, depthDblPipe = VK_NULL_HANDLE, opaqueDepthPipe = VK_NULL_HANDLE, opaqueDepthDblPipe = VK_NULL_HANDLE;
    VkDescriptorSet sunSet = VK_NULL_HANDLE;   // non-null: the six colour pipelines above are the sun variants and set 2 is bound
    VkPipelineLayout cullLayout, playout; VkDescriptorSet set, groundSet; VkBuffer vbo, ibo, cmdBuf;
    VkDeviceAddress pktAddr; uint32_t nDyn, dynOffsets[3], groundOffsets[4], runCount, drawLimit, listStart[kListCount + 1], counts[kListCount];
    float jx, jy; int w, h; bool hzbCulled;
    VkPipeline filterPipe = VK_NULL_HANDLE; VkPipelineLayout filterLayout = VK_NULL_HANDLE;   // PERF-TREES S5: non-null = shorten the tree packets' index counts first
    bool direct = false;   // HZB off: no compaction dispatch, the vertex shader reads gl_InstanceIndex (PropList::decideCull)
    std::function<void(VkCommandBuffer)> lateGround;   // MC2_GROUND_LAST: the waiting ground colour, empty = drawn already
};
// Pure vkCmd half, matching record_terrain_cmds: no island or camera-global reads.
static bool record_props_cmds(const PropRecPlan& plan, VkCommandBuffer cb) {
    ZoneScopedN("VKIsl.Props.Record");
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!plan.embedded && vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
    if (plan.coreStats) vkCmdResetQueryPool(cb, plan.coreStats, 0, 2);
    if (!plan.embedded) vk_render_pass_timer::Begin(cb, gos_render_pass_timer::Pass_SpColor);

    // Compaction: the HZB pass's last barrier targets VERTEX|HOST, so this pass first orders itself after the HZB compute writes, and the draw
    // stages (vertex shader reads the compacted slots, the indirect read takes the counts and instanceCounts) after its own writes.
    if (plan.runCount != 0 && !plan.direct) {
        MC2_VK_GPU_SCOPE(cullScope, cb, plan.embedded ? "VKIsl.Props.Refl.Cull" : "VKIsl.Props.Cull");
        VkMemoryBarrier pre{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        pre.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; pre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr);
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, plan.cullPipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, plan.cullLayout, 0, 1, &plan.set, plan.nDyn, plan.dynOffsets);
        const uint32_t hzbFlag = plan.hzbCulled ? 1u : 0u;
        vkCmdPushConstants(cb, plan.cullLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(hzbFlag), &hzbFlag);
        vkCmdDispatch(cb, plan.runCount, 1, 1);
        VkMemoryBarrier post{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        post.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; post.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                             0, 1, &post, 0, nullptr, 0, nullptr);
        cullScope.end();
    }

    // PERF-TREES S5: after the compaction (same set, same dynamic offsets), shorten each filtered packet's indexCount to the triangles that can reach a pixel.
    if (plan.filterPipe && plan.runCount != 0) {
        MC2_VK_GPU_SCOPE(filterScope, cb, "VKIsl.Props.SmallTri");
        VkMemoryBarrier pre{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        pre.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; pre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr);
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, plan.filterPipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, plan.filterLayout, 0, 1, &plan.set, plan.nDyn, plan.dynOffsets);
        const TriFilterPush fpc{static_cast<float>(plan.w), static_cast<float>(plan.h), kTriFilterMinPx, plan.hzbCulled ? 1u : 0u};
        vkCmdPushConstants(cb, plan.filterLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fpc), &fpc);
        vkCmdDispatch(cb, plan.runCount, 1, 1);
        VkMemoryBarrier post{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        post.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; post.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &post, 0, nullptr, 0, nullptr);
        filterScope.end();
    }

    // Begin the LOAD pass: all attachments LOAD, no clear values.
    // The main view and the embedded reflection run are separate scopes (and separate triangle rows).
    // plan.coreStats (diagnostic) opens its own statistics query around the core colour draws below; Vulkan forbids nesting two, so drop the tris flag then.
    ::mc2vk::gpuprof::Scope gpuScope(cb, plan.embedded ? "VKIsl.Props.Refl" : "VKIsl.Props", __FILE__, static_cast<uint32_t>(__LINE__), plan.coreStats == VK_NULL_HANDLE);
    t1_begin_pass(plan.views, plan.depthView, plan.depthFmt, cb, static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h));

    VkViewport vp{plan.jx, plan.jy, static_cast<float>(plan.w), static_cast<float>(plan.h), 0.0f, 1.0f};
    VkRect2D scissor = plan.scissor;
    const auto bindState = [&] {
        vkCmdSetViewport(cb, 0, 1, &vp);
        vkCmdSetScissor(cb, 0, 1, &scissor);

        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, plan.playout, 0, 1, &plan.set, plan.nDyn, plan.dynOffsets);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, plan.playout, 1, 1, &plan.groundSet, 4, plan.groundOffsets);
        if (plan.sunSet) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, plan.playout, 2, 1, &plan.sunSet, 0, nullptr);
        VkDeviceSize vboOff = 0;
        vkCmdBindVertexBuffers(cb, 0, 1, &plan.vbo, &vboOff);
        vkCmdBindIndexBuffer(cb, plan.ibo, 0, VK_INDEX_TYPE_UINT32);
    };
    bindState();

    // One indirect-count call per list; maxDrawCount is clamped to the device limit (a loop-wrap hazard on AMD when it is UINT32_MAX).
    uint32_t drawCalls = 0;
    auto drawList = [&](VkPipeline pipe, uint32_t first, uint32_t n, uint32_t listWord) {
        if (n == 0) return;
        ++drawCalls;
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        const PropPacketPush push{plan.pktAddr, first, plan.direct ? 1u : 0u};
        vkCmdPushConstants(cb, plan.playout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
        mc2::battlebench::add(mc2::battlebench::DrawProps);
        vkCmdDrawIndexedIndirectCount(cb, plan.cmdBuf, kPropCmdHeader + static_cast<VkDeviceSize>(first) * sizeof(PropDrawCmd), plan.cmdBuf,
                                      static_cast<VkDeviceSize>(listWord) * sizeof(uint32_t), (std::min)(n, plan.drawLimit), sizeof(PropDrawCmd));
    };
    // Opaque core first so early Z rejects the hidden fragments of everything after it.
    // Each stage draws its single-sided list (CULL_BACK) then its double-sided list (cull none).
    {
        MC2_VK_GPU_SCOPE(opaqueScope, cb, "VKIsl.Props.Opaque");
        if (plan.opaqueDepthPipe)   // depth pre-pass over both opaque lists; the colour pass below (depth EQUAL) shades only the surviving fragment
            for (uint32_t d = 0; d < 2; ++d) drawList(d ? plan.opaqueDepthDblPipe : plan.opaqueDepthPipe, plan.listStart[kListOpaque + d], plan.counts[kListOpaque + d], kListOpaque + d);
        if (plan.coreStats) vkCmdBeginQuery(cb, plan.coreStats, 1, 0);   // query 1: opaque list fragment invocations ([PROP_OPAQUE_STATS])
        for (uint32_t d = 0; d < 2; ++d) drawList(d ? plan.opaqueDblPipe : plan.opaquePipe, plan.listStart[kListOpaque + d], plan.counts[kListOpaque + d], kListOpaque + d);
        if (plan.coreStats) vkCmdEndQuery(cb, plan.coreStats, 1);
    }
    {
        MC2_VK_GPU_SCOPE(coreScope, cb, plan.embedded ? "VKIsl.Props.Refl.Core" : "VKIsl.Props.Core");
        if (plan.depthPipe) {   // depth pre-pass over both core lists, then the colour pass below shades only the surviving fragment
            MC2_VK_GPU_SCOPE(depthScope, cb, "VKIsl.Props.Core.Depth");
            for (uint32_t d = 0; d < 2; ++d) drawList(d ? plan.depthDblPipe : plan.depthPipe, plan.listStart[kListCore + d], plan.counts[kListCore + d], kListCore + d);
        }
        if (plan.coreStats) vkCmdBeginQuery(cb, plan.coreStats, 0, 0);
        for (uint32_t d = 0; d < 2; ++d) {
            const VkPipeline pipe = d ? plan.coreDblPipe : plan.corePipe;
            const uint32_t list = kListCore + d;
            if (plan.coreStats) {
                static constexpr const char* names[] = {"VKIsl.Props.Core.Q0", "VKIsl.Props.Core.Q1", "VKIsl.Props.Core.Q2", "VKIsl.Props.Core.Q3"};
                const uint32_t total = (std::min)(plan.counts[list], plan.drawLimit);
                for (uint32_t q = 0; q < 4; ++q) {
                    const uint32_t first = total * q / 4, end = total * (q + 1) / 4;
                    MC2_VK_GPU_SCOPE(partScope, cb, names[q]);
                    drawList(pipe, plan.listStart[list] + first, end - first, list);
                }
            } else drawList(pipe, plan.listStart[list], plan.counts[list], list);
        }
        if (plan.coreStats) vkCmdEndQuery(cb, plan.coreStats, 0);
    }
    {
        if (plan.canopy.layout) {
            const auto& trees=plan.canopy;
            auto& ctx=mc2vk::engineVulkanContextNoWait();
            mc2vk::dynrender::end(ctx,cb);
            drawCanopy(cb,trees,plan.cmdBuf,plan.depthView,plan.depthFmt,scissor,plan.direct,plan.set,plan.nDyn,plan.dynOffsets);
            t1_begin_pass(plan.views,plan.depthView,plan.depthFmt,cb,uint32_t(plan.w),uint32_t(plan.h));
            mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,trees.resolve);
            const PropPacketPush size{0,uint32_t(plan.w),uint32_t(plan.h)};
            vkCmdPushConstants(cb,trees.layout,CanopyPass::stages,0,sizeof(size),&size);
            VkViewport full{0,0,float(plan.w),float(plan.h),0,1};
            vkCmdSetViewport(cb,0,1,&full);
            { MC2_VK_GPU_SCOPE(shadeScope,cb,"VKIsl.Canopy.Shade"); vkCmdDraw(cb,3,1,0,0); }
            vkCmdSetViewport(cb,0,1,&vp);
            vkCmdBindIndexBuffer(cb,plan.ibo,0,VK_INDEX_TYPE_UINT32);
        }
        // MC2_GROUND_LAST: behind the opaque props and plants, ahead of everything that blends. The ground has its own pass (no object id).
        if (plan.lateGround) {
            mc2vk::dynrender::end(mc2vk::engineVulkanContextNoWait(), cb);
            plan.lateGround(cb);
            t1_begin_pass(plan.views, plan.depthView, plan.depthFmt, cb, static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h));
            bindState();   // the ground bound its own sets over ours
        }
        if (plan.canopy.edge) {   // rims of the crowns, over the ground and sky behind them
            const auto& trees=plan.canopy;
            vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,trees.layout,3,1,&trees.set,0,nullptr);
            mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,trees.edge);
            const PropPacketPush size{0,uint32_t(plan.w),uint32_t(plan.h)};
            vkCmdPushConstants(cb,trees.layout,CanopyPass::stages,0,sizeof(size),&size);
            const VkViewport full{0,0,float(plan.w),float(plan.h),0,1};
            vkCmdSetViewport(cb,0,1,&full);
            { MC2_VK_GPU_SCOPE(shadeScope,cb,"VKIsl.Canopy.Rim"); vkCmdDraw(cb,3,1,0,0); }
            bindState();
        }
        MC2_VK_GPU_SCOPE(fringeScope, cb, "VKIsl.Props.Fringe");
        for (uint32_t d = 0; d < 2; ++d) drawList(d ? plan.fringeDblPipe : plan.fringePipe, plan.listStart[kListFringe + d], plan.counts[kListFringe + d], kListFringe + d);
        if (plan.embedded)
            for (uint32_t d = 0; d < 2; ++d) drawList(d ? plan.fringeDblPipe : plan.fringePipe, plan.listStart[kListLate + d], plan.counts[kListLate + d], kListLate + d);
    }

    mc2vk::dynrender::end(mc2vk::engineVulkanContextNoWait(), cb);
    gpuScope.end();
    if (!plan.embedded) vk_render_pass_timer::End(cb, gos_render_pass_timer::Pass_SpColor);
    const bool recorded = plan.embedded || vkEndCommandBuffer(cb) == VK_SUCCESS;
    if (plan.logPlanarRecord)
        vlog("kind=planar frame=%llu map_generation=%u recorded=%d draw_calls=%u",
             static_cast<unsigned long long>(plan.frame), plan.mapGeneration, recorded ? 1 : 0, drawCalls);
    return recorded;
}

static bool record_props(const PropRecordIn& in, unsigned long& typeRunsOut, std::function<bool(VkCommandBuffer)>& recordOut,
                         const mc2::waterplanar::Target* target = nullptr) {
    ColorPropIsland* s = in.s; VkCommandBuffer cb = in.cb; const int w = in.w, h = in.h; const uint32_t par = in.par;
    const uint32_t nDyn = in.nDyn; const uint32_t* dynOffsets = in.dynOffsets; const Mc2GroundLightingFrame* ground = in.ground;
    const bool hzbCulled = in.hzbCulled; const uint32_t instanceCount = in.instanceCount;
    PropRecPlan plan{};
    s->sunSetNow = VK_NULL_HANDLE;
    if (!target && s->sunReady) {
        const auto sunTlas = mc2vk::rt::scene::sunShadowTlas();
        if (sunTlas && mc2vk::rt::scene::writeSunCutouts(s->sunSets[par])) {
            s->sunSets[par].writeTlas(s->device, 0, sunTlas);
            s->sunSetNow = plan.sunSet = s->sunSets[par].set();
        }
    }
    auto runs=in.runs;
    std::vector<PropInstanceRun> ordinary;
    std::vector<PropRunRow> extra;
    if (s->canopy && mc2::canopy::canSplit(target!=nullptr,plan.sunSet!=VK_NULL_HANDLE,s->hotReady)) {
        CanopyPlan candidate;
        if (splitCanopy(s,par,in.clip,instanceCount,in.runs,candidate,ordinary,extra)) {
            plan.canopy=std::move(candidate);
            runs=ordinary;
            s->recorded.reset();
            s->gpu[par].uploaded.reset();
        }
    }
    if (!target && s->canopy)
        mc2::canopy::status = plan.canopy.layout ? mc2::canopy::State::Active : mc2::canopy::State::Ordinary;
    // Metadata is independent of the camera/UBO and GPU HZB visibility. Keep it
    // until a scene, material or resource generation changes; commands still
    // record each frame with current dynamic offsets and compaction results.
    auto& listStart = s->listStart;
    auto& counts = s->listCounts;
    // Changing population within the same ordered type runs only moves instance
    // ranges. Material, recipe and geometry changes still rebuild every packet.
    if (s->recorded != s->recordKey && s->recorded &&
        s->recordedTopology == s->typeSource.topology &&
        s->recorded->material == s->recordKey.material &&
        s->recorded->resource == s->recordKey.resource) {
        ZoneScopedN("VKIsl.Props.PatchInstances");
        s->cachedLeaves = 0;
        size_t run = 0;
        for (const auto& [tid, first, count] : runs) {
            if (run < s->runScratch.size() && s->runScratch[run].metadata.typeId == tid) {
                auto& rr = s->runScratch[run++];
                patchPropRun(rr, s->cmdScratch, listStart, first, count);
                if (rr.metadata.hasLeaves) s->cachedLeaves += count;
            }
        }
        s->recorded = s->recordKey;
    }
    if (s->recorded != s->recordKey) {
    ZoneScopedN("VKIsl.Props.BuildMetadata");
    for (auto& v : s->cmdScratch) v.clear();
    for (auto& v : s->pktScratch) v.clear();
    s->runScratch.clear();

    FILE* s_pktDump = nullptr;
    {   // ADJUDICATION-1 draw-level dump: env-gated one-shot CSV of every core packet's draw parameters and layers (sim-freeze gated).
        static bool s_dumped = false;
        const std::string dpText = mc2::gate::str<"MC2_VK_PROP_PACKET_DUMP">();   // "" when unset or empty
        const char* dp = dpText.empty() ? nullptr : dpText.c_str();
        const bool frozen = mc2CaptureGaitFreezeActive() != 0 ||
                            !mc2::gate::isSet<"MC2_VISUAL_BOOKMARK_CAPTURE">();
        if (dp && dp[0] && !s_dumped && frozen) {
            s_dumped = true;
            s_pktDump = std::fopen(dp, "w");
            if (s_pktDump)
                mc2::fmt::print(s_pktDump, "typeID,packet,layerOff,layerOn,uvScaleX,uvScaleY,indexCount,firstIndex,baseVertex,instCount,firstInstance\n");
        }
    }

    unsigned long typeRuns = 0;
    uint64_t nativeLeaves = 0;
    {
        for (const auto& [tid, i, instCount] : runs) {
            if (tid < s->typeRuns.size()) {
                const TypeRun& tr = s->typeRuns[tid];
                PropRunRow rr{i, instCount, {}, {}};
                const bool dropsFringe = PropList::runDropsFringe(s->hotReady, s->hotCpu, tid,
                    std::span<const GpuStaticPropInstance>(in.instances + i, instCount));
                for (uint32_t list = 0; list < kListCount; ++list) rr.range[list][0] = static_cast<uint32_t>(s->cmdScratch[list].size());
                bool counted = false;
                // Opaque core list: the type's packets before its first alpha-testable one. The rest of the type stays in the
                // alpha core list in packet order, so a coplanar later packet still wins the GEQUAL tie against an earlier one.
                bool opaquePrefix = true, doubleSidedSeen = false;
                // OBJECT-ID-1: the RenderWorld handle for this type (recipe index, generation 1); 0 when the type has no recipe.
                const int32_t typeObjectId = static_cast<int32_t>(RenderWorld::objectIdRawForStaticPropRecipe(
                    GpuStaticPropRegistry::getRecipeIndexForType(tr.typeID)));
                for (uint32_t p = 0; p < tr.packetCount; ++p) {
                    const uint32_t pk = tr.firstPacket + p;
                    if (pk >= s->packets.size()) break;
                    const Mc2ShadowPacket& pkt = s->packets[pk];
                    // BLACK-FENCE FIX: this packet's own group-relative albedo layer (off/on), not the type's shared first-valid-wins layer.
                    // Its own uvScaleX/Y, default 1.0 (no crop) for any packet the feed did not cover.
                    PropPacketRow row{
                        (pk < s->packetLayerOff.size())  ? s->packetLayerOff[pk]  : -1,
                        (pk < s->packetLayerOn.size())   ? s->packetLayerOn[pk]   : -1,
                        (pk < s->packetUvScaleX.size())  ? s->packetUvScaleX[pk]  : 1.0f,
                        (pk < s->packetUvScaleY.size())  ? s->packetUvScaleY[pk]  : 1.0f,
                        mc2_static_prop_packet_alpha_test(pk),
                        mc2::prop_lit_core::packFringeGlass(0, mc2_static_prop_packet_glass_layer(pk)),   // WINDOWS-1221: the core row and its night glass mask
                        s->authoredReady && pk < s->packetMaterialIds.size() ? s->packetMaterialIds[pk] : -1,
                        typeObjectId,
                    };
                    const PropDrawCmd cmd{pkt.indexCount, instCount, pkt.firstIndex, static_cast<int32_t>(pkt.baseVertex), i};
                    if (mc2_diag::tagRequested("SUPPORT_CRAFT") && mc2SupportCraftTraceType(tid))
                        mc2::fmt::print_err("[SUPPORT_CRAFT] event=packet frame={} type={} pipeline=prop indices={} instances={} hzb={} albedo={} firstIndex={} baseVertex={}\n",
                            g_mc2RenderFrame, tid, pkt.indexCount, instCount, hzbCulled, row.layerOff, pkt.firstIndex, pkt.baseVertex);
                    // The core pass draws every packet (alpha-tested ones cut at the coverage threshold). Routed per packet by its
                    // alpha-test bit (PropList::routeCore), so a trunk of an alpha-ON type takes the opaque no-discard list.
                    const bool packetDouble = s->authoredReady && pk < s->packetDoubleSided.size() && s->packetDoubleSided[pk];
                    const uint32_t dbl = packetDouble ? kListDouble : 0u;
                    const PropList::CoreRoute route = PropList::routeCore(opaquePrefix, row.alphaTest, packetDouble, doubleSidedSeen);
                    opaquePrefix = route.opaquePrefix; doubleSidedSeen = route.doubleSidedSeen;
                    const uint32_t coreList = route.list;
                    s->cmdScratch[coreList].push_back(cmd); s->pktScratch[coreList].push_back(row); ++rr.range[coreList][1];
                    if (s_pktDump)
                        mc2::fmt::print(s_pktDump, "{:d},{:d},{:d},{:d},{:.4f},{:.4f},{:d},{:d},{:d},{:d},{:d}\n",
                                     mc2::fmt::as_u32(tid), mc2::fmt::as_u32(pk), mc2::fmt::as_i32(row.layerOff), mc2::fmt::as_i32(row.layerOn), row.uvScaleX, row.uvScaleY,
                                     mc2::fmt::as_u32(pkt.indexCount), mc2::fmt::as_u32(pkt.firstIndex),
                                     mc2::fmt::as_i32(static_cast<int32_t>(pkt.baseVertex)), mc2::fmt::as_u32(instCount), mc2::fmt::as_u32(i));
                    // PROP-COVERAGE-1 pass 1 re-draws only the packets with the per-packet alpha-test bit with the fringe pipeline,
                    // after every core is in the depth buffer; alphaTest == 2 packets wait for the late pass. Opaque packets of an
                    // alpha-ON type (trunks) get no fringe row (PropList::routeFringe).
                    if (const uint32_t list = dropsFringe ? PropList::kNoList
                            : PropList::routeFringe(row.alphaTest, dbl != 0, mc2_static_prop_lod_skips_late(tid) != 0);
                        list != PropList::kNoList) {
                        row.fringe |= 1;
                        s->cmdScratch[list].push_back(cmd); s->pktScratch[list].push_back(row);
                        ++rr.range[list][1];
                    }
                    // Native color leaves include cached registry replay; count once before GPU HZB/alpha rejection.
                    if (!counted && pkt.indexCount) {
                        nativeLeaves += instCount;
                        counted = true;
                    }
                }
                rr.metadata.typeId = tid;
                rr.metadata.hasLeaves = counted ? 1u : 0u;
                uint32_t drawn = 0;
                for (uint32_t list = 0; list < kListCount; ++list) drawn += rr.range[list][1];
                if (drawn != 0) s->runScratch.push_back(rr);
                ++typeRuns;
            }
        }
    }
    if (s_pktDump) { std::fclose(s_pktDump); s_pktDump = nullptr; }

    // Each list's first command in the buffer (lists laid out in kList order); run ranges become absolute.
    listStart[0] = 0;
    for (uint32_t list = 0; list < kListCount; ++list)
        listStart[list + 1] = listStart[list] + static_cast<uint32_t>(s->cmdScratch[list].size());
    for (PropRunRow& rr : s->runScratch)
        for (uint32_t list = 0; list < kListCount; ++list) rr.range[list][0] += listStart[list];
    for (uint32_t list = 0; list < kListCount; ++list)
        counts[list] = listStart[list + 1] - listStart[list];
    for (uint32_t d = 0; d < 2; ++d) counts[kListLate + d] = (std::min)(counts[kListLate + d], s->drawIndirectLimit);
    s->cachedTypeRuns = typeRuns;
    s->cachedLeaves = nativeLeaves;
    s->recorded = s->recordKey;
    s->recordedTopology = s->typeSource.topology;
    }
    // Tail commands have exclusive slot ranges. HZB patches their instance
    // counts via range 7, but the Late draw count excludes the entire tail.
    const uint32_t tail=listStart[kListCount];
    if (plan.canopy.layout) {
        plan.canopy.first=tail;
        for (auto rr : extra) {
            rr.range[kListCount-1][0]+=tail;
            s->runScratch.push_back(rr);
        }
        s->recorded.reset();
    }
    const uint32_t cmdTotal = tail+static_cast<uint32_t>(plan.canopy.draws.size());
    for (uint32_t d = 0; d < 2; ++d) { s->lateStart[d] = listStart[kListLate + d]; s->lateCount[d] = counts[kListLate + d]; }
    if (mc2::battlebench::output) mc2::battlebench::nativePropLeaves += s->cachedLeaves;

    // The per-parity buffers grow with headroom; a slot's previous submit and late fringe were waited before staging, so recreating is safe.
    // HZB off: skip the identity compaction. A slot whose commands an HZB dispatch overwrote re-uploads the originals first.
    const PropList::CullDecision cull = PropList::decideCull(hzbCulled, s->gpu[par].cmdsDispatched);
    s->gpu[par].cmdsDispatched = cull.slotDirty;
    s->lateDirect = !cull.dispatch;
    if (s->gpu[par].uploaded != s->recordKey || cull.reupload) {
        ZoneScopedN("VKIsl.Props.UploadMetadata");
        auto& g = s->gpu[par];
        bool rebound = false;
        auto ensure = [&](mc2vk::OwnedBuffer& buf, VkDeviceSize& cap, VkDeviceSize need, VkBufferUsageFlags usage, bool host, std::string_view name) {
            if (buf && need <= cap) return true;
            const VkDeviceSize cp = std::max<VkDeviceSize>(need + need / 2, 4096);
            buf.reset();
            if (!make_buffer(s, buf, cp, usage, host, name.data(), static_cast<int>(par))) { s->bufferRefused = true; return false; }
            cap = cp; rebound = true;
            return true;
        };
        const VkDeviceSize pktBytes = static_cast<VkDeviceSize>(cmdTotal ? cmdTotal : 1) * sizeof(PropPacketRow);
        const VkDeviceSize runBytes = static_cast<VkDeviceSize>(s->runScratch.empty() ? 1 : s->runScratch.size()) * sizeof(PropRunRow);
        const VkDeviceSize compactBytes = static_cast<VkDeviceSize>(instanceCount) * sizeof(uint32_t);
        const VkDeviceSize cmdBytes = kPropCmdHeader + static_cast<VkDeviceSize>(cmdTotal) * sizeof(PropDrawCmd);
        if (!ensure(g.pkt, g.pktCap, pktBytes, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, true, "colorprop.packets") ||
            !ensure(g.run, g.runCap, runBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, "colorprop.runs") ||
            !ensure(g.compact, g.compactCap, compactBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, "colorprop.compact") ||
            !ensure(g.cmd, g.cmdCap, cmdBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, true, "colorprop.indirect")) return false;
        if (rebound) {
            const VkBuffer bufs[3] = {g.run.get(), g.compact.get(), g.cmd.get()};
            VkDescriptorBufferInfo infos[3];
            VkWriteDescriptorSet wr[3]{};
            for (uint32_t k = 0; k < 3; ++k) {
                infos[k] = {bufs[k], 0, VK_WHOLE_SIZE};
                wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                wr[k].dstSet = s->set[par]; wr[k].dstBinding = 16 + k; wr[k].descriptorCount = 1;
                wr[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wr[k].pBufferInfo = &infos[k];
            }
            vkUpdateDescriptorSets(s->device, 3, wr, 0, nullptr);
        }
        // Rows and commands are laid out opaque, core, fringe, late (each single- then double-sided); the cmd buffer starts with the list counts.
        VkDeviceSize pOff = 0, cOff = kPropCmdHeader;
        bool ok = g.cmd.upload(counts, sizeof(counts), 0);
        for (uint32_t list = 0; list < kListCount; ++list) {
            const auto& rows = s->pktScratch[list]; const auto& cmds = s->cmdScratch[list];
            if (!rows.empty()) ok = g.pkt.upload(rows.data(), rows.size() * sizeof(PropPacketRow), pOff) && ok;
            if (!cmds.empty()) ok = g.cmd.upload(cmds.data(), cmds.size() * sizeof(PropDrawCmd), cOff) && ok;
            pOff += rows.size() * sizeof(PropPacketRow); cOff += cmds.size() * sizeof(PropDrawCmd);
        }
        for (auto& draw : plan.canopy.draws) {
            ok=g.cmd.upload(&draw.command,sizeof(PropDrawCmd),cOff) && ok;
            cOff+=sizeof(PropDrawCmd);
        }
        if (!s->runScratch.empty()) ok = g.run.upload(s->runScratch.data(), s->runScratch.size() * sizeof(PropRunRow), 0) && ok;
        if (!ok) return false;
        if (!plan.canopy.layout) g.uploaded = s->recordKey;
    }
    const VkBuffer cmdBuf = s->gpu[par].cmd.get();

    // Everything the recording reads is copied out here, on main: the callback runs later on a Render-pool worker (VulkanContext::submitRecorded) and
    // touches only these values and handles, never the island (cmdScratch/runScratch/gpu[] are rewritten by the next prepare).

    if (!target && propPerfGateRequested()) {
        plan.coreStats = s->coreStats[par].get();
        if (g_mc2RenderFrame % 120 == 0) {
            for (const auto& run : s->runScratch) {
                uint64_t triangles = 0;
                const uint32_t first = run.range[kListCore][0] - listStart[kListCore];
                const uint32_t n = run.range[kListCore][1];
                for (uint32_t p = first; p < first + n; ++p)
                    triangles += static_cast<uint64_t>(s->cmdScratch[kListCore][p].indexCount / 3) * run.count;
                if (n && mc2_diag::tagRequested("PROP_CORE_TYPE")) mc2::fmt::print_err("[PROP_CORE_TYPE] frame={} type={} instances={} first={} packets={} triangles={} hzb={}\n",
                    g_mc2RenderFrame, run.metadata.typeId, run.count, first, n, triangles, hzbCulled);
            }
        }
    }
    if (!target) {
        plan.views[0] = reinterpret_cast<VkImageResource*>(s->t1_colorRes)->view.get();
        plan.views[1] = reinterpret_cast<VkImageResource*>(s->t1_normalRes)->view.get();
        plan.views[2] = s->t1_haveId ? reinterpret_cast<VkImageResource*>(s->t1_idRes)->view.get() : VK_NULL_HANDLE;
        plan.depthView = reinterpret_cast<VkImageResource*>(s->t1_depthRes)->view.get(); plan.depthFmt = s->t1_depthFmt;
    }
    plan.cullPipe = s->cullPipe.get(); plan.opaquePipe = s->t1_opaquePipe.get(); plan.corePipe = s->t1_pipe.get(); plan.fringePipe = s->t1_fringePipe.get();
    plan.opaqueDblPipe = s->t1_opaqueDblPipe.get(); plan.coreDblPipe = s->t1_dblPipe.get(); plan.fringeDblPipe = s->t1_fringeDblPipe.get();
    plan.depthPipe = s->t1_depthPipe.get(); plan.depthDblPipe = s->t1_depthDblPipe.get();
    plan.opaqueDepthPipe = s->t1_opaqueDepthPipe.get(); plan.opaqueDepthDblPipe = s->t1_opaqueDepthDblPipe.get();
    if (plan.sunSet) {
        plan.opaquePipe = s->t1_sunPipes[0].get(); plan.opaqueDblPipe = s->t1_sunPipes[1].get();
        plan.corePipe = s->t1_sunPipes[2].get(); plan.coreDblPipe = s->t1_sunPipes[3].get();
        plan.fringePipe = s->t1_sunPipes[4].get(); plan.fringeDblPipe = s->t1_sunPipes[5].get();
    }
    if (!target && s->triFilterPipe && s->triTable) {
        if (s->triTableBound[par] != s->triTable.get()) {   // the table lives as long as the map's geometry; each parity's set is pointed at it once
            const VkDescriptorBufferInfo info{s->triTable.get(), 0, VK_WHOLE_SIZE};
            VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            wr.dstSet = s->set[par]; wr.dstBinding = 19; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wr.pBufferInfo = &info;
            vkUpdateDescriptorSets(s->device, 1, &wr, 0, nullptr);
            s->triTableBound[par] = s->triTable.get();
        }
        plan.filterPipe = s->triFilterPipe.get(); plan.filterLayout = s->triFilterLayout.get();
    }
    plan.cullLayout = s->cullLayout.get(); plan.playout = s->playout.get();
    plan.set = s->set[par]; plan.groundSet = s->groundLighting.set(par);
    const auto& geometry = geometrySource(s);
    plan.vbo = geometry.vbo.get(); plan.ibo = geometry.ibo.get(); plan.cmdBuf = cmdBuf; plan.pktAddr = s->gpu[par].pkt.deviceAddress();
    plan.nDyn = nDyn; std::copy_n(dynOffsets, nDyn, plan.dynOffsets); std::copy_n(ground->offsets.data(), 4, plan.groundOffsets);
    plan.runCount = static_cast<uint32_t>(s->runScratch.size()); plan.drawLimit = s->drawIndirectLimit;
    std::copy_n(listStart, kListCount + 1, plan.listStart); std::copy_n(counts, kListCount, plan.counts);
    { float jpx[2]; RenderCore::temporal::sceneJitterPixels(g_mc2RenderFrame, jpx); plan.jx = jpx[0]; plan.jy = jpx[1]; }
    plan.w = w; plan.h = h; plan.hzbCulled = hzbCulled; plan.direct = !cull.dispatch;
    plan.scissor={{0,0},{static_cast<uint32_t>(w),static_cast<uint32_t>(h)}};
    if (target) {
        plan.embedded = true;
        plan.logPlanarRecord = s->planarRecordDiagnostics++ < 3;
        plan.frame = g_mc2RenderFrame;
        plan.mapGeneration = geometry.mapGeneration;
        plan.w = (w + target->divisor - 1) / target->divisor; plan.h = (h + target->divisor - 1) / target->divisor;
        if (target->scissor.extent.width) plan.scissor=target->scissor;
        plan.views[0] = target->color; plan.views[1] = plan.views[2] = VK_NULL_HANDLE;
        plan.depthView = target->depth; plan.depthFmt = VK_FORMAT_D32_SFLOAT;
        plan.opaquePipe = s->planarOpaquePipe.get(); plan.corePipe = s->planarCorePipe.get(); plan.fringePipe = s->planarFringePipe.get();
        plan.opaqueDblPipe = s->planarOpaqueDblPipe.get(); plan.coreDblPipe = s->planarCoreDblPipe.get(); plan.fringeDblPipe = s->planarFringeDblPipe.get();
        plan.opaqueDepthPipe = plan.opaqueDepthDblPipe = VK_NULL_HANDLE;   // the reflection opaque list keeps its single GREATER+write pass
        plan.depthPipe = plan.depthDblPipe = VK_NULL_HANDLE;   // the reflection Core keeps its single GREATER+write pass (follow-up)
        plan.jx = plan.jy = 0;
    }

    if (!target) plan.lateGround = mc2::ground_last::peek();
    recordOut = [plan](VkCommandBuffer cb) -> bool { return record_props_cmds(plan, cb); };
    typeRunsOut = s->cachedTypeRuns;
    return true;
}

static int run_props(int w, int h, ColorPropIsland* supplied = nullptr,
                     const Mc2ColorPropFeed* reflectedFeed = nullptr, const mc2::waterplanar::Target* target = nullptr,
                     mc2vk::VulkanContext::RecordFn* reflectedRecord = nullptr) {
    if (!target) if (auto* previous = parkedIsland()) previous->lateCount[0] = previous->lateCount[1] = 0;
    ZoneScopedN("VK-props-island");   // VK-FLIP-FIELD-REPORT-1 coarse region zone
    mc2_hitch2::Scope hitchTotal("props.island");
    if (w <= 0 || h <= 0) return 0;

    using clk = std::chrono::steady_clock;
    auto usSince = [](clk::time_point t0){ return std::chrono::duration<double, std::micro>(clk::now() - t0).count(); };
    const clk::time_point tTotal0 = clk::now();
    const bool perf = propPerfGateRequested();
    double us_fence_wait = 0.0;   // deferred retire (beginFrame wait)

    // Pull the per-frame color instance feed (visible buckets + world->clip + bias).
    Mc2ColorPropFeed feed{};
    if (reflectedFeed) feed = *reflectedFeed;
    else if (!mc2_color_prop_island_get_frame_feed(&feed)) { setFallback("no_color_feed"); return 0; }
    if (!feed.instances112 || feed.count == 0) { setFallback("no_color_instances"); return 0; }
    if (mc2_diag::tagRequested("SUPPORT_CRAFT")) {
        const auto* instances = static_cast<const GpuStaticPropInstance*>(feed.instances112);
        for (uint32_t i = 0; i < feed.count; ++i) {
            const auto& inst = instances[i];
            if (!mc2SupportCraftTraceType(inst.typeID)) continue;
            // Match the production vertex shader's row-vector matrix and axis swap.
            const float world[4] = {-inst.modelMatrix[3], inst.modelMatrix[11], inst.modelMatrix[7], 1};
            float clip[4] = {};
            for (int a = 0; a < 4; ++a)
                for (int k = 0; k < 4; ++k) clip[a] += feed.worldToClipGL[k*4+a] * world[k];
            if (mc2_diag::tagRequested("SUPPORT_CRAFT")) {
                mc2::fmt::print_err("[SUPPORT_CRAFT] event=projection frame={} type={} world={},{},{} clip={},{},{},{} pixel={},{}\n",
                    g_mc2RenderFrame, inst.typeID, world[0], world[1], world[2], clip[0], clip[1], clip[2], clip[3],
                    (clip[0]/clip[3]+1)*0.5f*w, (1-clip[1]/clip[3])*0.5f*h);
            }
        }
    }
    // Shadow matrix diagnostics: the object matrix the props are projected with next to the live camera matrix, so a light-space leak into the colour pass shows.


    // Viewport/scissor are dynamic. Keep map geometry, material residency and pipelines across resizes.
    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    if (!supplied) if (ColorPropIsland* parked = parkedIsland()) {
        const ParkedFit fit = reconcile_parked(parked, w, h);
        if (fit == ParkedFit::Missing) return 0;
        if (fit == ParkedFit::Retire) {
            // An attachment format change still requires compatible pipelines.
            slotCtx.retireIsland(mc2vk::IslandSlot::Water);
            slotCtx.retireIsland(mc2vk::IslandSlot::ColorProp);
        }
    }
    if (!supplied && !islandSlot()) {
        ZoneScopedN("VKIsl.Props.Init");
        mc2_hitch2::Scope initScope("props.init");
        auto fresh = std::make_unique<ColorPropIsland>();
        (void)mc2vk::takeLastCreateFailure();
        if (!init_island(fresh.get(), w, h)) {
            slotCtx.waitIdle("color_prop_init_failure");   // objects made before the failure may have been submitted
            mc2vk::onIslandInitFailure(mc2vk::IslandKind::ColorProp, g_propInitReachedBuild != 0,
                                       mc2vk::takeLastCreateFailure(), g_health.fallbackReason);
            return 0;
        }
        mc2vk::islandInitFailures(mc2vk::IslandKind::ColorProp).reset();
        islandSlot() = std::move(fresh);
    }
    ColorPropIsland* s = supplied ? supplied : parkedIsland();
    // VK-OWNERSHIP-GAP-FIX (item-4 correctness): direct-chain sets useInterop=false
    // (init:781) but the old guard '|| !s->useInterop' then bailed here, so under the
    // strict umbrella the island returned 0 and GL silently drew props into the
    // VK-owned GBuffer (used_vulkan=0). Enter the native render path when direct-chain
    // OR the hybrid interop arm is armed -- mirrors mech/terrain (a0cba0c4/1f4a1a5a)
    // whose guard is 'disabled || !inited' with directChain unconditional-native.
    if (s->disabled || !s->inited) return 0;  // VK-RUNG8-ITEM5: direct-chain-native only

    { mc2_hitch2::Scope missionScope("props.missionRes"); if (!prepare_mission_resources(s)) return 0; }
    if (!target && mc2vk::rt::scene::demanded()) {
        ZoneScopedN("VKIsl.Props.RtPrepare");
        mc2_hitch2::Scope rtScope("props.rtPrepare");
        mc2vk::rt::scene::updateProps(s->vbo.deviceAddress());
    }

    // Frame-ring allocations already belong to the current engine frame slot.
    // Private commands and descriptors retire against this island's submissions,
    // independently of the shared image fence that may name current-frame terrain.
    Mc2ColorPropLightFeed lightFeed{};
    const bool haveLightFeed = mc2_color_prop_island_get_light_feed(&lightFeed);
    if (target && target->useTargetView) { lightFeed.poolMoverMax = 0; lightFeed.poolMoverDim = 0; }
    mc2vk::VulkanContext& rctx = mc2vk::getOrCreateEngineVulkanContext();
    const VkDeviceSize ringAlign = rctx.frameAlignment();
    const uint32_t instanceCount = feed.count;
    const VkDeviceSize instBytes = static_cast<VkDeviceSize>(instanceCount) * sizeof(GpuStaticPropInstance);
    int poolN = (haveLightFeed && lightFeed.poolLights48 && lightFeed.numPoolLights > 0) ? lightFeed.numPoolLights : 0;
    poolN = std::min(poolN, kMaxPoolLights);
    const mc2vk::FrameAlloc mainSpan = rctx.frameAlloc(mc2vk::alignUp(sizeof(ColorFrameUBO), ringAlign));
    if (!mainSpan) { setFallback("frame_ring_alloc_failed"); return 0; }   // a full slot / refused growth skips this frame and retries next frame, keeping the island
    uint8_t* const mainPtr = static_cast<uint8_t*>(mainSpan.ptr);

    const clk::time_point tFence0 = clk::now();
    const uint32_t par = rctx.frameContext().slot;
    {
        ZoneScopedN("VKIsl.Props.FenceWait"); mc2::battlebench::WaitScope gpuWait1(mc2::battlebench::WaitGpuMainNs);
        mc2_hitch2::Scope fenceScope("props.fenceWait");
        if (!vk_island_util::waitStrike(s->waitStrikes, s->disabled, rctx.wait(s->submitted[par], 5000000000ull, "prop submission slot"), "VK_PROP")) {
            setFallback("submission_slot_timeout"); vlog("LOUD: submission slot wait timed out (5 s); skipping this frame, will retry next frame."); return 0;
        }
        // Late coverage also reads this slot's descriptors and frame inputs.
        if (!vk_island_util::waitStrike(s->waitStrikes, s->disabled, [&] { mc2_hitch2::FenceWaitScope lateWait("color_prop_late_fence", mc2_hitch2::kSlot); return rctx.wait(s->lateSubmitted[par], 5000000000ull, "prop late submission slot"); }(), "VK_PROP")) {
            setFallback("late_fringe_fence_timeout"); vlog("LOUD: late fringe fence wait timed out (5 s); skipping this frame, will retry next frame."); return 0;
        }
    }
    us_fence_wait = usSince(tFence0);
    // No cached slot data is overwritten until BOTH submissions above retire.
    if (!target && propPerfGateRequested()) {
        if (s->coreStats[par]) {
            uint64_t values[6]{}; // query 0 = core colour pass, query 1 = opaque list; result order follows the statistic bit order: IA primitives, clipping primitives, FS invocations (colour pass only: fragment_invocations excludes the depth pre-pass)
            // invocations_per_pixel divides by the whole framebuffer (w*h), not the covered/visible pixels; field name is pinned by the log tag baseline.
            if (s->coreStatsRecorded[par] && mc2vk::infra::queryPoolResults(s->device, s->coreStats[par].get(), 0, 2, sizeof(values), values, 3 * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
                g_mc2RenderFrame % 120 == 0 && mc2_diag::tagRequested("PROP_CORE_STATS")) {
                mc2::fmt::print_err("[PROP_OPAQUE_STATS] frame={} slot={} ia_primitives={} raster_triangles={} fragment_invocations={} invocations_per_pixel={:.3f}\n",
                    g_mc2RenderFrame, par, values[3], values[4], values[5], static_cast<double>(values[5]) / (w * static_cast<double>(h)));
                mc2::fmt::print_err("[PROP_CORE_STATS] frame={} slot={} ia_primitives={} raster_triangles={} fragment_invocations={} invocations_per_pixel={:.3f}\n",
                    g_mc2RenderFrame, par, values[0], values[1], values[2], static_cast<double>(values[2]) / (w * static_cast<double>(h)));
            }
        } else {
            VkPhysicalDeviceFeatures features{};
            vkGetPhysicalDeviceFeatures(s->phys, &features);
            if (features.pipelineStatisticsQuery) {
                VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
                qi.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS; qi.queryCount = 2;
                qi.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT | VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT | VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
                VkQueryPool pool = VK_NULL_HANDLE;
                if (vkCreateQueryPool(s->device, &qi, nullptr, &pool) == VK_SUCCESS) s->coreStats[par] = mc2vk::OwnedQueryPool(s->device, pool);
            }
        }
    }
    // Upload before HZB: both readers use the same retired slot and 112B rows.
    const clk::time_point tInstanceUpload0 = clk::now();
    {
        ZoneScopedN("VK-props-instance-upload");   // VK-FLIP-FIELD-REPORT-1: instance SSBO staging
        mc2_hitch2::Scope uploadScope("props.instUpload");
        auto& g = s->gpu[par];
        if (!g.instances || feed.instanceGeneration == 0 || g.instanceGeneration != feed.instanceGeneration) {
            if (!g.instances || instBytes > g.instanceCap) {
                g.instances.reset();
                g.instanceSnapshot.clear();
                g.instanceCap = std::max<VkDeviceSize>(instBytes + instBytes / 2, sizeof(GpuStaticPropInstance));
                if (!make_buffer(s, g.instances, g.instanceCap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true,
                                 "colorprop.instances", static_cast<int>(par))) {
                    setFallback("instance_buffer_refused"); return 0;   // the budget is full this frame (late types, mirror, ray scene): retry next frame, keep the island
                }
                s->ringBound[par][1] = VK_NULL_HANDLE; // allocator may recycle the same VkBuffer handle
            }
            // Compare in cached RAM. Reading the mapped Vulkan allocation can be
            // slow, and uploading an entire forest for a few LOD changes is costly.
            constexpr size_t kBlockBytes = 4096;
            const auto* src = static_cast<const uint8_t*>(feed.instances112);
            const size_t bytes = static_cast<size_t>(instBytes);
            const size_t previousBytes = g.instanceSnapshot.size();
            g.instanceSnapshot.resize(bytes);
            auto* previous = g.instanceSnapshot.data();
            uint8_t* dst = nullptr;
            for (size_t offset = 0; offset < bytes; offset += kBlockBytes) {
                const size_t count = (std::min)(bytes - offset, kBlockBytes);
                if (offset + count <= previousBytes && std::memcmp(previous + offset, src + offset, count) == 0)
                    continue;
                if (!dst) dst = static_cast<uint8_t*>(g.instances.map());
                if (!dst) {
                    setFallback("instance_upload_failed"); s->disabled = true; return 0;
                }
                std::memcpy(dst + offset, src + offset, count);
                std::memcpy(previous + offset, src + offset, count);
            }
            if (dst) g.instances.unmap();
            g.instanceGeneration = feed.instanceGeneration;
        }
    }
    g_health.instRecords = instanceCount;
    const double instanceUploadUs = usSince(tInstanceUpload0);

    const std::span<const PropInstanceRun> runs(feed.runs, feed.runCount);
    const uint64_t typeGeneration = [&] { ZoneScopedN("VKIsl.Props.TypeGeneration"); mc2_hitch2::Scope typeScope("props.typeGen"); return s->typeSource.updateRuns(runs, [&](const PropInstanceRun& run) {
            // The fringe decision is part of the key: a table, a map change or a window that comes or goes rebuilds the lists.
            return PropList::runKey(run.typeID, static_cast<uint32_t>(GpuStaticPropRegistry::getRecipeIndexForType(run.typeID)),
                PropList::runDropsFringe(s->hotReady, s->hotCpu, run.typeID,
                    std::span<const GpuStaticPropInstance>(static_cast<const GpuStaticPropInstance*>(feed.instances112) + run.first, run.count)));
        }); }();
    s->recordKey = {typeGeneration, s->materialGeneration, s->resourceGeneration};
    { ZoneScopedN("VKIsl.Props.Samplers"); mc2_hitch2::Scope samplerScope("props.samplers"); cp_refresh_samplers(s); }
    // Props do not depend on terrain readiness: with no ground-lighting frame this frame (terrain not inited, fell back, or a different frame) reuse
    // the last frame's offsets over the descriptors this island's own set already holds; only a run that never had one skips the draw.
    auto groundNow = target ? std::optional<Mc2GroundLightingFrame>(target->ground) : mc2_vk_ground_lighting_frame();
    if (groundNow) { s->lastGround = *groundNow; s->groundMissing = false; s->groundMissingFrames = 0; }
    else if (++s->groundMissingFrames > 2) {   // terrain gone (teardown, ring growth, mission change): the cached offsets and copied set may name freed/recycled resources
        s->lastGround.reset(); for (auto& copied : s->groundCopied) copied = false;
        s->groundLighting.invalidate();
    }
    if (!groundNow && !s->groundMissing) {
        s->groundMissing = true;
        vlog("no terrain ground-lighting frame this frame; %s.", s->lastGround ? "reusing the last ground lighting" : "props skipped until the first one");
    }
    // The copy reads the terrain island's descriptor set, so it runs only from a LIVE frame (a cached set handle can outlive a terrain teardown);
    // a parity that never copied one has nothing valid to bind and skips the draw.
    if (groundNow) { s->groundLighting.copy(s->device, par, *groundNow); s->groundCopied[par] = true; }
    if (!s->lastGround || !s->groundCopied[par] || !mc2vk::bindMoverShadowDescriptors(s->device, s->set[par], &s->moverStamp[par])) return 0;
    const Mc2GroundLightingFrame* ground = &*s->lastGround;
    const auto objectView = reinterpret_cast<VkImageView>(mc2_vk_shadow_island_get_object_view());
    if (objectView) {
        // Binding 14 only changes with the bake's view (or after a map change / descriptor rewrite, which clear this): skip the identical write.
        if (s->descriptorsDirty[par] || s->boundObjectView[par] != objectView ||s->boundObjectViewMap[par] != s->mapGeneration) {
        s->boundObjectView[par] = objectView; s->boundObjectViewMap[par] = s->mapGeneration;
        VkDescriptorImageInfo image{s->treeShadowSampler.get(), objectView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=s->set[par]; write.dstBinding=14; write.descriptorCount=1;
        write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo=&image;
        vkUpdateDescriptorSets(s->device,1,&write,0,nullptr);
        }
        s->copy14Stamp[par].invalidate();   // 14 now holds the object view, not a copy of 24
    } else {
        s->boundObjectView[par] = VK_NULL_HANDLE;
        // Re-copy only when 24 changed (its stamp revision) or the map did.
        if (s->copy14Stamp[par].needsWrite({1, s->moverStamp[par].rev, s->mapGeneration, mc2vk::descKeyWord(s->set[par])})) {
            VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
            copy.srcSet=copy.dstSet=s->set[par]; copy.srcBinding=24; copy.dstBinding=14; copy.descriptorCount=1;
            vkUpdateDescriptorSets(s->device,0,nullptr,1,&copy);
            mc2vk::noteDescWrites(1,0);
        } else mc2vk::noteDescWrites(0,1);
    }
    mc2_hitch2::Scope texScope("props.texViews");
    std::array<VkImageView,2 * mc2::prop_buckets::kMaxBuckets> views{};
    for (uint32_t b = 0; b < mc2::prop_buckets::kMaxBuckets; ++b) {
        views[b] = cp_alpha_off_bucket(s, b).view();
        views[mc2::prop_buckets::kMaxBuckets + b] = cp_alpha_on_bucket(s, b).view();
    }
    if (s->descriptorsDirty[par] || s->boundTextures[par]!=views) {
        mc2_hitch2::Scope wdScope("props.writeDesc"); write_descriptors(s,static_cast<int>(par)); s->boundTextures[par]=views;
    }
    void* hzbMask = nullptr;
    uint64_t hzbMaskGeneration = 0;
    gosPostProcess* pp = getGosPostProcess();
    const bool hzbCulled = [&] { ZoneScopedN("VKIsl.Props.HzbPrepare"); mc2_hitch2::Scope hzbScope("props.hzb"); MC2_HITCH_CAUSE("VKIsl.Props.HzbPrepare");
        return !target && pp && pp->runVkPostHzbNative(feed, s->mapGeneration, reinterpret_cast<void*>(s->gpu[par].instances.get()), &hzbMask, &hzbMaskGeneration); }();
    VkDescriptorBufferInfo maskInfo{hzbCulled ? reinterpret_cast<VkBuffer>(hzbMask) : s->hotBuf.get(),0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet maskWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    maskWrite.dstSet = s->set[par]; maskWrite.dstBinding = 9; maskWrite.descriptorCount = 1;
    maskWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; maskWrite.pBufferInfo = &maskInfo;
    auto& boundMask = s->boundMask[par];
    const bool maskUnchanged = boundMask.set == maskWrite.dstSet &&
        boundMask.info.buffer == maskInfo.buffer && boundMask.info.offset == maskInfo.offset &&
        boundMask.info.range == maskInfo.range && boundMask.generation == hzbMaskGeneration &&
        boundMask.mapGeneration == s->mapGeneration;
    if (TracyIsConnected) {
        static thread_local uint64_t calls = 0, unchanged = 0;
        ++calls;
        unchanged += maskUnchanged;
        if (calls % 256 == 0)
            mc2::fmt::print_err("[DRAWSCREEN_MASK] calls={:d} unchanged={:d} writes={:d} items={:d}\n",
                         mc2::fmt::as_u64(static_cast<unsigned long long>(calls)), mc2::fmt::as_u64(static_cast<unsigned long long>(unchanged)),
                         mc2::fmt::as_u64(static_cast<unsigned long long>(calls - unchanged)), mc2::fmt::as_u32(instanceCount));
    }
    if (!maskUnchanged) {
        ZoneScopedN("VKIsl.Props.MaskDescriptorWrite"); mc2_hitch2::Scope maskScope("props.maskDesc");
        vkUpdateDescriptorSets(s->device,1,&maskWrite,0,nullptr);
        boundMask = {maskWrite.dstSet, maskInfo, hzbMaskGeneration, s->mapGeneration};
    }


    // VK-PROP-AMBIENT-IBL-1 / VK-PROP-LIGHTFEED-NATIVE-1: per-frame copy of the game's
    // CPU LightsData array (mc2::textures::ready() lightData_, the byte source of the GL SSBO
    // upload at renderLists) into the island's own SSBO (binding 4) so the vert shader's
    // ambientTerm sum reads the same ObjectLights[] the GL prop VS does. This is the mech
    // item-9 native-feed pattern: the former per-frame glGetBufferSubData GL SSBO readback
    // (a full GL client sync, ~1.3-1.5 ms/frame in the props receipts) was retired, then
    // (VK-PERF-2 cleanup) DELETED outright after the MC2_VK_PROP_FEED_AUDIT byte-compare
    // banked a clean run (3000 audited frames, 3.54 MB/frame, mismatches=0 — see
    // VK-ARC-STATE 2026-07-16). If the CPU array is not ready this frame, lighting is
    // simply not marked ready (shader falls back flat-lit via u.lightingReady=0) — no GL
    // readback rescue. IBL-SH coeffs are a static per-mission table (no GL round-trip)
    // fetched fresh each frame in case the mission's SH set changed.
    s->lightingReady = false;
    mc2vk::FrameAlloc lightSpan;
    const bool nativeLight = haveLightFeed && lightFeed.lights.data &&
                             lightFeed.lights.bytes >= 3600ull;
    if (s->tier1 && s->wantLighting && nativeLight) {
        // VK-LIGHTFEED-DEDUP-1: try the shared once-per-frame LightsData ring
        // first (ONE copy total across the mech + prop islands instead of twin
        // ~3.5 MB copies; the copy itself is zoned VKIsl.Shared.LightFeed
        // inside acquire). On the shared path only the binding-4 descriptor
        // moves -- set[par] is fence-retired by the beginFrame above, so the
        // rebind is safe. Killswitch MC2_VK_LIGHTFEED_DEDUP=0 or any acquire
        // fail-soft (mid-frame light-count growth, ring alloc failure) runs
        // the pre-slice per-island copy below (zone VKIsl.Props.LightFeed)
        // unchanged.
        const VkDeviceSize lbytes = static_cast<VkDeviceSize>(lightFeed.lights.bytes);
        mc2_hitch2::Scope acqScope("props.lightAcquire");
        lightSpan = mc2vkSharedLightFeedAcquire(lightFeed.lights);
        acqScope.end();
        if (lightSpan) {
            // Probe reads the CPU source -- byte-identical to the ring copy
            // (single-threaded copy of the same array this same frame).
            mc2_hitch2::Scope probeScope("props.lightProbe");
            prop_light_vertex_probe(static_cast<const uint8_t*>(lightFeed.lights.data), lbytes, feed);
            s->lightingReady = true;
        } else {
            ZoneScopedN("VKIsl.Props.LightFeed"); mc2_hitch2::Scope lightScope("props.lightFeed");   // VK-ISLAND-TRACY-1: per-frame LightsData CPU->VK copy (own-span path)
            lightSpan = rctx.frameAlloc(lbytes);
            if (lightSpan) {
                std::memcpy(lightSpan.ptr, lightFeed.lights.data, static_cast<size_t>(lbytes));
                prop_light_vertex_probe(static_cast<const uint8_t*>(lightSpan.ptr), lbytes, feed);
                s->lightingReady = true;
            }
        }
    }

    const unsigned long f0a = g_forbidden.vkCmdCopyImageToBuffer;
    const unsigned long f0b = g_forbidden.glGetTexImage;
    const unsigned long f0c = g_forbidden.glReadPixels;

    texScope.end();
    mc2_hitch2::Scope stageScope("props.stageUbo");
    const clk::time_point tStage0 = clk::now();
    // ---- 2) Upload the per-frame UBO (worldToClipGL + bias; instBase=0). ----
    {
        ColorFrameUBO u{};
        std::memcpy(u.worldToClipGL, feed.worldToClipGL, sizeof(u.worldToClipGL));
        u.objectDepthBias = feed.objectDepthBias;
        u.instBase = 0;
        static_assert(std::extent_v<decltype(u.albedoExtent)> == mc2::prop_buckets::kMaxBuckets);
        std::memcpy(u.albedoExtent, s->boundAlbedoExtent[par], sizeof(u.albedoExtent));
        // VK-P11 STATIC-PROP MATERIAL: gate FS albedo sample + computePBR on the real
        // import having landed (Tier-1 only). material-disabled paths leave these zero (the shaders
        // never read them).
        const auto bucketsReady = [&rctx](const auto& textures, uint32_t count) {
            for (uint32_t b = 0; b < count; ++b)
                if (!textures[b] || !rctx.textures().ready(textures[b].get())) return false;
            return true;
        };
        const bool offBucketsReady = bucketsReady(s->albedoTexture, s->albedoOffBuckets);
        const bool onBucketsReady = bucketsReady(s->albedoOnTexture, s->albedoOnBuckets);
        u.materialReady = (s->wantMaterial && s->tier1 && s->materialReady && offBucketsReady) ? 1 : 0;
        u.materialReadyOn = (s->wantMaterial && s->tier1 && s->materialReadyOn && onBucketsReady) ? 1 : 0;
        // PROP-ARRAY-BUCKETS: once per map, the device memory the albedo arrays really hold (VMA allocation sizes; the residency
        // upload may have dropped a top mip, so this can be below the import line's CPU byte count).
        if (u.materialReady && u.materialReadyOn && s->albedoMemLoggedMap != s->mapGeneration) {
            s->albedoMemLoggedMap = s->mapGeneration;
            const auto sum = [&rctx](const auto& textures, uint32_t count) {
                uint64_t bytes = 0;
                for (uint32_t b = 0; b < count; ++b) bytes += rctx.textures().allocationBytes(textures[b].get());
                return static_cast<unsigned long long>(bytes);
            };
            vlog("albedo arrays resident: alpha-OFF buckets=%u vma_bytes=%llu, alpha-ON buckets=%u vma_bytes=%llu.",
                 s->albedoOffBuckets, sum(s->albedoTexture, s->albedoOffBuckets),
                 s->albedoOnBuckets, sum(s->albedoOnTexture, s->albedoOnBuckets));
        }
        // Match the interpolated poses, using only the extracted sim snapshot.
        // Seconds stay seconds: the shader's wind speed and amplitude are unchanged.
        const auto& clock = mc2::render_view::clock();
        u.sway[0] = mc2::animationsFrozen() ? 0.0f : std::max(0.0f, clock.scenarioTime -
            (1.0f - clock.alpha) * mc2::sim::kTickSecondsF);
        {   // OWNERFB-1218-LIGHT: 0 = original look, 1 = lift 0.20, 2 = lift 0.35 (day only; the shader scales by darkness)
            static const int lightLift = mc2::gate::get<"MC2_LIGHT_LIFT">();
            u.sway[1] = lightLift >= 2 ? 0.35f : (lightLift == 1 ? 0.20f : 0.0f);
        }
        // VK-PROP-AMBIENT-IBL-1: IBL-SH coeffs (std140 vec3[9] tail, .w pad each) +
        // strength + lightingReady. lightingReady gates the vert shader's real
        // ObjectLights ambientTerm sum; iblShStrength==0.0 short-circuits evalShL2
        // exactly like the GL guard (byte-identical when the feature/env is off).
        if (haveLightFeed) {
            u.lightFloor = lightFeed.ambientColor[3];
            u.iblShStrength = lightFeed.iblShStrength;   // the SH coefficients are the EnvironmentUBO's (binding 26)
        } else {
            u.iblShStrength = 0.0f;
        }
        u.lightingReady = s->lightingReady ? 1 : 0;
        // The eye's night state lights the hot-colour tags; without the feed the island stays on its daytime arm.
        u.hotTableReady = s->hotReady ? 1 : 0;   // the shader reads the table only when the real one is bound
        for (int k = 0; k < 4; ++k) u.cameraWorldPos[k] = haveLightFeed ? lightFeed.cameraWorldPos[k] : 0.0f;
        // Diagnostic selector (bits 0-7) and PropSpecularAA off (bit 8) in the unused eye-position component; xyz stays the lighting eye.
        u.cameraWorldPos[3] = static_cast<float>((static_cast<int>(mc2::gate::get<"MC2_PROP_DEBUG_VIEW">()) & 255) |
                                                 (mc2::options::current().propSpecularAA ? 0 : 256));
        if (target && target->cameraPos) {
            u.cameraWorldPos[0] = target->cameraPos[0];
            u.cameraWorldPos[1] = -target->cameraPos[2];
            u.cameraWorldPos[2] = target->cameraPos[1];
        } else if (target) u.cameraWorldPos[2] = mc2::waterplanar::wp_mirror_z(u.cameraWorldPos[2], target->water);
        u.poolF[0] = lightFeed.poolMoverDim; u.poolF[1] = lightFeed.poolMoverScale; u.poolF[2] = lightFeed.poolObjScale; u.poolF[3] = mc2::options::current().shadowQuality == 0 ? 0.0f : objectView ? 2.0f : 1.0f;
        u.poolI[0] = poolN;                  u.poolI[1] = lightFeed.poolSoft;
        u.poolI[2] = lightFeed.poolMoverMax; u.poolI[3] = lightFeed.poolCompress;
        // ADJUDICATION-1 WASHOUT engagement probe: one-shot dump of the exact UBO
        // lighting terms so we can tell fed-real from fail-soft-constant. If
        // lightingReady==0, the VS ambientTerm falls back to a hemisphere constant
        // (= washout). Prints WHY the LightsData copy did/didn't land.
        {
            static bool s_lit_dumped = false;
            if (mc2::gate::get<"MC2_VK_PROP_LIGHT_PROBE">() && !s_lit_dumped) {
                s_lit_dumped = true;
                mc2::fmt::print_err("[PROP_LIGHT_PROBE v1] lightingReady={:d} haveLightFeed={:d} tier1={:d} wantLighting={:d} wantMaterial={:d} materialReady={:d} iblShStrength={:.4f} lightDataCpuBytes={:d}\n",
                    mc2::fmt::as_i32(u.lightingReady), mc2::fmt::as_i32(haveLightFeed ? 1 : 0), mc2::fmt::as_i32(s->tier1 ? 1 : 0),
                    mc2::fmt::as_i32(s->wantLighting ? 1 : 0), mc2::fmt::as_i32(s->wantMaterial ? 1 : 0), mc2::fmt::as_i32(u.materialReady),
                    u.iblShStrength,
                    mc2::fmt::as_u64(static_cast<unsigned long long>(lightFeed.lights.bytes)));
                std::fflush(stderr);
            }
        }
        std::memcpy(mainPtr, &u, sizeof(u));
    }
    // set[par] follows the buffers the spans came from; the draw passes the offsets (bindings 0, 1, then 4 when declared).
    stageScope.end();
    mc2_hitch2::Scope syncScope("props.syncRing");
    sync_ring_bindings(s, par, mainSpan, lightSpan);
    syncScope.end();
    uint32_t dynOffsets[3];
    uint32_t nDyn = 0;
    dynOffsets[nDyn++] = static_cast<uint32_t>(mainSpan.offset);
    dynOffsets[nDyn++] = 0; // persistent instance buffer, private to this retired slot
    if (s->tier1 && s->wantLighting) dynOffsets[nDyn++] = static_cast<uint32_t>(lightSpan ? lightSpan.offset : mainSpan.offset);
    s->lateParity = par; s->lateDynCount = nDyn;
    std::copy_n(dynOffsets, nDyn, s->lateOffsets);
    std::copy_n(ground->offsets.data(), 4, s->lateGroundOffsets);
    g_health.stageInstUs = instanceUploadUs + usSince(tStage0);
    // VK-FLIP-FIELD-REPORT-1: the instance+UBO staging above is the per-frame prop
    // upload cost (a coarse zone for it would nest cleanly; kept as the usSince metric
    // to avoid an extra scope around the two vmaMap blocks).

    // ===================================================================
    // TIER-1 co-write: props rendered IN-PLACE into the SHARED scene color(MRT0)+
    // normal(MRT1)+depth GBuffer. GL authored terrain into all three and handed them
    // to VK (each in its *_ATTACHMENT layout); VK LOADs (does NOT clear) all three,
    // depth-tests GEQUAL reverse-Z, and only overwrites where the prop wins. No
    // no composite, NO re-clear of GBuffer1 (respects clearGBuffer1()).
    // ===================================================================
    if (s->tier1) {
        // VK-RUNG8-ITEM5: direct-chain-native only. The shared GBuffer was left
        // Vulkan-owned by the terrain first-owner (same attachment layouts), so no
        // GL<->VK semaphore handoff is needed. VK-PROP-FENCE-DEFER-1: the beginFrame
        // (parity fence for CPU ordering) is HOISTED above the light/inst/UBO staging.
        const clk::time_point tRender0 = clk::now();
        ZoneNamedN(zPropRec, "VK-props-record-submit", true);   // VK-FLIP-FIELD-REPORT-1: CPU prepare + reservation in the deferred submit batch
        unsigned long typeRunsRec = 0;
        mc2vk::VulkanContext::RecordFn record;
        mc2_hitch2::Scope recScope("props.recordProps");
        if (!record_props({s, VK_NULL_HANDLE, w, h, par, nDyn, dynOffsets, ground, hzbCulled, instanceCount, runs, feed.worldToClipGL, static_cast<const GpuStaticPropInstance*>(feed.instances112)}, typeRunsRec, record, target)) {
            if (s->bufferRefused) {   // a refused allocation is retried next frame: the reset buffers are recreated by the upload block, which must run again
                s->bufferRefused = false;
                s->lateCount[0] = s->lateCount[1] = 0;
                s->gpu[par].uploaded.reset();
                s->gpu[par].cmdsDispatched = false;
                setFallback("buffer_refused");
                return 0;
            }
            setFallback("record_failed"); s->disabled = true; return 0;
        }
        if (target) { *reflectedRecord = std::move(record); return 1; }
        g_health.typeRuns = typeRunsRec;

        // Render-pass dependencies order shared attachments; the ticket protects this island's private recording resources. The recording runs at the
        // next flush on a worker with the frame's other recorded islands; done() runs in reserved order.
        auto done = [s, par](bool ok) {
            if (ok) { s->coreStatsRecorded[par] = true; return; }
            vk_render_pass_timer::Cancel(gos_render_pass_timer::Pass_SpColor);
            setFallback("record_failed"); s->disabled = true;
        };
        { ZoneScopedN("VKIsl.Props.Submit"); mc2_hitch2::Scope submitScope("props.submit");   // the reservation in the deferred submit batch
          if (slotCtx.submitRecorded(std::move(record), std::move(done), nullptr) != VK_SUCCESS) return 0; }   // done(false) already disabled the island
        s->submitted[par] = rctx.tracker().now();
        mc2::ground_last::submitted();   // MC2_GROUND_LAST: the ground colour went with it

        g_health.drawUs = usSince(tRender0);

        // NO composite — props were co-written in-place into the real GBuffer.

        const bool readbackFired =
            (g_forbidden.vkCmdCopyImageToBuffer != f0a) ||
            (g_forbidden.glGetTexImage != f0b) || (g_forbidden.glReadPixels != f0c);
        if (readbackFired) {
            vlog("FATAL(tier1): a readback fired on the co-write path — failing frame + disabling.");
            setFallback("interop_did_readback"); s->disabled = true; return 0;
        }

        g_health.vkDraws = 1;
        ++g_health.usedVulkan;
        // VK-RUNG8-ITEM5: never interop (direct-chain-native only).
        g_health.totalUs = usSince(tTotal0);
        static bool s_t1FirstOk = false;
        if (!s_t1FirstOk) {
            vlog("first TIER-1 in-place GBuffer co-write: instCount=%u typeRuns=%lu "
                 "(props co-written into shared color(MRT0)+normal(MRT1)+depth; no composite).",
                 instanceCount, g_health.typeRuns);
            s_t1FirstOk = true;
        }
        if (perf) {
            // [VK_PROPS_PERF] — water-style per-frame us breakdown (MC2_VK_PROP_PERF).
            // record_submit_us = record + submit (+ inline fence wait under killswitch);
            // fence_wait_us = the deferred retire (beginFrame wait) or the inline wait.
            mc2::fmt::print_err("[VK_PROPS_PERF] tier1=1 inst={:d} type_runs={:d} stage_us={:.1f} record_submit_us={:.1f} fence_wait_us={:.1f} island_total_us={:.1f}\n",
                mc2::fmt::as_u32(instanceCount), mc2::fmt::as_ulong(g_health.typeRuns), g_health.stageInstUs,
                g_health.drawUs, us_fence_wait, g_health.totalUs);
            std::fflush(stderr);
        }
        return 1;
    }

    return 0;
}
extern "C" int mc2_vk_color_prop_island_run(int w, int h) {
    const int ran = run_props(w, h);
    mc2::ground_last::drain();   // no props, or a run that did not submit: the ground colour is drawn here
    return ran;
}

} // anonymous namespace
namespace mc2::waterplanar {
struct PlanarProps : ColorPropIsland {
    std::vector<GpuStaticPropInstance> reflectedInstances;
    std::vector<PropInstanceRun> reflectedRuns;
    std::vector<mc2hzb::PropBounds> bounds;
    bool boundsReady = false;
    uint32_t sourceMapGeneration = 0;
};
bool prewarmProps(std::unique_ptr<mc2vk::IslandState>& state, int w, int h) {
    const auto* main = parkedIsland();
    if (!main || !main->inited || main->disabled) return false;
    const uint32_t generation = main->mapGeneration;
    if (state && static_cast<PlanarProps*>(state.get())->sourceMapGeneration != generation)
        mc2vk::getOrCreateEngineVulkanContext().retire(std::move(state));
    if (!state) {
        auto fresh = std::make_unique<PlanarProps>();
        fresh->sourceMapGeneration = generation;
        fresh->imageSource = main;
        state = std::move(fresh);
    }
    auto* s = static_cast<PlanarProps*>(state.get());
    // Pipelines borrow the realized scene formats; only recording uses the target extent.
    if (!s->inited && !init_island(s, main->w, main->h)) return false;
    if (!prepare_mission_resources(s)) return false;
    if (!s->boundsReady) {
        Mc2ShadowGeomFeed geom{};
        const void *vertices = nullptr, *indices = nullptr;
        uint64_t vb = 0, ib = 0;
        if (!mc2_shadow_island_get_geometry_feed(&geom) ||
            !mc2_static_prop_geometry_cpu(&vertices, &vb, &indices, &ib) ||
            !vertices || !indices || vb != geom.vboBytes || ib != geom.iboBytes) return false;
        s->bounds = geometryBounds(geom,
            std::span(static_cast<const std::byte*>(vertices), static_cast<size_t>(vb)),
            std::span(static_cast<const uint32_t*>(indices), static_cast<size_t>(ib / sizeof(uint32_t))));
        s->boundsReady = true;
    }
    return true;
}
bool prepareProps(std::unique_ptr<mc2vk::IslandState>& state, const Target& target, mc2vk::VulkanContext::RecordFn& record) {
    record = {};
    bool prewarmed;
    { ZoneScopedN("Water.PlanarProps.Prewarm"); prewarmed = prewarmProps(state, target.w, target.h); }
    if (!prewarmed) return false;
    auto* s = static_cast<PlanarProps*>(state.get());
    // Match the object projection; only the view-dependent instance list remains per frame.
    const float* objectMatrix = target.useTargetView ? target.mainWorldToClip : gos_GetObjectFixBMVPMat4();
    if (!objectMatrix) return false;
    const auto rect = target.scissorNdc();
    const View view(objectMatrix, target.water, rect ? &*rect : nullptr);
    preparePropInstances(view, s->bounds, s->reflectedInstances);
    { ZoneScopedN("Water.PlanarProps.Retype"); mc2_static_prop_retype_far_tier(std::span<GpuStaticPropInstance>(s->reflectedInstances)); }
    if (s->reflectedInstances.empty()) return true;
    ZoneScopedN("Water.PlanarProps.RunProps");
    Mc2ColorPropFeed feed{};
    feed.instances112 = s->reflectedInstances.data();
    feed.count = static_cast<uint32_t>(s->reflectedInstances.size());
    collectPropInstanceRuns(std::span<const GpuStaticPropInstance>(s->reflectedInstances), s->reflectedRuns);
    feed.runs = s->reflectedRuns.data();
    feed.runCount = static_cast<uint32_t>(s->reflectedRuns.size());
    std::copy(view.worldToClip.begin(), view.worldToClip.end(), feed.worldToClipGL);
    return run_props(target.w, target.h, s, &feed, &target, &record) != 0;
}
}

namespace {
extern "C" void mc2_vk_color_prop_island_late_fringe() {
    auto* s = parkedIsland();
    if (!s || s->disabled || (s->lateCount[0] | s->lateCount[1]) == 0) return;
    const uint32_t lateStart[2] = {s->lateStart[0], s->lateStart[1]}, lateCount[2] = {s->lateCount[0], s->lateCount[1]};
    s->lateCount[0] = s->lateCount[1] = 0;
    const uint32_t par = s->lateParity;
    const bool lateDirect = s->lateDirect;
    VkCommandBuffer cb = s->lateCbuf[par];
    vkResetCommandPool(s->device, s->latePool[par].get(), 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) { s->disabled = true; return; }
    MC2_VK_GPU_SCOPE_TRIS(lateScope, cb, "VKIsl.Props.Late");
    t1_begin_pass(s, cb, static_cast<uint32_t>(s->w), static_cast<uint32_t>(s->h));
    float jpx[2];
    RenderCore::temporal::sceneJitterPixels(g_mc2RenderFrame, jpx);
    VkViewport vp{jpx[0],jpx[1],static_cast<float>(s->w),static_cast<float>(s->h),0,1};
    VkRect2D scissor{{0,0},{static_cast<uint32_t>(s->w),static_cast<uint32_t>(s->h)}};
    vkCmdSetViewport(cb,0,1,&vp); vkCmdSetScissor(cb,0,1,&scissor);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,s->playout.get(),0,1,&s->set[par],s->lateDynCount,s->lateOffsets);
    // The fringe pipeline shares playout (set 1 = ground lighting); unbound set 1 is invalid and loses the device.
    const VkDescriptorSet lateGround = s->groundLighting.set(par);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,s->playout.get(),1,1,&lateGround,4,s->lateGroundOffsets);
    if (s->sunSetNow) vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,s->playout.get(),2,1,&s->sunSetNow,0,nullptr);
    VkDeviceSize offset = 0; const VkBuffer vertexBuffer = s->vbo.get();
    vkCmdBindVertexBuffers(cb,0,1,&vertexBuffer,&offset);
    vkCmdBindIndexBuffer(cb,s->ibo.get(),0,VK_INDEX_TYPE_UINT32);
    // The late list lives in the main pass's per-parity buffers; its instanceCounts were written by that pass's compaction dispatch, which the
    // main submit precedes in queue order (the compute-to-indirect barrier there covers later commands in submission order).
    const VkBuffer cmdBuf = s->gpu[par].cmd.get();
    for (uint32_t d = 0; d < 2; ++d) {   // single-sided (CULL_BACK) then double-sided (cull none) late leaves
        if (lateCount[d] == 0) continue;
        mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,s->sunSetNow ? s->t1_sunPipes[4 + d].get() : d ? s->t1_fringeDblPipe.get() : s->t1_fringePipe.get());
        const PropPacketPush latePush{s->gpu[par].pkt.deviceAddress(), lateStart[d], lateDirect ? 1u : 0u};
        vkCmdPushConstants(cb,s->playout.get(),VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(latePush),&latePush);
        mc2::battlebench::add(mc2::battlebench::DrawProps);
        vkCmdDrawIndexedIndirectCount(cb,cmdBuf,kPropCmdHeader + static_cast<VkDeviceSize>(lateStart[d]) * sizeof(PropDrawCmd),cmdBuf,(kListLate + d) * sizeof(uint32_t),
                                      (std::min)(lateCount[d],s->drawIndirectLimit),sizeof(PropDrawCmd));
    }
    mc2vk::dynrender::end(mc2vk::getOrCreateEngineVulkanContext(), cb);
    lateScope.end();
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) { s->disabled = true; return; }
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    mc2vk::VulkanContext& lctx = mc2vk::getOrCreateEngineVulkanContext();
    if (lctx.submit(si, VK_NULL_HANDLE) != VK_SUCCESS) s->disabled = true;
    else s->lateSubmitted[par] = lctx.tracker().now();
}

extern "C" void mc2_render_backend_color_prop_region_health(
    int* vulkanAvailable, int* buildEnabled, const char** deviceName,
    unsigned long* validationErrors, unsigned long* attempted, unsigned long* usedVulkan,
    const char** fallbackReason, unsigned long* vkDraws,
    unsigned long* instRecords, unsigned long* typeRuns, unsigned long* geomVerts,
    unsigned long* forbiddenCopyImgToBuf, unsigned long* forbiddenGetTexImage,
    unsigned long* forbiddenReadPixels,
    double* stageInstUs, double* drawUs, double* totalUs) {
    if (vulkanAvailable)  *vulkanAvailable  = g_health.vulkanAvailable;
    if (buildEnabled)     *buildEnabled     = g_health.buildEnabled;
    if (deviceName)       *deviceName       = g_health.deviceName;
    if (validationErrors) *validationErrors = g_health.validationErrors;
    if (attempted)        *attempted        = g_health.attempted;
    if (usedVulkan)       *usedVulkan       = g_health.usedVulkan;
    if (fallbackReason)   *fallbackReason   = g_health.fallbackReason;
    if (vkDraws)          *vkDraws          = g_health.vkDraws;
    if (instRecords)      *instRecords      = g_health.instRecords;
    if (typeRuns)         *typeRuns         = g_health.typeRuns;
    if (geomVerts)        *geomVerts        = g_health.geomVerts;
    if (forbiddenCopyImgToBuf) *forbiddenCopyImgToBuf = g_forbidden.vkCmdCopyImageToBuffer;
    if (forbiddenGetTexImage)  *forbiddenGetTexImage  = g_forbidden.glGetTexImage;
    if (forbiddenReadPixels)   *forbiddenReadPixels   = g_forbidden.glReadPixels;
    if (stageInstUs)      *stageInstUs      = g_health.stageInstUs;
    if (drawUs)           *drawUs           = g_health.drawUs;
    if (totalUs)          *totalUs          = g_health.totalUs;
}

extern "C" void mc2_vk_color_prop_island_destroy() {
    vlog("[VK_PROP_COLOR_TIER1] vulkan_available=%d used_vulkan=%lu "
         "validation_errors=%lu inst_records=%lu type_runs=%lu geom_verts=%lu "
         "fallback_reason=\"%s\" vk_draws=%lu forbidden_copyImgToBuf=%lu forbidden_getTexImage=%lu "
         "forbidden_readPixels=%lu stage_inst_us=%.1f draw_us=%.1f total_us=%.1f",
         g_health.vulkanAvailable, g_health.usedVulkan, g_health.validationErrors, g_health.instRecords, g_health.typeRuns,
         g_health.geomVerts, g_health.fallbackReason, g_health.vkDraws,
         g_forbidden.vkCmdCopyImageToBuffer, g_forbidden.glGetTexImage, g_forbidden.glReadPixels,
         g_health.stageInstUs, g_health.drawUs, g_health.totalUs);
    mc2vk::getOrCreateEngineVulkanContext().retireIsland(mc2vk::IslandSlot::ColorProp);
}

}

// ---- pipeline registry (PERF-32 slice 2): the props island's main set (opaque, core depth, core colour, fringe; single and double sided) and their
// RT-sun variants, described from the device and options alone with the same prop_fill_pipeline init_island builds them with. ----
void mc2vk::pipereg::enumerateProps(const Environment& env, const warm::ShaderFn& shaders, std::vector<warm::RegistryRecipe>& out) {
    const VkDevice dev = env.device;
    if (dev == VK_NULL_HANDLE) return;
    const auto load = [&](std::string_view name) { return mc2vk::OwnedShaderModule(dev, load_spv(dev, env.spvDir + std::string(name))); };
    const auto vert = load("color_prop_tier1.vert.spv");
    const auto frag = load("color_prop_tier1.frag.spv");
    if (!vert || !frag) return;
    const auto sunFrag = env.rayQuery ? load("color_prop_tier1_rt.frag.spv") : mc2vk::OwnedShaderModule{};
    // init_island's flags: tier1, material and lighting are always on (the only live prop path).
    const uint32_t texSlots = prop_tex_slots(env.physical, nullptr);
    PropSetLayoutDesc layoutDesc;
    prop_set_layout(layoutDesc, true, true, true, texSlots);
    VkDescriptorSetLayout set0 = VK_NULL_HANDLE, set2 = VK_NULL_HANDLE; VkPipelineLayout pl = VK_NULL_HANDLE;
    mc2veg::GroundLighting ground;   // its layout is set 1, built by the same init the island calls
    const bool sun = static_cast<bool>(sunFrag);
    if (vkCreateDescriptorSetLayout(dev, &layoutDesc.lci, nullptr, &set0) == VK_SUCCESS && ground.init(dev)) {
        bool ok = true;
        if (sun) {
            std::vector<VkDescriptorSetLayoutBinding> sunBindings;
            mc2vk::rt::fillSetLayoutBindings(mc2vk::rt::kSunShadowBindings, VK_SHADER_STAGE_FRAGMENT_BIT, sunBindings);
            VkDescriptorSetLayoutCreateInfo sci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            sci.bindingCount = static_cast<uint32_t>(sunBindings.size()); sci.pBindings = sunBindings.data();
            ok = vkCreateDescriptorSetLayout(dev, &sci, nullptr, &set2) == VK_SUCCESS;
        }
        if (ok) {
            VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PropPacketPush)};
            const VkDescriptorSetLayout layouts[]{set0, ground.layout(), set2};
            VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            plci.setLayoutCount = sun ? 3 : 2; plci.pSetLayouts = layouts;
            plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
            if (vkCreatePipelineLayout(dev, &plci, nullptr, &pl) != VK_SUCCESS) pl = VK_NULL_HANDLE;
        }
    }
    if (pl) {
        PropPipelineRecipe r;
        r.vert = vert.get(); r.frag = frag.get(); r.layout = pl;
        r.haveId = RenderWorld::IsObjectIdBufferEnabled();
        r.fmts[0] = env.sceneColor; r.fmts[1] = env.sceneNormal; r.fmts[2] = r.haveId ? mc2SharedSceneFormatFor(MC2_SHARED_SCENE_OBJECT_ID) : VK_FORMAT_UNDEFINED;
        r.depthFmt = env.sceneDepth;
        r.texSlots = texSlots;
        r.debugView = RenderCore::sceneDebugShaderActive();
        // init_island's order: opaque depth, opaque depth double, opaque, opaque double, depth, depth double, core, core double, fringe, fringe double; a sun variant after each
        // colour pipeline that has one (all but the depth pre-pass).
        struct V { PropVariant v; const char* name; const char* sunName; };
        static constexpr V kVariants[] = {
            {PropVariant::OpaqueDepth, "opaque_depth", nullptr}, {PropVariant::OpaqueDepthDbl, "opaque_depth_dbl", nullptr},
            {PropVariant::Opaque, "opaque", "opaque_sun"}, {PropVariant::OpaqueDbl, "opaque_dbl", "opaque_dbl_sun"},
            {PropVariant::Depth, "depth", nullptr}, {PropVariant::DepthDbl, "depth_dbl", nullptr},
            {PropVariant::Core, "core", "core_sun"}, {PropVariant::CoreDbl, "core_dbl", "core_dbl_sun"},
            {PropVariant::Fringe, "fringe", "fringe_sun"}, {PropVariant::FringeDbl, "fringe_dbl", "fringe_dbl_sun"}};
        for (const V& v : kVariants) {
            PropPipelineBuild build;
            prop_fill_pipeline(build, r, v.v);
            out.push_back({"props", v.name, warm::captureGraphics(build.gp, shaders)});
            if (sun && v.sunName) {
                build.stages[1].module = sunFrag.get();
                out.push_back({"props", v.sunName, warm::captureGraphics(build.gp, shaders)});
            }
        }
        // The reflection island's planar set (exists only on a wet map with live reflections), described with the same prop_fill_planar_pipeline.
        PropPipelineRecipe pr = r;
        pr.fmts[0] = VK_FORMAT_R16G16B16A16_SFLOAT; pr.fmts[1] = pr.fmts[2] = VK_FORMAT_UNDEFINED; pr.depthFmt = VK_FORMAT_D32_SFLOAT;
        struct P { PlanarKind k; bool dbl; const char* name; };
        static constexpr P kPlanar[] = {
            {PlanarKind::Fringe, false, "planar_fringe"}, {PlanarKind::Fringe, true, "planar_fringe_dbl"},
            {PlanarKind::Core, false, "planar_core"}, {PlanarKind::Core, true, "planar_core_dbl"},
            {PlanarKind::Opaque, false, "planar_opaque"}, {PlanarKind::Opaque, true, "planar_opaque_dbl"}};
        for (const P& p : kPlanar) {
            PropPipelineBuild build;
            prop_fill_planar_pipeline(build, pr, p.k, p.dbl);
            out.push_back({"props", p.name, warm::captureGraphics(build.gp, shaders)});
        }
    }
    // The compaction compute: set 0 only, one 4-byte compute push; same layout and create info as init_island.
    if (set0) {
        const auto cull = load("color_prop_cull.comp.spv");
        const VkPushConstantRange cpcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
        VkPipelineLayoutCreateInfo cli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        cli.setLayoutCount = 1; cli.pSetLayouts = &set0; cli.pushConstantRangeCount = 1; cli.pPushConstantRanges = &cpcr;
        VkPipelineLayout cl = VK_NULL_HANDLE;
        if (cull && vkCreatePipelineLayout(dev, &cli, nullptr, &cl) == VK_SUCCESS) {
            VkComputePipelineCreateInfo cpi;
            prop_fill_cull_pipeline(cpi, cull.get(), cl);
            out.push_back({"props", "cull", warm::captureCompute(cpi, shaders)});
        }
        if (cl) vkDestroyPipelineLayout(dev, cl, nullptr);
    }
    if (pl) vkDestroyPipelineLayout(dev, pl, nullptr);
    if (set2) vkDestroyDescriptorSetLayout(dev, set2, nullptr);
    if (set0) vkDestroyDescriptorSetLayout(dev, set0, nullptr);
}
