#pragma once
// Per-island pipeline registry (PERF-32). WHAT: each island that builds pipelines registers an enumerate function that describes, from the device and the
// renderer's own options alone (no scene resources, no recorded run), every pipeline it will build. WHY: the background warm-up (vk_pipeline_warm.h) replayed only
// what an earlier run had recorded, so a first run with no seed compiled ~110 pipelines serially on the main thread; with the registry the workers start compiling
// at device init, while the game sits in the intro and menu.
// HOW the description stays equal to the runtime: an island's enumerate calls the SAME fill function its runtime builder calls (the create info is built in one
// place), against throwaway handles whose content equals the runtime's (layouts and shader modules built by shared helpers), then captures the result with
// warm::captureGraphics. The recipe key is a hash of that content, so a runtime pipeline built from the same description gets the same key; the per-island
// `runtimeMatched` counter proves it in every run (enumerated is never reported as prewarmed).
#include "vk_pipeline_warm.h"
#include <string>
#include <vector>
#include <volk.h>
#include <span>
#include "vk_rt_descriptors.h"

namespace mc2vk { class VulkanContext; }

namespace mc2vk::rt {
// The descriptor-set-layout bindings for a binding table (one descriptor each, all in `stages`). RayQuerySet::create and the pipeline registry build the same layout from it.
void fillSetLayoutBindings(std::span<const BindingDesc> table, VkShaderStageFlags stages, std::vector<VkDescriptorSetLayoutBinding>& out);
}

namespace mc2vk::pipereg {
// What an island may know before the first scene exists. Contains no scene resource pointers.
struct Environment {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDriverId driverId = VK_DRIVER_ID_MAX_ENUM;
    bool shaderInt64 = false, rayQuery = false;
    VkFormat sceneColor = VK_FORMAT_UNDEFINED, sceneNormal = VK_FORMAT_UNDEFINED, sceneDepth = VK_FORMAT_UNDEFINED;   // the shared scene attachments' formats (policy, not resources)
    std::string spvDir;
};
// The scene depth attachment's format: shared by the depth image's creation and every pipeline that renders into it.
inline constexpr VkFormat kSceneDepthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;

// Appends this island's recipes to `out` (island name literal, one variant name each). An island lists variants in first-use order and only those eligible on this
// environment; variants that depend on runtime state (content keys, reflection mode) are not listed and stay first-use.
void enumerateTerrain(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);
// PERF-32 slice 2: the tier-1 props main set (8 variants) and its RT-sun variants (6, ray query only).
void enumerateProps(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);

// PERF-32 slice 10: the sky pass's pipeline.
void enumerateSky(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);
// PERF-32 slice 13: the impact decals' multiply and additive pipelines.
void enumerateImpactDecals(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);

// PERF-32 slice 16: the fog island's edge/oob/valley (and RT-sun valley) fog passes, the froxel inject compute and the froxel composite.
void enumerateFog(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);
// PERF-32 slice 17: the atmosphere LUT compute and its composite.
void enumerateAtmosphere(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);
// PERF-32 slice 18: the HZB prop cull and the pyramid build computes.
void enumerateHzb(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);

// Water's scene pipelines. VFX particles and indexed geometry need the real scene extent for their static scissor.
void enumerateWater(const Environment&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);
void enumerateVfx(const Environment&, const VulkanContext&, int width, int height, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);
void enumerateTerrainSun(const Environment&, const VulkanContext&, const warm::ShaderFn&, std::vector<warm::RegistryRecipe>& out);

// All device-time islands, in a fixed order.
std::vector<warm::RegistryRecipe> enumerateAll(const Environment&, const warm::ShaderFn&);
}

// The format the shared scene attachment for `slot` (Mc2SharedSceneColorSlot) is created with under the current options.
VkFormat mc2SharedSceneFormatFor(int slot);
