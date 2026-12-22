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

// Live resolution / window-size apply. A size the present stack could not build (and was reverted from) is held until the drawable changes again,
// so a refused size does not retry (and re-drain the device) every frame.
enum class ResizeAction { None, Apply, HoldFailed };

constexpr ResizeAction decideResize(uint32_t curW, uint32_t curH, uint32_t reqW, uint32_t reqH, uint32_t failedW, uint32_t failedH) {
    if (reqW == curW && reqH == curH) return ResizeAction::None;
    if (reqW == failedW && reqH == failedH) return ResizeAction::HoldFailed;
    return ResizeAction::Apply;
}

// The size the present stack last failed to build and reverted from. One frame notes the drawable against the current image
// size, a failed build records the refused size, a successful build of ANY size forgets it (the allocation failure may have
// been transient, and the hold must not outlive the chain it was recorded against).
struct ResizeHold {
    uint32_t w = 0, h = 0;
    void onFrame(uint32_t curW, uint32_t curH, uint32_t drawableW, uint32_t drawableH) { if (drawableW == curW && drawableH == curH) w = h = 0; }
    void onFailed(uint32_t reqW, uint32_t reqH) { w = reqW; h = reqH; }
    void onApplied() { w = h = 0; }
};

// Swapchain rebuilds (VSync change, out-of-date, resize) drop the HDR encode framebuffers (one per swapchain image) with the old
// chain; every rebuild site must re-run the present-stack build when this is true, or the tail falls back to a raw scene blit.
constexpr bool swapchainRebuildNeedsPresentStack(bool hdr, bool sharedFormatDiffersFromPresent) { return hdr || sharedFormatDiffersFromPresent; }

// HUD-RES-CLAMP split: the clamp always pins the LOGICAL canvas to the tuned base; whether it also pins the PHYSICAL window/swapchain depends on who asked.
// A boot/legacy mode request keeps the physical size (phys 0,0 = keep); an options apply (or an unclamped editor) resizes it through decideResize.
// fullscreenMode: only an options apply may change a fullscreen window's display mode (an editor canvas change keeps the desktop).
struct ScreenModePlan { uint32_t logicalW, logicalH, physW, physH; bool fullscreenMode; };

constexpr ScreenModePlan planScreenMode(bool clampEnabled, bool fromOptionsApply, uint32_t reqW, uint32_t reqH, uint32_t baseW, uint32_t baseH) {
    if (!clampEnabled) return {reqW, reqH, reqW, reqH, fromOptionsApply};
    if (fromOptionsApply) return {baseW, baseH, reqW, reqH, true};
    return {baseW, baseH, 0, 0, false};
}

// PERF-09 fullscreen branch: a windowed window takes the size; a fullscreen one changes its display mode only for an options apply
// (the desktop size returns to borderless desktop, any other size the display offers goes exclusive). The new drawable then rebuilds the
// swapchain through decideResize, as a windowed resize does.
enum class PhysResizeAction { SetWindowSize, DesktopMode, DisplayMode, Keep };

constexpr PhysResizeAction planPhysicalResize(bool fullscreen, bool fullscreenMode, uint32_t reqW, uint32_t reqH, uint32_t desktopW,
                                              uint32_t desktopH, bool displayOffersReq) {
    if (!fullscreen) return PhysResizeAction::SetWindowSize;
    if (!fullscreenMode) return PhysResizeAction::Keep;
    if (reqW == desktopW && reqH == desktopH) return PhysResizeAction::DesktopMode;
    return displayOffersReq ? PhysResizeAction::DisplayMode : PhysResizeAction::Keep;
}

} // namespace mc2::present
