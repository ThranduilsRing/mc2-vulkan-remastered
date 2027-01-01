#include "shore_foam_texture.h"
#include "hitch_stats.h"
// VK water island: the HDRI environment and shore height / mask texture imports.
// Declared in the class headers; shared names in vulkan_water_island_internal.h.
#include "vulkan_water_island_internal.h"
#include "gameos.hpp"
#include <algorithm>
#include "vk_one_shot.h"
#include <filesystem>
#include <fstream>
#include "vulkan_terrain_island.h"
#include "vk_barrier_batch_vk.h"
#include "water_planar_view.h"
#include "vk_gpu_profile.h"



extern float g_waterAtoll;   // visual_tuning_profile.cpp

mc2vk::ResidentTextureRef mc2vk::acquireShoreFoam(bool* found) {
    std::vector<uint8_t> pixels(512 * 512 * 4);
    std::ifstream foam("shaders/shore_foam.rgba", std::ios::binary);
    *found = !!foam.read(reinterpret_cast<char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    if (!*found) pixels.assign(4, 0);
    const uint32_t side = *found ? 512 : 1;
    return getOrCreateEngineVulkanContext().textures().acquirePixels(side, side, VK_FORMAT_R8G8B8A8_UNORM, pixels.data(), pixels.size(), true);
}

namespace vk_water_detail {

bool ensure_shore_fft(WaterIsland* s) {
    // Complete only when the LAST resource below exists; a partial failure leaves fftCompute set, so it must not read as done.
    if (!s->fftSurface[mc2vk::kMaxFramesInFlight-1]) {
        if (!s->fftCompute &&
            !s->fftCompute.create(s->device, spv_dir()+"water_fft.comp.spv",
                {{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},{1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
                 {2,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC},{3,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER}}, "water.fft")) return false;
        if (!s->fftSets.create(s->device,s->fftCompute,2*mc2vk::kMaxFramesInFlight,"water.fft")) return false;
        for (uint32_t axis=0;axis<2;++axis) {
            const uint32_t p[4]{axis,0,0,0};
            if (!s->fftPass[axis].createFilled(s->allocator,s->device,p,sizeof(p),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,"water.fft.pass")) return false;
        }
        for (uint32_t i=0;i<mc2vk::kMaxFramesInFlight;++i) {
            if (!s->fftRows[i].createDeviceLocal(s->allocator,s->device,8192*24,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,"water.fft.rows") ||
                !s->fftSurface[i].createDeviceLocal(s->allocator,s->device,8192*16,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,"water.fft.surface")) return false;
            for (uint32_t axis=0;axis<2;++axis) {
                const uint32_t set=2*i+axis;
                s->fftSets.write(s->device,set,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,s->fftRows[i].get());
                s->fftSets.write(s->device,set,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,s->fftSurface[i].get());
                s->fftSets.write(s->device,set,3,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,s->fftPass[axis].get());
            }
        }
        write_descriptors(s);
    }
    return true;
}

bool prepare_shore_fft(WaterIsland* s, uint32_t par, VkBuffer ring) {
    ZoneScopedN("VKIsl.Water.prepare_shore_fft"); MC2_HITCH_CAUSE("VKIsl.Water.prepare_shore_fft");
    if (!ensure_shore_fft(s)) return false;
    for (uint32_t axis=0;axis<2;++axis)
        s->fftSets.write(s->device,2*par+axis,2,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,ring,32);
    return true;
}

void record_shore_fft(WaterIsland* s, VkCommandBuffer cb, uint32_t par, uint32_t frameOffset) {
    MC2_VK_GPU_SCOPE(fftScope,cb,"VKIsl.Water.FFT");
    // The profiler's BOTTOM timestamps must bracket compute execution too.
    mc2vk::cmdBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT,
                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT);
    for (uint32_t axis=0;axis<2;++axis) {
        s->fftCompute.bind(cb,s->fftSets.set(2*par+axis),{&frameOffset,1});
        s->fftCompute.dispatch(cb,64,2);
        mc2vk::cmdBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,
            axis==0 ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    }
}

bool ensure_shore_surface(WaterIsland* s, std::optional<float> waterElevation) {
    ZoneScopedN("VKIsl.Water.ensure_shore_surface"); MC2_HITCH_CAUSE("VKIsl.Water.ensure_shore_surface");
    const auto* fields = gos_TerrainFieldStore();
    if (!fields || fields->visualSide() < 2) return true;
    const int side = fields->visualSide();
    const uint64_t version = fields->visualHeightVersion();
    const mc2::water::AtollBake atoll = mc2::water::atollBakeFor(::g_waterAtoll, waterElevation);
    if (s->shoreSurfaceVersion == version && s->shoreSurfaceSide == side && s->shoreAtoll == atoll) return true;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    // Rare terrain edits can replace buffers still read by the other frame slot.
    ctx.waitIdle("water shore surface version change");
    if (!s->shoreCompute &&
        !s->shoreCompute.create(s->device, (std::filesystem::path(spv_dir()) / "water_shore_surface.comp.spv").string(),
                {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}, {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
                 {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER}}, "water.shoreSurface")) return false;
    // The set is checked on its own: a failed pool allocation after the pipeline exists is retried here, never dispatched null.
    if (s->shoreSets.set(0) == VK_NULL_HANDLE && !s->shoreSets.create(s->device, s->shoreCompute, 1, "water.shoreSurface")) return false;
    if (s->shoreSets.set(0) == VK_NULL_HANDLE) return false;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(side) * side * sizeof(float);
    if (fields->visualHeight().size() < static_cast<size_t>(side) * side) return false;
    const int coarse = (side - 1) / 4 + 1;   // one atoll value per terrain cell, behind the surface
    const VkDeviceSize surfaceBytes = bytes + static_cast<VkDeviceSize>(coarse) * coarse * sizeof(float);
    struct { int side, coarse; float sea; int atoll; } const params{side, coarse, atoll.sea, atoll.on ? 1 : 0};
    if (!s->shoreRaw.createFilled(s->allocator, s->device, fields->visualHeight().data(), bytes,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "water.shoreRaw") ||
        !s->shoreSurface.createDeviceLocal(s->allocator, s->device, surfaceBytes,
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "water.shoreSurface") ||
        !s->shoreParams.createFilled(s->allocator, s->device, &params, sizeof(params),
                                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, "water.shoreParams")) return false;
    s->shoreSets.write(s->device, 0, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, s->shoreRaw.get());
    s->shoreSets.write(s->device, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, s->shoreSurface.get());
    s->shoreSets.write(s->device, 0, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, s->shoreParams.get());
    if (!mc2vk::submitOneShot(ctx, [&](VkCommandBuffer cb) {
            mc2vk::cmdBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_WRITE_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
            s->shoreCompute.bind(cb, s->shoreSets.set(0));
            const uint32_t groups = (static_cast<uint32_t>(side) + 7) / 8;
            s->shoreCompute.dispatch(cb, groups, groups);
            mc2vk::cmdBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        }, "water shore surface bake")) return false;
    s->shoreSurfaceVersion = version; s->shoreSurfaceSide = side; s->shoreAtoll = atoll;
    if (s->native) s->native->setShoreSurface(s->shoreSurface.get());
    write_descriptors(s);
    vlog("shore surface bake: side=%d version=%llu atoll=%d sea=%.1f", side, static_cast<unsigned long long>(version), atoll.on ? 1 : 0, atoll.sea);
    return true;
}

namespace {
struct WavePackets : mc2vk::IslandState {
    float span = 0, halfMap = 0;
    uint32_t size = 0;
    bool bound[mc2vk::kMaxFramesInFlight]{};
    mc2vk::OwnedImage image;
    mc2vk::OwnedImageView view;
    mc2vk::OwnedSampler sampler;
};

bool bakePackets(WaterIsland* s, WavePackets& b) {
    // Only the wave trains of looks 0 to 4 read this map; look 5 (the default) never samples it, so it gets a 1x1 stand-in and no bake.
    const bool read = (std::clamp)(mc2::gate::get<"MC2_WATER_SHORE_VARIETY">(), 0, 5) != 5;
    // Store lattice corners, including both ends of every train's map extent.
    b.size = read ? static_cast<uint32_t>(b.span / 93.0f) + 3 : 1u;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {b.size, b.size, 1}; ci.mipLevels = 1; ci.arrayLayers = 3;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (!b.image.create(s->allocator, s->device, ci, ai, "water.wavePackets")) return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = b.image.get(); vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 3};
    if (!mc2vk::create(b.view, s->device, [&](auto* h) { return vkCreateImageView(s->device, &vi, nullptr, h); })) return false;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!mc2vk::create(b.sampler, s->device, [&](auto* h) { return vkCreateSampler(s->device, &si, nullptr, h); })) return false;
    if (!read) {
        auto& standIn = mc2vk::getOrCreateEngineVulkanContext();
        if (!mc2vk::submitOneShot(standIn, [&](VkCommandBuffer cb) {
            mc2vk::sync::cmdImageBarrier(standIn, cb, b.image.get(), vi.subresourceRange,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, 0,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }, "water wave packet stand-in")) return false;
        vlog("WAVE_PACKETS stand-in 1x1 (look 5 never samples the map)");
        return true;
    }
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    mc2vk::OwnedPipelineLayout layout;
    mc2vk::OwnedPipeline pipe;
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    di.bindingCount = 2; di.pBindings = bindings;
    if (!mc2vk::create(dsl, s->device, [&](auto* h) { return vkCreateDescriptorSetLayout(s->device, &di, nullptr, h); })) return false;
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 1; pi.poolSizeCount = 2; pi.pPoolSizes = sizes;
    if (!mc2vk::create(pool, s->device, [&](auto* h) { return vkCreateDescriptorPool(s->device, &pi, nullptr, h); })) return false;
    const VkDescriptorSetLayout raw = dsl.get();
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool.get(); alloc.descriptorSetCount = 1; alloc.pSetLayouts = &raw;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (MC2_VK_ALLOC_SETS(s->device, &alloc, &set) != VK_SUCCESS) return false;
    struct Params { float span, halfMap; uint32_t size, pad; };
    const Params params{b.span, b.halfMap, b.size, 0};
    mc2vk::OwnedBuffer paramsBuffer;
    if (!paramsBuffer.createFilled(s->allocator, s->device, &params, sizeof(params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, "water.wavePackets.params")) return false;
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1; li.pSetLayouts = &raw;
    if (!mc2vk::create(layout, s->device, [&](auto* h) { return vkCreatePipelineLayout(s->device, &li, nullptr, h); })) return false;
    mc2vk::OwnedShaderModule shader(s->device, load_spv(s->device, spv_dir() + "water_wave_packets.comp.spv"));
    if (!shader) return false;
    VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pc.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader.get(), "main", nullptr};
    pc.layout = layout.get();
    if (!mc2vk::create(pipe, s->device, [&](auto* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &pc, nullptr, h); })) return false;
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, b.view.get(), VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set; write.dstBinding = 0; write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; write.pImageInfo = &image;
    vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
    const VkDescriptorBufferInfo buffer{paramsBuffer.get(), 0, sizeof(params)};
    write.dstBinding = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pImageInfo = nullptr; write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (!mc2vk::submitOneShot(ctx, [&](VkCommandBuffer cb) {
        mc2vk::sync::cmdImageBarrier(ctx, cb, b.image.get(), vi.subresourceRange,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, 0,
            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.get());
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout.get(), 0, 1, &set, 0, nullptr);
        vkCmdDispatch(cb, (b.size + 7) / 8, (b.size + 7) / 8, 3);
        mc2vk::sync::cmdImageBarrier(ctx, cb, b.image.get(), vi.subresourceRange,
            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }, "water wave packet bake")) return false;
    vlog("WAVE_PACKETS baked size=%u layers=3 format=RGBA8 span=%.1f halfMap=%.1f MiB=%.2f",
        b.size, b.span, b.halfMap, static_cast<double>(b.size) * b.size * 12 / (1024 * 1024));
    return true;
}
} // namespace

bool prepare_wave_packets(WaterIsland* s, uint32_t par, float patchHalfMap) {
    float halfMap = patchHalfMap;
    if (halfMap <= 0.0f) {
        Mc2TerrainTier1Feed feed{};
        if (!mc2_terrain_tier1_get_load_feed(&feed) || feed.mapSide < 2) return false;
        halfMap = feed.halfMap;
    }
    const float span = 2.0f * halfMap;
    auto& owner = s->wavePackets;
    if (owner) {
        const auto& b = *static_cast<WavePackets*>(owner.get());
        // No time, weather, camera or frame input: mission dimensions alone define the bake.
        if (b.span != span || b.halfMap != halfMap)
            mc2vk::getOrCreateEngineVulkanContext().retire(std::move(owner));
    }
    if (!owner) {
        auto b = std::make_unique<WavePackets>();
        b->span = span; b->halfMap = halfMap;
        if (!bakePackets(s, *b)) return false;
        owner = std::move(b);
    }
    auto& b = *static_cast<WavePackets*>(owner.get());
    if (!b.bound[par]) {
        const VkDescriptorImageInfo image{b.sampler.get(), b.view.get(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = s->set[par]; write.dstBinding = 17; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &image;
        vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
        if (!s->waveFieldImage) { write.dstBinding = 20; vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr); }   // never read: a stand-in
        b.bound[par] = true;
    }
    return true;
}

// A viewport resize keeps the island: only the shared scene views and the full-size reflection images depend on the size. False when an
// attachment format changed (the caller retires the island and builds a fresh one).
bool resize_keep(WaterIsland* s, int w, int h) {
    VkImageResource* const color = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_COLOR0);
    VkImageResource* const normal = mc2SharedSceneColorGetResource(MC2_SHARED_SCENE_NORMAL);
    VkImageResource* const depth = mc2SharedSceneDepthGetResource();
    if (!color || !normal || !depth || color->format != s->sceneFmts[0] || normal->format != s->sceneFmts[1] || depth->format != s->sceneDepthFmt) return false;
    s->sColorRes = color; s->sNormalRes = normal; s->sDepthRes = depth; s->w = w; s->h = h; s->sceneGen = mc2SharedSceneColorGeneration();
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    ctx.retire(std::move(s->reflectionMipView)); ctx.retire(std::move(s->reflectionView)); ctx.retire(std::move(s->reflectionImage));
    ctx.retire(std::move(s->planarDepthView)); ctx.retire(std::move(s->planarDepthImage));
    ctx.retire(std::move(s->coverageView)); ctx.retire(std::move(s->coverageImage));
    ctx.retire(std::move(s->maskHorizontal)); ctx.retire(std::move(s->maskDepth));
    ctx.retire(std::move(s->maskCompute)); ctx.retire(std::move(s->maskLayout));
    ctx.retire(std::move(s->maskBlocksFast)); ctx.retire(std::move(s->maskDilateFast)); ctx.retire(std::move(s->maskDepthFast)); ctx.retire(std::move(s->maskCompareFast));
    ctx.retire(std::move(s->maskHorizontalRef)); ctx.retire(std::move(s->maskDepthRef));
    ctx.retire(std::move(s->maskCountersDev));
    for (auto& c : s->maskCounters) ctx.retire(std::move(c));
    for (auto& p : s->maskCountersPending) p = false;
    s->maskSetRef = VK_NULL_HANDLE;
    ctx.retire(std::move(s->maskPool)); ctx.retire(std::move(s->maskDsl));
    s->maskSet = VK_NULL_HANDLE; s->planarDepthInitialized = false;
    s->reflectionInitialized = false; s->reflectionValid = false;
    for (auto& dirty : s->imageDescriptorsDirty) dirty = true;
    return init_reflection(s);
}

// The live mirror's resources other than the colour image, retired together: a failed build never leaves some of them behind.
static void retire_live_resources(WaterIsland* s) {
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    ctx.retire(std::move(s->planarDepthView)); ctx.retire(std::move(s->planarDepthImage));
    ctx.retire(std::move(s->coverageView)); ctx.retire(std::move(s->coverageImage));
    ctx.retire(std::move(s->maskHorizontal)); ctx.retire(std::move(s->maskDepth));
    ctx.retire(std::move(s->maskCompute)); ctx.retire(std::move(s->maskLayout));
    ctx.retire(std::move(s->maskBlocksFast)); ctx.retire(std::move(s->maskDilateFast)); ctx.retire(std::move(s->maskDepthFast)); ctx.retire(std::move(s->maskCompareFast));
    ctx.retire(std::move(s->maskHorizontalRef)); ctx.retire(std::move(s->maskDepthRef));
    ctx.retire(std::move(s->maskCountersDev));
    for (auto& c : s->maskCounters) ctx.retire(std::move(c));
    for (auto& p : s->maskCountersPending) p = false;
    s->maskSetRef = VK_NULL_HANDLE;
    ctx.retire(std::move(s->maskPool)); ctx.retire(std::move(s->maskDsl));   // frees maskSet with its pool
    s->maskSet = VK_NULL_HANDLE; s->planarDepthInitialized = false;
}

static bool build_reflection(WaterIsland* s) {
    ZoneScopedN("VKIsl.Water.init_reflection"); MC2_HITCH_CAUSE("VKIsl.Water.init_reflection");
    if (!s->reflectionSampler) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        sci.mipLodBias = 0.0f;
        if (!mc2vk::create(s->reflectionSampler, s->device, [&](VkSampler* h) { return vkCreateSampler(s->device, &sci, nullptr, h); })) return false;
    }
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType=VK_IMAGE_TYPE_2D; image.format=VK_FORMAT_R16G16B16A16_SFLOAT;
    // Only High allocates the live planar attachments.
    const bool live = reflect_live_active() && !s->mirrorRefused;
    const VkExtent3D full{static_cast<uint32_t>(s->w),static_cast<uint32_t>(s->h),1};
    constexpr uint32_t divisor = mc2::waterplanar::WP_LIVE_DIVISOR;
    s->reflectionRimMode = mc2::waterplanar::LimitDebug{mc2::gate::get<"MC2_VK_WATER_MASK">()}.rimMode();
    const VkExtent3D planar{
        static_cast<uint32_t>(mc2::waterplanar::wp_live_size(s->w, 0, s->reflectionRimMode)) / divisor,
        static_cast<uint32_t>(mc2::waterplanar::wp_live_size(s->h, 1, s->reflectionRimMode)) / divisor, 1};
    image.extent = live ? planar : VkExtent3D{1,1,1};
    // The live mirror gets a small mip chain, filled after it is drawn: the sea's taps read the level as wide as their distance.
    uint32_t mips = 1;
    while (live && mips < static_cast<uint32_t>(mc2::waterplanar::WP_MIP_LEVELS) && (planar.width >> mips) >= 1 && (planar.height >> mips) >= 1) ++mips;
    image.mipLevels=mips; image.arrayLayers=1; image.samples=VK_SAMPLE_COUNT_1_BIT;
    image.tiling=VK_IMAGE_TILING_OPTIMAL;
    image.usage=VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
              | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo allocation{}; allocation.usage=VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.viewType=VK_IMAGE_VIEW_TYPE_2D;
    view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    if (s->reflectionImage && s->reflectionLive != live) {   // live tier switch: swap the colour image, bound descriptors rewrite next
        auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
        ctx.retire(std::move(s->reflectionMipView)); ctx.retire(std::move(s->reflectionView)); ctx.retire(std::move(s->reflectionImage));
        s->reflectionInitialized = false; s->reflectionValid = false;
        for (auto& dirty : s->imageDescriptorsDirty) dirty = true;
    }
    if (!s->reflectionImage) {
        s->reflectionLive = live;
        if (!s->reflectionImage.create(s->allocator,s->device,image,allocation,"water.reflection.color")) return false;
        view.image=s->reflectionImage.get(); view.format=image.format;
        if (!mc2vk::create(s->reflectionView,s->device,[&](VkImageView* out){return vkCreateImageView(s->device,&view,nullptr,out);})) return false;
        s->reflectionMips = mips; s->reflectionSize = {image.extent.width, image.extent.height};
        view.subresourceRange.levelCount = mips;
        if (!mc2vk::create(s->reflectionMipView,s->device,[&](VkImageView* out){return vkCreateImageView(s->device,&view,nullptr,out);})) return false;
        view.subresourceRange.levelCount = 1;
    }
    image.mipLevels = 1;
    image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    // Below High nothing reads the coverage image, planar depth or mask scratch: free them (deferred retire); the next High rebuilds them.
    if (!live && (s->planarDepthImage || s->coverageImage || s->maskHorizontal || s->maskDepth)) {
        retire_live_resources(s);
        vlog("WATER_REFLECT high-only resources retired (below High): live=0");
    }
    // Prewarm can run before water presence is known; dry maps need no depth.
    if (s->mapHasWater && live && !s->maskCoverage && !create_mask_coverage(s)) return false;
    if (!s->mapHasWater || !live || s->planarDepthImage) return true;
    image.extent = full;
    // Coverage must not alias the reflection sampler bound by the water draw.
    if (!s->coverageImage.create(s->allocator,s->device,image,allocation,"water.reflection.coverage")) return false;
    view.image=s->coverageImage.get(); view.format=image.format;
    if (!mc2vk::create(s->coverageView,s->device,[&](VkImageView* out){return vkCreateImageView(s->device,&view,nullptr,out);})) return false;
    image.extent = planar;
    image.format=VK_FORMAT_D32_SFLOAT;
    image.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!s->planarDepthImage.create(s->allocator,s->device,image,allocation,"water.reflection.depth")) return false;
    view.image=s->planarDepthImage.get(); view.format=image.format;
    view.subresourceRange.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
    if (!mc2vk::create(s->planarDepthView,s->device,[&](VkImageView* out){return vkCreateImageView(s->device,&view,nullptr,out);})) {
        s->planarDepthImage.reset();
        return false;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(planar.width) * planar.height * sizeof(float);
    // The block mask keeps two 8x8 block-flag grids in this buffer and indexes nothing else.
    const VkDeviceSize horizontalBytes = mc2::waterplanar::maskScratchFloats(s->w, s->h) * sizeof(float);
    if (!make_buffer(s, s->maskHorizontal, horizontalBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "water.mask.horizontal") ||
        !make_buffer(s, s->maskDepth, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "water.mask.depth")) return false;
    VkDescriptorSetLayoutBinding bindings[6]{};
    for (uint32_t i=0; i<6; ++i) bindings[i]={i, i==0 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount=6; dsl.pBindings=bindings;
    if (!mc2vk::create(s->maskDsl,s->device,[&](auto* h){return vkCreateDescriptorSetLayout(s->device,&dsl,nullptr,h);})) return false;
    const VkDescriptorPoolSize sizes[2]{{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,2},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,10}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=2; pool.poolSizeCount=2; pool.pPoolSizes=sizes;
    if (!mc2vk::create(s->maskPool,s->device,[&](auto* h){return vkCreateDescriptorPool(s->device,&pool,nullptr,h);})) return false;
    const VkDescriptorSetLayout layout=s->maskDsl.get();
    // PERF-51: the debug run (MC2_VK_WATER_MASK bit 8) keeps a second pair of buffers for the legacy reference chain and per-slot counters.
    const bool maskDebug = (mc2::gate::get<"MC2_VK_WATER_MASK">() & 8) != 0;
    if (maskDebug) {
        if (!make_buffer(s, s->maskHorizontalRef, horizontalBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "water.mask.horizontal.ref") ||
            !make_buffer(s, s->maskDepthRef, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "water.mask.depth.ref")) return false;
        for (int32_t i=-1; i<static_cast<int32_t>(mc2vk::kMaxFramesInFlight); ++i) {   // -1: the device-side counters the compare shader adds into
            VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bci.size = 8 * sizeof(uint32_t);
            bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST; aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
            mc2vk::OwnedBuffer& dst = i < 0 ? s->maskCountersDev : s->maskCounters[i];
            if (!dst.create(s->allocator,s->device,bci,aci,"water.mask.counters",i)) return false;
        }
    }
    const VkDescriptorSetLayout layouts2[2]{layout,layout};
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool=s->maskPool.get(); alloc.descriptorSetCount=2; alloc.pSetLayouts=layouts2;
    VkDescriptorSet sets[2]{};
    if (vkAllocateDescriptorSets(s->device,&alloc,sets)!=VK_SUCCESS) return false;
    s->maskSet=sets[0]; s->maskSetRef=sets[1];
    const VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE,s->coverageView.get(),VK_IMAGE_LAYOUT_GENERAL};
    // Set 0: the live buffers at 1/2, the reference buffers at 3/4 (aliasing the live ones outside debug), counters at 5 (slot 0's: the debug run rebinds per slot below).
    VkBuffer refH = maskDebug ? s->maskHorizontalRef.get() : s->maskHorizontal.get();
    VkBuffer refD = maskDebug ? s->maskDepthRef.get() : s->maskDepth.get();
    VkBuffer cnt0 = maskDebug ? s->maskCountersDev.get() : s->maskDepth.get();
    for (int which=0; which<2; ++which) {
        VkDescriptorBufferInfo buffers[5]{};
        const VkBuffer live[2]{s->maskHorizontal.get(), s->maskDepth.get()};
        const VkBuffer ref[2]{refH, refD};
        buffers[0]={which==0?live[0]:ref[0],0,horizontalBytes}; buffers[1]={which==0?live[1]:ref[1],0,bytes};
        buffers[2]={which==0?ref[0]:live[0],0,horizontalBytes}; buffers[3]={which==0?ref[1]:live[1],0,bytes};
        buffers[4]={cnt0,0,maskDebug ? 8*sizeof(uint32_t) : bytes};
        VkWriteDescriptorSet writes[6]{};
        const VkDescriptorSet dst = which==0 ? s->maskSet : s->maskSetRef;
        for (uint32_t i=0; i<6; ++i) {
            writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[i].dstSet=dst; writes[i].dstBinding=i;
            writes[i].descriptorCount=1; writes[i].descriptorType=bindings[i].descriptorType;
            if (i==0) writes[i].pImageInfo=&imageInfo; else writes[i].pBufferInfo=&buffers[i-1];
        }
        vkUpdateDescriptorSets(s->device,6,writes,0,nullptr);
    }
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,8 * sizeof(int32_t)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount=1; pl.pSetLayouts=&layout; pl.pushConstantRangeCount=1; pl.pPushConstantRanges=&push;
    if (!mc2vk::create(s->maskLayout,s->device,[&](auto* h){return vkCreatePipelineLayout(s->device,&pl,nullptr,h);})) return false;
    mc2vk::OwnedShaderModule shader(s->device,load_spv(s->device,spv_dir()+"water_reflection_mask.comp.spv"));
    if (!shader) return false;
    VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    compute.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,shader.get(),"main",nullptr};
    compute.layout=s->maskLayout.get();
    if (!mc2vk::create(s->maskCompute,s->device,[&](auto* h){return mc2vk::infra::compute(s->device,VK_NULL_HANDLE,1,&compute,nullptr,h);})) return false;
    mc2vk::OwnedShaderModule fast(s->device,load_spv(s->device,spv_dir()+"water_reflection_mask_fast.comp.spv"));
    if (!fast) return false;
    mc2vk::OwnedPipeline* const fastPipes[4]{&s->maskBlocksFast,&s->maskDilateFast,&s->maskDepthFast,&s->maskCompareFast};
    for (int32_t mode=0; mode<4; ++mode) {
        const VkSpecializationMapEntry entry{0,0,sizeof(int32_t)};
        const VkSpecializationInfo spec{1,&entry,sizeof(mode),&mode};
        VkComputePipelineCreateInfo fastInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        fastInfo.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,fast.get(),"main",&spec};
        fastInfo.layout=s->maskLayout.get();
        if (!mc2vk::create(*fastPipes[mode],s->device,[&](auto* h){return mc2vk::infra::compute(s->device,VK_NULL_HANDLE,1,&fastInfo,nullptr,h);})) return false;
    }
    vlog("WATER_REFLECT high-only resources created (High): live=1");
    return true;
}

// The live mirror is optional: when its memory is refused the half-made images are retired, the water draws with the sky reflection for
// this mission (or until the reflection quality changes) and the next build is the small stand-in image.
bool init_reflection(WaterIsland* s) {
    if (build_reflection(s)) return true;
    if (!reflect_live_active() || s->mirrorRefused) return false;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    retire_live_resources(s);
    ctx.retire(std::move(s->reflectionMipView)); ctx.retire(std::move(s->reflectionView)); ctx.retire(std::move(s->reflectionImage));
    s->reflectionInitialized = false; s->reflectionValid = false; s->reflectionLive = false; s->mirrorRefused = true;
    for (auto& dirty : s->imageDescriptorsDirty) dirty = true;
    vlog("WATER_REFLECT live mirror refused (video memory): sky reflection until the next mission or quality change");
    return build_reflection(s);
}

// COPY-ONCE HDRI equirect import (not per frame) from the engine's CPU copy, in gos_hdri.cpp's two forms:
//   - BC6H .ktx2 sidecar (field default, MC2_HDRI_BC6H on): mip 0 only. GL's textureLod at LOD 4 clamps to mip 0 on
//     that texture (GL_TEXTURE_MAX_LEVEL=0), so a 1-mip VK image is exact parity.
//   - RGBA16F tinyexr fallback: the full mip chain, built on the CPU with glGenerateMipmap's box filter.
// Cost: one ~24 MB (BC6H 4K mip 0) or ~85 MB (RGBA16F 4K + chain) staging copy and one upload submit, once per load.
// Fail-soft: bind a 1x1 black dummy and patch the FS UBO's u_waterHdriLod to -1 (SH-L2 fallback), as GL does when
// !isHdriReady().
bool ensure_hdri(WaterIsland* s, uint64_t hdriGeneration) {
    // Keyed on the CPU copy's load generation: a reloaded HDRI can come back under the same GL name.
    const uint64_t generation = hdriGeneration;
    if (s->hdriAttempted && s->hdriGeneration == generation) {
        s->hdriRealImported=s->hdriSourceReal && mc2vk::getOrCreateEngineVulkanContext().textures().ready(s->hdriTexture.get());
        return static_cast<bool>(s->hdriTexture);
    }
    s->hdriAttempted = true;
    s->hdriGeneration = generation;
    s->hdriRealImported = false;
    // Re-import (tex id changed, e.g. dummy -> real after late HDRI load):
    // drop the old image first. Cheap + rare; idle the device so no pending
    // command buffer still references the outgoing view.


    if (!s->hdriSampler) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        mc2vk::infra::materialSampler(sci);
        mc2vk::hdriSamplerAniso(sci);
        s->sampBias = sci.mipLodBias;
        if (!mc2vk::create(s->hdriSampler, s->device, [&](VkSampler* h) { return vkCreateSampler(s->device, &sci, nullptr, h); })) {
            vlog("hdri: vkCreateSampler failed."); return false;
        }
    }

    // One resident image shared with the sky island (the residency dedupes on the key; the first island to ask builds the bytes).
    const char* reason = "";
    mc2vk::SharedHdri shared = mc2vk::acquireSharedHdri(s->phys, generation, &reason);
    if (generation != 0 && !shared.real) vlog("hdri: not imported (%s) -- SH-L2 fallback.", reason);
    const bool haveReal = shared.real;
    const VkFormat fmt = shared.fmt; const int w = shared.w, h = shared.h; const uint32_t mips = shared.mips;
    auto& texture = shared.texture;
    if (!texture) { s->hdriAttempted = false; return false; }
    s->hdriTexture=std::move(texture); s->hdriSourceReal=haveReal;
    s->hdriRealImported=false;
    // Real art is published after the service upload ticket; descriptors follow the retired slot.
    write_descriptors(s);   // binding 2 now valid
    vlog("hdri %s import: %dx%d fmt=%d mips=%u source_version=%llu (copy-once, zero per-frame cost).",
         haveReal ? "REAL" : "DUMMY", w, h, static_cast<int>(fmt), mips, static_cast<unsigned long long>(hdriGeneration));
    return true;
}

// VK-PARITY-WATER-SHORE-1: copy-once import of one shore sidecar (R32F height or RGBA8 mask, 4 bytes a texel) from the
// terrain field store's CPU copy into a sampled VK image. With no texels (no sidecar, or height disabled) a 1x1 zero dummy is
// created instead and *real is false. The service owns copy completion and retirement.
bool import_shore_tex(WaterIsland* s, const void* texels, int texelsW, int texelsH, bool isFloat,
                      mc2vk::ResidentTextureRef& texture, bool* real) {
    const bool have=texels && texelsW>0 && texelsH>0;
    static const uint32_t zero=0;
    const auto w=have ? static_cast<uint32_t>(texelsW) : 1u,h=have ? static_cast<uint32_t>(texelsH) : 1u;
    auto ref=mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(w,h,isFloat ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM,
        have ? texels : &zero,static_cast<size_t>(w)*h*4,false);
    if (!ref) return false;
    texture=std::move(ref); *real=have; return true;
}

// The field store is the version authority for both terrain and water. acquirePixels
// gives both consumers references to the same content-addressed mask allocation.
// Requires hdriSampler (created by ensure_hdri) -- shared linear/clamp sampler.
bool ensure_shore(WaterIsland* s) {
    if (!s->foamTexture) {
        bool haveFoam = false;
        s->foamTexture = mc2vk::acquireShoreFoam(&haveFoam);
        if (!haveFoam) vlog("shore foam missing or truncated: shaders/shore_foam.rgba; keeping water with neutral foam.");
        if (!s->foamTexture) return false;
        write_descriptors(s);
    }
    const auto* store = gos_TerrainFieldStore();
    const uint64_t heightVersion = store ? store->waterShoreHeight().version : 0;
    const uint64_t maskVersion = store ? store->shorelineMask().version : 0;
    if (s->shoreAttempted && s->shoreHeightVersion == heightVersion && s->shoreMaskVersion == maskVersion) {
        auto& textures=mc2vk::getOrCreateEngineVulkanContext().textures();
        s->shHReal=s->shHSourceReal && textures.ready(s->shHTexture.get());
        s->shMReal=s->shMSourceReal && textures.ready(s->shMTexture.get()); return true;
    }
    // R32_SFLOAT linear filtering is an optional format feature; without it the
    // height sidecar is treated as absent (FS degrades 2 -> 1, same as a missing
    // sidecar on GL).
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(s->phys, VK_FORMAT_R32_SFLOAT, &fp);
    const bool r32Linear = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    if (!r32Linear) vlog("shore: R32_SFLOAT lacks linear filtering -- height shore disabled (mode-1 fallback).");
    const mc2terrain::FieldImage<float>* height = store && r32Linear ? &store->waterShoreHeight() : nullptr;
    const mc2terrain::FieldImage<uint8_t>* mask = store ? &store->shorelineMask() : nullptr;
    s->shHSdf = store != nullptr && store->waterShoreHeightKind() == mc2terrain::WaterShoreHeightKind::ShoreSdf;
    if (!import_shore_tex(s, height && !height->texels.empty() ? height->texels.data() : nullptr, height ? height->width : 0,
                          height ? height->height : 0, true, s->shHTexture, &s->shHSourceReal))
        return false;
    if (!import_shore_tex(s, mask && !mask->texels.empty() ? mask->texels.data() : nullptr, mask ? mask->width : 0,
                          mask ? mask->height : 0, false, s->shMTexture, &s->shMSourceReal))
        return false;
    s->shHReal=s->shMReal=false;
    s->shoreAttempted = true;
    s->shoreHeightVersion = heightVersion;
    s->shoreMaskVersion = maskVersion;
    write_descriptors(s);
    vlog("shore import: height=%s mask=%s versions=%llu/%llu mask_handle=%u.",
         s->shHSourceReal ? "REAL" : "DUMMY", s->shMSourceReal ? "REAL" : "DUMMY",
         static_cast<unsigned long long>(heightVersion), static_cast<unsigned long long>(maskVersion), s->shMTexture.get().raw());
    return true;
}

// FSR/AA resolve state changed: rebuild the sampler (the old one retires with the in-flight frames) and mark both parities' sets for one rewrite.
void refresh_hdri_sampler(WaterIsland* s) {
    if (!mc2vk::infra::materialBiasStale(s->sampBias)) return;
    if (s->hdriSampler) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        mc2vk::infra::materialSampler(sci);
        mc2vk::hdriSamplerAniso(sci);
        mc2vk::OwnedSampler fresh;
        if (!mc2vk::create(fresh, s->device, [&](VkSampler* h) { return vkCreateSampler(s->device, &sci, nullptr, h); })) return;
        mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->hdriSampler));
        s->hdriSampler = std::move(fresh);
        s->sampBias = sci.mipLodBias;
    } else {
        VkSamplerCreateInfo probe{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        mc2vk::infra::materialSampler(probe);
        s->sampBias = probe.mipLodBias;
    }
    mc2vk::bumpDescEpoch();
    write_descriptors(s);
}

}  // namespace vk_water_detail

