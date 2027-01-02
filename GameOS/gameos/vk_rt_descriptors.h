// vk_rt_descriptors.h -- descriptor layout for a ray-query compute pass (acceleration-structure binding + storage buffers) and the shader binding table
// layout of a ray-tracing pipeline.
//
// WHAT: the top half is Vulkan-free (the binding table the smoke shader and any ray-query pass use, and the SBT region math) and is unit-tested without a
// Vulkan link (tests/unit/test_vk_rt_layout.cpp). The bottom half builds the set layout, pipeline layout, pool and set for that table and writes a TLAS into it.
// WHY here and not in ComputePipeline: that class takes buffer bindings only; an acceleration-structure binding has its own descriptor type and a
// VkWriteDescriptorSetAccelerationStructureKHR write.
#ifndef MC2_VK_RT_DESCRIPTORS_H
#define MC2_VK_RT_DESCRIPTORS_H

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace mc2vk::rt {

enum class BindingKind : uint8_t { AccelerationStructure, StorageBuffer, SampledImage };   // SampledImage: a combined image sampler

struct BindingDesc {
    uint32_t binding;
    BindingKind kind;
    const char* name;
};

// shaders/vulkan/rt_smoke.comp.slang: set 0. A ray-query pass puts the TLAS at binding 0 and its buffers after it.
inline constexpr std::array<BindingDesc, 3> kSmokeBindings = {{
    {0, BindingKind::AccelerationStructure, "tlas"},
    {1, BindingKind::StorageBuffer, "rays"},       // in: 2 x vec4 per ray (origin.xyz + tMin, direction.xyz + tMax)
    {2, BindingKind::StorageBuffer, "results"},    // out: 1 x vec4 per ray (x = hit flag, y = t, z = primitive id, w = instance custom index)
}};

// shaders/vulkan/include/rt_sun_shadow.glsl: the TLAS plus the alpha-cutout test of the sun ray (the scene's material rows, uv index, the prop VBO address
// and stride, and the colour-prop island's alpha-OFF (4..7) and alpha-ON (8..11) size buckets). scene::writeSunCutouts fills bindings 1..11; binding 12 is the movers-only TLAS.
// PERF-52 ray census builds (CMake MC2_RT_RAY_CENSUS, default OFF) add binding 16, the counter buffer (rt_ray_census.h); every other build keeps
// exactly the 14 bindings below.
#ifdef MC2_RT_RAY_CENSUS
inline constexpr std::array<BindingDesc, 15> kSunShadowBindings = {{
#else
inline constexpr std::array<BindingDesc, 14> kSunShadowBindings = {{
#endif
    {0, BindingKind::AccelerationStructure, "tlas"},
    {1, BindingKind::StorageBuffer, "materials"},
    {2, BindingKind::StorageBuffer, "uv_index"},
    {3, BindingKind::StorageBuffer, "vbo_params"},
    {4, BindingKind::SampledImage, "alpha_off0"},
    {5, BindingKind::SampledImage, "alpha_off1"},
    {6, BindingKind::SampledImage, "alpha_off2"},
    {7, BindingKind::SampledImage, "alpha_off3"},
    {8, BindingKind::SampledImage, "alpha_on0"},
    {9, BindingKind::SampledImage, "alpha_on1"},
    {10, BindingKind::SampledImage, "alpha_on2"},
    {11, BindingKind::SampledImage, "alpha_on3"},
    {12, BindingKind::AccelerationStructure, "mover_tlas"},   // the movers alone, rebuilt when a pose changed (scene::writeSunCutouts); binding 0 holds the static props
    {13, BindingKind::StorageBuffer, "terrain_sun_visibility"},
#ifdef MC2_RT_RAY_CENSUS
    {16, BindingKind::StorageBuffer, "ray_census"},   // rt_ray_census.h kBinding; written by scene::writeSunCutouts
#endif
}};

inline constexpr auto kSunBakeBindings = [] {
    constexpr size_t n = kSunShadowBindings.size();
    std::array<BindingDesc, n + 2> bindings{};
    for (uint32_t i = 0; i < n; ++i) bindings[i] = kSunShadowBindings[i];
    bindings[n] = {14, BindingKind::StorageBuffer, "terrain_heights"};
    bindings[n + 1] = {15, BindingKind::StorageBuffer, "visual_heights"};
    return bindings;
}();

// shaders/vulkan/rt_scene_probe.comp.slang: the RT scene material probe (vk_rt_scene.cpp, MC2_VK_RT_SELFTEST). Push constants: kSceneProbePushBytes.
inline constexpr std::array<BindingDesc, 15> kSceneProbeBindings = {{
    {0, BindingKind::AccelerationStructure, "tlas"},
    {1, BindingKind::StorageBuffer, "rays"},       // in: as kSmokeBindings
    {2, BindingKind::StorageBuffer, "results"},    // out: 6 x vec4 per ray ((hit, t, primitive id, custom index), (material row, albedo layer, packet / tile, flags), (position, kind), (shading normal, alpha), (colour, roughness), (face normal, metallic))
    {3, BindingKind::StorageBuffer, "materials"},  // scene::MaterialRow[]
    {4, BindingKind::StorageBuffer, "uv_index"},   // uint[]: the prop geometries' rebased indices (MaterialRow::firstIndex addresses it)
    {5, BindingKind::SampledImage, "alpha_off"},   // the colour-prop island's alpha-OFF size bucket 0 (buckets 1..3 on 10..12)
    {6, BindingKind::SampledImage, "alpha_on"},    // its alpha-ON size buckets 0..3 (PROP-ARRAY-BUCKETS; the layer names the bucket)
    {7, BindingKind::SampledImage, "alpha_on1"},
    {8, BindingKind::SampledImage, "alpha_on2"},
    {9, BindingKind::SampledImage, "alpha_on3"},
    {10, BindingKind::SampledImage, "alpha_off1"},
    {11, BindingKind::SampledImage, "alpha_off2"},
    {12, BindingKind::SampledImage, "alpha_off3"},
    {13, BindingKind::StorageBuffer, "prop_materials"},   // the colour-prop island's PropMaterialGpu table, read-only
    {14, BindingKind::SampledImage, "ground_color"},      // the terrain island's colour map, read-only
}};
// vbo address (uvec2), vertex stride, mode (0 alpha-tested cutouts, 1 every candidate opaque), colour map (left, top, one over span), colour map resident.
inline constexpr uint32_t kSceneProbePushBytes = 32;

constexpr bool bindingsAreValid(const BindingDesc* table, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i)
        for (uint32_t j = i + 1; j < count; ++j)
            if (table[i].binding == table[j].binding) return false;
    return count > 0 && table[0].binding == 0 && table[0].kind == BindingKind::AccelerationStructure;
}

constexpr uint64_t alignUpTo(uint64_t v, uint64_t a) { return a > 1 ? (v + a - 1) / a * a : v; }

struct SbtRegion {
    uint64_t offset = 0;                             // bytes from the start of the SBT buffer (a multiple of shaderGroupBaseAlignment)
    uint64_t stride = 0;
    uint64_t size = 0;
};

struct SbtLayout {
    bool valid = false;
    SbtRegion raygen, miss, hit, callable;
    uint64_t totalSize = 0;
};

// Lays out a shader binding table: one raygen record, then `missCount`, `hitCount` and `callableCount` records. Each region starts on
// shaderGroupBaseAlignment; the raygen region's stride equals its size (spec), miss / hit / callable strides are the handle size rounded up to
// shaderGroupHandleAlignment. Invalid when a limit is zero, an alignment is not a power of two, or a stride exceeds maxShaderGroupStride (0 = unchecked).
constexpr SbtLayout computeSbtLayout(uint32_t handleSize, uint32_t handleAlignment, uint32_t baseAlignment, uint32_t missCount, uint32_t hitCount,
                                     uint32_t callableCount, uint32_t maxStride = 0) {
    SbtLayout l;
    auto pow2 = [](uint32_t v) { return v != 0 && (v & (v - 1)) == 0; };
    if (handleSize == 0 || !pow2(handleAlignment) || !pow2(baseAlignment)) return l;
    const uint64_t stride = alignUpTo(handleSize, handleAlignment);
    if (maxStride != 0 && stride > maxStride) return l;
    uint64_t cursor = 0;
    l.raygen = {cursor, alignUpTo(stride, baseAlignment), alignUpTo(stride, baseAlignment)};
    cursor += l.raygen.size;
    auto place = [&](SbtRegion& r, uint32_t count) {
        if (count == 0) return;
        cursor = alignUpTo(cursor, baseAlignment);
        r = {cursor, stride, stride * count};
        cursor += r.size;
    };
    place(l.miss, missCount);
    place(l.hit, hitCount);
    place(l.callable, callableCount);
    l.totalSize = cursor;
    l.valid = true;
    return l;
}

}  // namespace mc2vk::rt


#ifndef MC2_RT_PURE_ONLY  // the unit tests include only the Vulkan-free half above

#include <volk.h>

#include "vk_owned.h"

namespace mc2vk {
class VulkanContext;
}

namespace mc2vk::rt {

// Set layout + pipeline layout (+ `pushBytes` of compute push constants) + one descriptor set for a binding table (kSmokeBindings by default),
// compute-stage visible.
class RayQuerySet {
public:
    bool create(const VulkanContext& ctx, std::span<const BindingDesc> table = kSmokeBindings, uint32_t pushBytes = 0,
                VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT);
    // Writes the TLAS and the two storage buffers (whole range) into the set (kSmokeBindings).
    void write(VkDevice device, VkAccelerationStructureKHR tlas, VkBuffer rays, VkBuffer results) const;
    void writeTlas(VkDevice device, uint32_t binding, VkAccelerationStructureKHR tlas) const;
    void writeBuffer(VkDevice device, uint32_t binding, VkBuffer buffer,
                     VkDeviceSize offset = 0, VkDeviceSize range = VK_WHOLE_SIZE) const;
    void writeImage(VkDevice device, uint32_t binding, VkSampler sampler, VkImageView view) const;   // SHADER_READ_ONLY_OPTIMAL
    VkDescriptorSetLayout setLayout() const noexcept { return dsl_.get(); }
    VkPipelineLayout pipelineLayout() const noexcept { return layout_.get(); }
    VkDescriptorSet set() const noexcept { return set_; }
    explicit operator bool() const noexcept { return set_ != VK_NULL_HANDLE; }

private:
    OwnedDescriptorSetLayout dsl_;
    OwnedPipelineLayout layout_;
    OwnedDescriptorPool pool_;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
};

}  // namespace mc2vk::rt

#endif  // MC2_RT_PURE_ONLY
#endif  // MC2_VK_RT_DESCRIPTORS_H
