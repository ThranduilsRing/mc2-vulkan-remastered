#pragma once

namespace graphics {
// Legacy callers clear both flags when a canvas change should keep the mode.
constexpr bool requested_fullscreen(bool current, bool enter, bool leave) {
    return enter || (current && !leave);
}

// A player's window is shown activated, so a full-screen request applies at
// once and the game reaches its mode without a click. An unattended run
// (harness, offscreen, no-grab) must never take the foreground or go exclusive
// full screen over the user's work, so it waits until the user focuses it.
// Never re-request the state the window already has.
constexpr bool needs_fullscreen_change(bool currentlyFullscreen, bool wantFullscreen) {
    return currentlyFullscreen != wantFullscreen;
}

constexpr bool should_defer_fullscreen(bool fullscreenRequested, bool ownsForeground, bool unattended) {
    return fullscreenRequested && unattended && !ownsForeground;
}
}
