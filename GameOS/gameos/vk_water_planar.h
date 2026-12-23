#pragma once
#include "vulkan_context.h"
#include "vulkan_ground_lighting.h"
#include "water_planar_view.h"
#include <optional>

namespace mc2::waterplanar {
// Frame-local attachments and projection. Recording callbacks borrow only GPU
// handles and ring spans; the owning water slot retires all view-local state.
struct Target {
    int w = 0, h = 0;
    int divisor = 1; // moving reflection attachment resolution relative to the scene
    float water = 0;
    const float* mainWorldToClip = nullptr;
    // Camera-independent bake: use the target projection for props as well.
    bool useTargetView = false;
    const float* cameraPos = nullptr; // optional terrain eye in Stuff/Y-up space
    VkImageView color = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
    VkRect2D scissor{};
    // Live rim transform applies to each caller's own matrix (terrain and props
    // have different source projections). The bake keeps the identity transform.
    float scaleX = 1, scaleY = 1, biasX = 0, biasY = 0;
    bool keepAll = false, noNear = false, noFar = false;
    Mc2GroundLightingFrame ground{};
    // The moving reflection's scissor and projection transform. An unscissored
    // live pass still carries its rim transform; the bake keeps its own matrix.
    std::optional<NdcRect> scissorNdc() const {
        if (useTargetView) return std::nullopt;
        auto rect = scissor.extent.width
            ? scissorNdcRect(scissor.offset.x, scissor.offset.y, static_cast<int>(scissor.extent.width), static_cast<int>(scissor.extent.height),
                             (w + divisor - 1) / divisor, (h + divisor - 1) / divisor)
            : NdcRect{-1, -1, 1, 1};
        rect.scaleX = scaleX; rect.scaleY = scaleY;
        rect.biasX = biasX; rect.biasY = biasY;
        rect.keepAll = keepAll; rect.noNear = noNear; rect.noFar = noFar;
        return rect;
    }
};
bool prepareTerrain(std::unique_ptr<mc2vk::IslandState>& state, Target& target, mc2vk::VulkanContext::RecordFn& record);
bool prewarmTerrain(std::unique_ptr<mc2vk::IslandState>& state, int w, int h);
bool prewarmProps(std::unique_ptr<mc2vk::IslandState>& state, int w, int h);
bool prepareProps(std::unique_ptr<mc2vk::IslandState>& state, const Target& target, mc2vk::VulkanContext::RecordFn& record);
}
