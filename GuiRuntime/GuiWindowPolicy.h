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
    bool owns = false;   // ImGui sees the press that started on this pad button
    bool held = false;   // the pad button was down last frame
    // The press always reaches ImGui together with this frame's position: it decides at that position (hover, MouseDownOwned) whether it
    // takes the press, and WantCaptureMouse after NewFrame gates the game's copy of it. The previous frame's WantCaptureMouse is the pointer's
    // OLD place, so a cursor that moves onto a control and presses A in the same frame would be refused by it.
    // A made-up release must not override a mouse button that is really held: mouseHeld keeps the button down for ImGui.
    PadPointerStep step(bool active, float nx, float ny, bool down, bool mouseHeld = false) {
        PadPointerStep s;
        if (active) {
            x = nx; y = ny;
            owns = down;
            held = down;
            s = {true, x, y, true, owns || mouseHeld};   // a retained pad pointer (A up) still sees the mouse button that is held
        } else if (owns || held) {
            s = {true, x, y, !mouseHeld, false};
            owns = false;
            held = false;
        }
        return s;
    }
};

// ONE KEYBOARD OWNER: the Options claim hands the keys to the legacy ring, except while an ImGui control is active (text field, open
// drop-down, held widget): the keyboard belongs to it until it closes, then goes back to the ring.
inline bool stripsNavigation(bool optionsClaim, bool wantTextInput, bool imguiActive) {
    return optionsClaim && !wantTextInput && !imguiActive;
}

// Leave partially visible windows alone; recover windows wholly off the work area.
inline float clampPosition(float position, float size, float origin, float extent) {
    if (extent <= 0.0f) return position;
    if (!std::isfinite(position)) return origin;
    if (position + size > origin && position < origin + extent) return position;
    return std::clamp(position, origin, origin + std::max(0.0f, extent - size));
}
}
