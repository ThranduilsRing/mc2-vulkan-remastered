#ifndef GOS_JOYSTICK_H
#define GOS_JOYSTICK_H

// Joystick / HOTAS for pilot mode (EXPERIMENTAL, off by default; written without a real device to test with).
// SDL joysticks that are not game controllers (a game controller stays with gos_gamepad). No SDL types in this header:
//   1. the pure part (dead zone, reversal, lever -> throttle, binding text), unit-tested offline;
//   2. the runtime (init / handleEvent / poll / state), implemented in gos_joystick.cpp.
// pilot_drive.cpp reads state() once per render frame and adds it to the keyboard and mouse input.

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>

namespace gos::joystick {

constexpr float kStickDeadzone = 0.08f;    // a flight stick is finer than a pad
constexpr float kLeverStopZone = 0.04f;    // the stop end of the lever (0..1) reads as a full stop
constexpr float kLeverMoved = 0.01f;       // the lever must travel this much (0..1) before it sets the throttle

enum Axis : int { kTurn, kAim, kTwist, kThrottle, kAxisCount };
enum Button : int { kFire1, kFire2, kFire3, kJump, kLock, kView, kStop, kReverse, kCenter, kTake, kButtonCount };
inline constexpr const char* kAxisTokens[kAxisCount] = {"TURN", "AIM", "TWIST", "THROTTLE"};
inline constexpr const char* kAxisNames[kAxisCount] = {"Turn", "Aim up / down", "Torso twist", "Throttle"};
inline constexpr const char* kButtonTokens[kButtonCount] = {"FIRE1", "FIRE2", "FIRE3", "JUMP", "LOCK", "VIEW", "STOP", "REVERSE", "CENTER", "TAKE"};
inline constexpr const char* kButtonNames[kButtonCount] = {"Fire group 1", "Fire group 2", "Fire group 3", "Jump jets", "Target lock", "Change view", "Full stop", "Reverse (held)", "Centre torso", "Take / leave mech"};

// One binding: a device (its GUID text; empty = any device that has the number) and an axis or button number (-1 = none).
struct Bind {
    std::string guid;
    int index = -1;
    bool reversed = false;   // axes only
    bool operator==(const Bind&) const = default;
};
struct Bindings {
    std::array<Bind, kAxisCount> axis{Bind{"", 0}, Bind{"", 1}, Bind{"", 2}, Bind{"", 3}};
    std::array<Bind, kButtonCount> button{Bind{"", 0}, Bind{"", 1}, Bind{"", 2}, Bind{"", 3}, Bind{"", 4}, Bind{"", 5}};
    bool operator==(const Bindings&) const = default;
};

// Linear dead zone: the edge maps to 0, full travel to 1, sign kept.
inline float deadzone(float v, float dz = kStickDeadzone) {
    const float a = std::fabs(v);
    return a <= dz ? 0.0f : std::copysign(std::min((a - dz) / (1.0f - dz), 1.0f), v);
}
inline float reverse(float v, bool reversed) { return reversed ? -v : v; }
// Lever -1..1 -> 0 (back, stop) .. 1 (forward, full run); the stop end has a small dead zone.
inline float leverLevel(float raw, bool reversed) {
    const float t = std::clamp((reverse(raw, reversed) + 1.0f) * 0.5f, 0.0f, 1.0f);
    return t <= kLeverStopZone ? 0.0f : (t - kLeverStopZone) / (1.0f - kLeverStopZone);
}
// An axis counts as chosen in a capture when it left its resting value by more than a quarter of the full travel.
inline bool axisCaptured(float now, float rest) { return std::fabs(now - rest) > 0.5f; }
// The lever feeds the numpad cruise only after it has moved, so a lever left anywhere never walks the mech off. Returns the throttle
// 0..1 on a frame where the lever moved by more than kLeverMoved since the last time it did, else -1 (no change). rearm() = "just taken".
struct Lever {
    float ref = -1.0f;   // the level when last read as moved / when the mech was taken; <0 = not known yet
    unsigned device = 0;
    float stepFrom(unsigned id, float level) {
        if (device == id) return step(level);
        const bool replaced = device != 0;
        device = id;
        ref = level;
        return replaced ? 0.0f : -1.0f;
    }
    float step(float level) {
        if (ref < 0.0f) { ref = level; return -1.0f; }
        if (std::fabs(level - ref) <= kLeverMoved) return -1.0f;
        ref = level;
        return level;
    }
    void rearm() { ref = -1.0f; }
};

// "TURN=<guid>:<n>[:r];FIRE1=<guid>:<n>": only the bindings that differ from the defaults. Anything unreadable is skipped (the default stays).
inline Bindings parseBindings(std::string_view text) {
    Bindings b;
    while (!text.empty()) {
        const size_t end = text.find(';');
        std::string_view item = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const size_t eq = item.find('='), c1 = item.find(':');
        if (eq == std::string_view::npos || c1 == std::string_view::npos || c1 < eq) continue;
        const std::string_view name = item.substr(0, eq), guid = item.substr(eq + 1, c1 - eq - 1);
        std::string_view rest = item.substr(c1 + 1);
        Bind nb{std::string(guid), -1, false};
        if (rest.size() >= 2 && rest.substr(rest.size() - 2) == ":r") { nb.reversed = true; rest.remove_suffix(2); }
        int n = -1;
        const auto r = std::from_chars(rest.data(), rest.data() + rest.size(), n);
        if (r.ec != std::errc{} || r.ptr != rest.data() + rest.size() || n < -1 || n > 255 || guid.size() > 32) continue;
        nb.index = n;
        for (int i = 0; i < kAxisCount; ++i) if (name == kAxisTokens[i] && n >= 0) b.axis[static_cast<size_t>(i)] = nb;
        for (int i = 0; i < kButtonCount; ++i) if (name == kButtonTokens[i]) { nb.reversed = false; b.button[static_cast<size_t>(i)] = nb; }
    }
    return b;
}
inline std::string formatBindings(const Bindings& b) {
    const Bindings d;
    std::string out;
    auto add = [&](const char* token, const Bind& v, bool axis) {
        if (!out.empty()) out += ';';
        out += token; out += '='; out += v.guid; out += ':'; out += std::to_string(v.index);
        if (axis && v.reversed) out += ":r";
    };
    for (size_t i = 0; i < kAxisCount; ++i) if (!(b.axis[i] == d.axis[i])) add(kAxisTokens[i], b.axis[i], true);
    for (size_t i = 0; i < kButtonCount; ++i) if (!(b.button[i] == d.button[i])) add(kButtonTokens[i], b.button[i], false);
    return out;
}

// One frame of resolved input, in the units of pilot::Input: turn and twist +1 = left, aim +1 = up, lever = the throttle 0..1 on a frame it moved (else -1).
struct State {
    bool present = false;       // at least one joystick is open
    float turn = 0, aim = 0, twist = 0, lever = -1;
    unsigned buttons = 0;       // bit per Button
    float dt = 0;               // seconds since the last poll
};

inline Bindings g_bindings;       // CPrefs::applyPrefs publishes the saved text here
inline bool g_capturing = false;  // the options screen waits for an axis or button: the game gets nothing
inline std::string g_capturedAxis, g_capturedButton;   // "<guid>:<n>" of what moved / was pressed while capturing (empty = nothing yet)

// Row Off = nothing opened, nothing read. On = every non-gamepad joystick is opened.
void setEnabled(bool on);
bool enabled();
void handleEvent(const void* sdlEvent);   // SDL_EVENT_JOYSTICK_ADDED / REMOVED
void poll();                              // once per frame
void rearm();                             // the mech was taken: the lever sets nothing until it moves
void idle();                              // this frame is not read (focus lost, a script owns the input): nothing is held
const State& state();
int openCount();
void beginCapture();   // remembers where every axis stands; an axis counts when it moves more than half its travel from there
void endCapture();

}  // namespace gos::joystick

#endif
