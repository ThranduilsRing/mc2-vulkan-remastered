#ifndef GOS_GAMEPAD_H
#define GOS_GAMEPAD_H

// SDL3 gamepad backend (OPT-14). Three layers, each testable on its own:
//   1. radialDeadzone / triggerValue: pure response-curve math.
//   2. init / handleEvent / poll / state: the SDL device lifecycle, one plain State per frame.
//   3. synthesize: the default bindings, State -> the keys / mouse buttons / pointer motion the game already reads.
// gos_input.cpp feeds the Synth into its own key and mouse state; nothing else consumes the pad.

#include <SDL3/SDL.h>
#include <cstdint>
#include "../../Gates/gamepad_bindings.h"

namespace gos::gamepad {

struct Tuning {
    float deadzone = 0.18f;        // radial, fraction of full deflection
    float curve = 1.6f;            // response exponent applied to the rescaled magnitude (1 = linear)
    float triggerDeadzone = 0.08f;
};

// Button bits in State::buttons.
constexpr uint32_t BTN_A = 1u << 0;
constexpr uint32_t BTN_B = 1u << 1;
constexpr uint32_t BTN_X = 1u << 2;
constexpr uint32_t BTN_Y = 1u << 3;
constexpr uint32_t BTN_LB = 1u << 4;
constexpr uint32_t BTN_RB = 1u << 5;
constexpr uint32_t BTN_START = 1u << 6;
constexpr uint32_t BTN_BACK = 1u << 7;
constexpr uint32_t BTN_DUP = 1u << 8;
constexpr uint32_t BTN_DDOWN = 1u << 9;
constexpr uint32_t BTN_DLEFT = 1u << 10;
constexpr uint32_t BTN_DRIGHT = 1u << 11;
constexpr uint32_t BTN_LSTICK = 1u << 12;
constexpr uint32_t BTN_RSTICK = 1u << 13;

// One frame of pad input after deadzone and curve. Sticks are -1..1 with +y = up; triggers are 0..1.
struct State {
    bool connected = false;
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
    uint32_t buttons = 0;
    SDL_JoystickID id = 0;
};

// Rescale so the deadzone edge maps to 0 and full deflection to 1, then apply the curve; direction is preserved.
void radialDeadzone(float x, float y, const Tuning& t, float* ox, float* oy);
float triggerValue(float raw01, const Tuning& t);

// Opens the gamepad subsystem. Safe to call repeatedly; false when SDL cannot provide it (the game then runs without a pad).
bool init();
void shutdown();
// Gamepad add, removal, button down and window focus loss.
void handleEvent(const SDL_Event& e);
// Once per frame: drops a pad that went away, reads the pad in use (the one that was last pressed: button, trigger or stick) into state().
void poll();
const State& state();
int openCount();

// Rumble (pilot mode). The simulation may run on a worker thread: requestRumble only stores the strongest pending value in an atomic; poll() (Main) hands it to SDL.
struct Rumble {
    float low = 0, high = 0;   // 0..1, low = heavy motor, high = light motor
    int ms = 0;
};
constexpr float rumbleStrength(const Rumble& r) { return r.low > r.high ? r.low : r.high; }
// Damage to a pulse. hitTaken: the heavy motor by damage, 100 to 350 ms; own shot: both motors, 80 to 250 ms. mode = PilotRumble option (0 Off, 1 Light = half strength, 2 Full).
Rumble rumbleForDamage(float damage, bool hitTaken, int mode);
// A request takes over from the pulse still running only when it is at least as strong or that one has ended.
constexpr bool rumbleTakesOver(float requestStrength, float runningStrength, int64_t nowMs, int64_t runningEndMs) {
    return nowMs >= runningEndMs || requestStrength >= runningStrength;
}
// Rumble runs only while both say yes: the pilot glue (a pilot view showing, no menu, not paused, mission not ended) and the input step (window focused, game owns the camera).
// Going from yes to no drops what is pending and stops the running pulse on the pad that received it, at once. Main thread.
void setRumbleAllowedByGame(bool on);
void setRumbleAllowedByInput(bool on);
void requestRumble(float low, float high, int ms);
void stopRumble();   // drops the pending request and stops the motors at the next poll
Rumble takePendingRumble();   // poll() and tests: the pending request, cleared (zero when none)

constexpr int kKeyCount = 512;   // SDL scancode space, same as input::KeyboardInfo::last_state_
struct Synth {
    bool any = false;                // pad produced any input this frame (false = leave the frame untouched)
    bool key[kKeyCount] = {};
    bool mouse[5] = {};              // left, middle, right, x1, x2 (input::MouseInfo order)
    float cursorDx = 0, cursorDy = 0;  // tactical cursor motion, window points, +y = down
    float aimDx = 0, aimDy = 0;      // pilot torso twist / aim motion, mouse-delta units
    float wheel = 0;                 // zoom, wheel ticks (may be fractional; caller accumulates)

    // Pilot input records fractions of a window. Use one reference resolution
    // so that a stick sweep has the same speed on every display.
    void addPilotAim(float& x, float& y) const {
        x += aimDx / 1920.0f;
        y += aimDy / 1080.0f;
    }
};

const Synth& frameInput();

// Is a binding source (Source in gamepad_bindings.h: a button, or a trigger past half travel) held in this frame.
bool sourceDown(const State& s, int source);
// The first held source, or -1: the options screen's "press a button" capture.
int firstSourceDown(const State& s);

// The digital actions follow `b` (default: the shipped bindings; the game passes g_bindings, the player's saved changes); the sticks are fixed.
// pilot = the game owns the camera (pilot views). uiScale scales cursor speed (the caller uses window height / 1080); dt in seconds.
// An overload, never `b = kDefaultBindings`: clang 20 in C++23 mode (the Linux build) then reads a `const int` taken from `b` inside the
// function out of the constexpr default, whatever the caller passed, so a rebound take-mech button was judged as the shipped one.
void synthesize(const State& s, bool pilot, float uiScale, float dt, Synth* out, const Bindings& b);
inline void synthesize(const State& s, bool pilot, float uiScale, float dt, Synth* out) {
    synthesize(s, pilot, uiScale, dt, out, kDefaultBindings);
}

} // namespace gos::gamepad

#endif
