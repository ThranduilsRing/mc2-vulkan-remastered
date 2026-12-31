// TERRAIN-CACHE-PROTO: the CPU side of the world-space terrain material cache (see vulkan_terrain_cache.h).
//
// Three levels of one array image pair, each a kSide^2 toroidal window of 256^2 tiles: level 0 at MC2_TERRAIN_CACHE_TEXEL (default
// 0.5 wu), level 1 four times coarser, level 2 the whole map. A tile is baked by drawing its ground with the terrain fragment shader
// (spec constant 35 = 2). A level is sampled only inside its resident rectangle. A changed input marks tiles stale: they stay usable
// and are rebaked a few per frame; only a new map (or the colormap arriving) drops them and fills level 2 in one frame.
#include "../../mclib/camera.h"   // LightingState before the terrain headers introduce Windows min/max macros.
#include "vulkan_terrain_island_internal.h"
#include "vulkan_terrain_cache.h"
#include "mission_environment_gpu.h"
#include "visual_tuning_profile.h"
#include "vk_dynamic_rendering.h"
#include "vk_gpu_profile.h"
#include "vk_pipeline_warm.h"
#include "vk_render_infra.h"
#include "RenderCore/GpuResidencyPolicy.h"
#include "Gates/render_options.h"
#include "terrain_field_store.h"

#include <algorithm>
#include <cmath>

float mc2SceneLightScale();    // mclib/camera.cpp
float mc2NightLightFactor();   // mclib/camera.cpp: 0 day .. 1 full night

namespace vk_terrain_detail {

namespace {

constexpr uint32_t kLevels = 3;
constexpr uint32_t kTilePx = 256;
constexpr int32_t kTiles = 16;                       // tiles per side of a level's window
constexpr uint32_t kSide = kTilePx * kTiles;         // 4096
constexpr uint32_t kMips = 5;
constexpr uint32_t kTilesPerFrame = 8;               // levels 0 and 1, and stale level 2 tiles
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

struct CacheInfo { float level[kLevels][4]; float rect[kLevels][4]; };   // LOCKSTEP with TerrainCacheInfo (terrain_cache.slang)

struct Slot { int32_t tx = INT32_MIN, ty = INT32_MIN; uint64_t stamp = 0; };

struct Hash {
    uint64_t v = 1469598103934665603ull;
    void bytes(const void* p, size_t n) {
        for (const auto* b = static_cast<const uint8_t*>(p); n; --n, ++b) v = (v ^ *b) * 1099511628211ull;
    }
    template <class... T> void add(const T&... x) { (bytes(&x, sizeof(x)), ...); }
};

}  // namespace

struct TerrainCache {
    mc2vk::OwnedImage albedo, detail;
    mc2vk::OwnedImageView albedoArray, detailArray, albedoLayer[kLevels], detailLayer[kLevels];
    mc2vk::OwnedSampler sampler;
    mc2vk::OwnedBuffer zeroInfo;
    mc2vk::OwnedShaderModule bakeVert;
    mc2vk::OwnedPipeline bakePipe;
    Slot slots[kLevels][kTiles][kTiles];
    uint64_t hardKey = 0, inputKey = 0;
    float texel[kLevels]{};
    float rect[kLevels][4]{};
    uint64_t baked = 0, stale = 0;
};

int terrainCacheMode() {
    static const int mode = static_cast<int>(mc2::gate::get<"MC2_TERRAIN_CACHE">());
    return mode;
}

namespace {

bool makeArray(TerrainIsland* s, TerrainCache& c, mc2vk::OwnedImage& img, mc2vk::OwnedImageView& array,
               mc2vk::OwnedImageView (&layers)[kLevels], uint32_t side, uint32_t mips, const char* name) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D; ici.format = kFormat; ici.extent = {side, side, 1};
    ici.mipLevels = mips; ici.arrayLayers = kLevels; ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (!img.create(s->allocator, s->device, ici, aci, name)) return false;
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img.get(); vci.format = kFormat;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, kLevels};
    if (!mc2vk::create(array, s->device, [&](auto* h) { return vkCreateImageView(s->device, &vci, nullptr, h); })) return false;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    for (uint32_t l = 0; l < kLevels; ++l) {
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, l, 1};
        if (!mc2vk::create(layers[l], s->device, [&](auto* h) { return vkCreateImageView(s->device, &vci, nullptr, h); })) return false;
    }
    return true;
}

// The images live in GENERAL for their whole life: a tile is rendered, blitted down its mips and sampled.
bool clearToGeneral(TerrainIsland* s, TerrainCache& c) {
    const VkCommandBuffer cb = begin_oneshot(s);
    if (!cb) return false;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    for (VkImage image : {c.albedo.get(), c.detail.get()}) {
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_NONE; b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, kLevels};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &b;
        ctx.cmdPipelineBarrier2(cb, dep);
        const VkClearColorValue zero{};
        vkCmdClearColorImage(cb, image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &b.subresourceRange);
    }
    mc2vk::dynrender::memoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    end_oneshot(s, cb);
    return true;
}

// The bake and its startup recipe use the same specialization and two cache attachment formats.
auto withBakePipeline(VkShaderModule vert, VkShaderModule frag, VkPipelineLayout layout, int32_t mask, const auto& use) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (auto& st : stages) { st.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; st.pName = "main"; }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vert;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = frag;
    const int32_t data[] = {2, mask};
    const VkSpecializationMapEntry entries[] = {{35, 0, 4}, {49, 4, 4}};
    const VkSpecializationInfo spec{2, entries, sizeof(data), data};
    stages[1].pSpecializationInfo = &spec;
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1; vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState cba[2]{};
    for (auto& a : cba) a.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 2; cbs.pAttachments = cba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dsci{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsci.dynamicStateCount = 2; dsci.pDynamicStates = dyn;
    const VkFormat formats[2] = {kFormat, kFormat};
    const VkPipelineRenderingCreateInfo rendering = mc2vk::dynrender::pipelineInfo(2, formats, VK_FORMAT_UNDEFINED);
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.pNext = &rendering;
    gp.stageCount = 2; gp.pStages = stages;
    gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia; gp.pViewportState = &vps; gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cbs; gp.pDynamicState = &dsci;
    gp.layout = layout;
    return use(gp);
}

bool buildBakePipeline(TerrainIsland* s, TerrainCache& c) {
    c.bakeVert = load_spv(s->device, spv_dir() + "terrain_cache_bake.vert.spv");
    if (!c.bakeVert || !s->frag) return false;
    return withBakePipeline(c.bakeVert.get(), s->frag.get(), s->playout.get(), s->groundMask, [&](const VkGraphicsPipelineCreateInfo& gp) {
        return mc2vk::create(c.bakePipe, s->device, [&](auto* h) {
            return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &gp, nullptr, h, mc2vk::getOrCreateEngineVulkanContext().tracker().frameNo());
        });
    });
}

}  // namespace

mc2vk::warm::EntryPtr describeTerrainCacheBake(VkShaderModule vert, VkShaderModule frag,
        VkPipelineLayout layout, const mc2vk::warm::ShaderFn& shaders) {
    return withBakePipeline(vert, frag, layout, -1, [&](const VkGraphicsPipelineCreateInfo& gp) {
        return mc2vk::warm::captureGraphics(gp, shaders);
    });
}

bool terrainCacheDeviceEligible(VkPhysicalDevice phys) {
    if (!phys || !terrainCacheMode()) return false;
    VkFormatProperties fmt{};
    vkGetPhysicalDeviceFormatProperties(phys, kFormat, &fmt);
    constexpr auto required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((fmt.optimalTilingFeatures & required) != required) return false;
    VkImageFormatProperties image{};
    if (vkGetPhysicalDeviceImageFormatProperties(phys, kFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0, &image) != VK_SUCCESS ||
        image.maxExtent.width < kSide || image.maxExtent.height < kSide ||
        image.maxMipLevels < kMips || image.maxArrayLayers < kLevels) return false;

    return true;
}

bool terrainCacheSupported(VkPhysicalDevice phys) {
    if (!terrainCacheDeviceEligible(phys)) return false;
    uint64_t budget, usage, allocated;
    return mc2vk::getOrCreateEngineVulkanContext().deviceLocalMemory(budget, usage, allocated) &&
           budget > usage && RenderCore::terrainCacheMemoryEligible(mc2::options::costShadowQuality(), mc2::options::textureTier(),
                                 mc2vk::infra::budget(), mc2vk::infra::headroom(), budget - usage);
}

bool terrainCacheInit(TerrainIsland* s) {
    auto c = std::make_shared<TerrainCache>();
    if (!buildBakePipeline(s, *c)) return false;
    constexpr uint32_t side = kSide, mips = kMips;
    if (!makeArray(s, *c, c->albedo, c->albedoArray, c->albedoLayer, side, mips, "terrain.cache.albedo") ||
        !makeArray(s, *c, c->detail, c->detailArray, c->detailLayer, side, mips, "terrain.cache.detail")) {
        return false;
    }
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;   // toroidal windows
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(s->phys, &props);
    sci.anisotropyEnable = mc2vk::profile::featureEnabled(mc2vk::getOrCreateEngineVulkanContext().profile(), "samplerAnisotropy");
    sci.maxAnisotropy = std::min(8.0f, props.limits.maxSamplerAnisotropy);
    sci.maxLod = VK_LOD_CLAMP_NONE;
    if (!mc2vk::create(c->sampler, s->device, [&](auto* h) { return vkCreateSampler(s->device, &sci, nullptr, h); })) return false;
    if (!make_buffer(s, c->zeroInfo, sizeof(CacheInfo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, "terrain.cache.zeroInfo")) return false;
    const CacheInfo zero{};
    if (!c->zeroInfo.upload(&zero, sizeof(zero), 0) || !clearToGeneral(s, *c)) return false;
    s->materialCache = std::move(c);
    return true;
}

void terrainCacheWriteDescriptors(TerrainIsland* s, int parity) {
    TerrainCache* c = s->materialCache.get();
    if (!c || s->set[parity] == VK_NULL_HANDLE) return;
    const VkDescriptorImageInfo images[2] = {{c->sampler.get(), c->albedoArray.get(), VK_IMAGE_LAYOUT_GENERAL},
                                             {c->sampler.get(), c->detailArray.get(), VK_IMAGE_LAYOUT_GENERAL}};
    const VkDescriptorBufferInfo info{c->zeroInfo.get(), 0, sizeof(CacheInfo)};
    VkWriteDescriptorSet w[3]{};
    for (auto& x : w) { x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; x.dstSet = s->set[parity]; x.descriptorCount = 1; }
    w[0].dstBinding = 27; w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w[0].pBufferInfo = &info;
    for (int i = 0; i < 2; ++i) {
        w[1 + i].dstBinding = 28 + i; w[1 + i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[1 + i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(s->device, 3, w, 0, nullptr);
}

uint64_t terrainCacheInputChanges(const TerrainIsland* s) { return s->materialCache ? s->materialCache->stale : 0; }

TerrainCacheBake terrainCacheUpdate(TerrainIsland* s,const Mc2TerrainTier1Feed& feed, const TerrainFrameUBO& u, uint32_t parity) {
    TerrainCacheBake out{};
    TerrainCache* c = s->materialCache.get();
    // Authored-only materials (moon biome) keep the live shader: the bake does not carry their detail normal.
    if (!c || u.reserved220 != 0.0f) return out;
    auto& rctx = mc2vk::getOrCreateEngineVulkanContext();
    // Reserve before publishing residency. Zero texel size selects live shading for this slot.
    const mc2vk::FrameAlloc slice = rctx.frameAlloc(sizeof(CacheInfo));
    if (!slice) {
        terrainCacheWriteDescriptors(s, parity);
        return out;
    }

    // Keys. Hard: the cache content is meaningless (new map, colormap arriving). Soft: it is out of date and gets rebaked in place.
    Hash hard;
    hard.add(u.mapSide, u.halfMap, u.colormapReady, u.atlasTopLeftX, u.atlasTopLeftY, u.atlasOneOverWorldUnits);
    if (const auto* fields = gos_TerrainFieldStore()) hard.add(fields->heightGeneration());
    // The version says an import was asked for, the view says it landed: until then the residency service hands out a placeholder.
    hard.add(s->colormapVersionImported, s->colormapTexture.view(), s->colormapShoreVersionImported, s->colormapCookParams,
             s->colormapBreakup, s->shoreMaskVersionImported, s->grassAlbedoTexture.view(),
             s->concreteDetailTexture.view(), u.groundAoMaterial, u.groundAoSource);
    Hash soft;
    soft.add(u.useCement, u.cementLayerCount, u.cementWUPT, u.useTransitionMask, u.cementDiagConnect, u.lightingEnabled, u.detailEnabled,
             u.detailReady, u.reserved220, u.nfhStrength, u.detailTiling, u.detailStrength, u.visualSide, u.missionFlatR, u.missionFlatG,
             u.missionFlatB, u.tintRock, u.tintGrass, u.tintDirt, u.tintConcrete, u.tintSnow, u.tintStrengthScale, u.snowBrightnessDampen,
             u.vegetationEnabled, u.groundMottleOn, u.groundRockLook, u.shorelineOn, u.shorelineWaterElev, u.concreteDetail,
             u.bakedDetail, u.normalFlatPeriod, u.normalFlatStrength, u.normalSlopePeriod, u.normalSlopeStrength,
             u.normalCliffPeriod, u.normalCliffStrength, u.normalCementPeriod, u.normalCementStrength);
    if (s->cliffReady) hard.add(s->cliffSurface);
    soft.add(s->heightVersionCopied, s->cementVersionCopied, s->visualHeightVersionCopied,
             s->cementVersionImported, s->materialSurfaceVersion, s->materialTypesVersion, s->materialControlVersion,
             s->materialCoverageVersion, s->materialTexture.view(), s->matNormalVersionImported, s->matNormalTexture.view(),
             s->bakedDetailVersion, s->forestTreeVersionImported,
             s->cementTexture.view(), s->bakedDetailTexture.view());   // a tile baked from the placeholder is baked again when the array lands
    {
        EnvironmentUBO env;
        mc2::environment::fillGpu(visualTuning_environment(), mc2SceneLightScale(), env,
            eye ? eye->currentLighting() : mc2::lighting::LightingState{},
            eye ? eye->bakeReferenceLighting() : mc2::lighting::LightingState{});
        for (float x : env.sceneLight) soft.add(static_cast<int32_t>(std::lround(x * 64.0f)));
        soft.add(static_cast<int32_t>(std::lround(mc2NightLightFactor() * 64.0f)));
    }
    const bool flush = hard.v != c->hardKey;
    if (flush) {
        for (auto& level : c->slots) for (auto& row : level) for (auto& slot : row) slot = Slot{};
        c->hardKey = hard.v;
        c->texel[0] = std::clamp(static_cast<int>(mc2::gate::get<"MC2_TERRAIN_CACHE_TEXEL">()), 12, 400) / 100.0f;
        c->texel[1] = c->texel[0] * static_cast<float>(std::clamp(static_cast<int>(mc2::gate::get<"MC2_TERRAIN_CACHE_L1_MUL">()), 1, 8));
        c->texel[2] = std::max(c->texel[1], 2.0f * u.halfMap / static_cast<float>(kSide - 16));
    }
    if (flush || soft.v != c->inputKey) {
        vlog("[TERRAIN_CACHE] %s frame=%llu key=%016llx baked=%llu texel=%.3f,%.3f,%.3f", flush ? "flush" : "stale",
             static_cast<unsigned long long>(rctx.tracker().frameNo()), static_cast<unsigned long long>(soft.v),
             static_cast<unsigned long long>(c->baked), c->texel[0], c->texel[1], c->texel[2]);
        c->inputKey = soft.v;
        ++c->stale;
    }
    const uint64_t stamp = c->stale;

    // The ground point the near levels are centred on: ahead of the camera along its view, less so as it looks down.
    const float camX = -feed.cameraPosMC2[0], camY = feed.cameraPosMC2[2];
    const float* m = feed.worldToClipGL;   // column-major: the w row is m[3], m[7], m[11]
    const float len = std::sqrt(m[3] * m[3] + m[7] * m[7] + m[11] * m[11]);
    const float fwdX = len > 0.0f ? m[3] / len : 0.0f, fwdY = len > 0.0f ? m[7] / len : 0.0f;

    struct Want { uint32_t level; int32_t tx, ty; float order; };
    std::vector<Want> missing, outdated;
    int32_t lo[kLevels][2], focus[kLevels][2];
    const auto slotOf = [&](uint32_t level, int32_t tx, int32_t ty) -> Slot& {
        return c->slots[level][((ty % kTiles) + kTiles) % kTiles][((tx % kTiles) + kTiles) % kTiles];
    };
    for (uint32_t l = 0; l < kLevels; ++l) {
        const float tileWu = c->texel[l] * kTilePx;
        float fx = camX + fwdX * 0.35f * c->texel[l] * kSide, fy = camY + fwdY * 0.35f * c->texel[l] * kSide;
        if (l == 2) { fx = 0.0f; fy = 0.0f; }
        // Tile space is (x, -y): texel rows grow toward world south.
        focus[l][0] = static_cast<int32_t>(std::floor(fx / tileWu));
        focus[l][1] = static_cast<int32_t>(std::floor(-fy / tileWu));
        lo[l][0] = static_cast<int32_t>(std::floor(fx / tileWu + 0.5f)) - kTiles / 2;
        lo[l][1] = static_cast<int32_t>(std::floor(-fy / tileWu + 0.5f)) - kTiles / 2;
        for (int32_t ty = lo[l][1]; ty < lo[l][1] + kTiles; ++ty) {
            for (int32_t tx = lo[l][0]; tx < lo[l][0] + kTiles; ++tx) {
                const Slot& slot = slotOf(l, tx, ty);
                const bool present = slot.tx == tx && slot.ty == ty;
                if (present && slot.stamp == stamp) continue;
                const float dx = (tx + 0.5f) * tileWu - fx, dy = (ty + 0.5f) * tileWu + fy;
                (present ? outdated : missing).push_back({l, tx, ty, (dx * dx + dy * dy) / (tileWu * tileWu) + (present ? l * 1000.0f : 0.0f)});
            }
        }
    }
    const auto nearest = [](const Want& a, const Want& b) { return a.order < b.order; };
    std::sort(missing.begin(), missing.end(), nearest);
    std::sort(outdated.begin(), outdated.end(), nearest);
    uint32_t budget = kTilesPerFrame;
    const auto take = [&](const Want& w) {
        // The first fill after a flush draws the whole-map level at once, so every pixel has a source from the first frame.
        const bool base = flush && w.level == 2;
        if (!base) { if (budget == 0) return; --budget; }
        const float tileWu = c->texel[w.level] * kTilePx;
        TerrainCacheBake::Tile t{};
        t.level = w.level;
        t.slotX = static_cast<uint32_t>(((w.tx % kTiles) + kTiles) % kTiles);
        t.slotY = static_cast<uint32_t>(((w.ty % kTiles) + kTiles) % kTiles);
        t.origin[0] = w.tx * tileWu; t.origin[1] = w.ty * tileWu; t.size = tileWu;
        t.grid = std::clamp(static_cast<int32_t>(std::ceil(tileWu / 32.0f)), 1, 64);
        out.tiles.push_back(t);
        slotOf(w.level, w.tx, w.ty) = Slot{w.tx, w.ty, stamp};
        ++c->baked;
    };
    for (const Want& w : missing) take(w);
    for (const Want& w : outdated) take(w);

    // Resident rectangle per level: grown from the focus tile while the whole next row or column is present.
    CacheInfo info{};
    for (uint32_t l = 0; l < kLevels; ++l) {
        const float tileWu = c->texel[l] * kTilePx;
        const auto present = [&](int32_t tx, int32_t ty) { const Slot& slot = slotOf(l, tx, ty); return slot.tx == tx && slot.ty == ty; };
        int32_t x0 = std::clamp(focus[l][0], lo[l][0], lo[l][0] + kTiles - 1), y0 = std::clamp(focus[l][1], lo[l][1], lo[l][1] + kTiles - 1);
        int32_t x1 = x0 + 1, y1 = y0 + 1;
        const bool any = present(x0, y0);
        for (bool grown = any; grown;) {
            grown = false;
            const auto column = [&](int32_t x) { for (int32_t y = y0; y < y1; ++y) if (!present(x, y)) return false; return true; };
            const auto row = [&](int32_t y) { for (int32_t x = x0; x < x1; ++x) if (!present(x, y)) return false; return true; };
            if (x0 > lo[l][0] && column(x0 - 1)) { --x0; grown = true; }
            if (x1 < lo[l][0] + kTiles && column(x1)) { ++x1; grown = true; }
            if (y0 > lo[l][1] && row(y0 - 1)) { --y0; grown = true; }
            if (y1 < lo[l][1] + kTiles && row(y1)) { ++y1; grown = true; }
        }
        info.level[l][0] = c->texel[l];
        info.level[l][1] = 1.0f / (c->texel[l] * kSide);
        info.level[l][2] = l == 0 ? c->texel[l] * 192.0f : c->texel[l] * 128.0f;
        info.level[l][3] = static_cast<float>(mc2::gate::get<"MC2_TERRAIN_CACHE_DETAIL">());
        if (l == 1) info.level[l][3] = static_cast<float>(mc2::gate::get<"MC2_TERRAIN_CACHE_LIVE_REACH">());   // shader: live detail reach (see terrain_tier1_baked.frag.slang)
        if (any) {   // world space: x as is, y negated (min/max swap), shrunk by a filter border
            const float border = c->texel[l] * 16.0f;
            info.rect[l][0] = x0 * tileWu + border; info.rect[l][2] = x1 * tileWu - border;
            info.rect[l][1] = -y1 * tileWu + border; info.rect[l][3] = -y0 * tileWu - border;
        } else {
            info.rect[l][0] = info.rect[l][1] = 1.0e9f; info.rect[l][2] = info.rect[l][3] = -1.0e9f;
        }
    }
    std::memcpy(slice.ptr, &info, sizeof(info));
    const VkDescriptorBufferInfo bi{slice.buffer, slice.offset, sizeof(CacheInfo)};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = s->set[parity]; w.dstBinding = 27; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w.pBufferInfo = &bi;
    vkUpdateDescriptorSets(s->device, 1, &w, 0, nullptr);

    out.pipe = c->bakePipe.get();
    out.albedo = c->albedo.get(); out.detail = c->detail.get();
    for (uint32_t l = 0; l < kLevels; ++l) { out.albedoLayer[l] = c->albedoLayer[l].get(); out.detailLayer[l] = c->detailLayer[l].get(); }
    return out;
}

void terrainCacheRecord(mc2vk::VulkanContext& ctx, VkCommandBuffer cb, const TerrainCacheBake& bake, VkPipelineLayout layout,
                        VkDescriptorSet set, const uint32_t (&dynOffs)[4]) {
    MC2_VK_GPU_SCOPE(scope, cb, "VKIsl.Terrain.CacheBake");
    namespace d = mc2vk::dynrender;
    // Earlier frames sample these images.
    d::memoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                     VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
    mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, bake.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 4, dynOffs);
    for (uint32_t l = 0; l < kLevels; ++l) {
        if (std::none_of(bake.tiles.begin(), bake.tiles.end(), [l](const auto& t) { return t.level == l; })) continue;
        d::Pass pass;
        pass.area = {{0, 0}, {kSide, kSide}};
        pass.colorCount = 2;
        pass.color[0] = d::attachment(bake.albedoLayer[l], VK_IMAGE_LAYOUT_GENERAL, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE);
        pass.color[1] = d::attachment(bake.detailLayer[l], VK_IMAGE_LAYOUT_GENERAL, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE);
        d::begin(ctx, cb, pass);
        for (const auto& t : bake.tiles) {
            if (t.level != l) continue;
            const VkViewport vp{static_cast<float>(t.slotX * kTilePx), static_cast<float>(t.slotY * kTilePx),
                                static_cast<float>(kTilePx), static_cast<float>(kTilePx), 0.0f, 1.0f};
            const VkRect2D sc{{static_cast<int32_t>(t.slotX * kTilePx), static_cast<int32_t>(t.slotY * kTilePx)}, {kTilePx, kTilePx}};
            vkCmdSetViewport(cb, 0, 1, &vp);
            vkCmdSetScissor(cb, 0, 1, &sc);
            const struct { float origin[2]; float size; int32_t grid; } pc{{t.origin[0], t.origin[1]}, t.size, t.grid};
            vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
            vkCmdDraw(cb, static_cast<uint32_t>(t.grid * t.grid) * 6u, 1, 0, 0);
        }
        d::end(ctx, cb);
    }
    d::memoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (uint32_t mip = 1; mip < kMips; ++mip) {
        for (const auto& t : bake.tiles) {
            const auto region = [&](uint32_t level, VkImageSubresourceLayers& sub, VkOffset3D (&off)[2]) {
                const int32_t size = static_cast<int32_t>(kTilePx >> level);
                sub = {VK_IMAGE_ASPECT_COLOR_BIT, level, t.level, 1};
                off[0] = {static_cast<int32_t>(t.slotX) * size, static_cast<int32_t>(t.slotY) * size, 0};
                off[1] = {off[0].x + size, off[0].y + size, 1};
            };
            VkImageBlit blit{};
            region(mip - 1, blit.srcSubresource, blit.srcOffsets);
            region(mip, blit.dstSubresource, blit.dstOffsets);
            for (VkImage image : {bake.albedo, bake.detail})
                vkCmdBlitImage(cb, image, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
        }
        d::memoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
}

}  // namespace vk_terrain_detail
