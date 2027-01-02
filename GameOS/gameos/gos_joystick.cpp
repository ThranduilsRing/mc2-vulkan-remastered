#include "gos_joystick.h"
#include "Platform/Dialog.hpp"
#include "gos_smoke.h"

#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../../Gates/gate.h"
#include "../../Gates/gate_cold.h"
#include "../../Gates/own/MC2_JOYSTICK_VIRTUAL.h"

namespace gos::joystick {

namespace {
struct Dev {
    SDL_Joystick* j;
    std::string guid;
    std::vector<float> base;   // axis values when a capture began
    std::vector<bool> held;    // buttons down when a capture began (ignored until released)
};
std::vector<Dev> s_devs;
State s_state;
bool s_on = false;
Uint64 s_lastTicks = 0;
Lever s_lever;

float axisValue(SDL_Joystick* j, int a) { return std::clamp(static_cast<float>(SDL_GetJoystickAxis(j, a)) / 32767.0f, -1.0f, 1.0f); }

std::string guidText(SDL_Joystick* j) {
    char buf[40] = {};
    SDL_GUIDToString(SDL_GetJoystickGUID(j), buf, sizeof buf);
    return buf;
}

void openDev(SDL_JoystickID id) {
    if (SDL_IsGamepad(id)) return;   // a game controller stays with gos_gamepad
    for (const Dev& d : s_devs) if (SDL_GetJoystickID(d.j) == id) return;
    if (SDL_Joystick* j = SDL_OpenJoystick(id)) s_devs.push_back({j, guidText(j), {}, {}});
}

// The first open device the binding names (empty guid = any) that has the number.
SDL_Joystick* find(const Bind& b, bool axis) {
    if (b.index < 0) return nullptr;
    for (const Dev& d : s_devs) {
        if (!b.guid.empty() && b.guid != d.guid) continue;
        if (b.index < (axis ? SDL_GetNumJoystickAxes(d.j) : SDL_GetNumJoystickButtons(d.j))) return d.j;
    }
    return nullptr;
}

// MC2_JOYSTICK_VIRTUAL="frame:j|g:a<n>=<-1..1>|b<n>=<0|1>|x,...": a virtual stick (j) and a virtual game controller (g) driven by frame number. Test only.
struct Step { int frame; char dev; char what; int n; float v; };
std::vector<Step> s_steps;
SDL_Joystick* s_virt[2] = {};
SDL_JoystickID s_virtId[2] = {};
int s_virtFrame = -1;

void virtualStep() {
    if (s_virtFrame < 0) {
        const std::string spec = mc2::gate::str<"MC2_JOYSTICK_VIRTUAL">();
        if (spec.empty()) { s_virtFrame = -2; return; }
        s_virtFrame = 0;
        for (size_t at = 0; at < spec.size();) {
            const size_t end = std::min(spec.find(',', at), spec.size());
            Step st{};
            char kind = 0; float v = 0.0f;
            const std::string item = spec.substr(at, end - at);
            at = end + 1;
            if (std::sscanf(item.c_str(), "%d:%c:%c%d=%f", &st.frame, &st.dev, &kind, &st.n, &v) == 5) { st.what = kind; st.v = v; s_steps.push_back(st); }
            else if (std::sscanf(item.c_str(), "%d:%c:x", &st.frame, &st.dev) == 2) { st.what = 'x'; s_steps.push_back(st); }
        }
        for (int i = 0; i < 2; ++i) {   // 0 = a flight stick, 1 = a game controller
            SDL_VirtualJoystickDesc d;
            SDL_INIT_INTERFACE(&d);
            d.type = i == 0 ? SDL_JOYSTICK_TYPE_FLIGHT_STICK : SDL_JOYSTICK_TYPE_GAMEPAD;
            d.naxes = i == 0 ? 4 : 6; d.nbuttons = i == 0 ? 8 : 15; d.nhats = i == 0 ? 1 : 0;
            d.name = i == 0 ? "MC2 virtual flight stick" : "MC2 virtual gamepad";
            s_virtId[i] = SDL_AttachVirtualJoystick(&d);
            if (s_virtId[i]) s_virt[i] = SDL_OpenJoystick(s_virtId[i]);
        }
        setEnabled(true);
        std::printf("[JOYSTICK v1] event=virtual stick=%u pad=%u\n", s_virtId[0], s_virtId[1]);
    }
    if (s_virtFrame < 0) return;
    for (const Step& st : s_steps) {
        if (st.frame != s_virtFrame) continue;
        const int i = st.dev == 'g' ? 1 : 0;
        if (st.what == 'x') { if (s_virt[i]) { SDL_CloseJoystick(s_virt[i]); s_virt[i] = nullptr; SDL_DetachVirtualJoystick(s_virtId[i]); } }
        else if (s_virt[i] && st.what == 'a') SDL_SetJoystickVirtualAxis(s_virt[i], st.n, static_cast<Sint16>(st.v * 32767.0f));
        else if (s_virt[i] && st.what == 'b') SDL_SetJoystickVirtualButton(s_virt[i], st.n, st.v > 0.5f);
        std::printf("[JOYSTICK v1] event=virtual_step frame=%d dev=%c what=%c n=%d v=%.2f\n", st.frame, st.dev, st.what, st.n, st.v);
    }
    ++s_virtFrame;
}
}  // namespace

bool enabled() { return s_on; }

void setEnabled(bool on) {
    if (on && SmokeMode::state().headless) return;   // a windowless run has no device: the saved JoystickOn must not start the SDL subsystem
    if (on == s_on) return;
    s_on = on;
    if (on) {
        if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK)) { s_on = false; return; }
        mc2::platform::g_windowsOpened.fetch_add(1);   // Windows: SDL opens a message-only helper window here; the [HEADLESS v1] windows count must see it
        int n = 0;
        if (SDL_JoystickID* ids = SDL_GetJoysticks(&n)) { for (int i = 0; i < n; ++i) openDev(ids[i]); SDL_free(ids); }
    } else {
        for (const Dev& d : s_devs) SDL_CloseJoystick(d.j);
        s_devs.clear();
        s_state = State{};
        s_lever.rearm();
        SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
    }
}

void handleEvent(const void* sdlEvent) {
    const SDL_Event& e = *static_cast<const SDL_Event*>(sdlEvent);
    if (!s_on) return;
    if (e.type == SDL_EVENT_JOYSTICK_ADDED) openDev(e.jdevice.which);
    else if (e.type == SDL_EVENT_JOYSTICK_REMOVED)
        for (auto it = s_devs.begin(); it != s_devs.end(); ++it)
            if (SDL_GetJoystickID(it->j) == e.jdevice.which) { SDL_CloseJoystick(it->j); s_devs.erase(it); break; }
}

void beginCapture() {
    for (Dev& d : s_devs) {
        d.base.assign(static_cast<size_t>(std::max(SDL_GetNumJoystickAxes(d.j), 0)), 0.0f);
        d.held.assign(static_cast<size_t>(std::max(SDL_GetNumJoystickButtons(d.j), 0)), false);
        for (size_t a = 0; a < d.base.size(); ++a) d.base[a] = axisValue(d.j, static_cast<int>(a));
        for (size_t b = 0; b < d.held.size(); ++b) d.held[b] = SDL_GetJoystickButton(d.j, static_cast<int>(b));
    }
    g_capturedAxis.clear(); g_capturedButton.clear();
}
void endCapture() { g_capturing = false; }

void idle() { s_state = State{}; s_lever.rearm(); }   // focus lost or a script owns the input: nothing is held, the lever must move again

void poll() {
    virtualStep();   // the test gate switches the row on by itself
    if (!s_on) return;
    for (size_t i = 0; i < s_devs.size();)   // an unplugged device is dropped even when its event was filtered
        if (!SDL_JoystickConnected(s_devs[i].j)) { SDL_CloseJoystick(s_devs[i].j); s_devs.erase(s_devs.begin() + static_cast<long>(i)); }
        else ++i;
    SDL_UpdateJoysticks();
    const Uint64 now = SDL_GetTicks();
    const float dt = s_lastTicks ? std::min(0.1f, static_cast<float>(now - s_lastTicks) * 0.001f) : 0.0f;
    s_lastTicks = now;
    s_state = State{};
    s_state.present = !s_devs.empty();
    s_state.dt = dt;
    if (g_capturing) {
        for (Dev& d : s_devs) {
            const auto axes = static_cast<size_t>(std::max(SDL_GetNumJoystickAxes(d.j), 0));
            const auto buttons = static_cast<size_t>(std::max(SDL_GetNumJoystickButtons(d.j), 0));
            while (d.base.size() < axes) d.base.push_back(axisValue(d.j, static_cast<int>(d.base.size())));   // a device opened mid-capture starts from its resting values
            while (d.held.size() < buttons) d.held.push_back(SDL_GetJoystickButton(d.j, static_cast<int>(d.held.size())));
            for (size_t a = 0; a < d.base.size() && g_capturedAxis.empty(); ++a)
                if (axisCaptured(axisValue(d.j, static_cast<int>(a)), d.base[a])) g_capturedAxis = d.guid + ":" + std::to_string(a);
            for (size_t b = 0; b < d.held.size(); ++b) {
                const bool down = SDL_GetJoystickButton(d.j, static_cast<int>(b));
                if (!down) d.held[b] = false;
                else if (!d.held[b] && g_capturedButton.empty()) g_capturedButton = d.guid + ":" + std::to_string(b);
            }
        }
        s_lever.rearm();
        return;
    }
    const Bindings& b = g_bindings;
    auto ax = [&](Axis a, bool dz) {
        const Bind& bind = b.axis[static_cast<size_t>(a)];
        SDL_Joystick* j = find(bind, true);
        if (!j) return 0.0f;
        const float v = reverse(axisValue(j, bind.index), bind.reversed);
        return dz ? deadzone(v) : v;
    };
    s_state.turn = -ax(kTurn, true);      // stick right = right; the pilot's +1 is left
    s_state.aim = -ax(kAim, true);        // SDL +y is down; the pilot's +1 is up
    s_state.twist = -ax(kTwist, true);
    if (SDL_Joystick* j = find(b.axis[kThrottle], true)) {
        s_state.lever = s_lever.stepFrom(SDL_GetJoystickID(j), leverLevel(axisValue(j, b.axis[kThrottle].index), b.axis[kThrottle].reversed));
    }
    else {   // unplugged: it must be moved again after it comes back, and a mech walking on the lever stops
        if (s_lever.device) { s_state.lever = 0.0f; s_state.present = true; }
        s_lever = Lever{};
    }
    for (const Dev& d : s_devs)   // the hat twists the torso in steps, like Q / E
        if (SDL_GetNumJoystickHats(d.j) > 0) {
            const Uint8 h = SDL_GetJoystickHat(d.j, 0);
            if (h & SDL_HAT_LEFT) s_state.twist = 1.0f;
            else if (h & SDL_HAT_RIGHT) s_state.twist = -1.0f;
        }
    for (int i = 0; i < kButtonCount; ++i) {
        SDL_Joystick* j = find(b.button[static_cast<size_t>(i)], false);
        if (j && SDL_GetJoystickButton(j, b.button[static_cast<size_t>(i)].index)) s_state.buttons |= 1u << i;
    }
}

void rearm() { s_lever.rearm(); }
const State& state() { return s_state; }
int openCount() { return static_cast<int>(s_devs.size()); }

}  // namespace gos::joystick
