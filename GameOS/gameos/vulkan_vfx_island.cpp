#include "mission_environment_gpu.h"
#include "hitch_stats.h"
#include "mc2fmt.h"
#include "diagnostic_trace.h"
#include "visual_tuning_profile.h"
#include "../../mclib/camera.h"
#include "../../RenderCore/EngineView.h"
// vulkan_vfx_island.cpp â€” VK-FIELD-VFX-1.
//
// Renders the GPU-particle billboard stream into the SHARED scene GBuffer color0
// as translucent, depth-tested (reverse-Z GEQUAL, NO depth write) colored soft
// billboards, so weapon fire (tracers / muzzle flashes / impact glows) survives
// the MC2_VK_SHARED_GBUFFER umbrella. Structurally a thin water island: it borrows
// the shared engine VK device + the same shared color0/normal/depth VkImageResources
// the terrain/water islands co-write, LOADs them, blends the particle billboards on
// top honoring the shared depth, and STOREs â€” no offscreen target, no composite, no
// GL<->VK interop.
//
// SCOPE (honest): textured â€” each group samples its sprite page (imported once per
// gos texture handle from the texels the GL path uploads) times the per-particle
// tint. Two blend pipelines (alpha + additive) mirror the GL particle bridge's
// per-group blend. Native geometry also covers tube ribbons and effect meshes.
// Built with the Vulkan renderer.



#include <volk.h>
#include "Gates/gate.h"
#include "vk_render_pass_timer.h"
#include "vk_gpu_profile.h"   // VK-GPU-ZONES: MC2_VK_GPU_SCOPE
#include "Gates/gate_cold.h"   // str<>()
#include "Gates/preferences_values.h"   // runtimePreferences().useShadows

#include <vk_mem_alloc.h>

#include "vk_image_resource.h"
#include "vk_island_util.h"
#include "vk_pipeline_registry.h"
#include "vk_owned.h"
#include "vulkan_context.h"
#include "grass_shadow_mask.h"
#include "vk_dynamic_rendering.h"
#define MC2_VULKAN_SHARED_SCENE_COLOR_IMPL_ISLAND
#include "vulkan_shared_scene_color.h"
#define MC2_VULKAN_SHARED_SCENE_DEPTH_IMPL_ISLAND
#include "vulkan_shared_scene_depth.h"
#include "vk_shared_gbuffer_gate.h"
#include "vulkan_vfx_island.h"
#include "gos_postprocess.h"
#include "vulkan_vfx_island_algo.h"
#include "vulkan_vfx_geometry.h"
#include "vfx_draw_plan.h"
#include "vfx_native_batch.h"
#include "vk_barrier_batch_vk.h"
#include "../../code/missile_salvo_gpu.h"
#include "../../mclib/fx/fx_render.h"
#include "vk_desc_write_cache.h"
#include "vulkan_mover_shadow.h"
#include "vulkan_shadow_island_live.h"
#include "texture_decode.h"
#include "../../RenderCore/KtxLoader.h"
#include "ui_texture.h"
#include "vk_texture_residency.h"
#include "vk_vegetation_state.h"
#include "gos_vegetation.h"
#include "vk_vegetation_ground.h"
#include "vk_rt_descriptors.h"
#include "vk_rt_scene.h"

#include <tracy/Tracy.hpp>   // VK-ISLAND-TRACY-1: per-frame CPU attribution zones

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cstdint>
#include <cstddef>   // offsetof (M2 layout asserts)
#include <memory>
#include <optional>
#include <cmath>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>
#include "../../mclib/battle_bench_wait.h"

extern uint32_t g_mc2RenderFrame;

namespace {

// â”€â”€ Health snapshot (mirrors the water island's; stderr summary at destroy) â”€â”€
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
VfxIslandHealth g_health;
std::shared_ptr<const mc2tex::TextureArrayCpu> vegetationAtlas;

void setFallback(const char* reason) {
    std::strncpy(g_health.fallbackReason, reason ? reason : "",
                 sizeof(g_health.fallbackReason) - 1);
    g_health.fallbackReason[sizeof(g_health.fallbackReason) - 1] = '\0';
}

void vlog(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vk_island_util::vlogv("[VK_VFX] ", fmt, ap);
    va_end(ap);
}

std::string spv_dir() { return vk_island_util::spvDir(); }

VkShaderModule load_spv(VkDevice device, std::string_view path) {
    return vk_island_util::loadSpv(device, path, vlog);
}

// std140 UBO mirror â€” LOCKSTEP with vfx_particle.vert.slang (VfxVsParams).
struct VfxVsParams {
    float worldToClipGL[16];  // column_major; SAME raw 16 floats as GL GL_FALSE upload   (off 0)
    float camRight[4];        // xyz + pad   (off 64)
    float camUp[4];           // xyz + pad   (off 80)
};
static_assert(sizeof(VfxVsParams) == 96, "VfxVsParams std140 size (vfx_particle.vert.slang)");
static_assert(offsetof(VfxVsParams, camRight) == 64 && offsetof(VfxVsParams, camUp) == 80, "VfxVsParams offsets");

// Push constants: the group's atlas sub-rect â€” LOCKSTEP with VfxGroupPush in vfx_particle.vert.slang.
struct VfxGroupPush {
    float    uvOffset[2];
    float    uvSize[2];
    uint32_t atlasColumns;
    uint32_t blendMode;
};
static_assert(sizeof(VfxGroupPush) == 24, "VfxGroupPush push-constant size (vfx_particle.vert.slang)");
static_assert(offsetof(VfxGroupPush, uvSize) == 8 && offsetof(VfxGroupPush, atlasColumns) == 16 && offsetof(VfxGroupPush, blendMode) == 20);
static_assert(offsetof(VfxGeometryVertex, pad0) == 12);

// std430 Group in vfx_particle.vert.slang; the record's unused pad at byte 12 selects it.
struct VfxIndexedGroup {
    VfxGroupPush draw;
    uint32_t page;
    uint32_t blend = 0;   // island blend mode; the fragment shader applies the premultiplied fold weights
};
static_assert(sizeof(VfxIndexedGroup) == 32 && offsetof(VfxIndexedGroup, page) == 24 && offsetof(VfxIndexedGroup, blend) == 28);

constexpr uint32_t kSpritePagesPerPool = 64;   // sprite pages per pool of the descriptor chain; a mission that needs more grows it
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

namespace salvo = mc2::missile_model::gpu;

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

// The compute layout is private to salvo expansion. The graphics VFX sets keep their existing layout.
bool SalvoCompute::init(VkDevice device) {
    if (attempted) return sets.front() != VK_NULL_HANDLE;
    attempted = true;
    constexpr VkDescriptorType kStorage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr VkDescriptorType kImage = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    constexpr VkDescriptorType kSampler = VK_DESCRIPTOR_TYPE_SAMPLER;
    constexpr VkShaderStageFlags kCompute = VK_SHADER_STAGE_COMPUTE_BIT;
    constexpr VkDescriptorSetLayoutBinding bindings[] = {
        {0, kStorage, 1, kCompute, nullptr}, {1, kStorage, 1, kCompute, nullptr},
        {2, kStorage, 1, kCompute, nullptr}, {3, kStorage, 1, kCompute, nullptr},
        {4, kStorage, 1, kCompute, nullptr}, {6, kImage, 1, kCompute, nullptr},
        {7, kSampler, 1, kCompute, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = static_cast<uint32_t>(std::size(bindings));
    dl.pBindings = bindings;
    if (!mc2vk::create(descriptors, device, [&](auto* out) { return vkCreateDescriptorSetLayout(device, &dl, nullptr, out); }))
        return false;

    const auto setLayout = descriptors.get();
    const VkPushConstantRange push{kCompute, 0, sizeof(salvo::SalvoGpuParams)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &setLayout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    if (!mc2vk::create(layout, device, [&](auto* out) { return vkCreatePipelineLayout(device, &pl, nullptr, out); }))
        return false;

    const mc2vk::OwnedShaderModule shader(device, load_spv(device, spv_dir() + "salvo_expand.comp.spv"));
    if (!shader) return false;
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = shader.get();
    cp.stage.pName = "main";
    cp.layout = layout.get();
    if (!mc2vk::create(pipeline, device, [&](auto* out) { return mc2vk::infra::compute(device, VK_NULL_HANDLE, 1, &cp, nullptr, out); }))
        return false;

    constexpr VkDescriptorPoolSize sizes[] = {{kStorage, kVfxSlots * 5}, {kImage, kVfxSlots}, {kSampler, kVfxSlots}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kVfxSlots;
    dp.poolSizeCount = static_cast<uint32_t>(std::size(sizes));
    dp.pPoolSizes = sizes;
    if (!mc2vk::create(pool, device, [&](auto* out) { return vkCreateDescriptorPool(device, &dp, nullptr, out); }))
        return false;

    std::array<VkDescriptorSetLayout, kVfxSlots> layouts;
    layouts.fill(setLayout);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool.get();
    alloc.descriptorSetCount = kVfxSlots;
    alloc.pSetLayouts = layouts.data();
    if (MC2_VK_ALLOC_SETS(device, &alloc, sets.data()) == VK_SUCCESS) return true;
    sets.fill(VK_NULL_HANDLE);
    return false;
}

// The slot for this call: the engine frame slot picks a group, the call index within the frame picks the member (extra calls reuse the last member).
uint32_t take_slot(VfxIsland* s, mc2vk::VulkanContext& ctx) {
    const auto fc = ctx.frameContext();
    if (s->slotFrame != fc.frame) { s->slotFrame = fc.frame; s->callInFrame = 0; }
    const uint32_t call = std::min(s->callInFrame++, kVfxCallsPerFrame - 1);
    return fc.slot * kVfxCallsPerFrame + call;
}

// The ring bindings of one parity set: 0 = frame constants (uniform, explicit range), 1 = particles (storage, the ring's dynamic range).
void write_ring_bindings(VfxIsland* s, uint32_t par, VkBuffer buf, VkDeviceSize range) {
    if (buf == VK_NULL_HANDLE || s->set[par] == VK_NULL_HANDLE) return;
    if (s->ringBound[par][0] != buf) {
        mc2vk::writeDynamicBinding(s->device, s->set[par], 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, buf, sizeof(VfxVsParams));
        s->ringBound[par][0] = buf;
    }
    if (s->ringBound[par][1] != buf) {
        mc2vk::writeDynamicBinding(s->device, s->set[par], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, buf, range);
        s->ringBound[par][1] = buf;
    }
}

uint64_t white_texture_id(mc2vk::VulkanContext& ctx) {
    static const auto white = std::make_shared<const std::vector<uint8_t>>(4, 255u);
    return ctx.textures().legacyUiId(0, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, white);
}

// Resolve after this parity's ticket retires. New/changed pages keep the other flight untouched.
std::optional<VkDescriptorSet> get_page(VfxIsland* s,uint32_t handle,uint32_t par) {
    if (handle==kVfxVegetationAtlas && s->vegetationSampler && mc2vk::infra::materialBiasStale(s->vegBias)) {   // FSR/AA resolve state changed
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        mc2vk::infra::materialSampler(sci);
        VkPhysicalDeviceProperties vegetationProps{};
        vkGetPhysicalDeviceProperties(s->phys, &vegetationProps);
        sci.anisotropyEnable = mc2vk::profile::featureEnabled(mc2vk::getOrCreateEngineVulkanContext().profile(), "samplerAnisotropy") ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = std::min(8.0f, vegetationProps.limits.maxSamplerAnisotropy);
        mc2vk::OwnedSampler fresh;
        if (mc2vk::create(fresh, s->device, [&](VkSampler* o) { return vkCreateSampler(s->device, &sci, nullptr, o); })) {
            mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->vegetationSampler));
            s->vegetationSampler = std::move(fresh);
            s->vegBias = sci.mipLodBias;
            ++s->vegGen;
            mc2vk::bumpDescEpoch();
        }
    }
    if (handle==0xffffffffu) return std::nullopt;
    auto& ctx=mc2vk::getOrCreateEngineVulkanContext();
    uint64_t id=0;
    if (handle==kVfxVegetationAtlas) {
        if (!vegetationAtlas) return std::nullopt;
        if (s->loadedVegetation != vegetationAtlas) {
            RenderCore::KtxImage image;
            image.width = static_cast<int>(vegetationAtlas->width); image.height = static_cast<int>(vegetationAtlas->height);
            image.vkFormat = vegetationAtlas->vkFormat; image.mipCount = static_cast<int>(vegetationAtlas->levels.size());
            image.isCompressed = image.vkFormat == mc2tex::kVkFormatBc7Unorm;
            image.blockSizeBytes = image.isCompressed ? 16 : 0;
            for (const auto& level : vegetationAtlas->levels) {
                image.mipByteOffsets.push_back(image.pixels.size());
                image.pixels.insert(image.pixels.end(), level.begin(), level.end());
            }
            RenderCore::TextureKey key;
            key.source = RenderCore::makeTextureSourceId("vegetation:P2", "cards",
                RenderCore::textureContentHash(image.pixels.data(), image.pixels.size()));
            key.format = image.vkFormat; key.hints = gosHint_MipmapFilter0;
            const uint32_t width = vegetationAtlas->width, height = vegetationAtlas->height;
            const int vegMips = image.mipCount;
            s->vegetationTexture = ctx.textures().acquire(key, std::make_shared<const RenderCore::KtxImage>(std::move(image)), {width, height, width, height}, 8, true);
            if (!s->vegetationTexture) return std::nullopt;
            s->loadedVegetation = vegetationAtlas;
            vlog("vegetation_cards layers=8 mips=%d depth_write=1 cutoff=0.5", vegMips);
        }
        id = RenderCore::uiTextureId(s->vegetationTexture.get());
    } else if (handle==0) {
        id=white_texture_id(ctx);
    } else id=gos_GetUiTextureId(handle);
    if (!id) return std::nullopt;
    auto it=s->pages.find(id);
    if (it==s->pages.end()) {
        SpritePage page;
        VkDescriptorSetLayout layouts[kVfxSlots]; for (auto& l : layouts) l=s->spriteDsl.get();
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorSetCount=kVfxSlots;alloc.pSetLayouts=layouts;
        if (MC2_VK_ALLOC_SETS_CHAIN(s->spritePool,alloc,page.set)!=VK_SUCCESS) return std::nullopt;
        const auto [cachedIt, inserted] = s->pages.emplace(id,page);
        it=cachedIt;
        vlog("sprite page identity: source=%u texture=%llu (%zu, pools=%zu).",handle,static_cast<unsigned long long>(id),s->pages.size(),s->spritePool.length());
    }
    auto& [pageId, page]=*it;
    // Invalid/missing pages get the visible placeholder; eventual uploads change this view.
    const VkImageView view=ctx.textures().view(RenderCore::uiTextureHandle(id));
    const bool vegStale = handle==kVfxVegetationAtlas && s->vegBoundGen[par]!=s->vegGen;
    if (page.bound[par]!=view || vegStale) {
        if (handle==kVfxVegetationAtlas) s->vegBoundGen[par]=s->vegGen;
        const VkDescriptorImageInfo image{handle==kVfxVegetationAtlas ? s->vegetationSampler.get() : s->samp.get(),view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=page.set[par];write.dstBinding=0;write.descriptorCount=1;
        write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&image;
        vkUpdateDescriptorSets(s->device,1,&write,0,nullptr);page.bound[par]=view;
    }
    return page.set[par];
}

auto with_vfx_pipeline(const VfxIsland* s, [[maybe_unused]] int w, [[maybe_unused]] int h, bool additive, bool oneOne, bool vegetation,
        unsigned tubeMode, bool indexed, bool depthOnly, bool fringe, bool sunShadow, const auto& use) {
    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;  // procedural
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = vegetation ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE;   // double-sided
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    // reverse-Z GEQUAL depth TEST, NO write (translucent) â€” matches the GL particle bridge.
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    // Vegetation cores establish depth before shading; fractional edges blend afterwards without depth writes.
    ds.depthWriteEnable = ((vegetation && depthOnly) || (!vegetation && tubeMode == 3)) ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = vegetation && !fringe ? (depthOnly ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_EQUAL) : VK_COMPARE_OP_GREATER_OR_EQUAL;
    // color0: straight-alpha (FS emits straight rgb,a; src-alpha factor premults in HW).
    //   alpha    = SRC_ALPHA / ONE_MINUS_SRC_ALPHA  (GL alpha groups)
    //   additive = SRC_ALPHA / ONE                  (GL additive groups)
    VkPipelineColorBlendAttachmentState cba[2]{};
    cba[0].blendEnable = ((vegetation && !fringe) || tubeMode == 3) ? VK_FALSE : VK_TRUE;
    cba[0].srcColorBlendFactor = oneOne ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    cba[0].dstColorBlendFactor = additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba[0].colorBlendOp = VK_BLEND_OP_ADD;
    cba[0].srcAlphaBlendFactor = oneOne ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    cba[0].dstAlphaBlendFactor = additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    if (tubeMode == 4 || tubeMode == 5) {
        cba[0].srcColorBlendFactor = cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba[0].dstColorBlendFactor = cba[0].dstAlphaBlendFactor =
            tubeMode == 4 ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    if (indexed && tubeMode == 0) {   // premultiplied fold of modes 0/1/2/5: the fragment shader weights rgb and alpha per record
        cba[0].srcColorBlendFactor = cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba[0].dstColorBlendFactor = cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    cba[0].alphaBlendOp = VK_BLEND_OP_ADD;
    cba[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    cba[1].blendEnable = VK_FALSE;   // shared normal target left untouched
    cba[1].colorWriteMask = vegetation && !fringe ? cba[0].colorWriteMask : 0;
    if (depthOnly) cba[0].colorWriteMask = cba[1].colorWriteMask = 0;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 2; cb.pAttachments = cba;
    VkPipelineViewportStateCreateInfo vps{};   // viewport and scissor are dynamic (setSceneViewport): no window size in the pipeline
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vegetation ? s->vegVert.get() : s->vert.get(); stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = vegetation ? (depthOnly ? s->vegFrag.get() : sunShadow ? s->vegShadeSunFrag.get() : s->vegShadeFrag.get()) : s->frag.get(); stages[1].pName = "main";
    if (indexed) { stages[0].module = s->indexedVert.get(); stages[1].module = s->indexedFrag.get(); }
    const bool tuft = vegetation && tubeMode == 1;
    if (vegetation && tubeMode == 2) {   // ground grass shadow, into its own mask: the darkest one counts
        ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        cba[0].blendEnable = VK_TRUE;
        cba[0].colorBlendOp = cba[0].alphaBlendOp = VK_BLEND_OP_MIN;
        cba[1].colorWriteMask = 0;
        stages[0].module = s->grassShadowVert.get(); stages[1].module = (sunShadow ? s->grassShadowSunFrag : s->grassShadowFrag).get();
    }
    if (tuft) { stages[0].module = s->grassVert.get(); stages[1].module = sunShadow ? s->grassSunFrag.get() : s->grassFrag.get(); }
    const VkBool32 vegetationModes[]{depthOnly ? VK_TRUE : VK_FALSE, fringe ? VK_TRUE : VK_FALSE, s->debugViewBuilt ? VK_TRUE : VK_FALSE};
    const VkSpecializationMapEntry vegetationEntries[]{{0, 0, sizeof(VkBool32)}, {1, sizeof(VkBool32), sizeof(VkBool32)}, {2, 2 * sizeof(VkBool32), sizeof(VkBool32)}};
    const VkSpecializationInfo vegetationSpec{3, vegetationEntries, sizeof(vegetationModes), vegetationModes};
    const VkBool32 deferStaticShadow = mc2::gate::get<"MC2_VFX_DEFER_STATIC_SHADOW">() ? VK_TRUE : VK_FALSE;
    const VkSpecializationMapEntry staticShadowEntry{0, 0, sizeof(deferStaticShadow)};
    const VkSpecializationInfo staticShadowSpec{1, &staticShadowEntry, sizeof(deferStaticShadow), &deferStaticShadow};
    stages[1].pSpecializationInfo = vegetation ? &vegetationSpec : &staticShadowSpec;
    VkGraphicsPipelineCreateInfo gp{};
    gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp.stageCount = tuft && depthOnly ? 1 : 2; gp.pStages = stages;
    gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia;
    const VkDynamicState dynViewport[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};   // temporal AA jitters the viewport per frame
    VkPipelineDynamicStateCreateInfo dyns{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyns.dynamicStateCount = 2; dyns.pDynamicStates = dynViewport;
    gp.pDynamicState = &dyns;
    gp.pViewportState = &vps; gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb;
    const VkPipelineRenderingCreateInfo sceneRendering = mc2vk::dynrender::pipelineInfo(2, vegetation && tubeMode == 2 ? mc2vk::GrassShadowMask::kFormats : s->sceneFmts, s->sceneDepthFmt);
    gp.pNext = &sceneRendering;
    gp.layout = vegetation ? s->vegLayout.get() : s->playout.get(); gp.renderPass = VK_NULL_HANDLE; gp.subpass = 0;
    if (indexed) gp.layout = s->indexedLayout.get();
    return use(gp);
}

mc2vk::OwnedPipeline make_pipeline(VfxIsland* s, int w, int h, bool additive, bool oneOne = false, bool vegetation = false, unsigned tubeMode = 0, bool indexed = false, bool depthOnly = false, bool fringe = false, bool sunShadow = false) {
    return with_vfx_pipeline(s, w, h, additive, oneOne, vegetation, tubeMode, indexed, depthOnly, fringe, sunShadow,
        [&](const VkGraphicsPipelineCreateInfo& gp) -> mc2vk::OwnedPipeline {
            mc2vk::OwnedPipeline pipe;
            if (!mc2vk::create(pipe, s->device, [&](auto* out) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &gp, nullptr, out); })) {
                vlog("mc2vk::infra::graphics(%s) failed.", additive ? "additive" : "alpha");
                return {};
            }
            mc2vk::nameObject(s->device, pipe.get(), additive ? "vfx.pipe.additive" : "vfx.pipe.alpha");
            return pipe;
        });
}

struct ParticleBlend {
    const char* name;
    mc2vk::OwnedPipeline VfxIsland::* pipe;
    bool additive;
    bool oneOne;
    unsigned tubeMode;
};

// Blend indexes match VfxDrawGroup::additive and vfx_particle.vert.slang.
constexpr ParticleBlend kParticleBlends[]{
    {"particle-alpha", &VfxIsland::alphaPipe, false, false, 0},
    {"particle-additive", &VfxIsland::addPipe, true, false, 0},
    {"particle-one-one", &VfxIsland::oneOnePipe, true, true, 0},
    {"particle-opaque", &VfxIsland::opaquePipe, false, false, 3},
    {"particle-one-alpha", &VfxIsland::oneAlphaPipe, false, false, 4},
    {"particle-one-inv-alpha", &VfxIsland::oneInvAlphaPipe, false, false, 5},
};
struct IndexedBlend { unsigned mode; const char* name; };
constexpr IndexedBlend kIndexedBlends[]{
    {0, "indexed-premultiplied"}, {3, "indexed-opaque"}, {4, "indexed-one-alpha"},
};

// The non-indexed pipeline set draws only when native indexed geometry is present or a call exceeds the page table, but every member is still built at
// mission load (init_island) so no first draw compiles one; this accessor is the lazy fallback.
mc2vk::OwnedPipeline& plain_pipe(VfxIsland* s, uint32_t additive) {
    const auto& blend = kParticleBlends[additive < std::size(kParticleBlends) ? additive : 0u];
    auto& p = s->*blend.pipe;
    if (!p) p = make_pipeline(s, s->w, s->h, blend.additive, blend.oneOne, false, blend.tubeMode);
    return p;
}
bool ensure_plain_pipes(VfxIsland* s) {
    for (uint32_t mode = 0; mode < std::size(kParticleBlends); ++mode) if (!plain_pipe(s, mode)) return false;
    return true;
}

VkResult create_particle_layout(VkDevice device, VkDescriptorSetLayout* out) {
    VkDescriptorSetLayoutBinding b[7]{};
    b[0].binding = 0; b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    b[0].descriptorCount = 1; b[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    b[1].binding = 1; b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    b[1].descriptorCount = 1; b[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    b[2].binding = 17; b[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[2].descriptorCount = 1; b[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    b[3].binding = 24; b[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[3].descriptorCount = 1; b[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    b[4].binding = 25; b[4].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    b[4].descriptorCount = 1; b[4].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    b[5] = {26, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[6].binding = 27; b[6].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    b[6].descriptorCount = 1; b[6].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 7; lci.pBindings = b;
    return vkCreateDescriptorSetLayout(device, &lci, nullptr, out);
}

VkResult create_sprite_layout(VkDevice device, VkDescriptorSetLayout* out) {
    VkDescriptorSetLayoutBinding sb{};
    sb.binding = 0; sb.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sb.descriptorCount = 1; sb.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo slci{};
    slci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    slci.bindingCount = 1; slci.pBindings = &sb;
    return vkCreateDescriptorSetLayout(device, &slci, nullptr, out);
}

VkResult create_indexed_layout(VkDevice device, VkDescriptorSetLayout* out) {
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSpritePagesPerPool, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo ilci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ilci.bindingCount = 2; ilci.pBindings = bindings;
    return vkCreateDescriptorSetLayout(device, &ilci, nullptr, out);
}

VkResult create_vfx_layout(VkDevice device, VkDescriptorSetLayout particles, VkDescriptorSetLayout pages,
        VkDescriptorSetLayout sprite, VkDescriptorSetLayout ground, VkPipelineLayout* out) {
    const VkDescriptorSetLayout sets[]{particles, pages, sprite, ground};
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(VfxGroupPush)};
    VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    ci.setLayoutCount = static_cast<uint32_t>(std::size(sets));
    ci.pSetLayouts = sets;
    ci.pushConstantRangeCount = 1;
    ci.pPushConstantRanges = &push;
    return vkCreatePipelineLayout(device, &ci, nullptr, out);
}

bool supports_indexed_vfx(const mc2vk::VulkanContext& ctx) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &props);
    return mc2vk::profile::featureEnabled(ctx.profile(), "shaderSampledImageArrayNonUniformIndexing") &&
        props.limits.maxPerStageDescriptorSamplers >= kSpritePagesPerPool + 7 &&
        props.limits.maxPerStageDescriptorSampledImages >= kSpritePagesPerPool + 7;
}

bool init_island(VfxIsland* s, int w, int h) {
    s->w = w; s->h = h; s->sceneGen = mc2SharedSceneColorGeneration();
    ++g_health.attempted;

    if (!mc2vk::ensureEngineVulkanContext()) { setFallback("engine_vk_context_birth_failed"); return false; }
    mc2vk::VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (!ctx.valid()) { setFallback("engine_vk_context_not_valid"); return false; }
    s->instance = ctx.instance(); s->phys = ctx.physicalDevice(); s->device = ctx.device();
    s->queue = ctx.graphicsQueue(); s->gfxFamily = ctx.graphicsFamily(); s->allocator = ctx.allocator();
    if (s->device == VK_NULL_HANDLE || s->allocator == VK_NULL_HANDLE) {
        setFallback("engine_vk_device_or_allocator_null"); return false;
    }
    g_health.vulkanAvailable = 1;
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(s->phys, &props);
        std::strncpy(g_health.deviceName, props.deviceName, sizeof(g_health.deviceName) - 1);
    }

    // Borrow the shared scene GBuffer (color0 + normal + depth). Not ready => decline.
    s->sColorRes  = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
    s->sNormalRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
    s->sDepthRes  = mc2SharedSceneDepthGetResource();
    if (!s->sColorRes || !s->sNormalRes || !s->sDepthRes) { setFallback("shared_gbuffer_not_ready"); return false; }
    // Not-ready guard: struct present but view/format not yet valid (boot warmup race).
    if (s->sColorRes->view.get() == VK_NULL_HANDLE || s->sColorRes->format == VK_FORMAT_UNDEFINED ||
        s->sNormalRes->view.get() == VK_NULL_HANDLE || s->sDepthRes->view.get() == VK_NULL_HANDLE ||
        s->sDepthRes->format == VK_FORMAT_UNDEFINED) {
        setFallback("shared_gbuffer_views_not_ready"); return false;
    }

    // Scene pass (VK_KHR_dynamic_rendering, no VkRenderPass/VkFramebuffer): color0 (LOAD, blend, STORE) + normal (LOAD, STORE, writemask 0) + depth (LOAD,
    // GEQUAL test, NO write, STORE unchanged). The pipelines carry these formats; the passes record sceneLoadBarrier (the old external dependency).
    s->sceneFmts[0] = s->sColorRes->format; s->sceneFmts[1] = s->sNormalRes->format; s->sceneDepthFmt = s->sDepthRes->format;

    // Descriptor set: UBO(0, vert) + particle SSBO(1, vert).
    {
        if (!mc2vk::create(s->dsl, s->device, [&](VkDescriptorSetLayout* o) { return create_particle_layout(s->device, o); })) { vlog("vkCreateDescriptorSetLayout failed."); return false; }
        VkDescriptorPoolSize sizes[4]{};
        sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; sizes[0].descriptorCount = kVfxSlots;
        sizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC; sizes[1].descriptorCount = kVfxSlots;
        sizes[2].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; sizes[2].descriptorCount = 2 * kVfxSlots;
        sizes[3].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; sizes[3].descriptorCount = 3 * kVfxSlots;
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = kVfxSlots; pci.poolSizeCount = 4; pci.pPoolSizes = sizes;
        if (!mc2vk::create(s->pool, s->device, [&](VkDescriptorPool* o) { return vkCreateDescriptorPool(s->device, &pci, nullptr, o); })) { vlog("vkCreateDescriptorPool failed."); return false; }
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        VkDescriptorSetLayout dslHandles2[kVfxSlots]; for (auto& l : dslHandles2) l = s->dsl.get();
        dsai.descriptorPool = s->pool.get(); dsai.descriptorSetCount = kVfxSlots; dsai.pSetLayouts = dslHandles2;
        if (MC2_VK_ALLOC_SETS(s->device, &dsai, s->set) != VK_SUCCESS) { vlog("vkAllocateDescriptorSets failed."); return false; }
    }

    // Pipelines (alpha + additive).
    {
        s->vert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_particle.vert.spv"));
        s->frag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_particle.frag.spv"));
        if (GosVegetation::isEnabled()) {
            s->vegFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_vegetation.frag.spv"));
            s->vegShadeFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_vegetation_shade.frag.spv"));
        }
        if (!s->vert || !s->frag || (GosVegetation::isEnabled() && (!s->vegFrag || !s->vegShadeFrag))) { setFallback("spv_load_failed"); return false; }
        // Sprite pages: set 1 = one combined sampler (LINEAR, no mips -- the FS samples level 0 like the GL path).
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        if (!mc2vk::create(s->samp, s->device, [&](VkSampler* o) { return vkCreateSampler(s->device, &sci, nullptr, o); })) { vlog("vkCreateSampler failed."); return false; }
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        mc2vk::infra::materialSampler(sci);
        s->vegBias = sci.mipLodBias;
        VkPhysicalDeviceProperties vegetationProps{};
        vkGetPhysicalDeviceProperties(s->phys, &vegetationProps);
        sci.anisotropyEnable = mc2vk::profile::featureEnabled(ctx.profile(), "samplerAnisotropy") ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = std::min(8.0f, vegetationProps.limits.maxSamplerAnisotropy);
        if (GosVegetation::isEnabled() && !mc2vk::create(s->vegetationSampler, s->device, [&](VkSampler* o) { return vkCreateSampler(s->device, &sci, nullptr, o); })) return false;

        if (!mc2vk::create(s->spriteDsl, s->device, [&](VkDescriptorSetLayout* o) { return create_sprite_layout(s->device, o); })) { vlog("vkCreateDescriptorSetLayout(sprite) failed."); return false; }
        // Sets are never freed one by one: the chain is reset as a whole at mission unload (mc2_vk_vfx_island_reset).
        VkDescriptorPoolSize spriteSize{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kVfxSlots * kSpritePagesPerPool };
        VkDescriptorPoolCreateInfo spci{};
        spci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        spci.maxSets = kVfxSlots * kSpritePagesPerPool; spci.poolSizeCount = 1; spci.pPoolSizes = &spriteSize;
        if (const VkResult r = s->spritePool.init(s->device, spci); r != VK_SUCCESS) { vlog("vkCreateDescriptorPool(sprite) failed result=%d.", static_cast<int>(r)); return false; }

        for (auto& lighting : s->groundLighting) if (!lighting.init(s->device)) return false;
        if (!mc2vk::create(s->playout, s->device, [&](auto* o) {
            return create_vfx_layout(s->device, s->dsl.get(), s->spriteDsl.get(), s->spriteDsl.get(), s->groundLighting[0].layout(), o);
        })) { vlog("vkCreatePipelineLayout failed."); return false; }
        if (GosVegetation::isEnabled()) {
            // Vegetation: its own vertex shader and a third descriptor set (the GPU-resident population and survivor list).
            mc2veg::State& veg = mc2veg::State::instance();
            if (!veg.ensureDrawLayout(ctx)) { setFallback("vegetation_draw_layout_failed"); return false; }
            s->vegVert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_vegetation.vert.spv"));
            if (!s->vegVert) { setFallback("spv_load_failed"); return false; }
            VkDescriptorSetLayout vegHandles[5] = { s->dsl.get(), s->spriteDsl.get(), veg.drawLayout(), s->groundLighting[0].layout(), VK_NULL_HANDLE };
            if (ctx.rt().rayQuery && vegetationProps.limits.maxBoundDescriptorSets >= 5) {
                s->sunReady = true;
                for (auto& sunSet : s->sunSets)
                    if (!sunSet.create(ctx, mc2vk::rt::kSunShadowBindings, 0, VK_SHADER_STAGE_FRAGMENT_BIT)) s->sunReady = false;
                if (s->sunReady) {
                    vegHandles[4] = s->sunSets[0].setLayout();
                    s->vegShadeSunFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_vegetation_shade_rt.frag.spv"));
                    if (!s->vegShadeSunFrag) return false;
                }
            }
            VkPipelineLayoutCreateInfo vlci{};
            vlci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            vlci.setLayoutCount = s->sunReady ? 5u : 4u; vlci.pSetLayouts = vegHandles;
            if (!mc2vk::create(s->vegLayout, s->device, [&](VkPipelineLayout* o) { return vkCreatePipelineLayout(s->device, &vlci, nullptr, o); })) { vlog("vkCreatePipelineLayout(vegetation) failed."); return false; }
        }
        s->debugViewBuilt = RenderCore::sceneDebugShaderActive();
        if (GosVegetation::isEnabled()) {
            s->vegetationPipe = make_pipeline(s, w, h, false, false, true);
            s->vegetationDepthPipe = make_pipeline(s, w, h, false, false, true, 0, false, true);
            s->vegetationFringePipe = make_pipeline(s, w, h, false, false, true, 0, false, false, true);
            if (s->sunReady) {
                s->vegetationSunPipe = make_pipeline(s, w, h, false, false, true, 0, false, false, false, true);
                s->vegetationSunFringePipe = make_pipeline(s, w, h, false, false, true, 0, false, false, true, true);
                if (!s->vegetationSunPipe || !s->vegetationSunFringePipe) { setFallback("pipeline_create_failed"); return false; }
            }
        }
        if (GosVegetation::isEnabled() && (!s->vegetationPipe || !s->vegetationDepthPipe || !s->vegetationFringePipe)) { setFallback("pipeline_create_failed"); return false; }

        s->indexed = supports_indexed_vfx(ctx);
        // Built at load on every device: a descriptor-indexed device otherwise compiled these inside the first frame that drew smoke or weapon fire (a 36 ms hitch).
        if (!ensure_plain_pipes(s)) { setFallback("pipeline_create_failed"); return false; }
        if (s->indexed) {
            s->indexedVert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_indexed.vert.spv"));
            s->indexedFrag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "vfx_indexed.frag.spv"));
            if (!s->indexedVert || !s->indexedFrag) return false;
            if (!mc2vk::create(s->indexedDsl, s->device, [&](VkDescriptorSetLayout* o) { return create_indexed_layout(s->device, o); })) return false;
            const VkDescriptorPoolSize sizes[] = {
                {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kVfxSlots * kSpritePagesPerPool},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kVfxSlots}};
            VkDescriptorPoolCreateInfo ipci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            ipci.maxSets = kVfxSlots; ipci.poolSizeCount = 2; ipci.pPoolSizes = sizes;
            if (!mc2vk::create(s->indexedPool, s->device, [&](VkDescriptorPool* o) { return vkCreateDescriptorPool(s->device, &ipci, nullptr, o); })) return false;
            VkDescriptorSetLayout layouts[kVfxSlots];
            for (auto& layout : layouts) layout = s->indexedDsl.get();
            VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            alloc.descriptorPool = s->indexedPool.get(); alloc.descriptorSetCount = kVfxSlots; alloc.pSetLayouts = layouts;
            if (MC2_VK_ALLOC_SETS(s->device, &alloc, s->indexedSet) != VK_SUCCESS) return false;
            if (!mc2vk::create(s->indexedLayout, s->device, [&](auto* o) {
                return create_vfx_layout(s->device, s->dsl.get(), s->indexedDsl.get(), s->spriteDsl.get(), s->groundLighting[0].layout(), o);
            })) return false;
            for (const auto& blend : kIndexedBlends) {
                s->indexedPipes[blend.mode] = make_pipeline(s, w, h, false, false, false, blend.mode, true);
                if (!s->indexedPipes[blend.mode]) return false;
            }
        }
    }

    // One command buffer per call and frame slot; reuse waits on its last timeline ticket.
    {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = 0;
        pci.queueFamilyIndex = s->gfxFamily;
        for (uint32_t i = 0; i < kVfxSlots; ++i) {
            if (!mc2vk::create(s->cpool[i], s->device, [&](VkCommandPool* o) { return vkCreateCommandPool(s->device, &pci, nullptr, o); })) { vlog("vkCreateCommandPool failed."); return false; }
            VkCommandBufferAllocateInfo cai{};
            cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cai.commandPool = s->cpool[i].get(); cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(s->device, &cai, &s->cbuf[i]) != VK_SUCCESS) { vlog("vkAllocateCommandBuffers failed."); return false; }
        }
    }

    s->inited = true;
    setFallback("");
    vlog("island initialized %dx%d (shared scene GBuffer co-write; procedural billboard VS; "
         "GEQUAL reverse-Z depth-test no-write; alpha+additive blend; textured sprite pages).", w, h);
    return true;
}

// Ground grass pipelines, made for the first mission that grows it. A failure costs the grass, never the island's other effects;
// a failed ray traced variant costs only that: the ordinary one draws in its place.
void ensure_grass(VfxIsland* s, int w, int h) {
    if (s->grassTried || !s->vegetationPipe || !GosVegetation::groundGrassActive()) return;
    s->grassTried = true;
    const auto load = [&](const char* file) { return mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + file)); };
    s->grassVert = load("grass_tuft.vert.spv");
    s->grassFrag = load("grass_tuft.frag.spv");
    if (s->sunReady) s->grassSunFrag = load("grass_tuft_rt.frag.spv");
    if (s->grassVert && s->grassFrag) {
        s->grassDepthPipe = make_pipeline(s, w, h, false, false, true, 1, false, true);
        s->grassPipe = make_pipeline(s, w, h, false, false, true, 1);
        if (s->grassSunFrag) s->grassSunPipe = make_pipeline(s, w, h, false, false, true, 1, false, false, false, true);
        s->grassReady = s->grassDepthPipe && s->grassPipe;
        if (s->grassReady && s->sunReady && !s->grassSunPipe) mc2::fmt::print_err("[VEG_GPU] ground grass: no ray traced pipeline, the ordinary one draws\n");
    }
    // Without its shadow the grass still draws.
    if (s->grassReady) {
        s->grassShadowVert = load("grass_shadow.vert.spv");
        s->grassShadowFrag = load("grass_shadow.frag.spv");
        if (s->sunReady) s->grassShadowSunFrag = load("grass_shadow_rt.frag.spv");
        if (s->grassShadowVert && s->grassShadowFrag) s->grassShadowPipe = make_pipeline(s, w, h, false, false, true, 2);
        if (s->grassShadowVert && s->grassShadowSunFrag) s->grassShadowSunPipe = make_pipeline(s, w, h, false, false, true, 2, false, false, false, true);
        if (!s->grassShadowMask.create(mc2vk::getOrCreateEngineVulkanContext(), static_cast<uint32_t>(w), static_cast<uint32_t>(h), s->sceneFmts, s->sceneDepthFmt)) {
            s->grassShadowPipe.reset(); s->grassShadowSunPipe.reset();
        }
        if (!s->grassShadowPipe || (s->sunReady && !s->grassShadowSunPipe)) mc2::fmt::print_err("[VEG_GPU] ground grass shadow pipeline unavailable\n");
    }
    if (!s->grassReady) mc2::fmt::print_err("[VEG_GPU] ground grass pipelines unavailable: no grass is drawn\n");
}

// The island lives in the engine context's slot: the context releases it ahead of the device whatever path ends the process. Returns the ready island,
// or nullptr when it is not available this frame (init failed, or an earlier failure disabled it).
VfxIsland* acquire_island(int w, int h) {
    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    std::unique_ptr<mc2vk::IslandState>& slot = slotCtx.islandSlot(mc2vk::IslandSlot::Vfx);
    if (slot) {
        const VfxIsland* parked = static_cast<const VfxIsland*>(slot.get());
        if (parked->w != w || parked->h != h || parked->sceneGen != mc2SharedSceneColorGeneration() ||
            (!parked->vegetationPipe && GosVegetation::isEnabled()) ||
            parked->debugViewBuilt != RenderCore::sceneDebugShaderActive()) slotCtx.retireIsland(mc2vk::IslandSlot::Vfx);
    }
    if (!slot) {
        auto fresh = std::make_unique<VfxIsland>();
        if (!init_island(fresh.get(), w, h)) {
            vlog("init failed (%s) -- VFX declined this frame.", g_health.fallbackReason);
            slotCtx.waitIdle("vfx_init_failure");   // objects made before the failure may have been submitted
            return nullptr;
        }
        slot = std::move(fresh);
    }
    VfxIsland* s = static_cast<VfxIsland*>(slot.get());
    if (s->disabled || !s->inited) return nullptr;
    ensure_grass(s, w, h);
    return s;
}

// The frame constants every VFX draw reads (set 0 binding 0). A missing camera basis defaults to the identity axes.
void fill_frame_params(void* dst, const float* worldToClipGL, const float* camRight, const float* camUp, int w, int h) {
    VfxVsParams up{};
    std::memcpy(up.worldToClipGL, worldToClipGL, sizeof(up.worldToClipGL));
    if (camRight) { up.camRight[0]=camRight[0]; up.camRight[1]=camRight[1]; up.camRight[2]=camRight[2]; }
    if (camUp)    { up.camUp[0]=camUp[0];       up.camUp[1]=camUp[1];       up.camUp[2]=camUp[2]; }
    else          { up.camUp[1]=1.0f; }
    if (!camRight) up.camRight[0]=1.0f;
    up.camRight[3] = 2.0f / static_cast<float>(w);
    up.camUp[3] = 2.0f / static_cast<float>(h);
    std::memcpy(dst, &up, sizeof(up));
}

// Both draw paths borrow current shadow resources only after this parity retires.
bool prepare_shadow_descriptors(VfxIsland* s, uint32_t par) {
    auto& rctx = mc2vk::getOrCreateEngineVulkanContext();
    const auto slice = rctx.frameAlloc(sizeof(EnvironmentUBO));
    if (!slice) return false;
    EnvironmentUBO environment;
    mc2::environment::fillGpu(visualTuning_environment(), mc2SceneLightScale(), environment,
        eye ? eye->currentLighting() : mc2::lighting::LightingState{},
        eye ? eye->bakeReferenceLighting() : mc2::lighting::LightingState{});
    std::memcpy(slice.ptr, &environment, sizeof(environment));
    const VkDescriptorBufferInfo info{slice.buffer, slice.offset, sizeof(environment)};
    VkWriteDescriptorSet envWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    envWrite.dstSet = s->set[par]; envWrite.dstBinding = 26; envWrite.descriptorCount = 1;
    envWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; envWrite.pBufferInfo = &info;
    vkUpdateDescriptorSets(s->device, 1, &envWrite, 0, nullptr);
    mc2vk::noteDescWrites(1, 0);

    const auto fogSlice = rctx.frameAlloc(sizeof(EdgeFogParams));
    if (!fogSlice) return false;
    EdgeFogParams fog{};
    if (const auto* pp = getGosPostProcess()) pp->fillWorldFogParams(fog);
    std::memcpy(fogSlice.ptr, &fog, sizeof(fog));
    const VkDescriptorBufferInfo fogInfo{fogSlice.buffer, fogSlice.offset, sizeof(fog)};
    envWrite.dstBinding = 27; envWrite.pBufferInfo = &fogInfo;
    vkUpdateDescriptorSets(s->device, 1, &envWrite, 0, nullptr);

    if (!mc2vk::bindMoverShadowDescriptors(s->device,s->set[par],&s->moverStamp[par])) return false;
    // The white page is a valid fallback while the bake is pending. This set
    // has retired its prior submission, so changing borrowed views is safe.
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    const uint64_t whiteId = white_texture_id(ctx);
    if (!whiteId) return false;
    const VkImageView white = ctx.textures().view(RenderCore::uiTextureHandle(whiteId));
    if (!white) return false;
    const VkImageView mask = mc2_vk_shadow_island_bake_ready()
        ? reinterpret_cast<VkImageView>(mc2_vk_shadow_island_get_bake_mask_view()) : white;
    const VkDescriptorImageInfo image{s->samp.get(),mask,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    // Mask vs white is the view; whiteId keys a recycled white page.
    if (!s->maskStamp[par].needsWrite({mc2vk::descKeyWord(s->set[par]),mc2vk::descKeyWord(mask),mc2vk::descKeyWord(image.sampler),whiteId})) {
        mc2vk::noteDescWrites(0,1);
        return true;
    }
    mc2vk::noteDescWrites(1,0);
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet=s->set[par]; write.dstBinding=17; write.descriptorCount=1;
    write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo=&image;
    vkUpdateDescriptorSets(s->device,1,&write,0,nullptr);
    return true;
}

}  // namespace

void mc2vk::pipereg::enumerateVfx(const Environment& env, const VulkanContext& ctx, int w, int h,
        const warm::ShaderFn& shaders, std::vector<warm::RegistryRecipe>& out) {
    VfxIsland recipe;
    recipe.device = env.device;
    recipe.sceneFmts[0] = env.sceneColor;
    recipe.sceneFmts[1] = env.sceneNormal;
    recipe.sceneDepthFmt = env.sceneDepth;
    const auto load = [&](std::string_view name) {
        return mc2vk::OwnedShaderModule(env.device, vk_island_util::loadSpv(env.device, env.spvDir + std::string(name), nullptr));
    };
    recipe.vert = load("vfx_particle.vert.spv");
    recipe.frag = load("vfx_particle.frag.spv");
    if (!recipe.vert || !recipe.frag) return;
    mc2vk::OwnedDescriptorSetLayout ground;
    if (!mc2vk::create(recipe.dsl, env.device, [&](auto* h) { return create_particle_layout(env.device, h); }) ||
        !mc2vk::create(recipe.spriteDsl, env.device, [&](auto* h) { return create_sprite_layout(env.device, h); }) ||
        !mc2vk::create(ground, env.device, [&](auto* h) { return mc2veg::GroundLighting::makeLayout(env.device, false, false, h); })) return;
    if (!mc2vk::create(recipe.playout, env.device, [&](auto* h) {
        return create_vfx_layout(env.device, recipe.dsl.get(), recipe.spriteDsl.get(), recipe.spriteDsl.get(), ground.get(), h);
    })) return;
    for (const auto& blend : kParticleBlends) {
        with_vfx_pipeline(&recipe, w, h, blend.additive, blend.oneOne, false, blend.tubeMode, false, false, false, false,
            [&](const VkGraphicsPipelineCreateInfo& gp) { out.push_back({"vfx", blend.name, warm::captureGraphics(gp, shaders)}); });
    }

    if (!supports_indexed_vfx(ctx)) return;
    recipe.indexedVert = load("vfx_indexed.vert.spv");
    recipe.indexedFrag = load("vfx_indexed.frag.spv");
    if (!recipe.indexedVert || !recipe.indexedFrag ||
        !mc2vk::create(recipe.indexedDsl, env.device, [&](auto* h) { return create_indexed_layout(env.device, h); })) return;
    if (!mc2vk::create(recipe.indexedLayout, env.device, [&](auto* h) {
        return create_vfx_layout(env.device, recipe.dsl.get(), recipe.indexedDsl.get(), recipe.spriteDsl.get(), ground.get(), h);
    })) return;
    for (const auto& blend : kIndexedBlends) {
        with_vfx_pipeline(&recipe, w, h, false, false, false, blend.mode, true, false, false, false,
            [&](const VkGraphicsPipelineCreateInfo& gp) { out.push_back({"vfx", blend.name, warm::captureGraphics(gp, shaders)}); });
    }
}

// ===========================================================================
// PUBLIC ENTRY POINTS
// ===========================================================================
extern "C" int mc2_vk_vfx_island_enabled() { return 1; }

extern "C" int mc2_vk_vfx_island_prewarm(int w,int h) {
    auto& ctx=mc2vk::getOrCreateEngineVulkanContext();
    if(!ctx.valid() || w<=0 || h<=0) return 0;
    // An island kept from a mission without vegetation has no vegetation sampler: acquire_island rebuilds it.
    VfxIsland* s=acquire_island(w,h);
    if(!s) return 0;
    if (vegetationAtlas && s->vegetationSampler) get_page(s,kVfxVegetationAtlas,0);
    if (mc2veg::State::exists() && mc2veg::State::instance().ready() &&
        !mc2veg::State::instance().prewarm(ctx)) return 0;
    return 1;
}

static mc2vfx::NativeBatch g_nativeBatch;   // see vfx_native_batch.h

namespace {
// A validation frame can expand four salvos in about 8 MiB of ring space. The regular CPU draw covers all salvos.
constexpr uint32_t kSalvoProbeLimit = 4;
struct PendingSalvos {
    std::array<salvo::SalvoGpuInput, kSalvoProbeLimit> inputs;
    std::array<salvo::SalvoGpuStyle, kSalvoProbeLimit> styles;
    salvo::SalvoGpuParams params;
    uint32_t count = 0;
    uint32_t frame = 0;
};
PendingSalvos pendingSalvos;

struct SalvoDispatch {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    salvo::SalvoGpuParams params;

    void record(const mc2vk::VulkanContext& ctx, VkCommandBuffer cb) const {
        if (!pipeline) return;
        MC2_VK_GPU_SCOPE(expand, cb, "VKIsl.Vfx.SalvoExpand");
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        const uint32_t rockets = params.counts[0] * mc2::missile_model::kMaxRockets;
        auto push = params;
        const auto dispatch = [&](uint32_t pass, uint32_t threads) {
            push.pass[0] = pass;
            vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            vkCmdDispatch(cb, (threads + 63u) / 64u, 1, 1);
        };
        dispatch(0, rockets);
        mc2vk::sync::cmdMemoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        dispatch(1, rockets * salvo::kSlotsPerRocket);
        mc2vk::sync::cmdMemoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                                     VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
                                     VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT);
    }
};

SalvoDispatch prepare_salvo_dispatch(VfxIsland& s, mc2vk::VulkanContext& ctx, uint32_t slot) {
    if (pendingSalvos.frame != g_mc2RenderFrame || !pendingSalvos.count) return {};
    const uint32_t count = pendingSalvos.count;
    pendingSalvos.count = 0;
    const bool firstAttempt = !s.salvoCompute.attempted;
    if (!s.salvoCompute.init(s.device)) {
        if (firstAttempt) vlog("salvo expansion preview unavailable (compute setup)");
        return {};
    }
    const uint64_t white = white_texture_id(ctx);
    const VkImageView fallbackHeight = white ? ctx.textures().view(RenderCore::uiTextureHandle(white)) : VK_NULL_HANDLE;
    if (!fallbackHeight) return {};

    const uint32_t rockets = count * mc2::missile_model::kMaxRockets;
    const uint32_t puffs = rockets * salvo::kSlotsPerRocket;
    static_assert(sizeof(mc2::fx::RenderVertex) == 40);
    const std::array<VkDeviceSize, 5> sizes{
        count * sizeof(salvo::SalvoGpuInput), count * sizeof(salvo::SalvoGpuStyle),
        rockets * sizeof(salvo::RocketSlot), puffs * salvo::kDiscVerts * sizeof(mc2::fx::RenderVertex),
        puffs * salvo::kDiscIndices * sizeof(uint32_t),
    };
    std::array<VkDeviceSize, sizes.size()> offsets{};
    VkDeviceSize bytes = 0;
    for (size_t i = 0; i < sizes.size(); ++i) {
        offsets[i] = mc2vk::alignUp(bytes, ctx.frameAlignment());
        bytes = offsets[i] + sizes[i];
    }
    const auto span = ctx.frameAlloc(bytes);
    if (!span) return {};
    auto* upload = static_cast<std::byte*>(span.ptr);
    std::memcpy(upload + offsets[0], pendingSalvos.inputs.data(), sizes[0]);
    std::memcpy(upload + offsets[1], pendingSalvos.styles.data(), sizes[1]);

    // This descriptor set belongs to the same retired parity slot as the graphics sets.
    const auto set = s.salvoCompute.sets[slot];
    std::array<VkDescriptorBufferInfo, sizes.size()> buffers{};
    std::array<VkWriteDescriptorSet, sizes.size() + 2> writes{};
    for (uint32_t i = 0; i < static_cast<uint32_t>(sizes.size()); ++i) {
        buffers[i] = {span.buffer, span.offset + offsets[i], sizes[i]};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffers[i], nullptr};
    }
    // The hidden validation path uses flat ground. Bind valid descriptors for the shader's terrain branch.
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, fallbackHeight, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo sampler{s.samp.get(), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    writes[5] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 6, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &image};
    writes[6] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 7, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &sampler};
    vkUpdateDescriptorSets(s.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    auto params = pendingSalvos.params;
    params.counts[0] = count;
    static bool logged = false;
    if (!logged) {
        logged = true;
        vlog("salvo expansion dispatched: salvos=%u rockets=%u puff_slots=%u ring_bytes=%llu", count, rockets, puffs,
             static_cast<unsigned long long>(bytes));
    }
    return {s.salvoCompute.pipeline.get(), s.salvoCompute.layout.get(), set, params};
}
} // namespace

void mc2_vk_vfx_queue_salvo(const salvo::SalvoGpuInput& input, const salvo::SalvoGpuStyle& style,
                            const float* camera, const float* key) {
    if (pendingSalvos.frame != g_mc2RenderFrame) {
        pendingSalvos.frame = g_mc2RenderFrame;
        pendingSalvos.count = 0;
    }
    if (pendingSalvos.count >= kSalvoProbeLimit) return;
    if (!pendingSalvos.count) {
        std::copy_n(camera, 3, pendingSalvos.params.camera);
        std::copy_n(key, 3, pendingSalvos.params.key);
    }
    pendingSalvos.inputs[pendingSalvos.count] = input;
    pendingSalvos.styles[pendingSalvos.count++] = style;
}

static int run_vfx(
    const void* particles, uint32_t particleCount,
    const VfxParticleDraw* draws, uint32_t drawCount,
    const float* worldToClipGL, const float* camRight, const float* camUp,
    int w, int h, const uint32_t* indices = nullptr, uint32_t indexCount = 0,
    const float* soaWords = nullptr, uint32_t soaWordCount = 0, const VfxTubeSoaHeader* soaHeaders = nullptr, uint32_t soaHeaderCount = 0, bool nativeBatch = false) {
    // SHADERIZE-01: SoA tube ribbons (vfx_tube_soa.h) may be the frame's only native geometry.
    if ((particleCount == 0 && soaHeaderCount == 0) || drawCount == 0 || (particles == nullptr && particleCount != 0) || draws == nullptr) return 0;
    if (w <= 0 || h <= 0 || worldToClipGL == nullptr) return 0;
    ZoneScopedN("VKIsl.Vfx.Run");   // VK-ISLAND-TRACY-1 per-call total (CPU)

    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    VfxIsland* s = acquire_island(w, h);
    if (!s) return 0;

    // Per-frame data goes into the engine frame ring: frame constants (UBO) then the whole particle array (64B/record), one span. The parity slot's last
    // submit must have completed before its command buffer and set are reused: a timeline ticket, not an island fence.
    const uint32_t par = take_slot(s, slotCtx);
    { ZoneScopedN("VKIsl.Vfx.SlotWait"); mc2::battlebench::WaitScope gpuWait1(mc2::battlebench::WaitGpuMainNs);
    if (!slotCtx.wait(mc2vk::GpuTicket{s->ticket[par], 0}, 5ull * 1000 * 1000 * 1000, "vfx_slot")) { setFallback("slot_timeout"); s->disabled = true; return 0; } }
    const bool nativeIdx = indices != nullptr;   // native gosFX packets: RenderVertex + index buffer (distinct from the descriptor-indexed page path below)
    const uint32_t stride = nativeIdx ? sizeof(mc2::fx::RenderVertex) : 64u;
    const VkDeviceSize needBytes = static_cast<VkDeviceSize>(particleCount) * stride;
    const VkDeviceSize partOff = mc2vk::alignUp(sizeof(VfxVsParams), slotCtx.frameAlignment());
    // SoA tube words, then their headers, follow the RenderVertex array in the same binding (words[] from partOff).
    const uint32_t soaWordBase = static_cast<uint32_t>(needBytes / 4u), soaHeaderWordBase = soaWordBase + soaWordCount;
    const VkDeviceSize soaBytes = (static_cast<VkDeviceSize>(soaWordCount) + static_cast<VkDeviceSize>(soaHeaderCount) * 4u) * 4u;
    const VkDeviceSize groupOff = mc2vk::alignUp(partOff + needBytes + soaBytes, slotCtx.frameAlignment());
    const VkDeviceSize indexOff = mc2vk::alignUp(groupOff + drawCount * sizeof(VfxIndexedGroup), slotCtx.frameAlignment());
    const mc2vk::FrameAlloc span = slotCtx.frameAlloc(indexOff + static_cast<VkDeviceSize>(indexCount) * sizeof(uint32_t));
    if (!span) { setFallback("frame_ring_alloc_failed"); return 0; }
    fill_frame_params(span.ptr, worldToClipGL, camRight, camUp, w, h);
    { ZoneScopedN("VKIsl.Vfx.Descriptors");
    if (!prepare_shadow_descriptors(s, par)) return 0;
    write_ring_bindings(s, par, span.buffer, span.range); }
    const uint32_t dynOffsets[2] = {static_cast<uint32_t>(span.offset), static_cast<uint32_t>(span.offset + partOff)};

    // Resolve service pages after parity retirement; uploads stay asynchronous.
    std::vector<std::optional<VkDescriptorSet>> groupPage(drawCount);
    { ZoneScopedN("VKIsl.Vfx.Pages");
    for (uint32_t gi = 0; gi < drawCount; ++gi) {
        if (draws[gi].count != 0 && (draws[gi].texture != 0 || draws[gi].atlasColumns == kVfxGeometryAtlas || draws[gi].atlasColumns == kVfxCompactGeometryAtlas ||
                                     draws[gi].atlasColumns == kVfxSoaTubeAtlas))
            groupPage[gi] = get_page(s, draws[gi].texture, par);
        // The mesh bridge drew unresolved textures as white; preserve that fallback.
        if (!groupPage[gi] && draws[gi].atlasColumns == kVfxGeometryAtlas && draws[gi].start < particleCount &&
            (static_cast<const VfxGeometryVertex*>(particles)[draws[gi].start].flags & VfxGeometryMesh) != 0u)
            groupPage[gi] = get_page(s, 0, par);
    } }
    if (s->disabled) return 0;

    // Pack drawable groups so equal-state neighbours are one draw (vfx_draw_plan.h); the ring holds the records in packed order.
    std::vector<mc2vfx::PlanItem> items;
    std::vector<mc2vfx::PlanDraw> plan;
    unsigned long meshDraws = 0, tubeDraws = 0, vegetationDraws = 0;
    // MECHS-FX-04.4 S4 (MC2_DIAG_TAGS=DUST_POOF): one row per island run (run id = frame id) with each non-native group's fate by resolved texture;
    // dust cards are non-native, 6 records per card. No row cap: the window is the whole run, rows appear only while such groups exist.
    static const bool dustTrace = mc2_diag::tagRequested("DUST_POOF");
    static uint32_t dustRun = 0;
    struct DustFrame {
        std::string groups;
        uint32_t n[3][2]{};
        uint32_t inFrustum = 0, behind = 0, total = 0;   // queued records of geometry-path groups projected with the frame's world-to-clip
        float firstNdc[3]{}, firstW = 0.0f, firstPos[3]{};
        void add(uint32_t gi, std::string_view fate, uint32_t tex, uint32_t count, uint32_t blend) {
            const int k = fate[0] == 'r' ? 0 : fate[0] == 'n' ? 1 : 2;
            ++n[k][0]; n[k][1] += count;
            if (groups.size() < 600) groups += std::format(" {:d}:{}:t{:d}:r{:d}:b{:d}", mc2::fmt::as_i32(gi), fate, mc2::fmt::as_u32(tex), mc2::fmt::as_u32(count), mc2::fmt::as_u32(blend));
        }
        // Clip-space fate of one record: render space is (-x, z, y) of the MC2 position, clip = column-major M * (p, 1).
        void project(const float* m, const float* pos) {
            const float v[4] = {-pos[0], pos[2], pos[1], 1.0f};
            float c[4];
            for (int i = 0; i < 4; ++i) c[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2] + m[12 + i] * v[3];
            if (total++ == 0) { firstW = c[3]; firstPos[0] = pos[0]; firstPos[1] = pos[1]; firstPos[2] = pos[2]; for (int i = 0; i < 3; ++i) firstNdc[i] = c[3] != 0.0f ? c[i] / c[3] : 0.0f; }
            if (c[3] <= 0.0f) { ++behind; return; }
            if (std::fabs(c[0]) <= c[3] && std::fabs(c[1]) <= c[3] && std::fabs(c[2]) <= c[3]) ++inFrustum;
        }
    } dustFrame;
    if (dustTrace) ++dustRun;
    items.reserve(drawCount);
    for (uint32_t gi = 0; gi < drawCount; ++gi) {
        const VfxParticleDraw& d = draws[gi];
        if (d.count == 0) continue;
        const auto dustRow = [&](std::string_view fate) {
            if (dustTrace && !nativeIdx) dustFrame.add(gi, fate, d.texture, d.count, d.additive);
        };
        if (static_cast<uint64_t>(d.start) + d.count > (nativeIdx ? indexCount : particleCount)) { dustRow("range_skip"); continue; }
        if (nativeIdx && d.atlasColumns == kVfxSoaTubeAtlas) {   // ribbon-local indices against the draw's own header
            if (d.soaHeader >= soaHeaderCount) continue;
            const uint32_t n = soaHeaders[d.soaHeader].numVerts;
            if (std::any_of(indices + d.start, indices + d.start + d.count, [=](auto i) { return i >= n; })) continue;
        } else if (nativeIdx && (d.atlasColumns != kVfxCompactGeometryAtlas ||
            std::any_of(indices + d.start, indices + d.start + d.count, [=](auto i) { return i >= particleCount; }))) continue;
        if (!groupPage[gi]) { dustRow("no_page_skip"); continue; }   // no resident texture: skipped, as the GL path does
        if (d.atlasColumns == kVfxVegetationAtlas) continue;   // vegetation draws through mc2_vk_vfx_vegetation_run
        dustRow("queued");
        if (dustTrace && !nativeIdx)
            for (uint32_t r = 0; r < d.count; ++r) dustFrame.project(worldToClipGL, static_cast<const VfxGeometryVertex*>(particles)[d.start + r].position);
        items.push_back({d.start, d.count, d.additive, d.atlasColumns, mc2vk::descKeyWord(*groupPage[gi]), d.u0, d.v0, d.us, d.vs, gi});
        if (d.atlasColumns == kVfxGeometryAtlas) {
            const auto flags = static_cast<const VfxGeometryVertex*>(particles)[d.start].flags;
            if ((flags & VfxGeometryMesh) != 0u) ++meshDraws;
            if ((flags & VfxGeometryTube) != 0u) ++tubeDraws;
        }
    }
    if (dustTrace && !nativeIdx && mc2_diag::tagRequested("DUST_POOF") && (dustFrame.n[0][0] | dustFrame.n[1][0] | dustFrame.n[2][0]) != 0u)
        mc2::fmt::print_err("[DUST_POOF v1] event=islandrun run={:d} draws={:d} particles={:d} range_skip={:d}/{:d} no_page={:d}/{:d} queued={:d}/{:d} frustum={:d}/{:d} behind={:d} first_pos={:.0f},{:.0f},{:.0f} first_ndc={:.3f},{:.3f},{:.3f} w={:.1f} groups={}\n",
            mc2::fmt::as_u32(dustRun), mc2::fmt::as_u32(drawCount), mc2::fmt::as_u32(particleCount), mc2::fmt::as_u32(dustFrame.n[0][0]), mc2::fmt::as_u32(dustFrame.n[0][1]),
            mc2::fmt::as_u32(dustFrame.n[1][0]), mc2::fmt::as_u32(dustFrame.n[1][1]), mc2::fmt::as_u32(dustFrame.n[2][0]), mc2::fmt::as_u32(dustFrame.n[2][1]),
            mc2::fmt::as_u32(dustFrame.inFrustum), mc2::fmt::as_u32(dustFrame.total), mc2::fmt::as_u32(dustFrame.behind), dustFrame.firstPos[0], dustFrame.firstPos[1], dustFrame.firstPos[2],
            dustFrame.firstNdc[0], dustFrame.firstNdc[1], dustFrame.firstNdc[2], dustFrame.firstW, dustFrame.groups);
    // Table writes happen only after this slot's previous submission retired. Fill
    // every descriptor; devices need neither partially-bound nor update-after-bind.
    bool indexed = s->indexed && !items.empty() && !nativeIdx;
    std::vector<VkDescriptorSet> pageSets;
    std::vector<VkDescriptorImageInfo> pageImages;
    auto* groups = reinterpret_cast<VfxIndexedGroup*>(static_cast<uint8_t*>(span.ptr) + groupOff);
    if (indexed) {
        const mc2vfx::PageOwners<decltype(s->pages)> owners(s->pages, par);
        for (const auto& it : items) {
            const VkDescriptorSet set = *groupPage[it.tag];
            auto page = std::find(pageSets.begin(), pageSets.end(), set);
            if (page == pageSets.end()) {
                if (pageSets.size() == kSpritePagesPerPool) { indexed = false; break; }
                const auto* resident = owners.find(set);
                if (resident == nullptr) { indexed = false; break; }
                pageSets.push_back(set);
                pageImages.push_back({s->samp.get(), resident->bound[par], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                page = pageSets.end() - 1;
            }
            groups[it.tag] = {{{it.u0, it.v0}, {it.us, it.vs}, it.atlas, it.blend},
                              static_cast<uint32_t>(page - pageSets.begin()), it.blend};
        }
    }
    if (indexed) {
        pageImages.resize(kSpritePagesPerPool, pageImages.front());
        const VkDescriptorBufferInfo buffer{span.buffer, span.offset + groupOff, drawCount * sizeof(VfxIndexedGroup)};
        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = writes[1].dstSet = s->indexedSet[par];
        writes[0].dstBinding = 0; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].descriptorCount = kSpritePagesPerPool; writes[0].pImageInfo = pageImages.data();
        writes[1].dstBinding = 1; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].descriptorCount = 1; writes[1].pBufferInfo = &buffer;
        vkUpdateDescriptorSets(s->device, 2, writes, 0, nullptr);
    }
    if (nativeIdx) {
        // Native packets include multipass surfaces. Preserve authored ordering
        // across all families and passes, including consecutive additive passes.
        uint32_t at = 0;
        for (uint32_t i = 0; i < items.size(); ++i) { plan.push_back({i, at, items[i].count}); at += items[i].count; }
    } else mc2vfx::plan_draws(items, plan, indexed);
    {
        ZoneScopedN("VKIsl.Vfx.Feed");   // VK-ISLAND-TRACY-1: particle staging
        if (nativeIdx) {
            if (needBytes) std::memcpy(static_cast<uint8_t*>(span.ptr) + partOff, particles, static_cast<size_t>(needBytes));
            if (soaHeaderCount) {   // one bulk copy of the SoA arena; headers become absolute word offsets in words[]
                auto* soaDst = static_cast<uint8_t*>(span.ptr) + partOff + needBytes;
                std::memcpy(soaDst, soaWords, static_cast<size_t>(soaWordCount) * 4u);
                auto* headerDst = reinterpret_cast<VfxTubeSoaHeader*>(soaDst + static_cast<size_t>(soaWordCount) * 4u);
                for (uint32_t i = 0; i < soaHeaderCount; ++i) {
                    headerDst[i] = soaHeaders[i];
                    headerDst[i].soaWord += soaWordBase;
                }
            }
            auto* dest = static_cast<uint8_t*>(span.ptr) + indexOff;
            for (const auto& item : items) {
                const auto bytes = static_cast<size_t>(item.count) * sizeof(uint32_t);
                std::memcpy(dest, indices + item.src, bytes); dest += bytes;
            }
        } else {
        uint8_t* dst = static_cast<uint8_t*>(span.ptr) + partOff;
        uint8_t* const dstEnd = dst + needBytes;
        for (const mc2vfx::PlanItem& it : items) {
            if (static_cast<size_t>(dstEnd - dst) < static_cast<size_t>(it.count) * 64u) break;   // never write past the particle staging region
            std::memcpy(dst, static_cast<const uint8_t*>(particles) + static_cast<size_t>(it.src) * 64u, static_cast<size_t>(it.count) * 64u);
            if (indexed) {
                for (uint32_t vertex = 0; vertex < it.count; ++vertex)
                    std::memcpy(dst + static_cast<size_t>(vertex) * 64u + 12u, &it.tag, sizeof(it.tag));
            }
            dst += static_cast<size_t>(it.count) * 64u;
        }
        }
    }

    // Record: one renderpass, per-group pipeline + sub-range draw. The draw list is copied out here (the caller's arrays do not outlive this call; the
    // pipelines and pages are resolved now, on the render thread) and the recording runs on a worker with the frame's other recorded islands
    // (VulkanContext::submitRecorded). It touches only the copies and handles it captured.
    // nativeIdx: count/start are indices; firstInstance = the SoA tube header's word offset in words[] (0 for every other draw)
    struct RecDraw { VkPipeline pipe; VkDescriptorSet page; VfxGroupPush push; uint32_t count; uint32_t start; uint32_t firstInstance = 0; };
    std::vector<RecDraw> recDraws;
    recDraws.reserve(plan.size());
    for (const mc2vfx::PlanDraw& pd : plan) {
        const uint32_t gi = items[pd.item].tag;
        const VfxParticleDraw& d = draws[gi];
        VkPipeline want = indexed ? VK_NULL_HANDLE : plain_pipe(s, d.additive).get();
        if (!indexed && want == VK_NULL_HANDLE) { setFallback("pipeline_create_failed"); return 0; }
        if (indexed) want = s->indexedPipes[mc2vfx::plan_pipe(d.additive)].get();
        const VfxGroupPush push{ {d.u0, d.v0}, {d.us, d.vs}, d.atlasColumns, d.additive };
        const uint32_t expansion = d.atlasColumns == kVfxGeometryAtlas ? 1u : 6u;
        const uint32_t firstInstance = nativeIdx && d.atlasColumns == kVfxSoaTubeAtlas ? soaHeaderWordBase + d.soaHeader * 4u : 0u;
        recDraws.push_back({want, indexed ? VK_NULL_HANDLE : *groupPage[gi], push, nativeIdx ? pd.count : pd.count * expansion,
                            nativeIdx ? pd.start : pd.start * expansion, firstInstance});
    }
    if (recDraws.empty()) return 0;   // nothing drawable this frame: nothing is recorded or submitted
    const unsigned long groupsDrawn = static_cast<unsigned long>(recDraws.size());

    const VkImageView sceneViews[3] = {s->sColorRes->view.get(), s->sNormalRes->view.get(), s->sDepthRes->view.get()};
    const VkFormat sceneDepthFmt = s->sceneDepthFmt;
    mc2vk::VulkanContext* const dctx = &mc2vk::engineVulkanContextNoWait();   // the recording runs on a worker: no wait/owner assert
    const VkPipelineLayout playout = indexed ? s->indexedLayout.get() : s->playout.get();
    const auto ground = mc2_vk_ground_lighting_frame();
    if (!ground) return 0;
    const uint32_t groundPar = par / kVfxCallsPerFrame;
    s->groundLighting[par % kVfxCallsPerFrame].copy(s->device, groundPar, *ground);
    const VkDescriptorSet groundSet = s->groundLighting[par % kVfxCallsPerFrame].set(groundPar);
    const auto groundOffsets = ground->offsets;
    const VkDescriptorSet frameSet = s->set[par];
    const VkDescriptorSet indexedSet = indexed ? s->indexedSet[par] : VK_NULL_HANDLE;
    const uint32_t offs0 = dynOffsets[0], offs1 = dynOffsets[1];
    const VkBuffer idxBuf = nativeIdx ? span.buffer : VK_NULL_HANDLE;
    const VkDeviceSize idxOffset = span.offset + indexOff;
    const SalvoDispatch salvoDispatch = nativeBatch ? prepare_salvo_dispatch(*s, slotCtx, par) : SalvoDispatch{};
    auto record = [salvoDispatch, recDraws = std::move(recDraws), nativeIdx, idxBuf, idxOffset, sceneViews, sceneDepthFmt, dctx, playout, frameSet, groundSet, groundOffsets, indexedSet, offs0, offs1, w, h](VkCommandBuffer cb) -> bool {
        ZoneScopedN("VKIsl.Vfx.Record");
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
        salvoDispatch.record(*dctx, cb);
        vk_render_pass_timer::Begin(cb, gos_render_pass_timer::Pass_AlphaVfx);
        MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.Vfx");   // all attachments LOAD: no clear values
        mc2vk::dynrender::beginSceneLoad(*dctx, cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h), sceneViews[0], sceneViews[1], sceneViews[2], sceneDepthFmt);
        mc2vk::infra::setSceneViewport(cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        const uint32_t dynOffsets[2] = {offs0, offs1};
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, playout, 0, 1, &frameSet, 2, dynOffsets);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, playout, 3, 1, &groundSet, 4, groundOffsets.data());
        if (indexedSet != VK_NULL_HANDLE) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, playout, 1, 1, &indexedSet, 0, nullptr);
        if (nativeIdx) vkCmdBindIndexBuffer(cb, idxBuf, idxOffset, VK_INDEX_TYPE_UINT32);
        VkPipeline bound = VK_NULL_HANDLE;
        VkDescriptorSet boundPage = VK_NULL_HANDLE;
        for (const RecDraw& d : recDraws) {
            if (d.pipe != bound) { mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe); bound = d.pipe; }
            if (d.page != VK_NULL_HANDLE && d.page != boundPage) {
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, playout, 1, 1, &d.page, 0, nullptr);
                boundPage = d.page;
            }
            vkCmdPushConstants(cb, playout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(d.push), &d.push);
            mc2::battlebench::add(mc2::battlebench::DrawVfx);
            if (nativeIdx) vkCmdDrawIndexed(cb, d.count, 1, d.start, 0, d.firstInstance);
            else vkCmdDraw(cb, d.count, 1, d.start, 0);
        }
        mc2vk::dynrender::end(*dctx, cb);
        gpuScope.end();
        vk_render_pass_timer::End(cb, gos_render_pass_timer::Pass_AlphaVfx);
        return vkEndCommandBuffer(cb) == VK_SUCCESS;
    };
    // done() runs on the render thread once the recording ran (and, with no worker pool, was submitted): a failed recording disables the island and
    // cancels the pass bracket, as the inline path did.
    auto done = [s](bool ok) {
        if (ok) return;
        vk_render_pass_timer::Cancel(gos_render_pass_timer::Pass_AlphaVfx);
        setFallback("record_failed");
        s->disabled = true;
    };
    uint64_t value = 0;
    { ZoneScopedN("VKIsl.Vfx.Submit");   // VK-ISLAND-TRACY-1: the reservation in the deferred submit batch (the recording runs at the flush)
      if (slotCtx.submitRecorded(std::move(record), std::move(done), &value) != VK_SUCCESS) return 0;   // done(false) already disabled the island
      s->ticket[par] = value; }

    if (meshDraws && !g_health.nativeMeshDraws) vlog("native_geometry kind=mesh draws=%lu", meshDraws);
    if (tubeDraws && !g_health.nativeTubeDraws) vlog("native_geometry kind=tube draws=%lu", tubeDraws);
    if (vegetationDraws && !g_health.nativeVegetationDraws) vlog("native_geometry kind=vegetation draws=%lu", vegetationDraws);
    g_health.nativeMeshDraws += meshDraws;
    g_health.nativeTubeDraws += tubeDraws;
    g_health.nativeVegetationDraws += vegetationDraws;
    g_health.vkDraws = groupsDrawn;
    g_health.particles = particleCount;
    g_health.groups = drawCount;
    ++g_health.usedVulkan;
    static bool s_firstOk = false;
    if (!s_firstOk) {
        s_firstOk = true;
        vlog("first frame OK: particles=%u groups=%u draws=%lu (in-place color0 co-write, "
             "shared depth GEQUAL test, no depth write, no composite).",
             particleCount, drawCount, groupsDrawn);
    }
    return 1;
}

extern "C" int mc2_vk_vfx_island_run(const void* particles, uint32_t count,
    const VfxParticleDraw* draws, uint32_t drawCount, const float* mvp,
    const float* right, const float* up, int w, int h) {
    mc2_hitch2::Scope hitchIsland("island.vfx");
    return run_vfx(particles, count, draws, drawCount, mvp, right, up, w, h);
}
int mc2_vk_vfx_indexed_run(const void* vertices, uint32_t vertexCount,
    const uint32_t* indices, uint32_t indexCount, const VfxParticleDraw* draws,
    uint32_t drawCount, const float* mvp, const float* right, const float* up, int w, int h) {
    if (!indices || !indexCount) return 0;
    if (g_nativeBatch.open) {   // gamecam's frame batch: append only; mc2_vk_vfx_native_batch_end records one pass for all of them
        if (!vertices || !vertexCount || !draws || !drawCount || !mvp || w <= 0 || h <= 0) return 0;
        ZoneScopedN("VKIsl.Vfx.Append");
        g_nativeBatch.append(static_cast<const mc2::fx::RenderVertex*>(vertices), vertexCount, indices, indexCount, draws, drawCount, mvp, right, up, w, h);
        return 1;
    }
    return run_vfx(vertices, vertexCount, draws, drawCount, mvp, right, up, w, h, indices, indexCount);
}
extern "C" void mc2_vk_vfx_native_batch_begin() { g_nativeBatch.begin(); }
extern "C" int mc2_vk_vfx_native_batch_is_open() { return g_nativeBatch.open ? 1 : 0; }
int mc2_vk_vfx_tube_soa_append(std::span<const float> soaWords, std::span<const VfxTubeSoaHeader> headers,
    std::span<const uint32_t> indices, std::span<const VfxParticleDraw> draws, const float* mvp, int w, int h) {
    if (!g_nativeBatch.open || soaWords.empty() || headers.empty() || indices.empty() || draws.empty() || !mvp || w <= 0 || h <= 0) return 0;
    ZoneScopedN("VKIsl.Vfx.AppendSoa");
    return g_nativeBatch.appendSoa(soaWords, headers, indices, draws, mvp, w, h) ? 1 : 0;
}
extern "C" int mc2_vk_vfx_native_batch_end() {
    if (!g_nativeBatch.open) return 0;
    g_nativeBatch.open = false;
    if (g_nativeBatch.draws.empty() || !g_nativeBatch.hasMvp) return 0;
    return run_vfx(g_nativeBatch.vertices.data(), static_cast<uint32_t>(g_nativeBatch.vertices.size()), g_nativeBatch.draws.data(),
                   static_cast<uint32_t>(g_nativeBatch.draws.size()), g_nativeBatch.mvp, g_nativeBatch.hasCam ? g_nativeBatch.camRight : nullptr,
                   g_nativeBatch.hasCam ? g_nativeBatch.camUp : nullptr, g_nativeBatch.w, g_nativeBatch.h,
                   g_nativeBatch.indices.data(), static_cast<uint32_t>(g_nativeBatch.indices.size()),
                   g_nativeBatch.soaWords.data(), static_cast<uint32_t>(g_nativeBatch.soaWords.size()),
                   g_nativeBatch.soaHeaders.data(), static_cast<uint32_t>(g_nativeBatch.soaHeaders.size()), true);
}

// Vegetation: GPU cull (cull -> scan -> compact) and the two indirect strips, in this island's own command buffer and parity slot. Nothing per instance
// crosses the CPU; the frame ring carries only the cull parameters and the block-visibility field.
bool mc2_vk_vfx_vegetation_run(const mc2veg::CullParams& params, const float* worldToClipGL, std::span<const uint32_t> visibility, int w, int h) {
    if (w <= 0 || h <= 0 || worldToClipGL == nullptr) return false;
    if (!mc2veg::State::exists()) return false;
    mc2veg::State& vegState = mc2veg::State::instance();
    mc2veg::State* veg = &vegState;
    if (!veg->ready()) return false;
    const auto ground = mc2_vk_ground_lighting_frame();
    if (!ground) return false;
    ZoneScopedN("VKIsl.Vfx.Vegetation");
    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    VfxIsland* s = acquire_island(w, h);
    // The island skips the vegetation pipeline when vegetation was off at its creation; a later quality change does not re-create it.
    if (!s || !s->vegetationPipe) return false;
    const uint32_t par = take_slot(s, slotCtx);
    if (!slotCtx.wait(mc2vk::GpuTicket{s->ticket[par], 0}, 5ull * 1000 * 1000 * 1000, "vfx_slot")) { setFallback("slot_timeout"); s->disabled = true; return false; }
    // The vegetation state keeps one buffer set per engine frame slot (it is not per island slot): the set is free once the last
    // vegetation submit that used it has retired, whichever call index the vegetation call got this frame. Only that submit
    // touches the set, so wait on its ticket, not on the other island slots of the frame slot.
    const uint32_t vegPar = par / kVfxCallsPerFrame;
    if (!slotCtx.wait(mc2vk::GpuTicket{s->vegTicket[vegPar], 0}, 5ull * 1000 * 1000 * 1000, "vfx_veg_slot")) { setFallback("slot_timeout"); s->disabled = true; return false; }
    const VkDeviceSize align = slotCtx.frameAlignment();
    if (!prepare_shadow_descriptors(s, par)) return false;
    s->groundLighting[par % kVfxCallsPerFrame].copy(s->device, vegPar, *ground);
    const VkDeviceSize cullOff = mc2vk::alignUp(sizeof(VfxVsParams), align);
    const VkDeviceSize visOff = mc2vk::alignUp(cullOff + sizeof(mc2veg::CullParams), align);
    const mc2vk::FrameAlloc span = slotCtx.frameAlloc(visOff + std::max<VkDeviceSize>(visibility.size_bytes(), 16));
    if (!span) { setFallback("frame_ring_alloc_failed"); return false; }
    fill_frame_params(span.ptr, worldToClipGL, nullptr, nullptr, w, h);
    write_ring_bindings(s, par, span.buffer, span.range);
    const uint32_t dynOffsets[2] = {static_cast<uint32_t>(span.offset), static_cast<uint32_t>(span.offset + cullOff)};
    const auto page = get_page(s, kVfxVegetationAtlas, par);
    if (!page || s->disabled) return false;

    VkCommandBuffer cb = s->cbuf[par];
    vkResetCommandPool(s->device, s->cpool[par].get(), 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) { setFallback("record_failed"); s->disabled = true; return false; }
    vk_render_pass_timer::Begin(cb, gos_render_pass_timer::Pass_AlphaVfx);
    vk_render_pass_timer::CancelUnlessSubmitted timerGuard(gos_render_pass_timer::Pass_AlphaVfx);
    const bool culled = veg->record(slotCtx, cb, vegPar, span, cullOff, visOff, params, visibility);
    if (culled) {
        MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.Vegetation");   // all attachments LOAD: no clear values
        const bool grass = s->grassReady && veg->prepareGrass(slotCtx, cb, vegPar, s->groundLighting[0].layout(), s->groundLighting[par % kVfxCallsPerFrame].set(vegPar), ground->offsets);
        auto sunTlas = s->sunReady ? mc2vk::rt::scene::sunShadowTlas() : VK_NULL_HANDLE;
        if (sunTlas && !mc2vk::rt::scene::writeSunCutouts(s->sunSets[vegPar])) sunTlas = VK_NULL_HANDLE;
        if (sunTlas) s->sunSets[vegPar].writeTlas(s->device, 0, sunTlas);
        const auto bindSets = [&] {
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 0, 1, &s->set[par], 2, dynOffsets);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 1, 1, &*page, 0, nullptr);
            const uint32_t drawDyn[2] = {veg->paramsDynamicOffset(vegPar), static_cast<uint32_t>(span.offset + visOff)};
            const VkDescriptorSet drawSet = veg->drawSet(vegPar);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 2, 1, &drawSet, 2, drawDyn);
            const VkDescriptorSet groundSet = s->groundLighting[par % kVfxCallsPerFrame].set(vegPar);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 3, 1, &groundSet, 4, ground->offsets.data());
            if (sunTlas) {
                const VkDescriptorSet sunSet = s->sunSets[vegPar].set();
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 4, 1, &sunSet, 0, nullptr);
            }
        };
        mc2vk::infra::setSceneViewport(cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        // On the bare ground, before any blade: what the grass then covers never shows it.
        // Ray-traced sun shadows can be off, or not ready this frame, on a card that has them: then the ordinary variant draws.
        const VkPipeline grassShadow = (sunTlas && s->grassShadowSunPipe ? s->grassShadowSunPipe : s->grassShadowPipe).get();
        const bool shadowed = grass && grassShadow && mc2::options::runtimePreferences().useShadows;
        if (shadowed) {
            MC2_VK_GPU_SCOPE(shadowScope, cb, "VKIsl.Vegetation.Shadow");
            s->grassShadowMask.begin(slotCtx, cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h), s->sDepthRes->view.get(), s->sceneDepthFmt);
            mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, grassShadow);
            bindSets();
            veg->drawGrass(cb, vegPar);   // every class: neighbours on both sides of a class line must match
            s->grassShadowMask.end(slotCtx, cb);
        }
        mc2vk::dynrender::beginSceneLoad(slotCtx, cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h), s->sColorRes->view.get(), s->sNormalRes->view.get(),
                                         s->sDepthRes->view.get(), s->sceneDepthFmt);
        if (shadowed) {
            MC2_VK_GPU_SCOPE(applyScope, cb, "VKIsl.Vegetation.ShadowApply");
            s->grassShadowMask.applyTo(cb);
            mc2vk::infra::setSceneViewport(cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h));   // the apply pipeline has a fixed scissor: binding it left the scissor undefined for the dynamic ones below
        }
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegetationDepthPipe.get());
        bindSets();
        {
            MC2_VK_GPU_SCOPE(depthScope, cb, "VKIsl.Vegetation.Depth");
            if (veg->hasCards()) veg->drawIndirect(cb, vegPar);
            if (grass) {
                mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->grassDepthPipe.get());
                veg->drawGrass(cb, vegPar);
            }
        }
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (sunTlas ? s->vegetationSunPipe : s->vegetationPipe).get());   // shading pass; the bound sets stay valid (same layout)
        {
            MC2_VK_GPU_SCOPE(shadeScope, cb, "VKIsl.Vegetation.Shade");
            if (veg->hasCards()) veg->drawIndirect(cb, vegPar);
            if (grass) {
                mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (sunTlas && s->grassSunPipe ? s->grassSunPipe : s->grassPipe).get());
                veg->drawGrass(cb, vegPar);
            }
        }
        // Soft card edges. Ground grass and stones are opaque (and card art is off with them), so there is nothing to blend.
        if (!veg->grass()) {
            mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (sunTlas ? s->vegetationSunFringePipe : s->vegetationFringePipe).get());
            veg->drawIndirect(cb, vegPar);
        }
        mc2vk::dynrender::end(slotCtx, cb);
        gpuScope.end();
    }
    vk_render_pass_timer::End(cb, gos_render_pass_timer::Pass_AlphaVfx);
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) { setFallback("record_failed"); s->disabled = true; return false; }
    if (!culled) return false;

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    { ZoneScopedN("VKIsl.Vfx.Submit");
      uint64_t value = 0;
      if (slotCtx.submit(si, VK_NULL_HANDLE, &value) != VK_SUCCESS) { setFallback("submit_failed"); s->disabled = true; return false; }
      s->ticket[par] = value; s->vegTicket[vegPar] = value; }
    timerGuard.submitted();
    if (!g_health.nativeVegetationDraws) vlog("native_geometry kind=vegetation gpu_cull=1 regions=%u instances=%u", veg->regionCount(), veg->instanceCount());
    g_health.nativeVegetationDraws += 3;
    ++g_health.usedVulkan;
    return true;
}

void mc2_vk_vfx_vegetation_atlas(const mc2tex::TextureArrayCpu& atlas) {
    vegetationAtlas = atlas.levels.empty() ? nullptr : std::make_shared<mc2tex::TextureArrayCpu>(atlas);
}

// Mission unload: the sprite pages name texture identities of the mission that ended. Idle the GPU (every submitted set retired), drop the pages and
// reset the whole sprite chain; its capacity is kept for the next mission, so the chain length is the largest mission's need, not a sum.
extern "C" void mc2_vk_vfx_island_reset() {
    auto& ctx=mc2vk::getOrCreateEngineVulkanContext();
    auto* s=static_cast<VfxIsland*>(ctx.islandSlot(mc2vk::IslandSlot::Vfx).get());
    if (!s || !s->inited) return;
    ctx.waitIdle("vfx_reset");
    s->spritePool.logChain("vfx_sprite");
    const size_t before=s->pages.size();
    s->pages.clear();
    if (s->spritePool) s->spritePool.reset();
    vlog("sprite page cache reset on mission unload: pages_before=%zu pools=%zu",before,s->spritePool.length());
}

extern "C" void mc2_vk_vfx_island_destroy() {
    vlog("native_mesh_draws=%lu native_tube_draws=%lu native_vegetation_draws=%lu",
         g_health.nativeMeshDraws, g_health.nativeTubeDraws, g_health.nativeVegetationDraws);
    vlog("[VK_VFX] vulkan_available=%d used_vulkan=%lu vk_draws=%lu particles=%lu groups=%lu "
         "fallback_reason=\"%s\"",
         g_health.vulkanAvailable, g_health.usedVulkan, g_health.vkDraws,
         g_health.particles, g_health.groups, g_health.fallbackReason);
    mc2vk::getOrCreateEngineVulkanContext().retireIsland(mc2vk::IslandSlot::Vfx);
}

