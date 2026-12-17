#pragma once
#include <cstdint>
namespace mc2::platform {
// Window-affecting requests the game itself issues, per kind. Diagnostic only (PLATFORMS-06).
// GrabSkipped counts grab requests that asked for the state the window already has (not re-asserted);
// FocusGained/FocusLost count the SDL focus events, so a focus ping-pong with an overlay shows as a rate.
enum class WindowRequest : unsigned { Fullscreen, Size, Position, Grab, GrabSkipped, FocusGained, FocusLost, Count };
struct WindowRequestCounts {
    std::uint32_t fullscreen = 0, size = 0, position = 0, grab = 0;
    std::uint32_t grabSkipped = 0, focusGained = 0, focusLost = 0;
};
constexpr void CountRequest(WindowRequestCounts& c, WindowRequest kind) {
    switch (kind) {
    case WindowRequest::Fullscreen: ++c.fullscreen; break;
    case WindowRequest::Size: ++c.size; break;
    case WindowRequest::Position: ++c.position; break;
    case WindowRequest::Grab: ++c.grab; break;
    case WindowRequest::GrabSkipped: ++c.grabSkipped; break;
    case WindowRequest::FocusGained: ++c.focusGained; break;
    case WindowRequest::FocusLost: ++c.focusLost; break;
    default: break;
    }
}
// PLATFORMS-06 slice 2: a GRAB is issued only when the window is not grabbed yet. The focus and move handlers
// re-request the grab on every event, and each real request is a ClipCursor the overlay can see. A RELEASE always
// goes through: it also undoes a clip a previous build left behind (gos_render.cpp apply_mouse_grab).
constexpr bool NeedsGrabRequest(bool currentlyGrabbed, bool want) { return !want || !currentlyGrabbed; }
}
