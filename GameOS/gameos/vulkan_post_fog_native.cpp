// VK-POST-FOG-NATIVE-1 (rung 8.1, VK full-ownership ladder — .claude/VK-RUNG8-LADDER-1.md).
//
// The FIRST rung-8 postprocess pass rendered natively by VK on the SHARED ENGINE
// VulkanContext, reading the shared scene GBuffer and writing the shared scene color
// IN PLACE — ZERO copies, ZERO CPU readbacks, ZERO private devices:
//
//   * samples the SHARED scene depth (vulkan_shared_scene_depth.cpp — the SAME
//     VkImage GL's sceneDepthTex_ is a view of) directly — kills the fog subgraph's
//     per-frame glGetTexImage(GL_DEPTH_COMPONENT) CPU readback + staging upload;
//   * blends edge fog + oob fog straight into the SHARED scene color0
//     (vulkan_shared_scene_color.cpp — the SAME VkImage GL's sceneColorTex_ views) —
//     kills the subgraph's 2x per-frame glCopyImageSubData color round-trips;
//   * borrows the shared engine VulkanContext (water/terrain/prop/mech island
//     pattern) — the old subgraph's PRIVATE VkInstance/VkDevice is bypassed entirely.
//
// SHADERS REUSED VERBATIM: shaders/vulkan/edge_fog.{vert,frag} + fog_oob.{vert,frag}
// (the parity-proven subgraph/island SPIR-V; port markers already registered in
// tools/glsl_port_diff.py). Same descriptor interface: set0 binding0 = depth
// combined-sampler, binding1 = std140 params UBO. UBO PODs are byte-identical to
// the subgraph's (cross-checked offline by tools/check_ubo_layout.py labels
// postfog_edge / postfog_oob).
//
// GATE: umbrella-armed (mc2vkgate::umbrellaOn(), see the block above
// vkPostFogNativeEnabled): the shared GBuffer substrate must be live. Edge and
// out-of-bounds fog are independently selected; only edge fog needs a map extent.
//
// SYNC: per frame BeginFrame on BOTH shared resources. Guarded by the full upstream
// native ownership chain, color/depth are treated as already Vulkan-owned: there is no
// GL<->VK handoff, fog renders in place and leaves both resources Vulkan-owned for later
// post/composite work.
//
// Built with the Vulkan renderer.

#include "gos_postprocess.h"
#include "mission_environment_gpu.h"
#include "visual_tuning_profile.h"
#include "vk_render_pass_timer.h"
#include "vk_gpu_profile.h"   // VK-GPU-ZONES: MC2_VK_GPU_SCOPE
#include <tracy/Tracy.hpp>
#include "Gates/gate.h"
#include "Gates/render_options.h"
#include "Gates/gate_cold.h"   // str<>()



#include <volk.h>

#include <vk_mem_alloc.h>

#include "vk_image_resource.h"
#include "vk_island_util.h"
#include "vulkan_context.h"
#include "../../RenderCore/postprocess_subpass_order.h"
// Expose the VkImageResource getters (island-side halves).
#define MC2_VULKAN_SHARED_SCENE_COLOR_IMPL_ISLAND
#include "vulkan_shared_scene_color.h"
#define MC2_VULKAN_SHARED_SCENE_DEPTH_IMPL_ISLAND
#include "vulkan_shared_scene_depth.h"
#include "vk_shared_gbuffer_gate.h"
#include "vk_vegetation_ground.h"
#include "vk_rt_descriptors.h"
#include "vk_pipeline_registry.h"
#include "vk_rt_scene.h"
#include "gos_terrain_lighting.h"
#include "terrain_field_store.h"
#include "vulkan_post_chain.h"

// Fixed-timestep clock so the animated OOB FBM time matches the GL path under smoke.
#include "gos_smoke.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <chrono>
#include <optional>
#include <string>
#include <vector>
#include "../../mclib/battle_bench_wait.h"
#include "vk_island_fail_policy.h"
#include "../../RenderCore/EngineView.h"

extern void gos_GetTerrainLightDir(float* x, float* y, float* z);
float mc2NightLightFactor();   // mclib/camera.cpp: 0 day/evening .. 1 full night

namespace {

void vlog(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vk_island_util::vlogv512("[VK_POST_FOG_NATIVE] ", fmt, ap);
    va_end(ap);
}

// Health snapshot — read by debug_state_dump.cpp via the extern "C" getter below
// (used_vulkan receipt for every VK capture, per the arc's evidence protocol).
struct PostFogNativeHealth {
    int  runtimeGate   = 1;   // the native fog pair is always on
    int  substrateLive = 0;   // shared color0 + depth resources present at init
    int  directChain   = 1;   // direct-chain engaged
    unsigned long attempted  = 0;  // frames the native path was entered
    unsigned long usedVulkan = 0;  // frames BOTH fogs actually rendered via VK
    unsigned long glSkipped  = 0;  // GL fog sites skipped (2 per used frame)
    char fallbackReason[64]  = {0};
    double renderUs = 0.0;         // record+submit+sem/fence wait, last frame
    // VK-QWI-TO-FENCE-1: water-style us_fence_wait telemetry around the per-frame
    // CPU-blocking queue wait (QWI before the conversion, the per-submit fence after).
    double waitUsLast = 0.0;
    double waitUsAccum = 0.0;
    unsigned long waitSamples = 0;
};
PostFogNativeHealth g_pf;

void setFallback(const char* reason) {
    std::strncpy(g_pf.fallbackReason, reason ? reason : "",
                 sizeof(g_pf.fallbackReason) - 1);
    g_pf.fallbackReason[sizeof(g_pf.fallbackReason) - 1] = '\0';
}

std::string spv_dir() { return vk_island_util::spvDir(); }

VkShaderModule load_spv(VkDevice device, std::string_view path) {
    return vk_island_util::loadSpv(device, path, vlog);
}

// std140 PODs for the same edge/oob fog shaders as the retired subgraph path;`r`n// offsets are offline-checked by check_ubo_layout.py postfog_edge/postfog_oob.


struct FogOobParams {
    float invViewProj[16];     // off 0
    float u_fogColor[3];       // off 64
    float u_fogOpacity;        // off 76
    float u_time;              // off 80
    int   u_horizonClampEnabled;   // off 84 (VK-PARITY-F3: FOG-HORIZON-CLAMP-1)
    float u_horizonFadeStartSin;   // off 88
    float u_horizonFadeEndSin;     // off 92
};
static_assert(sizeof(FogOobParams) == 96, "FogOobParams std140 offsets drifted");

// Matches atmosphere.slang. Each frame slot owns its LUTs until its ticket completes.
struct AtmosphereParams {
    float sun[4], sunlight[4], ambient[4], cloud[4];
    float threshold[2];
    int32_t quality, stage;
    float fade;   // 1 by day .. 0 at night: weight of the aerial perspective composite
};
static_assert(sizeof(AtmosphereParams) == 84);
constexpr VkDeviceSize kAtmosphereLutBytes = (96 * 24 + 24 * 12 + 128 * 72 + 32 * 18 * 16) * 16;

// std140 POD of shaders/vulkan/valley_fog.frag ValleyFogParams; offsets are offline-checked by check_ubo_layout.py postfog_valley.
struct ValleyFogParams {
    float invViewProj[16];    // off 0
    float eye[4];             // off 64  xyz camera, w highest fog floor on the map
    float layer[4];           // off 80  thickness wu, sigma per wu, coverage threshold, noise scale wu
    float shape[4];           // off 96  top relief wu, soft top wu, time s, quality
    float fogColor[4];        // off 112 rgb
    float sunTint[4];         // off 128 rgb sun multiplier, w static-shadow strength
};
static_assert(sizeof(ValleyFogParams) == 144, "ValleyFogParams std140 offsets drifted");
constexpr float kValleyNoiseScale = 900.0f;   // bank size (wu)
constexpr float kValleyRelief = 90.0f;        // rolling of the lit top (wu)
constexpr float kValleySoftTop = 60.0f;       // density ramp under the top (wu)

// std140 POD of shaders/vulkan/include/fog_froxel.slang FroxelParams.
constexpr uint32_t kMaxShaftLights = 32;
// Per listed shaft light, computed once per frame instead of once per pixel (volumetric_fog.frag lampInScatter reads it).
struct ShaftCone {
    float aimEdge[4];   // xyz aim (quantised octahedral aim plus residual), w cos of the cone half angle
    float lens[4];      // x core angle, y lens back distance (virtual apex behind the lamp), zw unused
    float rect[4];      // NDC bounds (minx, miny, maxx, maxy) of the lit cone; a pixel outside it takes no sample from this lamp
};
static_assert(sizeof(ShaftCone) == 48, "ShaftCone std140 stride drifted");
struct FroxelParams {
    float invViewProj[16];
    int32_t grid[4];
    float medium[4];
    int32_t shaft[4];                      // x = light count, y = tile mask row stride, z = exact height image ready
    uint32_t shaftLights[kMaxShaftLights];  // uvec4[8]
    ShaftCone cone[kMaxShaftLights];       // per listed light, same order as shaftLights
};
static_assert(sizeof(FroxelParams) == 240 + 48 * kMaxShaftLights, "FroxelParams std140 offsets drifted");
constexpr VkExtent3D kFroxelExtent{96, 54, 25};
constexpr int kShaftTilePx = 16;
inline uint32_t shaftTilesX(int w) { return static_cast<uint32_t>((w + kShaftTilePx - 1) / kShaftTilePx); }
inline uint32_t shaftTileCount(int w, int h) { return shaftTilesX(w) * static_cast<uint32_t>((h + kShaftTilePx - 1) / kShaftTilePx); }

// Bit k of a tile's word is set when lamp slot k's NDC rect (minx, miny, maxx, maxy) can contain a pixel of the tile.
// Conservative: the tile is widened by 2 px and a NaN bound counts as overlapping, so every pixel the shader's own
// rect test passes lies in a tile whose bit is set (the shader keeps that test; the mask only skips lamps it would reject).
void buildShaftTileMasks(std::span<const ShaftCone> cones, int w, int h, std::span<uint32_t> out) {
    const uint32_t tx = shaftTilesX(w), ty = static_cast<uint32_t>((h + kShaftTilePx - 1) / kShaftTilePx);
    // Stack cache covers widths through 65536 pixels without allocating per frame.
    // Larger widths remain valid: their uncached columns are evaluated per row.
    uint32_t columns[4096];
    const uint32_t cached = std::min(tx, static_cast<uint32_t>(std::size(columns)));
    const auto columnMask = [&](uint32_t x) {
        const float x0 = (static_cast<float>(x * kShaftTilePx) - 2.0f) / static_cast<float>(w) * 2.0f - 1.0f;
        const float x1 = (static_cast<float>((x + 1) * kShaftTilePx) + 2.0f) / static_cast<float>(w) * 2.0f - 1.0f;
        uint32_t bits = 0;
        for (size_t k = 0; k < cones.size(); ++k) {
            const float* r = cones[k].rect;
            if (!(r[2] < x0 || r[0] > x1)) bits |= 1u << k;
        }
        return bits;
    };
    for (uint32_t x = 0; x < cached; ++x) columns[x] = columnMask(x);
    size_t word = 0;
    for (uint32_t y = 0; y < ty; ++y) {
        const float y0 = (static_cast<float>(y * kShaftTilePx) - 2.0f) / static_cast<float>(h) * 2.0f - 1.0f;
        const float y1 = (static_cast<float>((y + 1) * kShaftTilePx) + 2.0f) / static_cast<float>(h) * 2.0f - 1.0f;
        uint32_t row = 0;
        for (size_t k = 0; k < cones.size(); ++k) {
            const float* r = cones[k].rect;
            if (!(r[3] < y0 || r[1] > y1)) row |= 1u << k;
        }
        uint32_t x = 0;
        for (; x < cached; ++x) out[word++] = columns[x] & row;
        for (; x < tx; ++x) out[word++] = columnMask(x) & row;
    }
}

// The coned pool lights whose reach meets the view, nearest first: the composite integrates each one along every
// pixel's ray, so the list is culled here to the four side planes of the frustum (column-major viewProj, world MC2
// frame) and capped. Omni lights have no beam and are left to the receivers.
// lpa_acos01 (light_pool_attenuation.hglsl), same polynomial.
float acos01(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return std::sqrt(1.0f - x) * (1.5707288f + x * (-0.2121144f + x * (0.0742610f - 0.0187293f * x)));
}

// The per-lamp constants of lampInScatter (the cone, its lens-fill apex) and the NDC rectangle that bounds the lit
// region: the cone from its virtual apex out to the lamp's reach, projected. A lamp or point behind the camera plane
// falls back to the whole screen.
void buildShaftCone(const gos_terrain_lighting::GpuTerrainLight& L, const float viewProj[16], ShaftCone& out) {
    const uint32_t packed = L.lightType;
    const float reach = L.farDistance;
    // lpa_spotAimFine
    const uint32_t n = static_cast<uint32_t>(L._pad1 * 4194304.0f + 0.5f);
    const float rx = static_cast<float>(n >> 10) * (1.0f / 1023.0f) - 0.5f;
    const float ry = static_cast<float>(n & 1023u) * (1.0f / 1023.0f) - 0.5f;
    const float qx = (static_cast<float>((packed >> 8) & 255u) + rx) * (2.0f / 255.0f) - 1.0f;
    const float qy = (static_cast<float>((packed >> 16) & 255u) + ry) * (2.0f / 255.0f) - 1.0f;
    float v[3] = {qx, qy, 1.0f - std::fabs(qx) - std::fabs(qy)};
    if (v[2] < 0.0f) {
        const float ox = (1.0f - std::fabs(v[1])) * (v[0] >= 0.0f ? 1.0f : -1.0f);
        const float oy = (1.0f - std::fabs(v[0])) * (v[1] >= 0.0f ? 1.0f : -1.0f);
        v[0] = ox; v[1] = oy;
    }
    const float vl = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    const float aim[3] = {v[0] / vl, v[1] / vl, v[2] / vl};
    const float packedCos = static_cast<float>(packed >> 24) / 255.0f;
    const bool mechLamp = (packed & 8u) != 0u;
    float coreAngle = 0.0f, edge, lensBack = 0.0f;
    if (mechLamp) {
        edge = 1.0f + (packedCos - 1.0f) * 0.42f;
    } else {
        const float deg = 0.017453292519943295f;
        const float outer = acos01(packedCos);
        coreAngle = std::clamp((outer - 12.0f * deg) * 0.5f, 4.0f * deg, 24.0f * deg) * 1.3f;   // kBeamWiden
        const float k = std::max(std::tan(coreAngle) - 5.6f / reach, 0.02f);                      // kLensRadius
        lensBack = 5.6f / k;
        coreAngle = std::atan(k);
        edge = std::cos(coreAngle * 2.0f);
    }
    for (int i = 0; i < 3; ++i) out.aimEdge[i] = aim[i];
    out.aimEdge[3] = edge;
    out.lens[0] = coreAngle; out.lens[1] = lensBack; out.lens[2] = 0.0f; out.lens[3] = 0.0f;
    out.rect[0] = -1.0f; out.rect[1] = -1.0f; out.rect[2] = 1.0f; out.rect[3] = 1.0f;
    if (edge < 0.17f || reach <= 0.0f) return;   // half angle past 80 degrees: no useful bound
    const float half = std::acos(std::min(edge, 1.0f));
    const float aMax = lensBack + reach;          // every lit point is within reach of the lamp
    const float radius = aMax * std::tan(half);
    // Basis perpendicular to the aim.
    float up[3] = {0.0f, 0.0f, 1.0f};
    if (std::fabs(aim[2]) >= 0.9f) { up[0] = 1.0f; up[1] = 0.0f; up[2] = 0.0f; }
    float t1[3] = {aim[1] * up[2] - aim[2] * up[1], aim[2] * up[0] - aim[0] * up[2], aim[0] * up[1] - aim[1] * up[0]};
    const float t1l = std::sqrt(t1[0] * t1[0] + t1[1] * t1[1] + t1[2] * t1[2]);
    for (float& c : t1) c /= t1l;
    const float t2[3] = {aim[1] * t1[2] - aim[2] * t1[1], aim[2] * t1[0] - aim[0] * t1[2], aim[0] * t1[1] - aim[1] * t1[0]};
    const float apex[3] = {L.position[0] - aim[0] * lensBack, L.position[1] - aim[1] * lensBack, L.position[2] - aim[2] * lensBack};
    float pts[5][3];
    for (int i = 0; i < 3; ++i) pts[0][i] = apex[i];
    for (int c = 0; c < 4; ++c) {
        const float s1 = (c & 1) ? radius : -radius, s2 = (c & 2) ? radius : -radius;
        for (int i = 0; i < 3; ++i) pts[1 + c][i] = apex[i] + aim[i] * aMax + t1[i] * s1 + t2[i] * s2;
    }
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (const auto& p : pts) {
        float clip[4];
        for (int r = 0; r < 4; ++r)
            clip[r] = viewProj[0 * 4 + r] * p[0] + viewProj[1 * 4 + r] * p[1] + viewProj[2 * 4 + r] * p[2] + viewProj[3 * 4 + r];
        if (clip[3] < 1e-3f) return;   // crosses the camera plane: whole screen
        for (int a = 0; a < 2; ++a) {
            const float nd = clip[a] / clip[3];
            lo[a] = std::min(lo[a], nd); hi[a] = std::max(hi[a], nd);
        }
    }
    const float pad = 0.02f;
    out.rect[0] = lo[0] - pad; out.rect[1] = lo[1] - pad; out.rect[2] = hi[0] + pad; out.rect[3] = hi[1] + pad;
}

uint32_t pickShaftLights(const float viewProj[16], const float eye[3], uint32_t out[kMaxShaftLights]) {
    uint32_t count = 0;
    const auto* pool = gos_terrain_lighting::GetLightPoolCpu(&count);
    if (!pool) return 0;
    float planes[4][4];
    for (int p = 0; p < 4; ++p) {
        const int row = p / 2;
        const float sign = (p % 2) ? -1.0f : 1.0f;
        float len = 0.0f;
        for (int c = 0; c < 4; ++c) {
            planes[p][c] = viewProj[c * 4 + 3] + sign * viewProj[c * 4 + row];
            if (c < 3) len += planes[p][c] * planes[p][c];
        }
        len = std::sqrt(std::max(len, 1e-12f));
        for (float& v : planes[p]) v /= len;
    }
    struct Cand { float d; uint32_t index; };
    static std::vector<Cand> cands;   // render thread only; kept to avoid a per-frame allocation
    cands.clear();
    for (uint32_t i = 0; i < count; ++i) {
        const auto& L = pool[i];
        if ((L.lightType & 0xFu) == 0u || (L.lightType >> 24) == 0u || L.intensity <= 0.0f || L.farDistance <= 0.0f) continue;
        bool inside = true;
        for (const auto& pl : planes)
            if (pl[0] * L.position[0] + pl[1] * L.position[1] + pl[2] * L.position[2] + pl[3] < -L.farDistance) { inside = false; break; }
        if (!inside) continue;
        const float dx = L.position[0] - eye[0], dy = L.position[1] - eye[1], dz = L.position[2] - eye[2];
        cands.push_back({std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - L.farDistance, 0.0f), i});
    }
    const size_t keep = std::min<size_t>(cands.size(), kMaxShaftLights);
    std::partial_sort(cands.begin(), cands.begin() + keep, cands.end(),
                      [](const Cand& a, const Cand& b) { return a.d < b.d; });
    for (size_t k = 0; k < keep; ++k) out[k] = cands[k].index;
    return static_cast<uint32_t>(keep);
}

} // namespace

// Persistent state. Lazy init at the fog site; torn down by destroyFBOs (resize)
// and destroy() via destroyVkPostFogNative().
struct gosPostProcess::VkPostFogNative {
    bool disabled = false;   // init failed (Degrade, vk_island_fail_policy.h) -> no native fog for this process
    bool inited   = false;
    int  width = 0, height = 0;

    // BORROWED engine context handles (never destroyed here).
    VkPhysicalDevice phys   = VK_NULL_HANDLE;
    VkDevice         device = VK_NULL_HANDLE;
    uint32_t         gfxFamily = UINT32_MAX;
    VkQueue          queue  = VK_NULL_HANDLE;
    VmaAllocator     allocator = VK_NULL_HANDLE;

    // BORROWED shared GBuffer resources/views (owned by vulkan_shared_scene_*.cpp).
    VkImageResource* sColorRes = nullptr;
    VkImageResource* sDepthRes = nullptr;
    // VK-RUNG8-ITEM5: shared scene is VK-only (no GL view); direct-chain only.

    // Match the engine frame ring so fog does not serialize next-frame setup.
    struct Frame {
        VkDescriptorSet edgeSet = VK_NULL_HANDLE, oobSet = VK_NULL_HANDLE, valleySet = VK_NULL_HANDLE;
        mc2vk::rt::RayQuerySet sunSet;
        VkCommandBuffer cbuf = VK_NULL_HANDLE;
        mc2vk::OwnedCommandPool cpool;   // per-frame-slot pool: vkResetCommandPool instead of per-cb reset
        mc2vk::OwnedBuffer edgeUbo, oobUbo, valleyUbo;
        VkDescriptorSet froxelSet = VK_NULL_HANDLE;
        mc2vk::DescWriteStamp fogHeightStamp;
        mc2vk::OwnedBuffer froxelUbo;
        mc2vk::OwnedBuffer shaftTileMasks;   // one uint per 16x16 tile: the lamp slots whose rect reaches it
        uint32_t* shaftTileMapped = nullptr;
        mc2vk::OwnedImage froxels;
        mc2vk::OwnedImageView froxelView;
        mc2vk::OwnedBuffer atmosphereLuts;
        float lutDensity = -1.0f;
        uint64_t ticket = 0;
    } frames[mc2vk::kMaxFramesInFlight];

    // OWNED objects, declared in creation order: the destructor releases them in reverse (the owner idles the GPU first, see destroy_state).
    mc2vk::OwnedImageView  depthSampleView; // depth-aspect view over sDepthRes->image
    mc2vk::OwnedSampler    depthSampler;    // NEAREST/CLAMP (matches GL fog sampling)
    mc2vk::OwnedRenderPass rpass;
    mc2vk::OwnedFramebuffer fb;
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    mc2vk::OwnedShaderModule edgeVert, edgeFrag;
    mc2vk::OwnedShaderModule oobVert, oobFrag;
    mc2vk::OwnedPipelineLayout playout;
    mc2vk::OwnedPipeline   edgePipe;
    mc2vk::OwnedPipeline   oobPipe;
    mc2vk::OwnedShaderModule valleyFrag, valleySunFrag;
    mc2vk::OwnedPipeline   valleyPipe, valleySunPipe;
    mc2vk::OwnedSampler froxelSampler;
    mc2vk::OwnedPipeline froxelCompute, froxelComposite;
    mc2vk::OwnedPipeline atmosphereCompute, atmosphereComposite;
    bool atmosphereReady = false;   // both atmosphere pipelines built; false drops only the atmosphere
    uint64_t injectFrame = ~0ull;   // the frame whose chain already holds this frame's froxel inject
    mc2veg::GroundLighting groundLighting;   // set 1 of the valley fog: the terrain's frame UBO and live environment
    // VALLEY-FOG (ground-fog-4): the loaded mission's fog floor (TerrainFieldStore::fogFloor), re-uploaded when the height
    // field's version changes.
    mc2vk::OwnedBuffer fogFloorBuf;
    size_t   fogFloorCapacity = 0;   // floats
    uint64_t fogFloorVersion = 0;
};

namespace {

bool make_buffer(gosPostProcess::VkPostFogNative* s, VkDeviceSize size,
                 VkBufferUsageFlags usage, mc2vk::OwnedBuffer& out,
                 std::string_view name, int i0 = -1, int i1 = -1) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size; bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;   // per-frame GPU-read feed: ReBAR device-local where available
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    if (!out.create(s->allocator, s->device, bci, aci, name, i0, i1)) {
        vlog("vmaCreateBuffer failed."); return false;
    }
    return true;
}

// Releases the owned objects (the state's destructor does it, once the GPU is idle) and resets the state; the borrowed handles are not touched.
void destroy_state(gosPostProcess::VkPostFogNative* s) {
    if (!s) return;
    if (s->device != VK_NULL_HANDLE) mc2vk::getOrCreateEngineVulkanContext().waitIdle("fog_destroy");
    const bool disabled = s->disabled;
    *s = gosPostProcess::VkPostFogNative{};
    s->disabled = disabled;
}

// ---- the fog island's pipeline create info in one place (PERF-32 slices 16 + 17): build_state builds the runtime objects from these and
// mc2vk::pipereg::enumerateFog / enumerateAtmosphere describe the same bytes before any scene exists. The viewport and scissor are dynamic state
// (set after beginPass), so no key depends on the resolution. ----
VkResult fog_make_set_layout(VkDevice device, VkDescriptorSetLayout* out) {
    VkDescriptorSetLayoutBinding binds[8]{};
    binds[0].binding = 0; binds[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binds[0].descriptorCount = 1; binds[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    binds[1].binding = 1; binds[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    binds[1].descriptorCount = 1; binds[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    binds[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    binds[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    binds[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    binds[5] = {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    binds[6] = {25, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // the valley fog's RT sun cache copy
    binds[7] = {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = static_cast<uint32_t>(std::size(binds)); lci.pBindings = binds;
    return vkCreateDescriptorSetLayout(device, &lci, nullptr, out);
}
// Render pass: 1 attachment = SHARED scene color0. LOAD (fog blends OVER the scene), STORE; layout-STABLE COLOR_ATTACHMENT both ends (GL hands it over /
// re-acquires it in GL_LAYOUT_COLOR_ATTACHMENT_EXT: subgraph-interop pattern). Incoming + outgoing external deps (water/subgraph-interop WAW/RAW pattern:
// sync-val can't see the GL semaphore serialization across parity slots).
VkResult fog_make_pass(VkDevice device, VkFormat colorFormat, VkRenderPass* out) {
    VkAttachmentDescription att{};
    att.format = colorFormat;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.finalLayout   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1; sub.pColorAttachments = &ref;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; deps[0].dstSubpass = 0;
    deps[0].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[0].dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0; deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask  = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    deps[1].dstAccessMask = 0;
    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1; rpci.pAttachments = &att;
    rpci.subpassCount = 1; rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2; rpci.pDependencies = deps;
    return vkCreateRenderPass(device, &rpci, nullptr, out);
}
// Set 0 = the fog set, set 1 = the terrain lighting inputs shared by valley fog and froxel injection, set 2 (RT sun, only with ray query) the valley fog draw only.
VkResult fog_make_layout(VkDevice device, VkDescriptorSetLayout fogSet, VkDescriptorSetLayout groundSet, VkDescriptorSetLayout sunSet, VkPipelineLayout* out) {
    VkDescriptorSetLayout setLayouts[3] = {fogSet, groundSet, sunSet};
    const VkPushConstantRange atmosphereRange{VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(AtmosphereParams)};
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = sunSet ? 3u : 2u; plci.pSetLayouts = setLayouts;
    plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &atmosphereRange;
    return vkCreatePipelineLayout(device, &plci, nullptr, out);
}
// Fullscreen-triangle fog pipelines: fixed-function state IDENTICAL to the subgraph's (no vertex input, cull none, AlphaBlend SRC_ALPHA/ONE_MINUS_SRC_ALPHA,
// no depth attachment); `srcColorFactor` is ONE for the froxel and atmosphere composites.
struct FogPipelineBuild {
    FogPipelineBuild() { std::memset(static_cast<void*>(this), 0, sizeof *this); }
    FogPipelineBuild(const FogPipelineBuild&) = delete;
    FogPipelineBuild& operator=(const FogPipelineBuild&) = delete;
    VkPipelineVertexInputStateCreateInfo vin;
    VkPipelineInputAssemblyStateCreateInfo ia;
    VkPipelineViewportStateCreateInfo vps;
    VkPipelineRasterizationStateCreateInfo rs;
    VkPipelineMultisampleStateCreateInfo ms;
    VkDynamicState dyn[2];
    VkPipelineDynamicStateCreateInfo dsci;
    VkPipelineColorBlendAttachmentState cba;
    VkPipelineColorBlendStateCreateInfo cb;
    VkPipelineShaderStageCreateInfo stages[2];
    VkGraphicsPipelineCreateInfo gp;
};
void fog_fill_pipeline(FogPipelineBuild& b, VkShaderModule vmod, VkShaderModule fmod, VkPipelineLayout layout, VkRenderPass pass, VkBlendFactor srcColorFactor) {
    b.vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    b.ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    b.ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    b.vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    b.vps.viewportCount = 1; b.vps.scissorCount = 1;
    b.rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    b.rs.polygonMode = VK_POLYGON_MODE_FILL;
    b.rs.cullMode = VK_CULL_MODE_NONE;
    b.rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    b.rs.lineWidth = 1.0f;
    b.ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    b.ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    b.dyn[0] = VK_DYNAMIC_STATE_VIEWPORT; b.dyn[1] = VK_DYNAMIC_STATE_SCISSOR;
    b.dsci.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO; b.dsci.dynamicStateCount = 2; b.dsci.pDynamicStates = b.dyn;
    b.cba.blendEnable = VK_TRUE;
    b.cba.srcColorBlendFactor = srcColorFactor;
    b.cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    b.cba.colorBlendOp = VK_BLEND_OP_ADD;
    b.cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    b.cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    b.cba.alphaBlendOp = VK_BLEND_OP_ADD;
    b.cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    b.cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    b.cb.attachmentCount = 1; b.cb.pAttachments = &b.cba;
    b.stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    b.stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; b.stages[0].module = vmod; b.stages[0].pName = "main";
    b.stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    b.stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; b.stages[1].module = fmod; b.stages[1].pName = "main";
    b.gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    b.gp.stageCount = 2; b.gp.pStages = b.stages;
    b.gp.pVertexInputState = &b.vin; b.gp.pInputAssemblyState = &b.ia; b.gp.pViewportState = &b.vps;
    b.gp.pRasterizationState = &b.rs; b.gp.pMultisampleState = &b.ms; b.gp.pColorBlendState = &b.cb; b.gp.pDynamicState = &b.dsci;
    b.gp.layout = layout; b.gp.renderPass = pass; b.gp.subpass = 0;
}
void fog_fill_compute(VkComputePipelineCreateInfo& ci, VkShaderModule module, VkPipelineLayout layout) {
    ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout = layout;
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
}

// Set once build_state is past its readiness checks (device, shared GBuffer at this size): a failure before that waits, not degrades.
static bool s_fogReachedBuild = false;
// The frame whose init attempt failed, so the frame's second call (inject, then full) does not attempt and count it again.
static uint64_t s_fogInitFailedFrame = ~0ull;

bool build_state(gosPostProcess::VkPostFogNative* s, int w, int h) {
    s->width = w; s->height = h;
    s_fogReachedBuild = false;

    // Shared engine device, on-demand (SSAO/water model; fail-soft -> GL fog).
    if (!mc2vk::ensureEngineVulkanContext()) {
        setFallback("engine_vk_context_birth_failed"); return false;
    }
    mc2vk::VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (!ctx.valid()) { setFallback("engine_vk_context_not_valid"); return false; }
    s->phys = ctx.physicalDevice();
    s->device = ctx.device();
    s->queue = ctx.graphicsQueue();
    s->gfxFamily = ctx.graphicsFamily();
    s->allocator = ctx.allocator();
    if (s->device == VK_NULL_HANDLE || s->allocator == VK_NULL_HANDLE) {
        setFallback("engine_vk_device_or_allocator_null"); return false;
    }

    // Borrow the shared GBuffer (same accessors the tier1 islands use).
    s->sColorRes  = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
    s->sDepthRes  = mc2SharedSceneDepthGetResource();
    // VK-RUNG8 item-4/item-5: direct-chain-native only. Only the VK-only shared
    // VkImageResources are required; there is no GL interop view.
    if (!s->sColorRes || !s->sDepthRes) {
        setFallback("shared_gbuffer_not_ready"); return false;
    }
    if (static_cast<int>(s->sColorRes->w) != w || static_cast<int>(s->sColorRes->h) != h ||
        static_cast<int>(s->sDepthRes->w) != w || static_cast<int>(s->sDepthRes->h) != h) {
        setFallback("shared_gbuffer_size_mismatch"); return false;
    }
    g_pf.substrateLive = 1;
    s_fogReachedBuild = true;

    VkResult r;

    // Depth-aspect sampling view over the SHARED depth image (sampling a depth
    // aspect returns depth in .r — identical values to the GL glGetTexImage float
    // conversion the subgraph uploaded, so the ported shader math is unchanged).
    {
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = s->sDepthRes->image.get();
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = s->sDepthRes->format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        if (!mc2vk::create(s->depthSampleView, s->device, [&](VkImageView* h) { r = vkCreateImageView(s->device, &vci, nullptr, h); return r; })) {
            vlog("depth sample view create failed (%d).", static_cast<int>(r)); return false;
        }
    }
    {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_NEAREST; sci.minFilter = VK_FILTER_NEAREST;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!mc2vk::create(s->depthSampler, s->device, [&](VkSampler* h) { r = vkCreateSampler(s->device, &sci, nullptr, h); return r; })) {
            vlog("vkCreateSampler failed (%d).", static_cast<int>(r)); return false;
        }
    }

    for (auto& frame : s->frames) {
        if (!make_buffer(s, sizeof(EdgeFogParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, frame.edgeUbo, "postfog.edgeUbo")) return false;
        if (!make_buffer(s, sizeof(FogOobParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, frame.oobUbo, "postfog.oobUbo")) return false;
        if (!make_buffer(s, sizeof(ValleyFogParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, frame.valleyUbo, "postfog.valleyUbo")) return false;
        if (!frame.atmosphereLuts.createDeviceLocal(s->allocator, s->device, kAtmosphereLutBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "postfog.atmosphereLuts")) return false;
    }

    // Render pass (fog_make_pass) and the framebuffer over the shared scene color0.
    {
        if (!mc2vk::create(s->rpass, s->device, [&](VkRenderPass* h) { r = fog_make_pass(s->device, s->sColorRes->format, h); return r; })) {
            vlog("vkCreateRenderPass failed (%d).", static_cast<int>(r)); return false;
        }

        VkFramebufferCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fci.renderPass = s->rpass.get();
        const VkImageView colorAttachment = s->sColorRes->view.get();
        fci.attachmentCount = 1; fci.pAttachments = &colorAttachment;
        fci.width = static_cast<uint32_t>(w); fci.height = static_cast<uint32_t>(h); fci.layers = 1;
        if (!mc2vk::create(s->fb, s->device, [&](VkFramebuffer* h) { r = vkCreateFramebuffer(s->device, &fci, nullptr, h); return r; })) {
            vlog("vkCreateFramebuffer failed (%d).", static_cast<int>(r)); return false;
        }
    }

    // Descriptor layout / pool / 3 sets (subgraph interface: 0=sampler, 1=UBO, frag). VALLEY-FOG (ground-fog-4) adds
    // 2 = the fog-floor SSBO and 3 = the terrain static-shadow mask copy.
    // The froxel set uses bindings 4/5 for the grid and binding 6 for the shaft height image.
    {
        if (!mc2vk::create(s->dsl, s->device, [&](VkDescriptorSetLayout* h) { r = fog_make_set_layout(s->device, h); return r; })) {
            vlog("vkCreateDescriptorSetLayout failed (%d).", static_cast<int>(r)); return false;
        }
        VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16 * mc2vk::kMaxFramesInFlight},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8 * mc2vk::kMaxFramesInFlight},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * mc2vk::kMaxFramesInFlight},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * mc2vk::kMaxFramesInFlight},
        };
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = 4 * mc2vk::kMaxFramesInFlight; pci.poolSizeCount = 4; pci.pPoolSizes = sizes;
        if (!mc2vk::create(s->pool, s->device, [&](VkDescriptorPool* h) { r = vkCreateDescriptorPool(s->device, &pci, nullptr, h); return r; })) {
            vlog("vkCreateDescriptorPool failed (%d).", static_cast<int>(r)); return false;
        }
    }
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!mc2vk::create(s->froxelSampler, s->device, [&](VkSampler* h) { return vkCreateSampler(s->device, &sampler, nullptr, h); })) return false;
    for (auto& frame : s->frames) {
        const auto dsl = s->dsl.get();
        VkDescriptorSetLayout layouts[] = {dsl, dsl, dsl, dsl};
        VkDescriptorSet setsOut[4]{};
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = s->pool.get(); dsai.descriptorSetCount = 4; dsai.pSetLayouts = layouts;
        r = MC2_VK_ALLOC_SETS(s->device, &dsai, setsOut);
        if (r != VK_SUCCESS) { vlog("vkAllocateDescriptorSets failed (%d).", static_cast<int>(r)); return false; }
        frame.edgeSet = setsOut[0]; frame.oobSet = setsOut[1]; frame.valleySet = setsOut[2];
        frame.froxelSet = setsOut[3];
        if (!make_buffer(s, sizeof(FroxelParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, frame.froxelUbo, "postfog.froxelUbo")) return false;
        if (!make_buffer(s, sizeof(uint32_t) * shaftTileCount(s->width, s->height), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, frame.shaftTileMasks, "postfog.shaftTileMasks")) return false;
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_3D;
        image.extent = kFroxelExtent;
        image.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (!frame.froxels.create(s->allocator, s->device, image, allocation, "postfog.froxels")) return false;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = frame.froxels.get();
        view.viewType = VK_IMAGE_VIEW_TYPE_3D;
        view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (!mc2vk::create(frame.froxelView, s->device, [&](VkImageView* h) { return vkCreateImageView(s->device, &view, nullptr, h); })) return false;

        VkDescriptorImageInfo imgInfo{};
        imgInfo.sampler = s->depthSampler.get();
        imgInfo.imageView = s->depthSampleView.get();
        imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkDescriptorBufferInfo edgeUboInfo{ frame.edgeUbo.get(), 0, VK_WHOLE_SIZE };
        VkDescriptorBufferInfo oobUboInfo { frame.oobUbo.get(), 0, VK_WHOLE_SIZE };
        VkDescriptorBufferInfo valleyUboInfo { frame.valleyUbo.get(), 0, VK_WHOLE_SIZE };
        VkDescriptorBufferInfo lutInfo{frame.atmosphereLuts.get(), 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet writes[13]{};
        const VkDescriptorBufferInfo tileInfo{frame.shaftTileMasks.get(), 0, VK_WHOLE_SIZE};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = frame.edgeSet; writes[0].dstBinding = 0; writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &imgInfo;
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = frame.edgeSet; writes[1].dstBinding = 1; writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[1].pBufferInfo = &edgeUboInfo;
        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = frame.oobSet; writes[2].dstBinding = 0; writes[2].descriptorCount = 1;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[2].pImageInfo = &imgInfo;
        writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[3].dstSet = frame.oobSet; writes[3].dstBinding = 1; writes[3].descriptorCount = 1;
        writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[3].pBufferInfo = &oobUboInfo;
        writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[4].dstSet = frame.valleySet; writes[4].dstBinding = 1; writes[4].descriptorCount = 1;
        writes[4].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[4].pBufferInfo = &valleyUboInfo;
        writes[5] = writes[0];
        writes[5].dstSet = frame.valleySet;
        writes[6] = writes[0];
        writes[6].dstSet = frame.froxelSet;
        const VkDescriptorBufferInfo froxelUboInfo{frame.froxelUbo.get(), 0, VK_WHOLE_SIZE};
        writes[7] = writes[1];
        writes[7].dstSet = frame.froxelSet;
        writes[7].pBufferInfo = &froxelUboInfo;
        const VkDescriptorImageInfo storage{VK_NULL_HANDLE, frame.froxelView.get(), VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo sampled{s->froxelSampler.get(), frame.froxelView.get(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[8] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.froxelSet, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &storage};
        writes[9] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.froxelSet, 5, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &sampled};
        writes[10] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.oobSet, 2, 0, 1,
                      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &lutInfo, nullptr};
        writes[11] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.froxelSet, 2, 0, 1,
                      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &tileInfo, nullptr};
        writes[12] = writes[0];   // valid fallback; sampled only when a matching height view is bound
        writes[12].dstSet = frame.froxelSet;
        writes[12].dstBinding = 6;
        vkUpdateDescriptorSets(s->device, static_cast<uint32_t>(std::size(writes)), writes, 0, nullptr);
    }

    // Pipelines over one fullscreen-triangle vertex shader (edge_fog.vert) — fixed-function state IDENTICAL to the subgraph's
    // (no vertex input, cull none, AlphaBlend SRC_ALPHA/ONE_MINUS_SRC_ALPHA, no depth attachment). Fog shaders reused verbatim.
    {
        s->edgeVert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "fullscreen_tri.vert.spv"));
        s->edgeFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "edge_fog.frag.spv"));
        s->oobVert  = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "fullscreen_tri.vert.spv"));
        s->oobFrag  = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "fog_oob.frag.spv"));
        s->valleyFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "valley_fog.frag.spv"));
        if (!s->edgeVert || !s->edgeFrag || !s->oobVert || !s->oobFrag || !s->valleyFrag) {
            setFallback("spv_load_failed"); return false;
        }
        // Set 1 shares the terrain lighting inputs between valley fog and froxel injection; set 2 (RT sun) only the valley fog draw.
        if (!s->groundLighting.init(s->device, true, true)) { setFallback("ground_lighting_init_failed"); return false; }
        VkDescriptorSetLayout sunLayout = VK_NULL_HANDLE;
        auto& context = mc2vk::getOrCreateEngineVulkanContext();
        if (context.rt().rayQuery) {
            for (auto& frame : s->frames)
                if (!frame.sunSet.create(context, mc2vk::rt::kSunShadowBindings, 0, VK_SHADER_STAGE_FRAGMENT_BIT)) return false;
            sunLayout = s->frames[0].sunSet.setLayout();
        }
        if (!mc2vk::create(s->playout, s->device, [&](VkPipelineLayout* h) { r = fog_make_layout(s->device, s->dsl.get(), s->groundLighting.layout(), sunLayout, h); return r; })) {
            vlog("vkCreatePipelineLayout failed (%d).", static_cast<int>(r)); return false;
        }

        auto make_pipeline = [&](VkShaderModule vmod, VkShaderModule fmod, mc2vk::OwnedPipeline& out, std::string_view name, VkBlendFactor srcColor = VK_BLEND_FACTOR_SRC_ALPHA) -> bool {
            FogPipelineBuild b;
            fog_fill_pipeline(b, vmod, fmod, s->playout.get(), s->rpass.get(), srcColor);
            if (!mc2vk::create(out, s->device, [&](VkPipeline* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &b.gp, nullptr, h); })) {
                vlog("vkCreateGraphicsPipelines failed."); return false;
            }
            mc2vk::nameObject(s->device, out.get(), name);
            return true;
        };
        if (!make_pipeline(s->edgeVert.get(), s->edgeFrag.get(), s->edgePipe, "postfog.edgePipe")) return false;
        if (!make_pipeline(s->oobVert.get(), s->oobFrag.get(), s->oobPipe, "postfog.oobPipe")) return false;
        if (!make_pipeline(s->edgeVert.get(), s->valleyFrag.get(), s->valleyPipe, "postfog.valleyPipe")) return false;
        if (sunLayout) {
            s->valleySunFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "valley_fog_rt.frag.spv"));
            if (!s->valleySunFrag || !make_pipeline(s->edgeVert.get(), s->valleySunFrag.get(), s->valleySunPipe, "postfog.valleySunPipe")) return false;
        }
        const mc2vk::OwnedShaderModule inject(s->device, load_spv(s->device, spv_dir() + "volumetric_fog.comp.spv"));
        const mc2vk::OwnedShaderModule composite(s->device, load_spv(s->device, spv_dir() + "volumetric_fog.frag.spv"));
        if (!inject || !composite) { setFallback("froxel_spv_load_failed"); return false; }
        VkComputePipelineCreateInfo compute;
        fog_fill_compute(compute, inject.get(), s->playout.get());
        if (!mc2vk::create(s->froxelCompute, s->device, [&](VkPipeline* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &compute, nullptr, h); })) return false;
        if (!make_pipeline(s->edgeVert.get(), composite.get(), s->froxelComposite, "postfog.froxelComposite", VK_BLEND_FACTOR_ONE)) return false;
        const mc2vk::OwnedShaderModule atmosphereFrag(s->device, load_spv(s->device, spv_dir() + "atmosphere_luts.frag.spv"));
        const mc2vk::OwnedShaderModule atmosphereComp(s->device, load_spv(s->device, spv_dir() + "atmosphere_luts.comp.spv"));
        // The atmosphere is optional: a missing shader or failed pipeline drops only the atmosphere, never the other fog passes.
        // (Built with the froxel composite's ONE source factor, as before: the old shared blend state was left at ONE by then.)
        if (!atmosphereFrag || !atmosphereComp) setFallback("atmosphere_spv_load_failed");
        else if (make_pipeline(s->edgeVert.get(), atmosphereFrag.get(), s->atmosphereComposite, "postfog.atmosphereComposite", VK_BLEND_FACTOR_ONE)) {
            VkComputePipelineCreateInfo atmosphereInfo;
            fog_fill_compute(atmosphereInfo, atmosphereComp.get(), s->playout.get());
            s->atmosphereReady = mc2vk::create(s->atmosphereCompute, s->device, [&](VkPipeline* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &atmosphereInfo, nullptr, h); });
            if (!s->atmosphereReady) setFallback("atmosphere_compute_pipeline_failed");
        }
    }

    {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = 0;
        pci.queueFamilyIndex = s->gfxFamily;
        VkCommandBufferAllocateInfo cai{};
        cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        for (auto& frame : s->frames) {
            if (!mc2vk::create(frame.cpool, s->device, [&](VkCommandPool* h) { r = vkCreateCommandPool(s->device, &pci, nullptr, h); return r; })) {
                vlog("vkCreateCommandPool failed (%d).", static_cast<int>(r)); return false;
            }
            cai.commandPool = frame.cpool.get();
            r = vkAllocateCommandBuffers(s->device, &cai, &frame.cbuf);
            if (r != VK_SUCCESS) { vlog("vkAllocateCommandBuffers failed (%d).", static_cast<int>(r)); return false; }
        }
    }

    s->inited = true;
    setFallback("");
    vlog("initialized %dx%d — NATIVE fog pair on the shared engine context "
         "(samples shared scene depth, blends into shared scene color0 in place; "
         "ZERO copies, ZERO readbacks, no private device).", w, h);
    return true;
}

// VALLEY-FOG: the baked fog floor of the loaded mission in the SSBO (binding 2 of the valley sets), re-uploaded when the
// height field's version changes (mission load, craters). Null while no terrain is loaded.
const mc2terrain::TerrainFieldStore* sync_fog_floor(gosPostProcess::VkPostFogNative* s) {
    const auto* store = gos_TerrainFieldStore();
    if (!store || store->mapSide() <= 0) return nullptr;
    const auto& floor = store->fogFloor();
    if (floor.size() > s->fogFloorCapacity) {
        // A bigger map than this buffer ever held: another frame slot may still read the old floor, so retire it first.
        mc2vk::getOrCreateEngineVulkanContext().waitIdle("fog_floor_grow");
        s->fogFloorBuf.reset();
        if (!make_buffer(s, static_cast<VkDeviceSize>(floor.size()) * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                         s->fogFloorBuf, "postfog.fogFloor")) return nullptr;
        s->fogFloorCapacity = floor.size();
        s->fogFloorVersion = 0;
        for (auto& frame : s->frames) {
            VkDescriptorBufferInfo info{ s->fogFloorBuf.get(), 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = frame.valleySet; write.dstBinding = 2; write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo = &info;
            vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
        }
    }
    if (s->fogFloorVersion != store->heightVersion()) {
        // Every frame slot's valley set binds this one buffer: an in-place same-size update (a terrain edit) must first wait for
        // the fog work of ALL slots that may still be reading it, not only the slot the caller already waited on.
        for (auto& frame : s->frames) {
            if (!mc2vk::getOrCreateEngineVulkanContext().wait(mc2vk::GpuTicket{frame.ticket, 0}, 5ull * 1000 * 1000 * 1000, "fog_floor_update")) return nullptr;
        }
        if (!s->fogFloorBuf.upload(floor.data(), floor.size() * sizeof(float))) return nullptr;
        s->fogFloorVersion = store->heightVersion();
    }
    return store;
}

} // namespace

// The owner's deleter: idles the GPU and releases the owned objects before the state itself goes.
void gosPostProcess::VkPostFogNativeDeleter::operator()(VkPostFogNative* s) const {
    destroy_state(s);
    delete s;
}

// ---------------------------------------------------------------------------
// Render the requested fog passes in canonical order, in one native render pass.
// ---------------------------------------------------------------------------
void gosPostProcess::prewarmVkFog() {
    if (!mc2::options::fogDrawn()) return; // No two full-screen depth/noise walks on shared DDR4.
    if(width_<=0 || height_<=0 || (!edgeFogEnabled_ && !fogOobEnabled_)) return;
    if(!vkPostFogNative_) vkPostFogNative_.reset(std::make_unique<VkPostFogNative>().release());
    auto* s=vkPostFogNative_.get();
    if(!s->inited && !build_state(s,width_,height_)) destroy_state(s);
}

void gosPostProcess::fillWorldFogParams(EdgeFogParams& p) const {
    p = {};
    std::memcpy(p.invViewProj, inverseViewProj_, 16 * sizeof(float));
    const auto& env = visualTuning_environment();
    const auto radiance = mc2::environment::skyRadianceScale(env);
    if (!env.lighting.night) {
        for (int c = 0; c < 3; ++c)
            p.u_fogColor[c] = edgeFogColor_[c] * std::pow(radiance[c], 1.0f / 2.2f);
    }
    p._pad0 = 0.0f;
    p.u_halfExtent = mapHalfExtent_;
    p.u_fogStart = edgeFogStart_;
    p.u_fogHeight = edgeFogHeight_;
    // Fog profile (DrawDistance): source wu = effective / 1.5. Stock (0) keeps edgeFogMax_ and the shader's own haze range.
    static constexpr float kHaze[4][2] = {{6000.0f, 12000.0f}, {4667.0f, 9333.0f}, {3333.0f, 6667.0f}, {2333.0f, 4667.0f}};
    // Profile 4 = Off: the shader drops the range haze; the map-edge fade keeps Stock's fogMax and seal.
    const int profile = std::clamp(mc2::options::current().drawDistance, 0, 4);
    const int hazeRow = profile == 4 ? 0 : profile;
    p.u_fogMax = (profile && profile != 4) ? 1.0f : edgeFogMax_;
    p.u_hazeStart = kHaze[hazeRow][0];
    p.u_hazeFull = kHaze[hazeRow][1];
    p.u_fogProfile = profile;
    p._pad1 = 0.0f;
    p.u_waterElevation = waterElevation_;
    p.u_horizonClampEnabled = fogHorizonClampEnabled_ ? 1 : 0;
    p.u_horizonFadeStartSin = fogHorizonFadeStartSin_;
    p.u_horizonFadeEndSin   = fogHorizonFadeEndSin_;
    {
        const int quality = std::clamp(mc2::options::current().atmosphereQuality, 0, 2);
        float lx = env.lighting.effectiveDirection[0];
        float ly = env.lighting.effectiveDirection[1];
        float lz = env.lighting.effectiveDirection[2];
        const float len = std::sqrt(lx * lx + ly * ly + lz * lz);
        if (len > 1e-6f) { lx /= len; ly /= len; lz /= len; } else { lx = ly = 0.f; lz = 1.f; }
        const float sunScale = (std::max)({env.lighting.directionalColor[0], env.lighting.directionalColor[1], env.lighting.directionalColor[2]});
        p.u_atmoParams[0] = static_cast<float>(quality);
        p.u_atmoParams[1] = 6e-5f * atmoDensity_ * (quality == 1 ? 0.7f : 1.0f);
        p.u_atmoParams[2] = atmoFalloff_;
        p.u_atmoParams[3] = atmoAnisotropy_;
        p.u_atmoSun[0] = lx; p.u_atmoSun[1] = ly; p.u_atmoSun[2] = lz;
        p.u_atmoSun[3] = env.lighting.night ? 0.0f : atmoSunScatter_ * sunScale;
        for (int c = 0; c < 3; ++c) p.u_atmoColor[c] = p.u_fogColor[c] * 0.85f;
        p.u_atmoColor[3] = waterElevation_;
    }
    if (!sceneHasTerrain_ || !edgeFogEnabled_) { p.u_fogMax = 0.0f; p.u_atmoParams[0] = 0.0f; p.u_halfExtent = 0.0f; }
}

bool gosPostProcess::runVkPostFogNative(bool injectOnly)
{
    ZoneScopedN("VKIsl.Post.Fog");
    if (!RenderCore::sceneCategoryVisible(RenderCore::kSceneFogPost)) return true;   // scene debug view: fog hidden
    // VALLEY-FOG (ground-fog-4): banks on missions keyed with a thickness (visual_tuning valleyFogThickness), scaled by the
    // player's ValleyFog option. The pass reads the terrain's lighting set, published once the terrain drew this frame.
    const int valleyOption = std::clamp(mc2::options::current().valleyFog, 0, 2);
    const bool legacyFog = mc2::options::fogDrawn();
    const bool valleyWanted = legacyFog && sceneHasTerrain_ && valleyFogThickness_ > 0.0f && valleyOption > 0;
    auto fog=RenderCore::vulkan::selectFogPasses(sceneHasTerrain_,legacyFog && edgeFogEnabled_,legacyFog && fogOobEnabled_,mapHalfExtent_,valleyWanted);
    const auto& env = visualTuning_environment();
    const bool froxelWanted = !mc2::options::onSteamDeck() && sceneHasTerrain_ && env.lighting.night &&
        env.legacyTuning.at("nightFogDensity") > 0.0f;
    // Sky atmosphere: day LUTs (transmittance, multiple scattering, sky view, aerial perspective) replace the OOB haze band.
    const int atmosphereQuality = mc2::options::current().atmosphereQuality;
    // The aerial term carries no skylight, so it fades out with the dusk band (nightFactor). The OOB haze band stays: it is the
    // horizon the HDRI sky meets (the atmosphere no longer replaces the sky).
    const float dayFade = env.lighting.night ? 0.0f : 1.0f - std::clamp(env.lighting.nightFactor, 0.0f, 1.0f);
    bool atmosphere = legacyFog && sceneHasTerrain_ && atmosphereQuality > 0 && skyNumber_ > 0 && dayFade > 0.0f
        && mc2::options::current().skyWeather;
    const auto ground = (valleyWanted || froxelWanted) ? mc2_vk_ground_lighting_frame() : std::nullopt;
    const bool useFroxels = froxelWanted && ground.has_value();
    fog.valley = fog.valley && ground.has_value();
    if (!fog.edge && !fog.oob && !fog.valley && !useFroxels && !atmosphere) return false;
    if (injectOnly && !useFroxels) return false;
    // The GL fog passes' stencil sky-exclusion (SKYBOX-FOG-EXCLUDE-1) has no VK port, but
    // with the horizon clamp both fog passes are exactly zero above fogHorizonFadeEnd
    // (5 deg), the only elevations the exclusion would touch, so native fog runs without
    // it (VK-PARITY-F3).

    if (width_ <= 0 || height_ <= 0) return false;

    if (!vkPostFogNative_) vkPostFogNative_.reset(new VkPostFogNative());
    VkPostFogNative* s = vkPostFogNative_.get();
    if (s->disabled) return false;
    auto& frame = s->frames[mc2vk::getOrCreateEngineVulkanContext().frameContext().slot];
    // Wait only when reusing this slot, before host writes and command-buffer reset.
    {
        ZoneScopedN("VKIsl.Post.FogSlotWait"); mc2::battlebench::WaitScope gpuWait1(mc2::battlebench::WaitGpuMainNs);
        const std::chrono::steady_clock::time_point tWait0 = std::chrono::steady_clock::now();
        if (!mc2vk::getOrCreateEngineVulkanContext().wait(mc2vk::GpuTicket{frame.ticket, 0}, 5ull * 1000 * 1000 * 1000, "post_prev_submit")) {
            setFallback("fence_timeout"); s->disabled = true; return false;
        }
        g_pf.waitUsLast = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tWait0).count();
        g_pf.waitUsAccum += g_pf.waitUsLast;
        ++g_pf.waitSamples;
        if ((g_pf.waitSamples % 600) == 1)
            vlog("[QWI-WAIT] wait_us_last=%.1f wait_us_avg=%.1f samples=%lu",
                 g_pf.waitUsLast,
                 g_pf.waitUsAccum / static_cast<double>(g_pf.waitSamples), g_pf.waitSamples);
    }
    if (!s->inited || s->width != width_ || s->height != height_) {
        // The head-of-chain inject call and the full call both reach this block each frame; a build that failed in the first is
        // one failed frame, not two (a second count turned the policy's single transient Retry into Degrade within one frame).
        const uint64_t initFrame = mc2vk::getOrCreateEngineVulkanContext().tracker().frameNo();
        if (s_fogInitFailedFrame == initFrame) return false;
        if (s->inited) destroy_state(s);
        (void)mc2vk::takeLastCreateFailure();
        if (!build_state(s, width_, height_)) {
            s_fogInitFailedFrame = initFrame;
            // Fog is optional: a build failure degrades to no fog for this process (one transient-VkResult retry).
            const mc2vk::IslandInitAction action = mc2vk::onIslandInitFailure(mc2vk::IslandKind::Fog, s_fogReachedBuild,
                mc2vk::takeLastCreateFailure(), g_pf.fallbackReason[0] ? g_pf.fallbackReason : "unknown");
            destroy_state(s);
            s->disabled = action == mc2vk::IslandInitAction::Degrade;   // Wait / Retry: try again next frame
            return false;
        }
        mc2vk::islandInitFailures(mc2vk::IslandKind::Fog).reset();
    }
    if (atmosphere && !s->atmosphereReady) {   // atmosphere pipelines missing: the legacy fog stands alone
        atmosphere = false;
        if (!fog.edge && !fog.oob && !fog.valley && !useFroxels) return false;
    }

    if (!injectOnly) ++g_pf.attempted;
    using clk = std::chrono::steady_clock;
    const clk::time_point t0 = clk::now();

    // ---- UBOs (values IDENTICAL to the GL runEdgeFog()/runFogOob() uploads). ----
    const float animTime = SmokeMode::fixedTimestepEnabled()
                               ? static_cast<float>(SmokeMode::fixedClockSeconds())
                               : static_cast<float>(SDL_GetTicks()) / 1000.0f;
    if (fog.edge && !injectOnly) {
        EdgeFogParams p{};
        fillWorldFogParams(p);
        if (atmosphere) p.u_atmoParams[0] *= 1.0f - dayFade;   // the atmosphere composite carries the aerial perspective by day
        if (void* m = frame.edgeUbo.map()) {
            std::memcpy(m, &p, sizeof(p));
            frame.edgeUbo.unmap();
        }
    }
    if ((fog.oob || atmosphere) && !injectOnly) {
        FogOobParams p{};
        std::memcpy(p.invViewProj, inverseViewProj_, 16 * sizeof(float));
        if (!visualTuning_environment().lighting.night)
            std::memcpy(p.u_fogColor, oobFogColor_, sizeof(p.u_fogColor));
        p.u_fogOpacity  = oobFogOpacity_;
        p.u_horizonClampEnabled = fogHorizonClampEnabled_ ? 1 : 0;
        p.u_horizonFadeStartSin = oobFadeStartSin_;   // SKY-SHIP-1: own band, the sky above the horizon is not fogged
        p.u_horizonFadeEndSin   = oobFadeEndSin_;
        p.u_time = animTime;
        if (void* m = frame.oobUbo.map()) {
            std::memcpy(m, &p, sizeof(p));
            frame.oobUbo.unmap();
        }
    }
    bool useValleySun = false;
    const auto slot = mc2vk::getOrCreateEngineVulkanContext().frameContext().slot;
    if (fog.valley || useFroxels) s->groundLighting.copy(s->device, slot, *ground);
    if (fog.valley && !injectOnly) {
        ValleyFogParams p{};
        std::memcpy(p.invViewProj, inverseViewProj_, sizeof(p.invViewProj));
        // Each pixel reconstructs its own near-plane ray origin in the shader.
        const bool low = valleyOption < 2;
        p.layer[0] = valleyFogThickness_;
        p.layer[1] = valleyFogSigma_ * (low ? 0.7f : 1.0f);
        p.layer[2] = valleyFogCoverage_;
        p.layer[3] = kValleyNoiseScale;
        p.shape[0] = kValleyRelief;
        p.shape[1] = kValleySoftTop;
        p.shape[2] = animTime;
        p.shape[3] = low ? 1.0f : 2.0f;
        for (int c = 0; c < 3; ++c) p.fogColor[c] = valleyFogColor_[c];
        p.sunTint[0] = p.sunTint[1] = p.sunTint[2] = 1.0f;
        p.sunTint[3] = 0.5f;   // static terrain shadow: faint
        const auto* store = sync_fog_floor(s);
        if (!store) fog.valley = false;
        else {
            p.eye[3] = store->fogFloorMax();
            if (void* m = frame.valleyUbo.map()) {
                std::memcpy(m, &p, sizeof(p));
                frame.valleyUbo.unmap();
            }
            // The terrain's static-shadow mask into this slot's set (the slot's previous use has completed above).
            VkCopyDescriptorSet maskCopy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
            maskCopy.srcSet = ground->set; maskCopy.srcBinding = 17;
            maskCopy.dstSet = frame.valleySet; maskCopy.dstBinding = 3; maskCopy.descriptorCount = 1;
            vkUpdateDescriptorSets(s->device, 0, nullptr, 1, &maskCopy);
            const auto sunTlas = s->valleySunPipe ? mc2vk::rt::scene::sunShadowTlas() : VK_NULL_HANDLE;
            useValleySun = sunTlas && mc2vk::rt::scene::writeSunCutouts(frame.sunSet);
            if (useValleySun) {
                frame.sunSet.writeTlas(s->device, 0, sunTlas);
                VkCopyDescriptorSet sunCopy = maskCopy;
                sunCopy.srcBinding = 25;
                sunCopy.dstBinding = 25;
                vkUpdateDescriptorSets(s->device, 0, nullptr, 1, &sunCopy);
            }
        }
    }

    // The inject runs once per frame: the head-of-chain call records it, the full call only draws the composite.
    const uint64_t frameNo = mc2vk::getOrCreateEngineVulkanContext().tracker().frameNo();
    const bool injectedEarly = !injectOnly && s->injectFrame == frameNo && mc2vk::postchain::chain().open;
    FroxelParams froxel{};
    if (useFroxels && !injectedEarly) {
        std::memcpy(froxel.invViewProj, inverseViewProj_, sizeof(froxel.invViewProj));
        froxel.grid[0] = kFroxelExtent.width;
        froxel.grid[1] = kFroxelExtent.height;
        froxel.grid[2] = kFroxelExtent.depth;
        froxel.grid[3] = 10400;
        froxel.medium[0] = env.legacyTuning.at("nightFogDensity");
        froxel.medium[1] = env.legacyTuning.at("nightFogAnisotropy");
        froxel.medium[2] = env.legacyTuning.at("nightFogShaftIntensity");
        // The eye: the near plane (reverse-Z depth 1) at the view centre.
        const float* iv = inverseViewProj_;
        const float eyeW = iv[11] + iv[15];
        const float eye[3] = {(iv[8] + iv[12]) / eyeW, (iv[9] + iv[13]) / eyeW, (iv[10] + iv[14]) / eyeW};
        froxel.shaft[0] = static_cast<int32_t>(pickShaftLights(viewProj_, eye, froxel.shaftLights));
        {
            uint32_t poolCount = 0;
            const auto* pool = gos_terrain_lighting::GetLightPoolCpu(&poolCount);
            for (int32_t k = 0; pool && k < froxel.shaft[0]; ++k)
                if (froxel.shaftLights[k] < poolCount) buildShaftCone(pool[froxel.shaftLights[k]], viewProj_, froxel.cone[k]);
        }
        froxel.shaft[1] = static_cast<int32_t>(shaftTilesX(s->width));
        froxel.shaft[2] = ground->fogHeightView != VK_NULL_HANDLE ? 1 : 0;
        // Update only the retired parity, before either inject or composite records its set.
        const VkImageView heightView = ground->fogHeightView ? ground->fogHeightView : s->depthSampleView.get();
        if (frame.fogHeightStamp.needsWrite({mc2vk::descKeyWord(frame.froxelSet), mc2vk::descKeyWord(heightView),
                                             ground->fogHeightVersion, 0})) {
            const VkDescriptorImageInfo image{s->depthSampler.get(), heightView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.froxelSet, 6, 0, 1,
                                             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
            vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
        }
        if (void* tiles = frame.shaftTileMasks.map()) {
            auto* words = static_cast<uint32_t*>(tiles);
            buildShaftTileMasks(std::span<const ShaftCone>(froxel.cone, static_cast<size_t>(froxel.shaft[0])), s->width, s->height, std::span<uint32_t>(words, shaftTileCount(s->width, s->height)));
            frame.shaftTileMasks.unmap();
        }
        if (void* mapped = frame.froxelUbo.map()) {
            std::memcpy(mapped, &froxel, sizeof(froxel));
            frame.froxelUbo.unmap();
        }
    }

    // ---- Shared resource ownership (VK-RUNG8 item-4: direct-chain only). Native fog
    // engages only when upstream left the shared GBuffer Vulkan-owned; otherwise decline
    // to the GL fog pass (native-or-decline). No GL<->VK semaphore handoff. ----
    if (!mc2vk::postchain::chain().open) vkResetCommandPool(s->device, frame.cpool.get(), 0);
    // The later screen effects sample normals even when fog opens the chain.
    auto* normal = vkPostScreenFxNativeEnabled() ? mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL) : nullptr;
    VkCommandBuffer cb = mc2vk::postchain::acquire(frame.cbuf, s->sDepthRes->image.get(), normal ? normal->image.get() : VK_NULL_HANDLE);
    if (!cb) { setFallback("record_failed"); s->disabled = true; return false; }
    mc2vk::postchain::addTicket(&frame.ticket);

    if (useFroxels && !injectedEarly) {
        auto& chain = mc2vk::postchain::chain();
        if (chain.rpOpen) {
            vkCmdEndRenderPass(cb);
            chain.rpOpen = false;
        }
        MC2_VK_GPU_SCOPE(injectScope, cb, "VKIsl.Post.FroxelInject");
        // Terrain/light-list/shadow writes normally feed fragment receivers.
        VkMemoryBarrier lighting{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        lighting.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        lighting.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &lighting, 0, nullptr, 0, nullptr);
        const auto image = frame.froxels.get();
        mc2vk::postchain::imageBarrier(cb, image, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s->froxelCompute.get());
        const VkDescriptorSet sets[] = {frame.froxelSet, s->groundLighting.set(slot)};
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s->playout.get(), 0, 2, sets, 4, ground->offsets.data());
        vkCmdDispatch(cb, (froxel.grid[0] + 7) / 8, (froxel.grid[1] + 7) / 8, 1);
        mc2vk::postchain::imageBarrier(cb, image, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        s->injectFrame = frameNo;
    }
    if (injectOnly) return true;

    constexpr VkShaderStageFlags atmosphereStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    if (atmosphere) {
        // Screen shadows are recorded first. End their render pass before dispatching compute.
        auto& chain = mc2vk::postchain::chain();
        if (chain.rpOpen) {
            vkCmdEndRenderPass(cb);
            chain.rpOpen = false;
        }
        MC2_VK_GPU_SCOPE(lutScope, cb, "VKIsl.Post.AtmosphereLuts");
        AtmosphereParams p{};
        for (int i = 0; i < 3; ++i) {
            p.sun[i] = env.lighting.effectiveDirection[i];
            p.sunlight[i] = env.lighting.directionalColor[i];
            p.ambient[i] = env.lighting.ambientColor[i];
        }
        const float sunLength = std::sqrt(p.sun[0] * p.sun[0] + p.sun[1] * p.sun[1] + p.sun[2] * p.sun[2]);
        if (sunLength > 1e-6f) {
            for (int i = 0; i < 3; ++i) p.sun[i] /= sunLength;
        } else p.sun[2] = 1.0f;
        p.sun[3] = atmoDensity_;
        p.sunlight[3] = waterElevation_;
        p.ambient[3] = animTime;
        p.cloud[0] = cloudScrollX_; p.cloud[1] = cloudScrollY_;
        p.cloud[2] = cloudScale_; p.cloud[3] = enableCloudShadow_ ? static_cast<float>(cloudOctaves_) : 0.0f;
        p.threshold[0] = cloudThreshLo_; p.threshold[1] = cloudThreshHi_;
        p.quality = atmosphereQuality;
        p.fade = dayFade;
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s->atmosphereCompute.get());
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s->playout.get(), 0, 1, &frame.oobSet, 0, nullptr);
        constexpr uint32_t groups[4][3] = {{12, 3, 1}, {3, 2, 1}, {16, 9, 1}, {4, 3, 16}};
        for (p.stage = frame.lutDensity == p.sun[3] ? 3 : 0; p.stage < 4; ++p.stage) {   // stage 2 (the sky-view LUT) is not composited: the HDRI is the sky
            if (p.stage == 2) continue;
            vkCmdPushConstants(cb, s->playout.get(), atmosphereStages, 0, sizeof(p), &p);
            vkCmdDispatch(cb, groups[p.stage][0], groups[p.stage][1], groups[p.stage][2]);
            const VkAccessFlags nextAccess = p.stage == 3 ? VK_ACCESS_SHADER_READ_BIT
                : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            const VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, nextAccess};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                p.stage == 3 ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 1, &ready, 0, nullptr, 0, nullptr);
        }
        frame.lutDensity = p.sun[3];
    }

    // Fog blends over the shadowed scene inside the chain's render pass; depth is already in the sampleable layout (read once for the chain).
    mc2vk::postchain::beginPass(s->rpass.get(), s->fb.get(), static_cast<uint32_t>(s->width), static_cast<uint32_t>(s->height));
    {   // the pipelines carry dynamic viewport/scissor (resolution-independent keys): the full target, as the baked state was
        const VkViewport vp{0.0f, 0.0f, static_cast<float>(s->width), static_cast<float>(s->height), 0.0f, 1.0f};
        const VkRect2D sc{{0, 0}, {static_cast<uint32_t>(s->width), static_cast<uint32_t>(s->height)}};
        vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    }
    MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.Post.Fog");
    if (atmosphere) {
        MC2_VK_GPU_SCOPE(atmosphereScope, cb, "VKIsl.Post.AtmosphereComposite");
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->atmosphereComposite.get());
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->playout.get(), 0, 1, &frame.oobSet, 0, nullptr);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    if (useFroxels) {
        MC2_VK_GPU_SCOPE(compositeScope, cb, "VKIsl.Post.FroxelComposite");
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->froxelComposite.get());
        // Set 1: the pool lights, their shadow atlas and the terrain heights for the per-pixel in-scatter.
        const VkDescriptorSet sets[] = {frame.froxelSet, s->groundLighting.set(slot)};
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->playout.get(), 0, 2, sets, 4, ground->offsets.data());
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    const auto fogDraws = fog.record([&](RenderCore::vulkan::PostprocessSubPassId pass) {
        if (pass==RenderCore::vulkan::PostprocessSubPassId::ValleyFog) {
            MC2_VK_GPU_SCOPE(valleyScope, cb, "VKIsl.Post.ValleyFog");
            mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, useValleySun ? s->valleySunPipe.get() : s->valleyPipe.get());
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->playout.get(), 0, 1, &frame.valleySet, 0, nullptr);
            const auto groundSet = s->groundLighting.set(mc2vk::getOrCreateEngineVulkanContext().frameContext().slot);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->playout.get(), 1, 1, &groundSet, 4, ground->offsets.data());
            if (useValleySun) {
                const VkDescriptorSet sunSet = frame.sunSet.set();
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->playout.get(), 2, 1, &sunSet, 0, nullptr);
            }
            vkCmdDraw(cb, 3, 1, 0, 0);
            return;
        }
        const bool edge=pass==RenderCore::vulkan::PostprocessSubPassId::EdgeFog;
        const auto pipeline=edge ? s->edgePipe.get() : s->oobPipe.get();
        const auto descriptor=edge ? frame.edgeSet : frame.oobSet;
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->playout.get(), 0, 1, &descriptor, 0, nullptr);
        vkCmdDraw(cb, 3, 1, 0, 0);
    });
    gpuScope.end();

    g_pf.renderUs = std::chrono::duration<double, std::micro>(clk::now() - t0).count();
    ++g_pf.usedVulkan;
    g_pf.glSkipped += fogDraws;
    return true;
}

void gosPostProcess::destroyVkPostFogNative()
{
    if (g_pf.runtimeGate) {
        vlog("[HEALTH] runtime_gate=%d substrate_live=%d attempted=%lu used_vulkan=%lu "
             "direct_chain=%d gl_skipped=%lu fallback_reason=\"%s\" "
             "render_us_last=%.1f wait_us_last=%.1f wait_us_avg=%.1f wait_samples=%lu",
             g_pf.runtimeGate, g_pf.substrateLive, g_pf.attempted, g_pf.usedVulkan,
             g_pf.directChain, g_pf.glSkipped, g_pf.fallbackReason,
             g_pf.renderUs, g_pf.waitUsLast,
             g_pf.waitSamples ? g_pf.waitUsAccum / static_cast<double>(g_pf.waitSamples) : 0.0,
             g_pf.waitSamples);
    }
    if (!vkPostFogNative_) return;
    vkPostFogNative_.reset();
}

// Debug-state dump receipt (used_vulkan receipts for every VK capture).
extern "C" void mc2_vk_post_fog_native_health(
    int* runtimeGate, int* substrateLive,
    unsigned long* attempted, unsigned long* usedVulkan, unsigned long* glSkipped,
    const char** fallbackReason, double* renderUs)
{
    if (runtimeGate)    *runtimeGate = g_pf.runtimeGate;
    if (substrateLive)  *substrateLive = g_pf.substrateLive;
    if (attempted)      *attempted = g_pf.attempted;
    if (usedVulkan)     *usedVulkan = g_pf.usedVulkan;
    if (glSkipped)      *glSkipped = g_pf.glSkipped;
    if (fallbackReason) *fallbackReason = g_pf.fallbackReason;
    if (renderUs)       *renderUs = g_pf.renderUs;
}

// ---- pipeline registry (PERF-32 slices 16 + 17): the fog and atmosphere pipelines, described from the device and the scene color format alone with the same
// fog_make_* / fog_fill_* the runtime uses. The layouts and the render pass are throwaway objects whose content equals the runtime's. ----
namespace {
struct FogRegistryContext {
    VkDevice dev; VkDescriptorSetLayout fogSet = VK_NULL_HANDLE, ground = VK_NULL_HANDLE, sun = VK_NULL_HANDLE; VkPipelineLayout layout = VK_NULL_HANDLE; VkRenderPass pass = VK_NULL_HANDLE;
    explicit FogRegistryContext(const mc2vk::pipereg::Environment& env) : dev(env.device) {
        if (fog_make_set_layout(dev, &fogSet) != VK_SUCCESS) { fogSet = VK_NULL_HANDLE; return; }
        if (mc2veg::GroundLighting::makeLayout(dev, true, true, &ground) != VK_SUCCESS) { ground = VK_NULL_HANDLE; return; }
        if (env.rayQuery) {
            std::vector<VkDescriptorSetLayoutBinding> b;
            mc2vk::rt::fillSetLayoutBindings(mc2vk::rt::kSunShadowBindings, VK_SHADER_STAGE_FRAGMENT_BIT, b);
            VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            lci.bindingCount = static_cast<uint32_t>(b.size()); lci.pBindings = b.data();
            if (vkCreateDescriptorSetLayout(dev, &lci, nullptr, &sun) != VK_SUCCESS) { sun = VK_NULL_HANDLE; return; }
        }
        if (fog_make_layout(dev, fogSet, ground, sun, &layout) != VK_SUCCESS) { layout = VK_NULL_HANDLE; return; }
        if (fog_make_pass(dev, env.sceneColor, &pass) != VK_SUCCESS) pass = VK_NULL_HANDLE;
    }
    ~FogRegistryContext() {
        if (pass) vkDestroyRenderPass(dev, pass, nullptr);
        if (layout) vkDestroyPipelineLayout(dev, layout, nullptr);
        if (sun) vkDestroyDescriptorSetLayout(dev, sun, nullptr);
        if (ground) vkDestroyDescriptorSetLayout(dev, ground, nullptr);
        if (fogSet) vkDestroyDescriptorSetLayout(dev, fogSet, nullptr);
    }
    FogRegistryContext(const FogRegistryContext&) = delete;
    FogRegistryContext& operator=(const FogRegistryContext&) = delete;
    bool ok() const { return layout && pass; }
};
void fog_registry_graphics(const FogRegistryContext& c, const mc2vk::warm::ShaderFn& shaders, VkShaderModule vert, VkShaderModule frag, VkBlendFactor srcColor,
                           const char* island, const char* variant, std::vector<mc2vk::warm::RegistryRecipe>& out) {
    FogPipelineBuild b;
    fog_fill_pipeline(b, vert, frag, c.layout, c.pass, srcColor);
    out.push_back({island, variant, mc2vk::warm::captureGraphics(b.gp, shaders)});
}
void fog_registry_compute(const FogRegistryContext& c, const mc2vk::warm::ShaderFn& shaders, VkShaderModule comp, const char* island, const char* variant,
                          std::vector<mc2vk::warm::RegistryRecipe>& out) {
    VkComputePipelineCreateInfo ci;
    fog_fill_compute(ci, comp, c.layout);
    out.push_back({island, variant, mc2vk::warm::captureCompute(ci, shaders)});
}
}

void mc2vk::pipereg::enumerateFog(const Environment& env, const warm::ShaderFn& shaders, std::vector<warm::RegistryRecipe>& out) {
    if (env.device == VK_NULL_HANDLE || env.sceneColor == VK_FORMAT_UNDEFINED) return;
    const FogRegistryContext c(env);
    if (!c.ok()) return;
    const VkDevice dev = env.device;
    const mc2vk::OwnedShaderModule vert(dev, load_spv(dev, env.spvDir + "fullscreen_tri.vert.spv"));
    const mc2vk::OwnedShaderModule edgeFrag(dev, load_spv(dev, env.spvDir + "edge_fog.frag.spv"));
    const mc2vk::OwnedShaderModule oobFrag(dev, load_spv(dev, env.spvDir + "fog_oob.frag.spv"));
    const mc2vk::OwnedShaderModule valleyFrag(dev, load_spv(dev, env.spvDir + "valley_fog.frag.spv"));
    if (!vert || !edgeFrag || !oobFrag || !valleyFrag) return;
    fog_registry_graphics(c, shaders, vert.get(), edgeFrag.get(), VK_BLEND_FACTOR_SRC_ALPHA, "fog", "edge", out);
    fog_registry_graphics(c, shaders, vert.get(), oobFrag.get(), VK_BLEND_FACTOR_SRC_ALPHA, "fog", "oob", out);
    fog_registry_graphics(c, shaders, vert.get(), valleyFrag.get(), VK_BLEND_FACTOR_SRC_ALPHA, "fog", "valley", out);
    if (c.sun) {
        const mc2vk::OwnedShaderModule valleySun(dev, load_spv(dev, env.spvDir + "valley_fog_rt.frag.spv"));
        if (valleySun) fog_registry_graphics(c, shaders, vert.get(), valleySun.get(), VK_BLEND_FACTOR_SRC_ALPHA, "fog", "valley_rt", out);
    }
    const mc2vk::OwnedShaderModule inject(dev, load_spv(dev, env.spvDir + "volumetric_fog.comp.spv"));
    const mc2vk::OwnedShaderModule composite(dev, load_spv(dev, env.spvDir + "volumetric_fog.frag.spv"));
    if (!inject || !composite) return;
    fog_registry_compute(c, shaders, inject.get(), "fog", "froxel_inject", out);
    fog_registry_graphics(c, shaders, vert.get(), composite.get(), VK_BLEND_FACTOR_ONE, "fog", "froxel_composite", out);
}

void mc2vk::pipereg::enumerateAtmosphere(const Environment& env, const warm::ShaderFn& shaders, std::vector<warm::RegistryRecipe>& out) {
    if (env.device == VK_NULL_HANDLE || env.sceneColor == VK_FORMAT_UNDEFINED) return;
    const FogRegistryContext c(env);
    if (!c.ok()) return;
    const VkDevice dev = env.device;
    const mc2vk::OwnedShaderModule vert(dev, load_spv(dev, env.spvDir + "fullscreen_tri.vert.spv"));
    const mc2vk::OwnedShaderModule frag(dev, load_spv(dev, env.spvDir + "atmosphere_luts.frag.spv"));
    const mc2vk::OwnedShaderModule comp(dev, load_spv(dev, env.spvDir + "atmosphere_luts.comp.spv"));
    if (!vert || !frag || !comp) return;
    fog_registry_graphics(c, shaders, vert.get(), frag.get(), VK_BLEND_FACTOR_ONE, "atmosphere", "composite", out);
    fog_registry_compute(c, shaders, comp.get(), "atmosphere", "luts", out);
}
