#pragma once

#include <algorithm>
#include <cmath>

namespace gui_window_policy {
// Use the same IO flag selector in production and the capture regression rows.
template<class IO> inline bool capturesKeyboard(const IO& io) { return io.WantTextInput; }
inline float scaleForHeight(float height) {
    return std::clamp(height / 1080.0f, 1.0f, 4.0f);
}
// ACCESS-03: the TextScale option step (0..4) as a text multiplier, 100% to 200% in 25% steps; out of range reads the
// nearest end. Step 0 is exactly 1, so the default draws every glyph where it drew before.
inline float textScaleForOption(int step) {
    return 1.0f + 0.25f * static_cast<float>(std::clamp(step, 0, 4));
}

// The pad's menu pointer as ImGui sees it. The pad cursor keeps its place through the release of A (the stick idle, the pad
// pointer inactive) so the release lands on the control the press began on, not where the physical mouse rests.
struct PadPointerStep {
    bool movePos = false;
    float x = 0.f, y = 0.f;   // normalised, valid with movePos
    bool sendButton = false;
    bool buttonDown = false;
};
struct PadPointer {
    float x = 0.f, y = 0.f;
    bool owns = false;   // ImGui owns the press that started on this pad button
    bool held = false;   // the pad button was down last frame
    PadPointerStep step(bool active, float nx, float ny, bool down, bool wantCaptureMouse) {
        PadPointerStep s;
        if (active) {
            x = nx; y = ny;
            if (!down) owns = false;
            else if (!held) owns = wantCaptureMouse;
            held = down;
            s = {true, x, y, true, owns};
        } else if (owns || held) {
            s = {true, x, y, true, false};
            owns = false;
            held = false;
        }
        return s;
    }
};

// Leave partially visible windows alone; recover windows wholly off the work area.
inline float clampPosition(float position, float size, float origin, float extent) {
    if (extent <= 0.0f) return position;
    if (!std::isfinite(position)) return origin;
    if (position + size > origin && position < origin + extent) return position;
    return std::clamp(position, origin, origin + std::max(0.0f, extent - size));
}
}
