// TERRAIN-CACHE-PROTO (gate MC2_TERRAIN_CACHE, default off): world-space terrain material cache, a camera-centred toroidal
// clipmap of the composited terrain material. Baked by the terrain fragment shader itself (shaders/vulkan/terrain/terrain_cache.slang).
#ifndef VULKAN_TERRAIN_CACHE_H
#define VULKAN_TERRAIN_CACHE_H

#include <volk.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

struct Mc2TerrainTier1Feed;
struct TerrainFrameUBO;
namespace mc2vk { class VulkanContext; }

namespace vk_terrain_detail {

struct TerrainIsland;
struct TerrainCache;

// 0 off, 1 sample the cache, 2 sample it with a level tint (MC2_TERRAIN_CACHE).
int terrainCacheMode();

// The tiles one terrain recording bakes: plain handles and values, so the record worker reads nothing of the island.
struct TerrainCacheBake {
    struct Tile { uint32_t level, slotX, slotY; float origin[2]; float size; int32_t grid; };
    std::vector<Tile> tiles;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkImage albedo = VK_NULL_HANDLE, detail = VK_NULL_HANDLE;
    VkImageView albedoLayer[3]{}, detailLayer[3]{};
    explicit operator bool() const { return !tiles.empty(); }
};

// Creates the set-0 resources of bindings 27-29 (stand-ins while the gate is off or on the reflection island). False: the island cannot run.
bool terrainCacheInit(TerrainIsland* s);
void terrainCacheWriteDescriptors(TerrainIsland* s, int parity);
// After the slot wait: pick this frame's tiles and publish the resident rectangles in set[parity] binding 27.
// Empty result: a failure. A result with no pipe: the cache is off, nothing to record.
std::optional<TerrainCacheBake> terrainCacheUpdate(TerrainIsland* s, const Mc2TerrainTier1Feed& feed, const TerrainFrameUBO& frame, uint32_t parity);
// Outside a render pass, before the terrain pass that samples the cache.
void terrainCacheRecord(mc2vk::VulkanContext& ctx, VkCommandBuffer cb, const TerrainCacheBake& bake, VkPipelineLayout layout,
                        VkDescriptorSet set, const uint32_t (&dynOffs)[4]);

}  // namespace vk_terrain_detail

#endif
