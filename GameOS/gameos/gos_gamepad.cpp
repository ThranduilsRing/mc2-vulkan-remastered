#include "gos_gamepad.h"
#include "Platform/Dialog.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <vector>

namespace gos::gamepad {

namespace {
struct Pad {
    SDL_Gamepad* g;
    uint32_t blocked = 0;
    uint32_t taps[SDL_GAMEPAD_BUTTON_COUNT] = {};   // button-down events not yet shown, so a tap shorter than a frame still counts, each one
    bool blockLT = false, blockRT = false;
    uint32_t held = ~0u;   // what was held at the last poll; at first everything, so what is already down never counts as pressed
};
std::vector<Pad> s_pads;   // the one in use first
State s_state;
bool s_inited = false;
const Tuning kTuning;

float axis(SDL_Gamepad* g, SDL_GamepadAxis a) {
    const float v = static_cast<float>(SDL_GetGamepadAxis(g, a)) / 32767.0f;
    return std::clamp(v, -1.0f, 1.0f);
}

void openPad(SDL_JoystickID id) {
    for (const Pad& p : s_pads)
        if (SDL_GetGamepadID(p.g) == id) return;
    if (SDL_Gamepad* g = SDL_OpenGamepad(id)) s_pads.push_back({g});
}

// True when something on this pad went down since the last poll. A stuck button is held, not pressed.
bool pressed(Pad& p) {
    static_assert(SDL_GAMEPAD_BUTTON_COUNT + SDL_GAMEPAD_AXIS_COUNT <= 32);
    uint32_t tapped = 0, again = 0;
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
        if (!p.taps[b]) continue;
        if (p.held & (1u << b)) again |= 1u << b;   // pressed again after a sample that saw it down: this poll shows the release, a later one the press
        else { --p.taps[b]; tapped |= 1u << b; }
    }
    uint32_t now = tapped;
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
        if (SDL_GetGamepadButton(p.g, static_cast<SDL_GamepadButton>(b))) now |= 1u << b;
    auto stick = [&](SDL_GamepadAxis x, SDL_GamepadAxis y) {
        const float dx = axis(p.g, x), dy = axis(p.g, y);
        if (dx * dx + dy * dy > kTuning.deadzone * kTuning.deadzone)
            now |= 1u << (SDL_GAMEPAD_BUTTON_COUNT + x);
    };
    stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY);
    stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY);
    for (auto a : {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER})
        if (triggerValue(axis(p.g, a), kTuning) > 0.5f)
            now |= 1u << (SDL_GAMEPAD_BUTTON_COUNT + a);
    now &= ~again;
    const bool any = tapped != 0 || (now & ~p.held) != 0;
    p.held = now;
    return any;
}

void closePad(SDL_JoystickID id) {
    for (auto it = s_pads.begin(); it != s_pads.end(); ++it)
        if (SDL_GetGamepadID(it->g) == id) { SDL_CloseGamepad(it->g); s_pads.erase(it); return; }
}
}

void radialDeadzone(float x, float y, const Tuning& t, float* ox, float* oy) {
    const float mag = std::sqrt(x * x + y * y);
    if (mag <= t.deadzone || mag <= 0.0f) { *ox = 0; *oy = 0; return; }
    const float span = std::max(1.0f - t.deadzone, 1e-6f);
    float m = std::min((mag - t.deadzone) / span, 1.0f);
    m = std::pow(m, t.curve);
    *ox = x / mag * m;
    *oy = y / mag * m;
}

float triggerValue(float raw, const Tuning& t) {
    if (raw <= t.triggerDeadzone) return 0.0f;
    return std::min((raw - t.triggerDeadzone) / (1.0f - t.triggerDeadzone), 1.0f);
}

bool init() {
    if (s_inited) return true;
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return false;
    s_inited = true;
    mc2::platform::g_windowsOpened.fetch_add(1);   // Windows: SDL opens a message-only helper window here; the [HEADLESS v1] windows count must see it
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; ++i) openPad(ids[i]);
        SDL_free(ids);
    }
    return true;
}

namespace {
// Pending rumble request packed as low | high << 16 | ms << 32 (16 bits each); 0 = none. Written by the simulation thread, taken by poll().
std::atomic<uint64_t> s_rumblePending{0};
std::atomic<bool> s_rumbleStop{false};
int64_t s_rumbleEnd = 0;       // Main thread only: end of the pulse started by the last request
float s_rumbleRunning = 0.0f;
SDL_JoystickID s_rumblePadId = 0;   // the pad that received the running pulse (0 = none)
int s_rumbleTraced = 0;
std::atomic<bool> s_allowPilot{false};   // set by the pilot glue: a pilot view is showing, no menu, not paused, mission not ended
std::atomic<bool> s_allowInput{false};   // set by the input step: the window has focus and the game owns the camera

uint64_t packRumble(const Rumble& r) {
    auto q = [](float v) { return static_cast<uint64_t>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
    return q(r.low) | (q(r.high) << 16) | (static_cast<uint64_t>(std::clamp(r.ms, 0, 65535)) << 32);
}
Rumble unpackRumble(uint64_t v) {
    return {static_cast<float>(v & 0xFFFF) / 65535.0f, static_cast<float>((v >> 16) & 0xFFFF) / 65535.0f, static_cast<int>((v >> 32) & 0xFFFF)};
}

bool allowed() { return s_allowPilot.load() && s_allowInput.load(); }

// Main thread: ends the pulse on the pad that actually received it (it may no longer be the pad in use) and forgets it.
void stopRunning() {
    if (s_rumblePadId != 0)
        for (Pad& p : s_pads)
            if (SDL_GetGamepadID(p.g) == s_rumblePadId) { SDL_RumbleGamepad(p.g, 0, 0, 0); break; }
    s_rumblePadId = 0;
    s_rumbleEnd = 0;
    s_rumbleRunning = 0.0f;
}
void forgetRumble() { s_rumblePadId = 0; s_rumbleEnd = 0; s_rumbleRunning = 0.0f; }   // the pad is gone: nothing to stop

// Main thread, once per frame: hands the strongest pending request to the pad in use.
void applyRumble(SDL_Gamepad* g) {
    const int64_t now = static_cast<int64_t>(SDL_GetTicks());
    if (s_rumbleStop.exchange(false) || !allowed()) stopRunning();
    if (!allowed()) { s_rumblePending.store(0); return; }
    if (s_rumblePadId != 0 && g && s_rumblePadId != SDL_GetGamepadID(g)) stopRunning();   // the player moved to another pad: the old one is not left vibrating, request or not
    const Rumble r = takePendingRumble();
    if (r.ms <= 0 || !g) return;
    const SDL_JoystickID id = SDL_GetGamepadID(g);
    if (!rumbleTakesOver(rumbleStrength(r), s_rumbleRunning, now, s_rumbleEnd)) return;
    const bool ok = SDL_RumbleGamepad(g, static_cast<Uint16>(r.low * 65535.0f + 0.5f), static_cast<Uint16>(r.high * 65535.0f + 0.5f), static_cast<Uint32>(r.ms));
    if (s_rumbleTraced < 4 || (!ok && s_rumbleTraced == 4)) {   // a pad without motors says no; logged a few times, never every hit
        std::fprintf(stderr, "[PILOT_RUMBLE] SDL_RumbleGamepad low=%.2f high=%.2f ms=%d -> %s\n", r.low, r.high, r.ms, ok ? "ok" : "no motors");
        ++s_rumbleTraced;
    }
    if (ok) { s_rumbleEnd = now + r.ms; s_rumbleRunning = rumbleStrength(r); s_rumblePadId = id; }
}
}

void setRumbleAllowedByGame(bool on) {
    const bool was = allowed();
    s_allowPilot.store(on);
    if (was && !allowed()) { stopRumble(); stopRunning(); }
}
void setRumbleAllowedByInput(bool on) {
    const bool was = allowed();
    s_allowInput.store(on);
    if (was && !allowed()) { stopRumble(); stopRunning(); }
}

Rumble rumbleForDamage(float damage, bool hitTaken, int mode) {
    if (mode <= 0 || !(damage > 0.0f)) return {};
    const float scale = mode == 1 ? 0.5f : 1.0f;
    if (hitTaken) {
        const float t = std::min(damage / 30.0f, 1.0f);
        return {(0.25f + 0.75f * t) * scale, 0.3f * t * scale, 100 + static_cast<int>(250.0f * t)};
    }
    const float t = std::min(damage / 20.0f, 1.0f);
    return {(0.05f + 0.8f * t) * scale, (0.1f + 0.9f * t) * scale, 80 + static_cast<int>(170.0f * t)};
}

void requestRumble(float low, float high, int ms) {
    const Rumble r{low, high, ms};
    if (ms <= 0 || !allowed()) return;
    const uint64_t mine = packRumble(r);
    uint64_t cur = s_rumblePending.load();
    while (cur == 0 || rumbleStrength(unpackRumble(mine)) > rumbleStrength(unpackRumble(cur))
           || (rumbleStrength(unpackRumble(mine)) == rumbleStrength(unpackRumble(cur)) && (mine >> 32) > (cur >> 32))) {
        if (s_rumblePending.compare_exchange_weak(cur, mine)) return;
    }
}

void stopRumble() {
    s_rumblePending.store(0);
    s_rumbleStop.store(true);
}

Rumble takePendingRumble() { return unpackRumble(s_rumblePending.exchange(0)); }

void shutdown() {
    stopRunning();
    s_rumbleStop.store(false);
    for (const Pad& p : s_pads) SDL_CloseGamepad(p.g);
    s_pads.clear();
    forgetRumble();
    s_rumblePending.store(0);
    s_state = State{};
    if (s_inited) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    s_inited = false;
}

void handleEvent(const SDL_Event& e) {
    if (!s_inited) return;
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) openPad(e.gdevice.which);
    else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) { if (s_rumblePadId == e.gdevice.which) forgetRumble(); closePad(e.gdevice.which); }
    else if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        for (Pad& p : s_pads) std::fill(std::begin(p.taps), std::end(p.taps), uint32_t{0});
    } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button < SDL_GAMEPAD_BUTTON_COUNT) {
        for (Pad& p : s_pads)
            if (SDL_GetGamepadID(p.g) == e.gbutton.which)
                ++p.taps[e.gbutton.button];
    }
}

void poll() {
    if (!s_inited && !init()) return;
    for (size_t i = 0; i < s_pads.size();) {   // a removal can arrive while input events are filtered (unfocused)
        if (!SDL_GamepadConnected(s_pads[i].g)) { if (s_rumblePadId == SDL_GetGamepadID(s_pads[i].g)) forgetRumble(); SDL_CloseGamepad(s_pads[i].g); s_pads.erase(s_pads.begin() + i); }
        else ++i;
    }
    SDL_UpdateGamepads();
    s_state = State{};
    if (s_pads.empty()) { s_rumblePending.store(0); s_rumbleStop.store(false); forgetRumble(); return; }
    size_t used = s_pads.size();   // a wheel adapter or virtual pad may have been found before the pad in the player's hands
    for (size_t i = 0; i < s_pads.size(); ++i)   // every pad, each keeps its own held state
        if (pressed(s_pads[i])) used = std::min(used, i);
    if (used < s_pads.size()) std::swap(s_pads.front(), s_pads[used]);
    // Remember binding sources held while inactive, including the pad we just left.
    for (size_t i = 1; i < s_pads.size(); ++i) {
        Pad& p = s_pads[i];
        p.blocked = p.held;
        p.blockLT = triggerValue(axis(p.g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), kTuning) > 0.5f;
        p.blockRT = triggerValue(axis(p.g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), kTuning) > 0.5f;
    }
    Pad& pad = s_pads.front();
    pad.blocked &= pad.held;
    SDL_Gamepad* g = s_pads.front().g;
    s_state.id = SDL_GetGamepadID(g);
    s_state.connected = true;
    // SDL stick Y is +down; the state is +up.
    radialDeadzone(axis(g, SDL_GAMEPAD_AXIS_LEFTX), -axis(g, SDL_GAMEPAD_AXIS_LEFTY), kTuning, &s_state.lx, &s_state.ly);
    radialDeadzone(axis(g, SDL_GAMEPAD_AXIS_RIGHTX), -axis(g, SDL_GAMEPAD_AXIS_RIGHTY), kTuning, &s_state.rx, &s_state.ry);
    s_state.lt = triggerValue(std::max(axis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), 0.0f), kTuning);
    s_state.rt = triggerValue(std::max(axis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), 0.0f), kTuning);
    pad.blockLT = pad.blockLT && sourceDown(s_state, kSrcLT);
    pad.blockRT = pad.blockRT && sourceDown(s_state, kSrcRT);
    if (pad.blockLT) s_state.lt = 0;
    if (pad.blockRT) s_state.rt = 0;
    struct { SDL_GamepadButton sb; uint32_t b; } map[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, BTN_A}, {SDL_GAMEPAD_BUTTON_EAST, BTN_B}, {SDL_GAMEPAD_BUTTON_WEST, BTN_X},
        {SDL_GAMEPAD_BUTTON_NORTH, BTN_Y}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, BTN_LB},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, BTN_RB}, {SDL_GAMEPAD_BUTTON_START, BTN_START},
        {SDL_GAMEPAD_BUTTON_BACK, BTN_BACK}, {SDL_GAMEPAD_BUTTON_DPAD_UP, BTN_DUP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, BTN_DDOWN}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, BTN_DLEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, BTN_DRIGHT}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, BTN_LSTICK},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, BTN_RSTICK},
    };
    for (const auto& m : map)
        if ((pad.held & ~pad.blocked) & (1u << m.sb)) s_state.buttons |= m.b;
    applyRumble(g);
}

const State& state() { return s_state; }

const char* sourceLabel(int source) {
    if (source < 0 || source >= kSourceCount) return "Unbound";
    if (source <= kSrcY && !s_pads.empty()) {
        constexpr SDL_GamepadButton face[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH};
        switch (SDL_GetGamepadButtonLabel(s_pads.front().g, face[source])) {
            case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
            case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
            case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
            case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
            case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
            case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
            case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
            case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
            default: break;
        }
    }
    return kSourceNames[source];
}
int openCount() { return static_cast<int>(s_pads.size()); }

bool sourceDown(const State& s, int source) {
    if (source == kSrcLT) return s.lt > 0.5f;
    if (source == kSrcRT) return s.rt > 0.5f;
    return source >= 0 && source < kSrcLT && (s.buttons & (1u << source)) != 0;
}
int firstSourceDown(const State& s) {
    for (int i = 0; i < kSourceCount; ++i) if (sourceDown(s, i)) return i;
    return -1;
}

void synthesize(const State& s, bool pilot, float uiScale, float dt, Synth* out, const Bindings& b) {
    *out = Synth{};
    if (!s.connected) return;
    constexpr float kStickKey = 0.35f;        // processed stick magnitude that counts as a held direction key
    constexpr float kCursorSpeed = 900.0f;    // window points per second at full deflection, UI scale 1
    constexpr float kAimSpeed = 1400.0f;      // mouse-delta units per second at full deflection
    constexpr float kZoomRate = 8.0f;         // wheel ticks per second at full trigger
    auto key = [&](SDL_Scancode k, bool v) { if (v) { out->key[k] = true; out->any = true; } };
    auto down = [&](Action a) { return sourceDown(s, b.src[a]); };
    auto mouse = [&](int i, bool v) { if (v) { out->mouse[i] = true; out->any = true; } };
    // Presses the keyboard binding of a command row: the player's current key and modifiers, else the shipped keys (unit tests, tools).
    auto pressCommand = [&](int cmd, bool v) {
        if (!v || cmd < 0) return;
        Hotkey h;
        if (g_commandHotkey) h = g_commandHotkey(cmd);
        else switch (cmd) {   // no game hook (unit tests/tools): the shipped keys
            case kCmdSelectVisible: h.scancode = SDL_SCANCODE_E; break;
            case kCmdPause: h.scancode = SDL_SCANCODE_ESCAPE; break;
            case kCmdShortRange: h.scancode = SDL_SCANCODE_S; break;
            case kCmdMediumRange: h.scancode = SDL_SCANCODE_M; break;
            case kCmdLongRange: h.scancode = SDL_SCANCODE_L; break;
            case kCmdStop: h.scancode = SDL_SCANCODE_BACKSPACE; break;
            case kCmdJump: h.scancode = SDL_SCANCODE_J; break;
            case kCmdScrollUp: h.scancode = SDL_SCANCODE_UP; break;
            case kCmdScrollDown: h.scancode = SDL_SCANCODE_DOWN; break;
            case kCmdScrollLeft: h.scancode = SDL_SCANCODE_LEFT; break;
            case kCmdScrollRight: h.scancode = SDL_SCANCODE_RIGHT; break;
            case kCmdRotateLeft: h.scancode = SDL_SCANCODE_LEFT; h.shift = true; break;   // the game binds rotate to Shift + Left/Right
            case kCmdRotateRight: h.scancode = SDL_SCANCODE_RIGHT; h.shift = true; break;
            default: break;
        }
        if (h.scancode < 0 || h.scancode >= kKeyCount) return;
        if (h.shift) key(SDL_SCANCODE_LSHIFT, true);
        if (h.ctrl) key(SDL_SCANCODE_LCTRL, true);
        if (h.alt) key(SDL_SCANCODE_LALT, true);
        key(static_cast<SDL_Scancode>(h.scancode), true);
    };
    // Camera pan and rotate follow the player's keys only while the tactical map is live; in menus and over a confirmation question they stay the shipped
    // arrow keys (a rebound camera key such as Enter must never answer YES to a question).
    auto cameraKey = [&](int cmd, bool v) {
        if (!v) return;
        if (g_tacticalLive && !g_tacticalLive()) {
            const bool rotate = cmd == kCmdRotateLeft || cmd == kCmdRotateRight;
            const bool left = cmd == kCmdScrollLeft || cmd == kCmdRotateLeft;
            key(cmd == kCmdScrollUp ? SDL_SCANCODE_UP : cmd == kCmdScrollDown ? SDL_SCANCODE_DOWN : left ? SDL_SCANCODE_LEFT : SDL_SCANCODE_RIGHT, true);
            key(SDL_SCANCODE_LSHIFT, rotate);
            return;
        }
        pressCommand(cmd, true);
    };
    auto commandKey = [&](Action a, bool v) {
        if (!v || (g_tacticalLive && !g_tacticalLive())) return;
        pressCommand(commandForAction(a), true);
    };

    if (pilot) {
        key(SDL_SCANCODE_W, s.ly > kStickKey);
        key(SDL_SCANCODE_S, s.ly < -kStickKey);
        key(SDL_SCANCODE_A, s.lx < -kStickKey);
        key(SDL_SCANCODE_D, s.lx > kStickKey);
        out->aimDx = s.rx * kAimSpeed * dt;
        out->aimDy = -s.ry * kAimSpeed * dt;
        mouse(0, down(kFire1));
        mouse(2, down(kFire2));
        mouse(1, down(kFire3));
        key(SDL_SCANCODE_F7, down(kChangeView));
        key(SDL_SCANCODE_SPACE, down(kJump));
        key(SDL_SCANCODE_T, down(kTargetLock));
    } else {
        cameraKey(kCmdScrollUp, s.ly > kStickKey);
        cameraKey(kCmdScrollDown, s.ly < -kStickKey);
        cameraKey(kCmdScrollLeft, s.lx < -kStickKey);
        cameraKey(kCmdScrollRight, s.lx > kStickKey);
        out->cursorDx = s.rx * kCursorSpeed * uiScale * dt;
        out->cursorDy = -s.ry * kCursorSpeed * uiScale * dt;
        mouse(0, down(kSelect));
        mouse(2, down(kCommand));
        // Rotate: the player's current rotate keys (Shift + Left/Right as shipped).
        cameraKey(kCmdRotateLeft, down(kRotateLeft));
        cameraKey(kCmdRotateRight, down(kRotateRight));
        out->wheel = (s.rt - s.lt) * kZoomRate * dt;
        if (out->wheel != 0.0f) out->any = true;
        commandKey(kTactSelectAll, down(kTactSelectAll));
        commandKey(kTactPause, down(kTactPause));
        commandKey(kTactRangeShort, down(kTactRangeShort));
        commandKey(kTactRangeMedium, down(kTactRangeMedium));
        commandKey(kTactRangeLong, down(kTactRangeLong));
        commandKey(kTactStop, down(kTactStop));
        commandKey(kTactJump, down(kTactJump));
    }
    const int take = b.src[kTakeMech];
    const bool takeTactical = takeMechTacticalEligible(b, take);
    key(SDL_SCANCODE_F8, down(kTakeMech) && (pilot || takeTactical));
    key(SDL_SCANCODE_ESCAPE, down(kMenu));
    if (out->cursorDx != 0.0f || out->cursorDy != 0.0f || out->aimDx != 0.0f || out->aimDy != 0.0f) out->any = true;
}

} // namespace gos::gamepad
