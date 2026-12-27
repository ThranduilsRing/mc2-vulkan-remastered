// Present-path decisions that must not tear the present stack down: a surface with a zero extent (window minimized) skips the frame and keeps
// the swapchain; every other out-of-date/resize case rebuilds. Pure so a unit test pins it without a device.
#pragma once
#include <cstdint>
#include <vector>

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

// FULLSCREEN-RES: whenever the window ENTERS fullscreen (creation, toggle, deferred entry) the saved resolution becomes the exclusive display
// mode, so the size the player picked is the size that is shown no matter what mode SDL still holds from an earlier session or toggle.
// Desktop: no saved size, or it is the desktop size (borderless desktop). Exclusive: the display offers the saved size.
// Unsupported: the display does not offer it; the window enters at the desktop size and the request is reported as failed.
enum class FullscreenEntry { Desktop, Exclusive, Unsupported };

constexpr FullscreenEntry planFullscreenEntry(uint32_t savedW, uint32_t savedH, uint32_t desktopW, uint32_t desktopH, bool displayOffersSaved) {
    if (savedW == 0 || savedH == 0 || (savedW == desktopW && savedH == desktopH)) return FullscreenEntry::Desktop;
    if (savedW > desktopW || savedH > desktopH) return FullscreenEntry::Desktop;   // larger than the display: it runs at the desktop size, nothing to report
    return displayOffersSaved ? FullscreenEntry::Exclusive : FullscreenEntry::Unsupported;
}

// Whether the plan needs the display's mode list at all (the list of a 4K display costs about 1.9 s): only a saved size that is
// neither absent, nor the desktop, nor larger than it.
constexpr bool entryNeedsModeList(uint32_t savedW, uint32_t savedH, uint32_t desktopW, uint32_t desktopH) {
    return planFullscreenEntry(savedW, savedH, desktopW, desktopH, true) == FullscreenEntry::Exclusive;
}

// The mode SDL still holds from an earlier fullscreen is reused (it keeps its refresh rate and format) only when it belongs to the display
// the window is on: a mode carries its display, and SDL lets that display win over the window's.
constexpr bool reuseKeptMode(uint32_t keptW, uint32_t keptH, uint32_t keptDisplay, uint32_t w, uint32_t h, uint32_t display) {
    return keptW == w && keptH == h && keptDisplay == display;
}

// The drawable is in pixels, the desktop mode in points (Wayland, macOS): the desktop target is scaled by the mode's pixel density.
constexpr uint32_t desktopPixels(uint32_t points, float density) {
    return density > 1.0f ? static_cast<uint32_t>(static_cast<float>(points) * density + 0.5f) : points;
}

// A mode change is reported as success only when SDL took it. The unapplied size must not stay saved: Rollback restores the size that is
// really in effect (the drawable), Keep leaves the saved size alone.
enum class ModeOutcome { Keep, Rollback };
constexpr ModeOutcome modeOutcome(bool applied) { return applied ? ModeOutcome::Keep : ModeOutcome::Rollback; }

// Mode-list enumeration reads the same display it counts. A failed read drops the entry instead of listing an uninitialised size.
constexpr int modeListCount(int countOnActiveDisplay) { return countOnActiveDisplay > 0 ? countOnActiveDisplay : 0; }

struct ListedMode { int w = 0, h = 0, bpp = 0; };
// Src: int count(int display); bool read(int display, int index, int* w, int* h, int* bpp). The count and every read name the same display.
template <class Src>
std::vector<ListedMode> listDisplayModes(Src& src, int display) {
	std::vector<ListedMode> modes;
	const int count = modeListCount(src.count(display));
	modes.reserve(static_cast<size_t>(count));
	for (int i = 0; i < count; ++i) {
		ListedMode m;
		if (src.read(display, i, &m.w, &m.h, &m.bpp)) modes.push_back(m);   // a failed read is dropped, never listed uninitialised
	}
	return modes;
}

// ImGui's backend uploads each frame's vertices and indices into one reusable buffer ring and advances a slot on every draw. The ring must
// cover the engine's whole in-flight window: the frame ring only waits framesInFlight frames back before overwriting a slot, so a ring
// sized by the surface image count alone (one placeholder image offscreen, or a two-image chain) can be reused too early.
constexpr uint32_t imguiUploadBufferSlots(uint32_t swapchainImages, uint32_t framesInFlight) {
    const uint32_t images = swapchainImages < 2u ? 2u : swapchainImages;   // the backend requires at least two slots
    return framesInFlight > images ? framesInFlight : images;
}

// Mission editor frame pacing: the editor redraws the whole map every frame, so it is held to 60 FPS while open. A lower limit the player
// already chose for the game (MC2_FPS_CAP, or a slow display's rate) still wins; 0 (Off) is not a lower limit. The game's own setting is
// neither edited nor written to the player's options.
constexpr int kEditorFrameCap = 60;
constexpr int editorFrameCap(int playerCap) {
    return playerCap > 0 && playerCap < kEditorFrameCap ? playerCap : kEditorFrameCap;
}
// Whole nanoseconds per editor frame, rounded up so a 60 FPS cap never sleeps to a period shorter than 1/60 s.
constexpr int64_t editorFramePeriodNs(int cap) {
    return cap > 0 ? (int64_t{1000000000} + cap - 1) / cap : 0;
}

} // namespace mc2::present
