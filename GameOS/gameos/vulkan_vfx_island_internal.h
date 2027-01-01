#pragma once
// vulkan_vfx_island.cpp keeps the island's setup, the billboard, tube and mesh effect draws and the extern "C" lifecycle entry points.
// The ground cover and grass draw lives in vulkan_vfx_island_vegetation.cpp. This header is what the two share: the island state, its health
// snapshot and the helpers both call (namespace mc2vfx, because the other islands have their own vlog and load_spv).

#include <volk.h>
#include <vk_mem_alloc.h>

#include "vk_image_resource.h"
#include "vk_owned.h"
#include "vulkan_context.h"
#include "grass_shadow_mask.h"
#include "vk_desc_write_cache.h"
#include "texture_decode.h"
#include "vk_texture_residency.h"
#include "vk_vegetation_state.h"
#include "vk_vegetation_ground.h"
#include "vk_rt_descriptors.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mc2vfx {

// Health snapshot (mirrors the water island's; stderr summary at destroy)
struct VfxIslandHealth {
    int   vulkanAvailable = 0;
    int   buildEnabled    = 1;
    char  deviceName[256] = {0};
    unsigned long attempted   = 0;
    unsigned long usedVulkan  = 0;
    char  fallbackReason[256] = {0};
    unsigned long vkDraws     = 0;   // per-group draws issued (last frame)
    unsigned long particles   = 0;   // particles uploaded (last frame)
    unsigned long groups      = 0;
    unsigned long nativeMeshDraws = 0, nativeTubeDraws = 0, nativeVegetationDraws = 0;
};
extern VfxIslandHealth g_health;
extern std::shared_ptr<const mc2tex::TextureArrayCpu> vegetationAtlas;

// std140 UBO mirror - LOCKSTEP with vfx_particle.vert.slang (VfxVsParams).
struct VfxVsParams {
    float worldToClipGL[16];  // column_major; SAME raw 16 floats as GL GL_FALSE upload   (off 0)
    float camRight[4];        // xyz + pad   (off 64)
    float camUp[4];           // xyz + pad   (off 80)
};
static_assert(sizeof(VfxVsParams) == 96, "VfxVsParams std140 size (vfx_particle.vert.slang)");
static_assert(offsetof(VfxVsParams, camRight) == 64 && offsetof(VfxVsParams, camUp) == 80, "VfxVsParams offsets");

// Each engine frame can submit vegetation, billboards, tube ribbons and mesh effects.
// Give each call its own command buffer and descriptors: sharing the last slot makes
// the fourth call wait for the third call's same-frame GPU submission to retire.
constexpr uint32_t kVfxCallsPerFrame = 4;
constexpr uint32_t kVfxSlots = mc2vk::kMaxFramesInFlight * kVfxCallsPerFrame;

// Sprite pages borrow generation identities from shared residency. Only descriptor pairs live here; they stay until mission unload
// (mc2_vk_vfx_island_reset), which resets the whole chain after the GPU is idle.
struct SpritePage {
    VkDescriptorSet set[kVfxSlots]{};
    VkImageView bound[kVfxSlots]{};
};

struct SalvoCompute {
    mc2vk::OwnedDescriptorSetLayout descriptors;
    mc2vk::OwnedPipelineLayout layout;
    mc2vk::OwnedPipeline pipeline;
    mc2vk::OwnedDescriptorPool pool;
    std::array<VkDescriptorSet, kVfxSlots> sets{};
    bool attempted = false;

    bool init(VkDevice device);
};

struct VfxIsland : mc2vk::IslandState {
    SalvoCompute salvoCompute;
    VkInstance       instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys     = VK_NULL_HANDLE;
    VkDevice         device   = VK_NULL_HANDLE;
    VkQueue          queue    = VK_NULL_HANDLE;
    uint32_t         gfxFamily = 0;
    VmaAllocator     allocator = VK_NULL_HANDLE;

    VkImageResource* sColorRes  = nullptr;
    VkImageResource* sNormalRes = nullptr;
    VkImageResource* sDepthRes  = nullptr;

    // The objects the island owns, in creation order: the destructor releases them in reverse (fence first, buffers last), so the island is released
    // by deleting it, after the GPU is idle. The descriptor set and the command buffer belong to their pool.
    VkFormat sceneFmts[2]{VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};   // colour0, normal: the scene pass is dynamic rendering, pipelines carry the formats
    VkFormat sceneDepthFmt = VK_FORMAT_UNDEFINED;
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    // One set per parity slot; both bind the engine frame ring with dynamic offsets (0 = frame constants, 1 = particles). ringBound[par][binding] = the ring
    // buffer that binding of set[par] currently points at; a frame whose span came from another buffer (the ring grew) re-points it after the slot's last
    // submit completed.
    VkDescriptorSet  set[kVfxSlots] = {};
    VkBuffer         ringBound[kVfxSlots][2] = {};
    mc2vk::DescWriteStamp moverStamp[kVfxSlots]{};   // binding 24 of set[i]
    mc2vk::DescWriteStamp maskStamp[kVfxSlots]{};    // binding 17 of set[i] (bake mask or the white fallback)
    mc2vk::OwnedShaderModule vert, frag, vegFrag, vegShadeFrag;
    mc2vk::OwnedSampler samp;
    mc2vk::OwnedSampler vegetationSampler;
    float vegBias = 0.0f; uint32_t vegGen = 0, vegBoundGen[kVfxSlots] = {};   // bias the vegetation sampler was built with; per-slot rewrite generation
    mc2vk::ResidentTextureRef vegetationTexture;
    std::shared_ptr<const mc2tex::TextureArrayCpu> loadedVegetation;
    mc2vk::OwnedDescriptorSetLayout spriteDsl;
    mc2vk::DescPoolChain spritePool;
    std::unordered_map<uint64_t, SpritePage> pages; // keyed on full service identity, never a mutable gos name
    // One per call within a frame (take_slot): a set that an earlier call of the frame has recorded must not be written again
    // before that frame is submitted, and a new sprite page makes every copy stale (descriptor epoch).
    std::array<mc2veg::GroundLighting, kVfxCallsPerFrame> groundLighting;
    mc2vk::OwnedPipelineLayout playout;
    mc2vk::OwnedPipeline alphaPipe;
    mc2vk::OwnedPipeline addPipe;
    mc2vk::OwnedPipeline vegetationPipe;
    bool debugViewBuilt = false;   // a scene debug view was active when the vegetation pipelines were built (vfx_vegetation.frag kDebugViewSpec); a change rebuilds the island
    mc2vk::OwnedPipeline vegetationDepthPipe;   // depth pre-pass of the same draw (vfx_vegetation.frag kDepthOnly)
    mc2vk::OwnedPipeline vegetationFringePipe;
    // RT prop sun shadow variants of the two shading pipelines (set 4 = TLAS); null without ray query
    mc2vk::OwnedShaderModule vegShadeSunFrag;
    mc2vk::OwnedPipeline vegetationSunPipe, vegetationSunFringePipe;
    // Ground grass blades (grass_tuft.*): drawn from the lists of grass_prep; the depth pass has no fragment stage.
    mc2vk::OwnedShaderModule grassVert, grassFrag, grassSunFrag, grassShadowVert, grassShadowFrag, grassShadowSunFrag;
    mc2vk::OwnedPipeline grassDepthPipe, grassPipe, grassSunPipe, grassShadowPipe, grassShadowSunPipe;   // shadow: near blades laid on the ground, darkening it
    mc2vk::GrassShadowMask grassShadowMask;
    bool grassTried = false, grassReady = false;   // built by ensure_grass on the first mission that grows grass
    mc2vk::rt::RayQuerySet sunSets[mc2vk::kMaxFramesInFlight];
    bool sunReady = false;
    mc2vk::OwnedShaderModule vegVert;        // vfx_vegetation.vert: reads the GPU cull's survivor list
    mc2vk::OwnedPipelineLayout vegLayout;    // set 0 ring, set 1 atlas page, set 2 the vegetation state's draw set
    mc2vk::OwnedPipeline oneOnePipe;  // GL OneOne: (ONE, ONE), alpha ignored
    mc2vk::OwnedPipeline oneAlphaPipe, oneInvAlphaPipe, opaquePipe;
    bool indexed = false;
    mc2vk::OwnedShaderModule indexedVert, indexedFrag;
    mc2vk::OwnedDescriptorSetLayout indexedDsl;
    mc2vk::OwnedDescriptorPool indexedPool;
    VkDescriptorSet indexedSet[kVfxSlots]{};
    mc2vk::OwnedPipelineLayout indexedLayout;
    mc2vk::OwnedPipeline indexedPipes[5];   // [0] premultiplied fold of modes 0/1/2/5, [3] opaque, [4] ONE/SRC_ALPHA
    mc2vk::OwnedCommandPool cpool[kVfxSlots];   // per-slot pools: vkResetCommandPool instead of per-cb reset
    VkCommandBuffer  cbuf[kVfxSlots] = {};   // one per slot
    uint64_t         ticket[kVfxSlots] = {};   // timeline value of the slot's last submit (0 = never submitted)
    uint64_t         vegTicket[mc2vk::kMaxFramesInFlight] = {};        // timeline value of the last vegetation submit per engine frame slot (its buffer set is per frame slot)
    uint64_t         slotFrame = ~static_cast<uint64_t>(0);   // engine frame of callInFrame
    uint32_t         callInFrame = 0;

    int  w = 0, h = 0;
    unsigned long long sceneGen = 0;   // shared scene targets the borrowed pointers belong to
    bool inited = false;
    bool disabled = false;
};

void setFallback(const char* reason);
void vlog(const char* fmt, ...);
std::string spv_dir();
VkShaderModule load_spv(VkDevice device, std::string_view path);
uint32_t take_slot(VfxIsland* s, mc2vk::VulkanContext& ctx);
void write_ring_bindings(VfxIsland* s, uint32_t par, VkBuffer buf, VkDeviceSize range);
std::optional<VkDescriptorSet> get_page(VfxIsland* s, uint32_t handle, uint32_t par);
mc2vk::OwnedPipeline make_pipeline(VfxIsland* s, int w, int h, bool additive, bool oneOne = false, bool vegetation = false, unsigned tubeMode = 0, bool indexed = false, bool depthOnly = false, bool fringe = false, bool sunShadow = false);
void ensure_grass(VfxIsland* s, int w, int h);
VfxIsland* acquire_island(int w, int h);
void fill_frame_params(void* dst, const float* worldToClipGL, const float* camRight, const float* camUp, int w, int h);
bool prepare_shadow_descriptors(VfxIsland* s, uint32_t par);

}  // namespace mc2vfx
