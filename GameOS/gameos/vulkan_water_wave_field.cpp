// VK water island: the wind waves of shore variety 5 (shaders/vulkan/water_wave_field.comp.slang). Three tiles of 512 x 512 slopes with all their mip
// levels are added up once per frame with water in view, inside the water's own command buffer; the water shader reads them at binding 20.
#include "vulkan_water_island_internal.h"
#include "vk_barrier_batch_vk.h"
#include "vk_gpu_profile.h"
#include "vk_one_shot.h"

namespace vk_water_detail {
namespace {
struct WaveField : mc2vk::IslandState {
    static constexpr uint32_t kSize = 512, kLevels = 10, kLayers = 3, kGroups = 5464, kFftRowGroups = 224, kFftColumns = 448, kDirectFrom = 3, kDirectGroups = 88;   // 8 x 8 groups over all levels, over the levels from 3 on; (512 + 256 + 128) / 4 row groups and (512 + 256 + 128) / 2 column pairs (sizes: water_wave_tile.slang)
    bool bound[mc2vk::kMaxFramesInFlight]{};
    VkBuffer ring[mc2vk::kMaxFramesInFlight]{};
    VkDescriptorSet sets[mc2vk::kMaxFramesInFlight]{};
    mc2vk::OwnedImage image;
    mc2vk::OwnedImageView all, level[kLevels];
    mc2vk::OwnedSampler sampler;
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    mc2vk::OwnedPipelineLayout layout;
    mc2vk::OwnedPipeline pipe;   // empty = the pass is missing: the water keeps the sliding ripple map
    mc2vk::OwnedPipeline fft;    // the three finest levels as a transform; empty = pipe adds up all levels
};
constexpr VkImageSubresourceRange kWaveRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, WaveField::kLevels, 0, WaveField::kLayers};

bool createImage(WaterIsland* s, WaveField& b) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.extent = {WaveField::kSize, WaveField::kSize, 1}; ci.mipLevels = WaveField::kLevels; ci.arrayLayers = WaveField::kLayers;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (!b.image.create(s->allocator, s->device, ci, ai, "water.waveField")) return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = b.image.get(); vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vi.format = ci.format; vi.subresourceRange = kWaveRange;
    if (!mc2vk::create(b.all, s->device, [&](auto* h) { return vkCreateImageView(s->device, &vi, nullptr, h); })) return false;
    vi.subresourceRange.levelCount = 1;
    for (uint32_t i = 0; i < WaveField::kLevels; ++i) {
        vi.subresourceRange.baseMipLevel = i;
        if (!mc2vk::create(b.level[i], s->device, [&](auto* h) { return vkCreateImageView(s->device, &vi, nullptr, h); })) return false;
    }
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    si.anisotropyEnable = ctx.featureEnabled("samplerAnisotropy") ? VK_TRUE : VK_FALSE;
    si.maxAnisotropy = 4.0f;   // 12 degrees above the water a pixel is five times as long as wide
    si.maxLod = VK_LOD_CLAMP_NONE;
    if (!mc2vk::create(b.sampler, s->device, [&](auto* h) { return vkCreateSampler(s->device, &si, nullptr, h); })) return false;
    // The water's descriptor must be readable from the first frame, also where the pass never runs (Low, older looks).
    return mc2vk::submitOneShot(ctx, [&](VkCommandBuffer cb) {
        mc2vk::sync::cmdImageBarrier(ctx, cb, b.image.get(), kWaveRange, VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, 0,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }, "water wave field");
}

bool createPass(WaterIsland* s, WaveField& b) {
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, WaveField::kLevels, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    di.bindingCount = 2; di.pBindings = bindings;
    if (!mc2vk::create(b.dsl, s->device, [&](auto* h) { return vkCreateDescriptorSetLayout(s->device, &di, nullptr, h); })) return false;
    constexpr uint32_t frames = mc2vk::kMaxFramesInFlight;
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, frames * WaveField::kLevels}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, frames}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = frames; pi.poolSizeCount = 2; pi.pPoolSizes = sizes;
    if (!mc2vk::create(b.pool, s->device, [&](auto* h) { return vkCreateDescriptorPool(s->device, &pi, nullptr, h); })) return false;
    VkDescriptorSetLayout raw[frames]; for (auto& l : raw) l = b.dsl.get();
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = b.pool.get(); alloc.descriptorSetCount = frames; alloc.pSetLayouts = raw;
    if (MC2_VK_ALLOC_SETS(s->device, &alloc, b.sets) != VK_SUCCESS) return false;
    VkDescriptorImageInfo levels[WaveField::kLevels];
    for (uint32_t i = 0; i < WaveField::kLevels; ++i) levels[i] = {VK_NULL_HANDLE, b.level[i].get(), VK_IMAGE_LAYOUT_GENERAL};
    for (const VkDescriptorSet set : b.sets) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set; write.dstBinding = 0; write.descriptorCount = WaveField::kLevels;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; write.pImageInfo = levels;
        vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
    }
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(int32_t)};   // the first level to add up (field), rows or columns (fft)
    li.setLayoutCount = 1; li.pSetLayouts = raw; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &push;
    if (!mc2vk::create(b.layout, s->device, [&](auto* h) { return vkCreatePipelineLayout(s->device, &li, nullptr, h); })) return false;
    mc2vk::OwnedShaderModule shader(s->device, load_spv(s->device, spv_dir() + "water_wave_field.comp.spv"));
    if (!shader) return false;
    VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pc.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader.get(), "main", nullptr};
    pc.layout = b.layout.get();
    if (!mc2vk::create(b.pipe, s->device, [&](auto* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &pc, nullptr, h); })) return false;
    // Without the transform the direct pass keeps all levels.
    mc2vk::OwnedShaderModule fftShader(s->device, load_spv(s->device, spv_dir() + "water_wave_fft.comp.spv"));
    if (!fftShader) return true;
    pc.stage.module = fftShader.get();
    if (!mc2vk::create(b.fft, s->device, [&](auto* h) { return mc2vk::infra::compute(s->device, VK_NULL_HANDLE, 1, &pc, nullptr, h); }))
        vlog("WAVE_FIELD transform missing: the direct sum adds up every level.");
    return true;
}
}  // namespace

void ensure_wave_field(WaterIsland* s) {
    if (s->waveField) return;   // tried once, also when it failed
    auto b = std::make_unique<WaveField>();
    s->waveFieldImage = createImage(s, *b);
    if (!s->waveFieldImage || !createPass(s, *b)) vlog("WAVE_FIELD missing: the water keeps the sliding ripple map.");
    s->waveField = std::move(b);
}

void prepare_wave_field(WaterIsland* s, uint32_t par, VkBuffer ringBuffer, bool visualField, bool waterInView, WaterFsParams& params) {
    ensure_wave_field(s);
    auto& b = *static_cast<WaveField*>(s->waveField.get());
    if (s->waveFieldImage && !b.bound[par]) {   // without the image prepare_wave_packets keeps binding 20 valid
        const VkDescriptorImageInfo image{b.sampler.get(), b.all.get(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = s->set[par]; write.dstBinding = 20; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &image;
        vkUpdateDescriptorSets(s->device, 1, &write, 0, nullptr);
        b.bound[par] = true;
    }
    if (b.pipe && b.ring[par] != ringBuffer) {
        mc2vk::writeDynamicBinding(s->device, b.sets[par], 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, ringBuffer, sizeof(WaterFsParams));
        b.ring[par] = ringBuffer;
    }
    // fog_color.w tells both shaders which waves this frame has.
    const bool noWaves = s->lowQuality || params.debug[1] >= 0.5f;   // kLowWater and F.debug.y of the water shader
    const auto tiles = b.pipe ? mc2::water::waveTilesFor(params.foam[3], noWaves, params.hazeHorizon[3], params.f3[3], visualField, waterInView)
                              : mc2::water::WaveTiles::None;
    s->waveFieldOn = tiles != mc2::water::WaveTiles::None;
    params.fog_color[3] = static_cast<float>(tiles);
}

void record_wave_field(WaterIsland* s, VkCommandBuffer cb, uint32_t par, uint32_t frameOffset) {
    if (!s->waveFieldOn) return;
    MC2_VK_GPU_SCOPE(waveScope, cb, "VKIsl.Water.WaveField");
    auto& b = *static_cast<WaveField*>(s->waveField.get());
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    // Nothing of the last frame is kept, but its water pass must have read it first.
    mc2vk::sync::cmdImageBarrier(ctx, cb, b.image.get(), kWaveRange, VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
        VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, b.pipe.get());
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, b.layout.get(), 0, 1, &b.sets[par], 1, &frameOffset);
    const int32_t from = b.fft ? static_cast<int32_t>(WaveField::kDirectFrom) : 0;
    vkCmdPushConstants(cb, b.layout.get(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(from), &from);
    {
        MC2_VK_GPU_SCOPE(directScope, cb, "VKIsl.Water.WaveField.Direct");
        vkCmdDispatch(cb, b.fft ? WaveField::kDirectGroups : WaveField::kGroups, WaveField::kLayers, 1);
    }
    if (b.fft) {   // rows write the complex rows, columns read them back: both in the levels' own texels
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_COMPUTE, b.fft.get());
        int32_t pass = 0;
        vkCmdPushConstants(cb, b.layout.get(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pass), &pass);
        {
            MC2_VK_GPU_SCOPE(rowScope, cb, "VKIsl.Water.WaveField.Rows");
            vkCmdDispatch(cb, WaveField::kFftRowGroups, WaveField::kLayers, 1);
        }
        mc2vk::sync::cmdImageBarrier(ctx, cb, b.image.get(), kWaveRange, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        pass = 1;
        vkCmdPushConstants(cb, b.layout.get(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pass), &pass);
        MC2_VK_GPU_SCOPE(columnScope, cb, "VKIsl.Water.WaveField.Columns");
        vkCmdDispatch(cb, WaveField::kFftColumns, WaveField::kLayers, 1);
    }
    mc2vk::sync::cmdImageBarrier(ctx, cb, b.image.get(), kWaveRange, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
}  // namespace vk_water_detail
