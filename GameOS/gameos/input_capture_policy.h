#ifndef MC2_INPUT_CAPTURE_POLICY_H
#define MC2_INPUT_CAPTURE_POLICY_H

#include <array>
#include <deque>

// I3: the pure capture/focus/modal decisions of the input layer.
//
// Everything here is a function of booleans and the previous key/button
// state -- no SDL, no Win32, no globals. The acquisition adapters
// (SDL_GetMouseState / GetAsyncKeyState / SDL_GetKeyboardState) stay in
// gos_input.cpp; this header only decides what the acquired state means.
// Keeping the decisions pure lets the event-sequence matrix in
// tests/unit/test_input_capture_policy.cpp lock them without a device.

namespace input {
namespace capture {

// The three per-frame flags the game and the ImGui layer publish.
struct PolicyState {
    bool imguiWantsMouse  = false;  // ImGui::GetIO().WantCaptureMouse
    bool imguiHoversMouse = false;  // ImGui::IsWindowHovered(AnyWindow)
    bool gameModalActive  = false;  // legacy pause menu owns its button clicks
};

// IMGUI-PAUSE-INPUT-FIX-1: legacy pause buttons win over open ImGui windows.
inline bool mouseButtonsReachGame(const PolicyState& s) {
    return !(s.imguiWantsMouse && !s.gameModalActive);
}

// Wheel follows ImGui hover or capture, including during legacy modals.
inline bool wheelReachesGame(const PolicyState& s) {
    return !s.imguiHoversMouse && !s.imguiWantsMouse;
}

inline bool consumePanelEscape(bool& active, bool down, bool& held) {
    if (active && down) { active = false; held = true; }
    const bool consumed = held;
    if (!down) held = false;
    return consumed;
}

// Press/release edge kernel. Values match input::KeyState in gos_input.h
// (KS_FREE/KS_PRESSED/KS_HELD/KS_RELEASED); gos_input.cpp static_asserts it.
enum class Edge : int {
    Free     = 0,
    Pressed  = 1,
    Held     = 2,
    Released = 3
};

inline Edge nextEdge(Edge prev, bool down) {
    if (down)
        return (prev == Edge::Free || prev == Edge::Released) ? Edge::Pressed : Edge::Held;
    return (prev == Edge::Held || prev == Edge::Pressed) ? Edge::Released : Edge::Free;
}

inline Edge combinedModifierEdge(Edge left, Edge right) {
    const auto down = [](Edge e) { return e == Edge::Pressed || e == Edge::Held; };
    const auto wasDown = [](Edge e) { return e == Edge::Released || e == Edge::Held; };
    return nextEdge(wasDown(left) || wasDown(right) ? Edge::Held : Edge::Free,
                    down(left) || down(right));
}

// A legacy state slot can publish one edge per frame. Defer the remaining
// events in order, even when the hardware poll already sees their final state.
template <std::size_t N>
struct PendingEdges {
    struct Event { std::size_t index; bool down; };
    std::deque<Event> events;
    struct Frame {
        std::array<int, N> state;
        int firstPress = -1;

        bool down(std::size_t index, bool polled, bool previous) const {
            return state[index] == 2 ? previous : state[index] == -1 ? polled : state[index] != 0;
        }
    };
    Frame take(bool onePress = false) {
        Frame frame;
        frame.state.fill(-1);
        while (!events.empty()) {
            const auto [index, down] = events.front();
            if (frame.state[index] != -1 || (onePress && down && frame.firstPress != -1)) break;
            frame.state[index] = static_cast<int>(down);
            if (down && frame.firstPress == -1) frame.firstPress = static_cast<int>(index);
            events.pop_front();
        }
        for (const auto& event : events)
            if (frame.state[event.index] == -1) frame.state[event.index] = 2;
        return frame;
    }
};

// Swallow the entire captured key gesture, including its release. Closing a
// panel while a key is held must not manufacture a game shortcut.
inline Edge keyboardEdge(Edge previous, bool down, bool captured, bool& blocked, bool dialogKey = false) {
    if (dialogKey) { blocked = false; return nextEdge(previous, down); }
    if (captured) blocked = down;
    if (blocked || captured) {
        blocked = down;
        return Edge::Free;
    }
    return nextEdge(previous, down);
}

// A gesture belongs to whoever received its press, even after leaving that
// surface. Focus regain quarantines the activation buttons until released.
struct PointerCapture {
    bool focused = true;
    bool quarantine = false;
    unsigned held = 0;
    unsigned pressed = 0;
    unsigned blocked = 0;
    unsigned stale = 0;   // new presses blocked only by the PREVIOUS frame's capture, which the current frame may overturn

    void claim() { blocked |= pressed; }
    // The current frame's capture says ImGui does not want the pointer: a press that began this frame was refused by last frame's value
    // (the pointer left a panel and pressed in the same frame), so it goes to the game. Returns the handed-over buttons: the caller
    // publishes them as Pressed for this frame, so a release at the next sample is a Released edge and the click is not lost.
    unsigned yield() {
        const unsigned handed = stale & blocked;
        blocked &= ~stale;
        stale = 0;
        return handed;
    }

    void setFocus(bool value) {
        if (focused != value) quarantine = true;
        focused = value;
    }
    unsigned sample(unsigned buttons, bool allowPress) {
        stale = focused && !quarantine && !allowPress ? buttons & ~held & ~blocked : 0;
        if (!focused || quarantine) blocked |= buttons;
        if (!allowPress) blocked |= buttons & ~held;
        blocked &= buttons;
        pressed = buttons & ~held;
        held = buttons;
        quarantine = !focused;
        return focused ? buttons & ~blocked : 0;
    }
    Edge edge(Edge previous, unsigned mask, unsigned accepted) const {
        if (!focused || (blocked & mask)) return Edge::Free;
        return nextEdge(previous, (accepted & mask) != 0);
    }
};

// Logistics widgets capture from the press location, not the moving pointer.
inline bool startsWidgetDrag(bool dragging, bool anchorInside) {
    return dragging && anchorInside;
}

// ImGui hit-tests last frame's clipped windows. Wait for one resized layout before a new press.
struct PadPress {
    bool pending = false, held = false;
    bool sample(bool down, bool resized) {
        if (resized && !held) {
            pending |= down;
            return false;
        }
        held = down || pending;
        pending = false;
        return held;
    }
};

// The menu pointer belongs to the pad from its first cursor move or press until the physical mouse moves: an idle stick must not hand the
// pointer back to a mouse that rests elsewhere.
struct PadPointerKeep {
    bool kept = false;
    void padActed() { kept = true; }
    void mouseMoved() { kept = false; }
    bool active(bool moved, bool pressed) const { return moved || pressed || kept; }
};

} // namespace capture
} // namespace input

#endif // MC2_INPUT_CAPTURE_POLICY_H
