// vulkan_sky_island.cpp -- VK-PARITY-F3: HDRI equirect sky co-write. See header.
// Structure follows vulkan_legacy_shape_island.cpp (shared-GBuffer LOAD pass,
// parity-fenced submit) and vulkan_water_island.cpp ensure_hdri (copy-once import).


#include "mission_environment_gpu.h"
#include "hitch_stats.h"
#include "visual_tuning_profile.h"
#include "utils/colour_grade.h"
#include <volk.h>
#include "load_scope.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()

#include <vk_mem_alloc.h>

#include "vk_image_resource.h"
#include "vk_island_util.h"
#include "vk_one_shot.h"
#include "vulkan_context.h"
#include "vk_dynamic_rendering.h"
#include "vk_barrier_batch_vk.h"
#include "vk_gpu_profile.h"   // VK-GPU-ZONES: MC2_VK_GPU_SCOPE
#include "vulkan_sky_island.h"
#include "vulkan_ground_last.h"
#include "vk_pipeline_registry.h"
#include "vk_hdri_source.h"
#include "vk_shared_gbuffer_gate.h"
#define MC2_VULKAN_SHARED_SCENE_COLOR_IMPL_ISLAND
#include "vulkan_shared_scene_color.h"
#define MC2_VULKAN_SHARED_SCENE_DEPTH_IMPL_ISLAND
#include "vulkan_shared_scene_depth.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cstdint>
#include <vector>
#include <string>
#include <utility>
#include <functional>
#include <tracy/Tracy.hpp>
#include "../../mclib/battle_bench_wait.h"

namespace {

struct Health { unsigned long attempted = 0, usedVulkan = 0; char fallbackReason[128] = {0}; };
Health g_health;
void setFallback(const char* r) {
    std::strncpy(g_health.fallbackReason, r ? r : "", sizeof(g_health.fallbackReason) - 1);
    g_health.fallbackReason[sizeof(g_health.fallbackReason) - 1] = 0;
}
void vlog(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vk_island_util::vlogv("[VK_SKY] ", fmt, ap);
    va_end(ap);
}

std::string spv_dir() { return vk_island_util::spvDir(); }

VkShaderModule load_spv(VkDevice device, std::string_view path) {
    return vk_island_util::loadSpv(device, path, vlog, true);
}

// LOCKSTEP with hdri_sky.frag SkyPC (push constant).
struct SkyPC {
    float invProj[16];
    float rotC0[4], rotC1[4], rotC2[4];
    float skyYaw;
    float encode;
};
static_assert(sizeof(SkyPC) == 120, "SkyPC lockstep");

// Owned objects are declared in creation order and released in reverse by the destructor, while the device is alive (the engine context releases the
// parked island ahead of the device).
struct Island : mc2vk::IslandState {
    bool inited = false, disabled = false;
    int  waitStrikes = 0;
    int  w = 0, h = 0;
    unsigned long long sceneGen = 0;   // shared scene targets colorRes/depthRes belong to
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE; uint32_t gfxFamily = UINT32_MAX;
    VkQueue queue = VK_NULL_HANDLE; VmaAllocator allocator = VK_NULL_HANDLE;
    struct VkImageResource* colorRes = nullptr;
    struct VkImageResource* depthRes = nullptr;
    VkDescriptorSet set = VK_NULL_HANDLE;   // allocated from `pool`, freed with it
    VkCommandBuffer cbuf[mc2vk::kMaxFramesInFlight] = {};           // allocated from `cpool`, freed with it
    mc2vk::GpuTicket submitted[mc2vk::kMaxFramesInFlight];          // per engine frame slot: the last submit that used cbuf[slot]
    uint64_t hdriGeneration = 0; bool hdriAttempted = false, hdriReal = false;   // the CPU HDRI generation imported

    mc2vk::OwnedCommandPool cpool[mc2vk::kMaxFramesInFlight];   // per-slot pools: vkResetCommandPool per frame; cpool[0] also serves the synchronous one-shot
    mc2vk::OwnedSampler samp;
    VkFormat sceneFmt = VK_FORMAT_UNDEFINED, depthFmt = VK_FORMAT_UNDEFINED;   // the pass is dynamic rendering: pipelines carry these formats
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    mc2vk::OwnedShaderModule vert, frag;
    mc2vk::OwnedPipelineLayout playout;
    mc2vk::OwnedPipeline pipe;
    mc2vk::ResidentTextureRef hdriTex;  // shared with the water island (vk_hdri_source.h acquireSharedHdri)
};

bool g_sessionDeclined = false;
int  g_initReachedBuild = 0;

struct Pending { bool valid = false; float invProj[16] = {}; float rot[9] = {}; float yaw = 0.f; uint64_t hdriGeneration = 0; };
Pending g_pending;

// The sky pipeline's create info in one place: init_island builds the runtime pipeline from it and mc2vk::pipereg::enumerateSky captures the same bytes.
// Owns every nested struct and is zeroed whole (padding included): a recipe key hashes these bytes.
struct SkyPipelineBuild {
    SkyPipelineBuild() { std::memset(static_cast<void*>(this), 0, sizeof *this); }
    SkyPipelineBuild(const SkyPipelineBuild&) = delete;
    SkyPipelineBuild& operator=(const SkyPipelineBuild&) = delete;
    VkPipelineVertexInputStateCreateInfo vin;
    VkPipelineInputAssemblyStateCreateInfo ia;
    VkPipelineViewportStateCreateInfo vps;
    VkPipelineRasterizationStateCreateInfo rs;
    VkPipelineMultisampleStateCreateInfo ms;
    VkDynamicState dyn[2];
    VkPipelineDynamicStateCreateInfo dsci;
    VkPipelineShaderStageCreateInfo stages[2];
    VkPipelineDepthStencilStateCreateInfo ds;
    VkPipelineColorBlendAttachmentState cba;
    VkPipelineColorBlendStateCreateInfo cb;
    VkFormat colorFmt;
    VkPipelineRenderingCreateInfo rendering;
    VkGraphicsPipelineCreateInfo gp;
};
VkResult sky_make_layout(VkDevice device, VkDescriptorSetLayout dsl, VkPipelineLayout* out) {
    VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SkyPC)};
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1; plci.pSetLayouts = &dsl; plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
    return vkCreatePipelineLayout(device, &plci, nullptr, out);
}
void sky_fill_pipeline(SkyPipelineBuild& b, VkShaderModule vert, VkShaderModule frag, VkPipelineLayout layout, VkFormat sceneFmt, VkFormat depthFmt) {
    b.vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    b.ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO; b.ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    b.vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO; b.vps.viewportCount = 1; b.vps.scissorCount = 1;
    b.rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    b.rs.polygonMode = VK_POLYGON_MODE_FILL; b.rs.cullMode = VK_CULL_MODE_NONE;
    b.rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; b.rs.lineWidth = 1.0f;
    b.ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO; b.ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    b.dyn[0] = VK_DYNAMIC_STATE_VIEWPORT; b.dyn[1] = VK_DYNAMIC_STATE_SCISSOR;
    b.dsci.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO; b.dsci.dynamicStateCount = 2; b.dsci.pDynamicStates = b.dyn;
    b.stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    b.stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; b.stages[0].module = vert; b.stages[0].pName = "main";
    b.stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    b.stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; b.stages[1].module = frag; b.stages[1].pName = "main";
    b.ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    b.ds.depthTestEnable = VK_TRUE; b.ds.depthWriteEnable = VK_FALSE; b.ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    b.cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    b.cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO; b.cb.attachmentCount = 1; b.cb.pAttachments = &b.cba;
    b.colorFmt = sceneFmt;
    b.rendering = mc2vk::dynrender::pipelineInfo(1, &b.colorFmt, depthFmt);
    b.gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    b.gp.stageCount = 2; b.gp.pStages = b.stages; b.gp.pVertexInputState = &b.vin; b.gp.pInputAssemblyState = &b.ia;
    b.gp.pViewportState = &b.vps; b.gp.pRasterizationState = &b.rs; b.gp.pMultisampleState = &b.ms;
    b.gp.pDepthStencilState = &b.ds; b.gp.pColorBlendState = &b.cb; b.gp.pDynamicState = &b.dsci;
    b.gp.pNext = &b.rendering;
    b.gp.layout = layout; b.gp.renderPass = VK_NULL_HANDLE; b.gp.subpass = 0;
}
// The one-binding set layout (HDRI sampler) the island's descriptor set uses.
VkResult sky_make_set_layout(VkDevice device, VkDescriptorSetLayout* out) {
    VkDescriptorSetLayoutBinding b{};
    b.binding = 0; b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b.descriptorCount = 1; b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; lci.bindingCount = 1; lci.pBindings = &b;
    return vkCreateDescriptorSetLayout(device, &lci, nullptr, out);
}

void update_set(Island* s) {
    VkDescriptorImageInfo ii{};
    ii.sampler = s->samp.get(); ii.imageView = s->hdriTex.view(); ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.dstSet = s->set; w.dstBinding = 0;
    w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &ii;
    vkUpdateDescriptorSets(s->device, 1, &w, 0, nullptr);
}

struct EarlyHdri {
    bool valid = false;
    uint64_t generation = 0;
    mc2vk::SharedHdri hdri;
};
EarlyHdri g_earlyHdri;
void dropEarlyHdri() { g_earlyHdri = {}; }

// HDRI import: the sky and water islands share ONE resident image per load generation (vk_hdri_source.h acquireSharedHdri; the residency
// dedupes on the key). Called before recording. On failure/absence a 1x1 black dummy is bound (sky = black, the same as GL's "no HDRI" baseline).
bool ensure_hdri(Island* s, uint64_t generation) {
    // Keyed on the CPU copy's load generation: a reloaded HDRI can come back under the same GL name.
    if (s->hdriAttempted && s->hdriGeneration == generation) return static_cast<bool>(s->hdriTex);
    s->hdriAttempted = true; s->hdriGeneration = generation; s->hdriReal = false;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (s->hdriTex) { ctx.waitIdle("hdri_replace"); s->hdriTex = {}; }
    const char* reason = "";
    mc2vk::SharedHdri hdri;
    if (g_earlyHdri.valid && g_earlyHdri.generation == generation) {
        hdri = std::move(g_earlyHdri.hdri);
        g_earlyHdri.valid = false;
        g_earlyHdri.generation = 0;
    } else {
        if (g_earlyHdri.valid) dropEarlyHdri();
        hdri = [&] { MC2_LOAD_SCOPE("sky.hdri.acquire"); return mc2vk::acquireSharedHdri(s->phys, generation, &reason); }();
    }
    if (generation != 0 && !hdri.real) vlog("HDRI not imported (%s) -- black sky.", reason);
    if (!hdri.texture) { s->hdriAttempted = false; return false; }
    // Load-only barrier: decode, upload and publish before the first sky frame.
    if (!ctx.textures().ready(hdri.texture.get())) { MC2_LOAD_SCOPE("sky.hdri.finishLoading"); ctx.textures().finishLoading(); }
    if (!ctx.textures().ready(hdri.texture.get()) || hdri.texture.view() == VK_NULL_HANDLE) { vlog("HDRI image not resident -- no sky this frame."); s->hdriAttempted = false; return false; }
    s->hdriTex = std::move(hdri.texture);
    s->hdriReal = hdri.real;
    if (hdri.real) (void)gos_DropHdriCpuLevels(generation);   // the card has it (ready, held by this island); a late reader reads the file again
    ctx.waitIdle("hdri_descriptors");
    update_set(s);
    const auto [residentW, residentH] = s->hdriTex.extent();   // after the residency's refusals: what the sky samples
    vlog("HDRI %s import: authored %dx%d resident %ux%u fmt=%d mips=%u source_version=%llu (shared with water).", hdri.real ? "REAL" : "DUMMY", hdri.w, hdri.h, residentW, residentH, static_cast<int>(hdri.fmt), hdri.mips, static_cast<unsigned long long>(generation));
    return true;
}

bool init_island(Island* s, int w, int h) {
    s->w = w; s->h = h; s->sceneGen = mc2SharedSceneColorGeneration();
    ++g_health.attempted;
    g_initReachedBuild = 0;
    if (!mc2vk::ensureEngineVulkanContext()) { setFallback("engine_vk_context_birth_failed"); return false; }
    mc2vk::VulkanContext& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (!ctx.valid()) { setFallback("engine_vk_context_not_valid"); return false; }
    s->phys = ctx.physicalDevice(); s->device = ctx.device(); s->queue = ctx.graphicsQueue();
    s->gfxFamily = ctx.graphicsFamily(); s->allocator = ctx.allocator();
    if (s->device == VK_NULL_HANDLE || s->allocator == VK_NULL_HANDLE) { setFallback("device_or_allocator_null"); return false; }
    s->colorRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
    s->depthRes = mc2SharedSceneDepthGetResource();
    if (!s->colorRes || !s->depthRes) { setFallback("shared_gbuffer_not_ready"); return false; }
    g_initReachedBuild = 1;

    {
        VkCommandPoolCreateInfo cpi{};
        cpi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpi.flags = 0; cpi.queueFamilyIndex = s->gfxFamily;
        for (uint32_t i = 0; i < mc2vk::kMaxFramesInFlight; ++i) {
            if (!mc2vk::create(s->cpool[i], s->device, [&](VkCommandPool* h) { return vkCreateCommandPool(s->device, &cpi, nullptr, h); })) { setFallback("cmdpool_failed"); return false; }
            VkCommandBufferAllocateInfo cbi{};
            cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cbi.commandPool = s->cpool[i].get(); cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbi.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(s->device, &cbi, &s->cbuf[i]) != VK_SUCCESS) { setFallback("cmdbuf_failed"); return false; }
        }
    }
    {   // sampler: same as the water island's HDRI sampler (linear, clamp, full mip range)
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        mc2vk::hdriSamplerAniso(sci);
        if (!mc2vk::create(s->samp, s->device, [&](VkSampler* h) { return vkCreateSampler(s->device, &sci, nullptr, h); })) { setFallback("sampler_failed"); return false; }
    }
    {   // scene pass formats: colour0 + depth LOAD/STORE (depth is read-only in use, stored unchanged); recorded with dynamic rendering, no VkRenderPass/VkFramebuffer
        s->sceneFmt = s->colorRes->format;
        s->depthFmt = reinterpret_cast<VkImageResource*>(s->depthRes)->format;
    }
    {   // descriptor: binding 0 = HDRI sampler
        if (!mc2vk::create(s->dsl, s->device, [&](VkDescriptorSetLayout* h) { return sky_make_set_layout(s->device, h); })) { setFallback("dsl_failed"); return false; }
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO; pci.maxSets = 1; pci.poolSizeCount = 1; pci.pPoolSizes = &ps;
        if (!mc2vk::create(s->pool, s->device, [&](VkDescriptorPool* h) { return vkCreateDescriptorPool(s->device, &pci, nullptr, h); })) { setFallback("pool_failed"); return false; }
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        const VkDescriptorSetLayout dslHandle = s->dsl.get();
        dsai.descriptorPool = s->pool.get(); dsai.descriptorSetCount = 1; dsai.pSetLayouts = &dslHandle;
        if (MC2_VK_ALLOC_SETS(s->device, &dsai, &s->set) != VK_SUCCESS) { setFallback("set_failed"); return false; }
    }
    {   // pipeline
        s->vert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "hdri_sky.vert.spv"));
        s->frag = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "hdri_sky.frag.spv"));
        if (!s->vert || !s->frag) { setFallback("spv_load_failed"); return false; }
        const VkDescriptorSetLayout dslHandle = s->dsl.get();
        if (!mc2vk::create(s->playout, s->device, [&](VkPipelineLayout* h) { return sky_make_layout(s->device, dslHandle, h); })) { setFallback("playout_failed"); return false; }
        SkyPipelineBuild b;
        sky_fill_pipeline(b, s->vert.get(), s->frag.get(), s->playout.get(), s->sceneFmt, s->depthFmt);
        if (!mc2vk::create(s->pipe, s->device, [&](VkPipeline* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &b.gp, nullptr, h); })) { setFallback("pipeline_failed"); return false; }
        mc2vk::nameObject(s->device, s->pipe.get(), "sky.pipe");
    }
    s->inited = true; setFallback("");
    vlog("island initialized %dx%d (HDRI equirect sky -> shared color0; GEQUAL z=0, no depth write).", w, h);
    return true;
}

} // namespace

// ---- pipeline registry (PERF-32 slice 10): the sky pass's one pipeline, described from the device and the scene formats alone with the same sky_fill_pipeline. ----
void mc2vk::pipereg::enumerateSky(const Environment& env, const warm::ShaderFn& shaders, std::vector<warm::RegistryRecipe>& out) {
    const VkDevice dev = env.device;
    if (dev == VK_NULL_HANDLE) return;
    const mc2vk::OwnedShaderModule vert(dev, load_spv(dev, env.spvDir + "hdri_sky.vert.spv"));
    const mc2vk::OwnedShaderModule frag(dev, load_spv(dev, env.spvDir + "hdri_sky.frag.spv"));
    if (!vert || !frag) return;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkPipelineLayout pl = VK_NULL_HANDLE;
    if (sky_make_set_layout(dev, &dsl) == VK_SUCCESS && sky_make_layout(dev, dsl, &pl) == VK_SUCCESS) {
        SkyPipelineBuild b;
        sky_fill_pipeline(b, vert.get(), frag.get(), pl, env.sceneColor, env.sceneDepth);
        out.push_back({"sky", "sky", warm::captureGraphics(b.gp, shaders)});
    }
    if (pl) vkDestroyPipelineLayout(dev, pl, nullptr);
    if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, nullptr);
}

extern "C" int mc2_vk_sky_island_enabled(void) { return g_sessionDeclined ? 0 : 1; }

extern "C" void mc2_vk_sky_acquire_hdri_early(void) {
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (!ctx.valid()) return;
    const uint64_t generation = mc2vk::hdriCpuGeneration();
    if (generation == 0) { dropEarlyHdri(); return; }
    if (g_earlyHdri.valid && g_earlyHdri.generation == generation) return;
    dropEarlyHdri();
    const char* reason = "";
    mc2vk::SharedHdri hdri = [&] { MC2_LOAD_SCOPE("sky.hdri.acquire"); return mc2vk::acquireSharedHdri(ctx.physicalDevice(), generation, &reason); }();
    if (!hdri.real || !hdri.texture) return;
    g_earlyHdri.generation = generation;
    g_earlyHdri.hdri = std::move(hdri);
    g_earlyHdri.valid = true;
}

extern "C" void mc2_vk_sky_submit(const float* invProj16, const float* invViewRot9, float skyYaw, uint64_t hdriGeneration) {
    if (!invProj16 || !invViewRot9) return;
    std::memcpy(g_pending.invProj, invProj16, sizeof(g_pending.invProj));
    std::memcpy(g_pending.rot, invViewRot9, sizeof(g_pending.rot));
    g_pending.yaw = skyYaw; g_pending.hdriGeneration = hdriGeneration; g_pending.valid = true;
}

extern "C" int mc2_vk_sky_island_prewarm(int w,int h) {
    auto& ctx=mc2vk::getOrCreateEngineVulkanContext();
    if(!ctx.valid() || w<=0 || h<=0) return 0;
    auto& slot=ctx.islandSlot(mc2vk::IslandSlot::Sky);
    if(!slot) {
        MC2_LOAD_SCOPE("sky.init");
        auto fresh=std::make_unique<Island>();
        if(!init_island(fresh.get(),w,h)) { ctx.waitIdle("sky_prewarm_failure"); return 0; }
        slot=std::move(fresh);
    }
    MC2_LOAD_SCOPE("sky.hdri");
    return ensure_hdri(static_cast<Island*>(slot.get()), mc2vk::hdriCpuGeneration()) ? 1 : 0;
}

extern "C" int mc2_vk_sky_island_run(int w, int h) {
    ZoneScopedN("VK-sky-island");
    mc2_hitch2::Scope hitchIsland("island.sky");
    Pending p = g_pending;
    g_pending.valid = false;   // consume: a frame with no sky submit draws no sky
    if (g_sessionDeclined || !p.valid || w <= 0 || h <= 0) return 0;

    // The island lives in the engine context's slot: the context releases it ahead of the device whatever path ends the process.
    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    std::unique_ptr<mc2vk::IslandState>& slot = slotCtx.islandSlot(mc2vk::IslandSlot::Sky);
    if (slot) {
        const Island* parked = static_cast<const Island*>(slot.get());
        if (parked->w != w || parked->h != h || parked->sceneGen != mc2SharedSceneColorGeneration()) {
            // The pass is viewport-dynamic and only the shared scene views depend on the size, so a resize keeps the island and its 16k HDRI
            // (about 1 GB, re-imported on every alt-tab/resize before). Only a changed attachment format needs a fresh pipeline.
            Island* live = static_cast<Island*>(slot.get());
            VkImageResource* const color = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
            VkImageResource* const depth = mc2SharedSceneDepthGetResource();
            if (color && depth && color->format == live->sceneFmt && depth->format == live->depthFmt) {
                live->colorRes = color; live->depthRes = depth; live->w = w; live->h = h; live->sceneGen = mc2SharedSceneColorGeneration();
            } else slotCtx.retireIsland(mc2vk::IslandSlot::Sky);
        }
    }
    if (!slot) {
        auto fresh = std::make_unique<Island>();
        if (!init_island(fresh.get(), w, h)) {
            const bool permanent = (g_initReachedBuild != 0);
            slotCtx.waitIdle("sky_init_failure");   // objects made before the failure may have been submitted
            if (permanent) { g_sessionDeclined = true; vlog("permanent init failure (%s) -- flat clear sky.", g_health.fallbackReason); }
            return 0;
        }
        slot = std::move(fresh);
    }
    Island* s = static_cast<Island*>(slot.get());
    if (s->disabled || !s->inited) return 0;
    if (!ensure_hdri(s, p.hdriGeneration) || !s->hdriTex) { setFallback("hdri_import_failed"); return 0; }

    // GPU-FRONTIER-1: the slot follows the engine frame and the wait is on this island's own previous submit at that slot. The shared scene-color
    // fence ring this replaces flipped per island call, so every island waited on a submit made earlier in the SAME frame.
    mc2vk::VulkanContext& rctx = mc2vk::getOrCreateEngineVulkanContext();
    const uint32_t par = rctx.frameContext().slot;
    { ZoneScopedN("VKIsl.Sky.FenceWait"); mc2::battlebench::WaitScope gpuWait1(mc2::battlebench::WaitGpuMainNs);
      if (!vk_island_util::waitStrike(s->waitStrikes, s->disabled, rctx.wait(s->submitted[par], 5000000000ull, "sky submission slot"), "VK_SKY")) { setFallback("submission_slot_timeout"); vlog("LOUD: submission slot wait timed out (5 s); skipping this frame, will retry next frame."); return 0; } }

    // The push constants and every handle the recording needs are copied here; the recording itself runs on a worker with the frame's other recorded
    // islands (VulkanContext::submitRecorded).
    SkyPC pc{};
    std::memcpy(pc.invProj, p.invProj, sizeof(pc.invProj));
    for (int i = 0; i < 3; ++i) { pc.rotC0[i] = p.rot[i]; pc.rotC1[i] = p.rot[3 + i]; pc.rotC2[i] = p.rot[6 + i]; }
    pc.skyYaw = p.yaw;
    pc.encode = colour_grade::latched().skyEncode;
    const auto radiance = mc2::environment::skyDisplayScale(visualTuning_environment());
    pc.rotC0[3] = radiance[0]; pc.rotC1[3] = radiance[1]; pc.rotC2[3] = radiance[2];
    const VkImageView colorView = s->colorRes->view.get();
    const VkImageView depthView = reinterpret_cast<VkImageResource*>(s->depthRes)->view.get();
    const VkFormat depthFmt = s->depthFmt;
    mc2vk::VulkanContext* const dctx = &rctx;
    const VkPipeline pipe = s->pipe.get();
    const VkPipelineLayout playout = s->playout.get();
    const VkDescriptorSet set = s->set;
    auto draw = [pc, dctx, colorView, depthView, depthFmt, pipe, playout, set, w, h](VkCommandBuffer cb) {
        MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.Sky");
        mc2vk::dynrender::sceneLoadBarrier(*dctx, cb);
        mc2vk::dynrender::beginLoad(*dctx, cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1, &colorView, depthView, depthFmt);
        VkViewport vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, {static_cast<uint32_t>(w), static_cast<uint32_t>(h)}};
        vkCmdSetViewport(cb, 0, 1, &vp);
        vkCmdSetScissor(cb, 0, 1, &scissor);
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, playout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, playout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        mc2::battlebench::add(mc2::battlebench::DrawSky), vkCmdDraw(cb, 3, 1, 0, 0);
        mc2vk::dynrender::end(*dctx, cb);
    };
    // MC2_GROUND_LAST: while the ground's colour waits, the sky waits behind it (it only fills pixels nothing wrote depth to).
    if (mc2::ground_last::attach(draw)) { s->submitted[par] = rctx.tracker().now(); ++g_health.usedVulkan; return 1; }
    auto record = [draw](VkCommandBuffer cb) -> bool {
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
        draw(cb);
        return vkEndCommandBuffer(cb) == VK_SUCCESS;
    };
    auto done = [s](bool ok) { if (!ok) { setFallback("record_failed"); s->disabled = true; } };
    { ZoneScopedN("VKIsl.Sky.Submit");   // the reservation in the deferred submit batch; the recording runs at the flush
      if (slotCtx.submitRecorded(std::move(record), std::move(done), nullptr) != VK_SUCCESS) return 0; }   // done(false) already disabled the island
    s->submitted[par] = rctx.tracker().now();
    ++g_health.usedVulkan;
    static bool s_firstOk = false;
    if (!s_firstOk) { vlog("first HDRI sky co-write (hdriReal=%d).", s->hdriReal ? 1 : 0); s_firstOk = true; }
    return 1;
}

extern "C" void mc2_vk_sky_island_destroy(void) {
    vlog("used_vulkan=%lu fallback_reason=\"%s\"", g_health.usedVulkan, g_health.fallbackReason);
    dropEarlyHdri();
    mc2vk::getOrCreateEngineVulkanContext().retireIsland(mc2vk::IslandSlot::Sky);
}

