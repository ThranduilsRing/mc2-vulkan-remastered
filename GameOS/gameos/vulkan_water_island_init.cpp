// VK water island: init_island: the shared-device borrow, the GBuffer / depth images, buffers, render pass and pipeline.
// Declared in the class headers; shared names in vulkan_water_island_internal.h.
#include "vk_owned.h"
#include "vulkan_water_island_internal.h"
#include "vk_dynamic_rendering.h"
#include "hud_mask.h"
#include "Gates/own/MC2_HUD_SKIP.h"
#include "vk_pipeline_registry.h"
#include "Gates/render_options.h"
#include "Gates/own/MC2_SCANNED_HEADLAND.h"
#include "scanned_cliff.h"
int gos_GetWaterFsDebugMode();



namespace vk_water_detail {

int g_waterInitReachedBuild = 0;

// One-time init: borrow the shared device, build the exportable color seam,
// gbuffer1 + depth images, recipe/thin/UBO buffers, render pass, pipeline.
// Coverage pass of the High live planar reflection (rasterises the water surface into the mask image). Built with the live reflection resources:
// the pipeline is unused when the reflection setting is below High or the map has no water.
static auto with_mask_coverage(const WaterIsland* s, const auto& use) {
    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    VkPhysicalDeviceFeatures waterFeatures{};
    vkGetPhysicalDeviceFeatures(s->phys, &waterFeatures);
    rs.depthClampEnable = waterFeatures.depthClamp;
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_GREATER;
    VkPipelineColorBlendAttachmentState cba[2]{};
    cba[0].blendEnable = VK_FALSE;
    cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba[0].colorBlendOp = VK_BLEND_OP_ADD;
    cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba[0].alphaBlendOp = VK_BLEND_OP_ADD;
    cba[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    cba[1].blendEnable = VK_FALSE; cba[1].colorWriteMask = 0;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 2; cb.pAttachments = cba;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = s->vert.get(); stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = s->frag.get(); stages[1].pName = "main";
    const int32_t coverage = 1;
    const VkSpecializationMapEntry entry{11, 0, sizeof(coverage)};
    const VkSpecializationInfo spec{1, &entry, sizeof(coverage), &coverage};
    stages[1].pSpecializationInfo = &spec;
    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyns{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyns.dynamicStateCount = 2; dyns.pDynamicStates = dynamicStates;
    const VkFormat maskFormats[2]{VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_UNDEFINED};
    const auto maskRendering = mc2vk::dynrender::pipelineInfo(2, maskFormats, s->sceneDepthFmt);
    VkGraphicsPipelineCreateInfo gp{};
    gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp.stageCount = 2; gp.pStages = stages;
    gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia;
    gp.pDynamicState = &dyns;
    gp.pViewportState = &vps; gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb;
    gp.layout = s->playout.get(); gp.renderPass = VK_NULL_HANDLE; gp.subpass = 0;
    gp.pNext = &maskRendering;
    return use(gp);
}

bool create_mask_coverage(WaterIsland* s) {
    return with_mask_coverage(s, [&](const VkGraphicsPipelineCreateInfo& gp) {
        return mc2vk::create(s->maskCoverage, s->device, [&](auto* h) {
            return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &gp, nullptr, h);
        });
    });
}


static VkResult create_water_set_layout(VkDevice device, VkDescriptorSetLayout* out) {
    VkDescriptorSetLayoutBinding b[19]{};
    b[0].binding = 0; b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    b[0].descriptorCount = 1; b[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    b[1].binding = 1; b[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    // HORIZON-WAVE-1: the VS reads the camera position from this block too (grazing-angle wave fade).
    b[1].descriptorCount = 1; b[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    b[2].binding = 5; b[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[2].descriptorCount = 1; b[2].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    b[3].binding = 6; b[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[3].descriptorCount = 1; b[3].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    // RUNG-6.5: HDRI equirect (copy-once import), FS-only.
    b[4].binding = 2; b[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[4].descriptorCount = 1; b[4].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    // VK-PARITY-WATER-SHORE-1: shore height (3) + shore mask (4), FS-only.
    for (int k = 0; k < 2; ++k) {
        b[5 + k].binding = 3 + k; b[5 + k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[5 + k].descriptorCount = 1; b[5 + k].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    // The static shadow bake's mask (7), FS-only: the water surface reads the same static shadow as the ground under it.
    b[7].binding = 7; b[7].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[7].descriptorCount = 1; b[7].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    b[8].binding=24; b[8].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[8].descriptorCount=1; b[8].stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
    b[9].binding=25; b[9].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    b[9].descriptorCount=1; b[9].stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
    for (int k=0;k<2;++k) {
        b[10+k].binding=k==0 ? 8 : 11;
        b[10+k].descriptorType=k==1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[10+k].descriptorCount=1;
        b[10+k].stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    b[12].binding=13; b[12].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[12].descriptorCount=1; b[12].stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
    b[13] = {14, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[14] = {9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[15] = {17, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[16] = {18, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[17] = {19, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[18] = {20, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // the wind waves (vulkan_water_wave_field.cpp)
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 19; lci.pBindings = b;
    return vkCreateDescriptorSetLayout(device, &lci, nullptr, out);
}

static VkResult create_water_pipeline_layout(VkDevice device, VkDescriptorSetLayout water,
        VkDescriptorSetLayout ground, VkDescriptorSetLayout sun, VkPipelineLayout* out) {
    const VkDescriptorSetLayout layouts[]{water, ground, sun};
    VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    ci.setLayoutCount = sun ? 3u : 2u;
    ci.pSetLayouts = layouts;
    return vkCreatePipelineLayout(device, &ci, nullptr, out);
}

static bool visit_water_pipelines(WaterIsland* s, VkDriverId waterDrv, bool depthDebug, const auto& use) {
    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO; // count=0 (procedural)
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    VkPhysicalDeviceFeatures waterFeatures{};
    vkGetPhysicalDeviceFeatures(s->phys, &waterFeatures);
    rs.depthClampEnable = waterFeatures.depthClamp;
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Strict reverse-Z rejects coplanar dry terrain at the physical water level.
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_GREATER;
    // MC2_HUD_SKIP: no water behind the opaque HUD (the absorption and the colour draw both come from this state).
    if (mc2::gate::get<"MC2_HUD_SKIP">() && mc2vk::dynrender::formatHasStencil(s->sceneDepthFmt)) {
        ds.stencilTestEnable = VK_TRUE;
        ds.front = ds.back = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, mc2::hud_mask::kStencil, 0u, 0u};
    }

    // RUNG 6 tier1 blend: in-place over the LOADed scene color. The FS emits
    // premultiplied (col*a, a), producing the same RGB result as GL's
    // straight-alpha SRC_ALPHA/ONE_MINUS_SRC_ALPHA water pass.
    VkPipelineColorBlendAttachmentState cba[2]{};
    cba[0].blendEnable = VK_TRUE;
    cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba[0].colorBlendOp = VK_BLEND_OP_ADD;
    cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba[0].alphaBlendOp = VK_BLEND_OP_ADD;
    cba[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    // Attachment 1 = shared scene normal. GL's water GBuffer1 output has src.a
    // 0, so under GL's SRC_ALPHA blend it contributes nothing; writeMask=0 is
    // the exact no-op without requiring independentBlend.
    cba[1].blendEnable = VK_FALSE;
    // Keep normal RGB masked. Water shades its own light, so its alpha marker
    // must prevent the screen resolve from darkening the reflected sky again.
    cba[1].colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 2; cb.pAttachments = cba;

    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = s->vert.get(); stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = s->frag.get(); stages[1].pName = "main";
    // Metal (KosmicKrisp / MoltenVK) aliases the deep-water swell into dark lines at grazing views; only it takes the footprint fade.
    const int32_t swellFade = (waterDrv == VK_DRIVER_ID_MESA_KOSMICKRISP || waterDrv == VK_DRIVER_ID_MOLTENVK) ? 1 : 0;
    int32_t waterSpecData[3]{0, s->lowQuality ? 1 : 0, swellFade};
    const VkSpecializationMapEntry waterEntries[3]{{14, 0, sizeof(int32_t)}, {15, sizeof(int32_t), sizeof(int32_t)}, {16, 2 * sizeof(int32_t), sizeof(int32_t)}};
    const VkSpecializationInfo waterSpec{3, waterEntries, sizeof(waterSpecData), waterSpecData};
    stages[1].pSpecializationInfo = &waterSpec;
    VkGraphicsPipelineCreateInfo gp{};
    gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp.stageCount = 2; gp.pStages = stages;
    gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia;
    // The island keeps these pipelines when the scene attachments resize.
    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyns{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyns.dynamicStateCount = 2; dyns.pDynamicStates = dynamicStates;
    gp.pDynamicState = &dyns;
    gp.pViewportState = &vps; gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb;
    gp.layout = s->playout.get(); gp.renderPass = VK_NULL_HANDLE; gp.subpass = 0;
    const VkPipelineRenderingCreateInfo sceneRendering = mc2vk::dynrender::pipelineInfo(2, s->sceneFmts, s->sceneDepthFmt);
    gp.pNext = &sceneRendering;
    if (!use("main", s->pipe, gp)) return false;
    stages[1].module = s->fragEarly.get();
    if (!use("early", s->pipeEarly, gp)) return false;
    if (s->sunReady) {
        stages[1].module = s->fragEarlySun.get();
        if (!use("early-sun", s->pipeEarlySun, gp)) return false;
        stages[1].module = s->fragSun.get();
        if (!use("sun", s->pipeSun, gp)) return false;
    }
    stages[1].module = s->frag.get();
    waterSpecData[0] = 1;
    ds.depthWriteEnable = VK_FALSE;
    cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    cba[0].colorWriteMask &= ~VK_COLOR_COMPONENT_A_BIT;
    cba[1].colorWriteMask = 0;
    if (!use("absorption", s->absorption, gp)) return false;
    if (!depthDebug) return true;

    waterSpecData[0] = 0;
    ds.depthWriteEnable = VK_TRUE;
    cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba[0].colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
    cba[1].colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
    const VkSpecializationMapEntry vsEntry{12, 0, sizeof(int32_t)};
    const VkSpecializationMapEntry fsEntry{13, 0, sizeof(int32_t)};
    const char* debugNames[]{"debug-physical", "debug-displaced", "debug-overlay"};
    cba[0].blendEnable = VK_FALSE;
    for (int32_t pass = 1; pass <= 3; ++pass) {
        const int32_t physical = pass != 2;
        const VkSpecializationInfo vsSpec{1, &vsEntry, sizeof(physical), &physical};
        const VkSpecializationInfo fsSpec{1, &fsEntry, sizeof(pass), &pass};
        stages[0].pSpecializationInfo = &vsSpec;
        stages[1].pSpecializationInfo = &fsSpec;
        ds.depthWriteEnable = pass == 3 ? VK_TRUE : VK_FALSE;
        cba[1].colorWriteMask = pass == 3 ? VK_COLOR_COMPONENT_A_BIT : 0;
        if (!use(debugNames[pass - 1], s->debugWater[pass - 1], gp)) return false;
    }
    return true;
}

// The colour pipeline again with one shade module and spec constant 18 (the atoll sea compiled in); `use` gets the create info.
static void with_sea_spec(WaterIsland* s, VkDriverId driver, VkShaderModule colour, const auto& use) {
    visit_water_pipelines(s, driver, false, [&](std::string_view name, mc2vk::OwnedPipeline&, const VkGraphicsPipelineCreateInfo& gp) {
        if (name != "main") return true;
        VkPipelineShaderStageCreateInfo stages[2]{gp.pStages[0], gp.pStages[1]};
        const VkSpecializationInfo& base = *stages[1].pSpecializationInfo;
        std::vector<VkSpecializationMapEntry> entries(base.pMapEntries, base.pMapEntries + base.mapEntryCount);
        std::vector<char> data(static_cast<const char*>(base.pData), static_cast<const char*>(base.pData) + base.dataSize);
        const int32_t on = 1;
        entries.push_back({18, static_cast<uint32_t>(data.size()), sizeof(on)});
        data.insert(data.end(), reinterpret_cast<const char*>(&on), reinterpret_cast<const char*>(&on) + sizeof(on));
        const VkSpecializationInfo spec{static_cast<uint32_t>(entries.size()), entries.data(), data.size(), data.data()};
        stages[1].module = colour; stages[1].pSpecializationInfo = &spec;
        VkGraphicsPipelineCreateInfo mine = gp; mine.pStages = stages;
        use(mine);
        return false;
    });
}

// MC2_WATER_SEA_CONST: the pipeline for one shade module, built on a worker; until it is there the general one draws.
VkPipeline seaWaterPipeline(WaterIsland* s, VkDriverId driver, VkShaderModule colour, int slot, uint64_t frame) {
    auto& building = s->seaBuilding[slot];
    if (!s->seaAsked[slot]) {
        s->seaAsked[slot] = true;
        building = std::async(std::launch::async, [s, driver, colour] {
            mc2vk::OwnedPipeline pipe;
            with_sea_spec(s, driver, colour, [&](const VkGraphicsPipelineCreateInfo& gp) {
                mc2vk::create(pipe, s->device, [&](auto* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &gp, nullptr, h); });
            });
            return pipe;
        });
    } else if (building.valid() && building.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        s->seaPipe[slot] = building.get();
        vlog("[WATER_SEA_CONST] compile slot=%d ok=%d frame=%llu", slot, static_cast<int>(static_cast<bool>(s->seaPipe[slot])), static_cast<unsigned long long>(frame));
    }
    return s->seaPipe[slot].get();
}

static bool earlyVariant(std::string_view name) {
    return name == "early" || name == "early-sun";
}

void requestEarlyWater(WaterIsland* s, VkDriverId driver, bool sun, uint64_t frame) {
    auto& wanted = sun ? s->pipeEarlySun : s->pipeEarly;
    auto& next = s->nextEarlyRequest[sun];
    if (wanted || frame < next) return;
    // Reconstruct the same description only occasionally during a long compile.
    // A missing recipe, failed compile or shader reload keeps the general path.
    next = UINT64_MAX;
    visit_water_pipelines(s, driver, false, [&](std::string_view, mc2vk::OwnedPipeline& pipe,
                                                const VkGraphicsPipelineCreateInfo& gp) {
        if (&pipe != &wanted) return true;
        // A pending request is normal and must not latch a device creation error.
        VkPipeline handle = VK_NULL_HANDLE;
        const VkResult result = mc2vk::infra::requestGraphics(s->device, gp, &handle, frame);
        if (result == VK_SUCCESS) pipe = mc2vk::OwnedPipeline(s->device, handle);
        if (result == VK_NOT_READY) next = frame + 16;
        return true;
    });
}

bool wantCliffList() {
    if (!mc2::gate::get<"MC2_SCANNED_HEADLAND">()) return false;
    return bool(mc2::cliff::drawnAsset());
}

bool init_island(WaterIsland* s, int w, int h) {
    s->w = w; s->h = h; s->sceneGen = mc2SharedSceneColorGeneration();
    s->lowQuality = mc2::options::current().baseQuality < 2;
    ++g_health.attempted;
    g_waterInitReachedBuild = 0;

    // Bring up the shared engine device on demand (a no-op once born); not ready => retry next frame.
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

    // ---- RUNG 6 (tier1): borrow the SHARED scene GBuffer (color0+normal+depth)
    // the scene renders into. Not ready => retry next frame.
    // VK-RUNG8-ITEM5: fire the one-shot MC2_VK_WATER_DIRECT_CHAIN deprecation note if
    // the retired gate was explicitly set (result ignored — always direct-chain-native).
    (void)waterDirectChainRequested();

    s->tier1 = true;
    s->sColorRes  = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
    s->sNormalRes = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
    s->sDepthRes  = mc2SharedSceneDepthGetResource();
    // VK-RUNG8-ITEM5: direct-chain-native only. The shared GBuffer is VK-only and
    // left Vulkan-owned by the upstream first-owner; only the VkImageResources are
    // required (no GL interop view, no GL<->VK semaphore handoff).
    if (!s->sColorRes || !s->sNormalRes || !s->sDepthRes) {
        setFallback("shared_gbuffer_not_ready");
        return false;
    }
    g_waterInitReachedBuild = 1;
    s->useInterop = false;
    vlog("TIER-1 shared scene GBuffer seam ACTIVE - in-place water co-write "
         "(color0+normal+depth, no composite, direct-chain native, no interop).");
    // ---- Recipe SSBO (mission-static, copied once at first run). Sized to the
    // current recipe count; if empty now, deferred to run() first frame. ----
    {
        const uint32_t rc = WaterStream::GetRecipeCount();
        // 64B/recipe (WaterRecipe). Allocate at least 1 to keep the descriptor valid.
        s->recipeBytes = static_cast<VkDeviceSize>((rc ? rc : 1)) * 64;
        if (!make_buffer(s, s->recipeBuf, s->recipeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "water.recipeBuf")) return false;
    }
    // Thin SSBOs (per parity slot) — start with a small ring; grows in run().
    for (uint32_t par = 0; par < mc2vk::kMaxFramesInFlight; ++par)
        if (!ensure_thin_capacity(s, par, 64 * 1024)) return false; // ~1365 records to start
    // ---- Scene pass (VK_KHR_dynamic_rendering, no VkRenderPass/VkFramebuffer): color0 (shared, LOAD scene color, alpha-blend, STORE) + normal (LOAD,
    // STORE) + depth (LOAD, GEQUAL, write). Water runs after terrain/props/mechs wrote scene depth. The incoming WAW dependency of the old render pass
    // (this frame's colour/depth writes after the prior frame's stores) is the memory barrier recorded by beginSceneLoad. ----
    s->sceneFmts[0] = s->sColorRes->format; s->sceneFmts[1] = s->sNormalRes->format; s->sceneDepthFmt = s->sDepthRes->format;

    // ---- Descriptor layout/pool/set (2 UBO + 2 SSBO), both stages. ----
    {
        if (!mc2vk::create(s->dsl, s->device, [&](VkDescriptorSetLayout* h) { return create_water_set_layout(s->device, h); })) {
            vlog("vkCreateDescriptorSetLayout failed."); return false;
        }
        // One descriptor set per frame slot, including the reflection bindings.
        VkDescriptorPoolSize sizes[5]{};
        sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; sizes[0].descriptorCount = 2 * mc2vk::kMaxFramesInFlight;
        sizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; sizes[1].descriptorCount = 5 * mc2vk::kMaxFramesInFlight;
        sizes[2].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; sizes[2].descriptorCount = 10 * mc2vk::kMaxFramesInFlight;
        sizes[3].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; sizes[3].descriptorCount = 1 * mc2vk::kMaxFramesInFlight;
        sizes[4].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; sizes[4].descriptorCount = mc2vk::kMaxFramesInFlight;
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = mc2vk::kMaxFramesInFlight; pci.poolSizeCount = 5; pci.pPoolSizes = sizes;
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
        write_descriptors(s);
    }

    // ---- Pipeline (procedural VS, no vertex input; GEQUAL depth on+write on;
    // cull none; MRT alpha-blend SRC_ALPHA/ONE_MINUS_SRC_ALPHA on both color atts). ----
    {
        s->vert = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + "water_geom.vert.spv"));
        s->cliffList = wantCliffList();
        const std::string cliffs = s->cliffList ? "_list" : "";
        // A partial shader installation must still draw water.
        const auto water = [&](const char* name) {
            mc2vk::OwnedShaderModule m(s->device, load_spv(s->device, spv_dir() + name + cliffs + ".frag.spv"));
            if (!m && !cliffs.empty()) m = mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + name + ".frag.spv"));
            return m;
        };
        s->frag = water("water_geom");
        if (!s->vert || !s->frag) { setFallback("spv_load_failed"); return false; }

        if (!s->groundLighting.init(s->device, true)) return false;
        if (ctx.rt().rayQuery) {
            s->fragSun = water("water_geom_rt");
            s->fragEarlySun = water("water_geom_early_rt");
            s->sunReady = s->fragSun && s->fragEarlySun;
            for (auto& sunSet : s->sunSets)
                if (!sunSet.create(ctx, mc2vk::rt::kSunShadowBindings, 0, VK_SHADER_STAGE_FRAGMENT_BIT)) s->sunReady = false;
        }
        const auto sunLayout = s->sunReady ? s->sunSets[0].setLayout() : VK_NULL_HANDLE;
        if (!mc2vk::create(s->playout, s->device, [&](auto* h) {
            return create_water_pipeline_layout(s->device, s->dsl.get(), s->groundLighting.layout(), sunLayout, h);
        })) {
            vlog("vkCreatePipelineLayout failed."); return false;
        }

        s->fragEarly = water("water_geom_early");
        if (!s->fragEarly) { setFallback("spv_load_failed"); return false; }
        const int debugMode = gos_GetWaterFsDebugMode();
        if (!visit_water_pipelines(s, ctx.driverId(), debugMode == 10 || debugMode == 11,
                [&](std::string_view name, mc2vk::OwnedPipeline& pipe, const VkGraphicsPipelineCreateInfo& gp) {
            if (earlyVariant(name) && mc2vk::warm::canDefer("water", name)) return true;
            if (mc2vk::create(pipe, s->device, [&](auto* h) { return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &gp, nullptr, h); }))
                return true;
            vlog("vkCreateGraphicsPipelines failed for water %.*s.", static_cast<int>(name.size()), name.data());
            return false;
        })) return false;
        mc2vk::nameObject(s->device, s->pipe.get(), "water.pipe");
        if (s->pipeEarly) mc2vk::nameObject(s->device, s->pipeEarly.get(), "water.pipeEarly");
        // maskCoverage (live-reflection coverage mask) is built by create_mask_coverage when the live reflection resources are.
    }

    // ---- Command pool + 2 command buffers (per parity) + fence. ----
    {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = 0;
        pci.queueFamilyIndex = s->gfxFamily;
        for (uint32_t i = 0; i < mc2vk::kMaxFramesInFlight; ++i) {
            if (!mc2vk::create(s->cpool[i], s->device, [&](VkCommandPool* h) { return vkCreateCommandPool(s->device, &pci, nullptr, h); })) {
                vlog("vkCreateCommandPool failed."); return false;
            }
            VkCommandBufferAllocateInfo cai{};
            cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cai.commandPool = s->cpool[i].get(); cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(s->device, &cai, &s->cbuf[i]) != VK_SUCCESS) {
                vlog("vkAllocateCommandBuffers failed."); return false;
            }
        }
    }

    if (!init_reflection(s)) return false;
    s->inited = true;
    setFallback("");
    vlog("island initialized %dx%d (borrowed shared device; shared scene GBuffer; "
         "procedural water VS; GREATER reverse-Z depth-write-on; "
         "MRT alpha-blend).", w, h);
    return true;
}

} // namespace vk_water_detail


void mc2vk::pipereg::enumerateWater(const Environment& env, const warm::ShaderFn& shaders,
        std::vector<warm::RegistryRecipe>& out) {
    using namespace vk_water_detail;
    WaterIsland recipe;
    recipe.device = env.device;
    recipe.phys = env.physical;
    recipe.sceneFmts[0] = env.sceneColor;
    recipe.sceneFmts[1] = env.sceneNormal;
    recipe.sceneDepthFmt = env.sceneDepth;
    recipe.lowQuality = mc2::options::current().baseQuality < 2;
    const auto load = [&](std::string_view name) {
        return mc2vk::OwnedShaderModule(env.device, vk_island_util::loadSpv(env.device, env.spvDir + std::string(name), nullptr));
    };
    recipe.vert = load("water_geom.vert.spv");
    recipe.frag = load("water_geom.frag.spv");
    recipe.fragEarly = load("water_geom_early.frag.spv");
    if (!recipe.vert || !recipe.frag || !recipe.fragEarly) return;

    mc2vk::OwnedDescriptorSetLayout ground, sun;
    if (!mc2vk::create(recipe.dsl, env.device, [&](auto* h) { return create_water_set_layout(env.device, h); }) ||
        !mc2vk::create(ground, env.device, [&](auto* h) { return mc2veg::GroundLighting::makeLayout(env.device, true, false, h); })) return;
    if (env.rayQuery) {
        recipe.fragSun = load("water_geom_rt.frag.spv");
        recipe.fragEarlySun = load("water_geom_early_rt.frag.spv");
        if (recipe.fragSun && recipe.fragEarlySun) {
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            mc2vk::rt::fillSetLayoutBindings(mc2vk::rt::kSunShadowBindings, VK_SHADER_STAGE_FRAGMENT_BIT, bindings);
            VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            ci.bindingCount = static_cast<uint32_t>(bindings.size());
            ci.pBindings = bindings.data();
            recipe.sunReady = mc2vk::create(sun, env.device, [&](auto* h) {
                return vkCreateDescriptorSetLayout(env.device, &ci, nullptr, h);
            });
        }
    }
    if (!mc2vk::create(recipe.playout, env.device, [&](auto* h) {
        return create_water_pipeline_layout(env.device, recipe.dsl.get(), ground.get(), sun.get(), h);
    })) return;

    const int debugMode = gos_GetWaterFsDebugMode();
    const auto describe = [&](std::string_view suffix) {
        visit_water_pipelines(&recipe, env.driverId, debugMode == 10 || debugMode == 11,
            [&](std::string_view name, mc2vk::OwnedPipeline&, const VkGraphicsPipelineCreateInfo& gp) {
                out.push_back({"water", std::string(name).append(suffix), warm::captureGraphics(gp, shaders), earlyVariant(name)});
                return true;
            });
        if (reflect_live_active()) {
            with_mask_coverage(&recipe, [&](const VkGraphicsPipelineCreateInfo& gp) {
                out.push_back({"water", std::string("reflection-coverage").append(suffix), warm::captureGraphics(gp, shaders)});
            });
        }
    };
    describe("");
    if (!mc2::gate::get<"MC2_SCANNED_HEADLAND">()) return;
    recipe.frag = load("water_geom_list.frag.spv");
    recipe.fragEarly = load("water_geom_early_list.frag.spv");
    if (!recipe.frag || !recipe.fragEarly) return;
    if (recipe.sunReady) {
        recipe.fragSun = load("water_geom_rt_list.frag.spv");
        recipe.fragEarlySun = load("water_geom_early_rt_list.frag.spv");
        recipe.sunReady = recipe.fragSun && recipe.fragEarlySun;
    }
    describe("-cliffs");
}
