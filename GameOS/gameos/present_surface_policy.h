// Present-path decisions that must not tear the present stack down: a surface with a zero extent (window minimized) skips the frame and keeps
// the swapchain; every other out-of-date/resize case rebuilds. Pure so a unit test pins it without a device.
#pragma once
#include <cstdint>

namespace mc2::present {

constexpr uint32_t kSurfaceExtentUndefined = 0xFFFFFFFFu;   // VkSurfaceCapabilitiesKHR::currentExtent "size decided by the swapchain"

// True when the surface reports a real extent of zero on either axis (minimized / zero drawable).
constexpr bool surfaceExtentIsZero(uint32_t currentW, uint32_t currentH) {
    return currentW != kSurfaceExtentUndefined && (currentW == 0 || currentH == 0);
}

enum class SurfaceAction { Proceed, SkipFrame };

// offscreen windows never minimize; a failed capability query proceeds (the rebuild reports its own failure).
constexpr SurfaceAction decideSurfaceAction(bool offscreen, bool capsOk, uint32_t currentW, uint32_t currentH) {
    return (!offscreen && capsOk && surfaceExtentIsZero(currentW, currentH)) ? SurfaceAction::SkipFrame : SurfaceAction::Proceed;
}

} // namespace mc2::present
