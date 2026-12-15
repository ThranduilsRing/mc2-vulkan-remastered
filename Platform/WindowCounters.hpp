#pragma once
#include <cstdint>
namespace mc2::platform {
// Window-affecting requests the game itself issues, per kind. Diagnostic only (PLATFORMS-06).
enum class WindowRequest : unsigned { Fullscreen, Size, Position, Grab, Count };
struct WindowRequestCounts { std::uint32_t fullscreen = 0, size = 0, position = 0, grab = 0; };
constexpr void CountRequest(WindowRequestCounts& c, WindowRequest kind) {
    switch (kind) {
    case WindowRequest::Fullscreen: ++c.fullscreen; break;
    case WindowRequest::Size: ++c.size; break;
    case WindowRequest::Position: ++c.position; break;
    case WindowRequest::Grab: ++c.grab; break;
    default: break;
    }
}
}
