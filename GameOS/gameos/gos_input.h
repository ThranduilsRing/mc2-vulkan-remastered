#pragma once

// SDL-backed mouse and keyboard state, refreshed once per frame by the update calls below.
#include <cstdint>

#include <SDL3/SDL.h>
#include "Gates/input_actions.h"
#include "Gates/input_layers.h"

namespace input
{
enum class KeyState : int
{
    KS_FREE = 0,
    KS_PRESSED = 1,
    KS_HELD = 2,
    KS_RELEASED = 3,
};
using enum KeyState;  // the KS_* names are used unqualified by callers

struct MouseInfo
{
    static constexpr int NUM_BUTTONS = 5;
    float x_ = 0;
    float y_ = 0;
    float rel_x_ = 0;
    float rel_y_ = 0;
    float wheel_vert_ = 0;
    float wheel_notches_ = 0;   // the same wheel in fractional notches (SDL wheel.y, > 0 = away from the user); the one source for UI lists
    float wheel_hor_ = 0;
    KeyState button_state_[NUM_BUTTONS]{};
};  // MouseInfo

struct KeyboardInfo
{
    std::uint32_t first_pressed_ = UINT32_MAX;
    std::uint8_t last_state_[512]{};
};  // KeyboardInfo

const MouseInfo* getMouseInfo();
const KeyboardInfo* getKeyboardInfo();

// Test-only: inject a synthetic raw SDL mouse point (window-points space).
void setMouseInfoRaw(float x, float y);

void handleMouseMotion(const SDL_Event* event);
void handleMouseButton(const SDL_Event* event);
void handleMouseWheel(const SDL_Event* event);
void beginUpdateMouseState();
void updateMouseState();

void handleKeyEvent(const SDL_Event* event);
void updateKeyboardState();

void resetKeypress();
void setInputFocus(bool focused);
// MC2_INPUT_SCRIPT (scripted player, see gos_input.cpp): true + normalised 0..1 position once the script has moved the pointer.
bool scriptMouseNorm(float* nx, float* ny, bool* buttons = nullptr);
// The pad's menu cursor (0..1) and left button, true while the pad drives a menu pointer; the ImGui layer hit-tests it.
bool padOwnsPointer();
bool padPointerNorm(float* nx, float* ny, bool* down);
// True while an MC2_INPUT_SCRIPT is driving the pointer.
bool scriptActive();
// Window fraction a scripted click must name to reach (cx, cy) on the authored canvas, both 0..1.
void canvasToWindowFraction(float cx, float cy, float* fx, float* fy);
// A front-end relaunch: record how many script lines ran, so the child resumes there instead of replaying the script.
bool inputFocused(); // false while the window is unfocused

// Set by the ImGui layer each frame after NewFrame(); gates game mouse input.
// The capture/focus/modal decisions these flags feed live in
// input_capture_policy.h (pure, SDL-free); this header only publishes them.
void setImguiWantsMouse(bool v);
void setImguiWantsKeyboard(bool v);

// HUD-IMGUI wheel guard (IN-MISSION-HUD-IMGUI-SCOPE-1 slice E, fixes slice D's
// deferred wheel-zoom conflict for ALL ImGui HUD panels): set per-frame from
// ImGui::IsWindowHovered(AnyWindow). Purely spatial — deliberately NOT
// WantCaptureMouse, which is tainted by mouse_any_down (true for the whole
// duration of any click, even over the 3D viewport) and would eat wheel-zoom
// during every drag. When true, SDL wheel events are not forwarded to the
// game (camera zoom); ImGui still receives them through its own backend.
// One frame of hover staleness is acceptable (hover is spatial/slow).
void setImguiHoversMouse(bool v);
bool imguiOwnsMouse(); // Shared camera guard: capture OR hover, for every panel.

// Legacy modal state remains published; it cannot override ImGui input ownership.
void setGameModalActive(bool v);

// The one answer to who owns pointer and keys this frame (diagnostic: no reader uses it yet).
const layers::Frame& frameLayers();
// A screen's layer for this frame; the keys of the next frame are read against it (Gates/input_actions.h).
void pushLayer(const layers::Layer& layer);
// True once per key release for the layer that owned the press.
bool took(actions::Action action, const void* id);

} // namespace input
