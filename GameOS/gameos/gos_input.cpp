#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>

#include "Platform/Input.hpp"
#include "Platform/Dialog.hpp"
#include "gos_smoke.h"
#include "gos_input.h"
#include "input_capture_policy.h"
#include <deque>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include "mc2fmt.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "gos_screenshot.h"
#include "gameos.hpp"
#ifdef MC2_IMGUI
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#endif
#include "tune_mode_state.h"
#include "gos_gamepad.h"
#include "gos_joystick.h"
#include "gos_visual_capture.h"


// I3: the pure edge kernel in input_capture_policy.h stores its result in the
// same byte slots as input::KeyState; the two enums must stay value-identical.
static_assert(static_cast<int>(input::capture::Edge::Free)     == std::to_underlying(input::KS_FREE),     "capture::Edge must mirror input::KeyState");
static_assert(static_cast<int>(input::capture::Edge::Pressed)  == std::to_underlying(input::KS_PRESSED),  "capture::Edge must mirror input::KeyState");
static_assert(static_cast<int>(input::capture::Edge::Held)     == std::to_underlying(input::KS_HELD),     "capture::Edge must mirror input::KeyState");
static_assert(static_cast<int>(input::capture::Edge::Released) == std::to_underlying(input::KS_RELEASED), "capture::Edge must mirror input::KeyState");

static input::MouseInfo g_mouse_info;
static input::KeyboardInfo g_keyboard_info;
static input::capture::PointerCapture g_pointer_capture;

// File scope on purpose: a block-scope extern inside the anonymous namespace below names an
// internal-linkage symbol, which Clang/lld leave undefined (the Linux box link failed on it).
extern SDL_Window* g_sdl_window;

bool gos_RendererResizePending();   // gameosmain_internal.h

namespace input
{
static bool s_imguiWantsMouse = false;
static bool s_imguiWantsKeyboard = false;
static bool s_gameModalActive = false;
static bool s_blockedKeys[512] = {};
static capture::PendingEdges<512> s_keyEdges;
static capture::PendingEdges<MouseInfo::NUM_BUTTONS> s_mouseEdges;
static actions::Resolver s_actions;

static_assert(actions::kKeyReturn == KEY_RETURN && actions::kKeyEscape == KEY_ESCAPE && actions::kKeyTab == KEY_TAB);
static_assert(actions::kKeyUp == KEY_UP && actions::kKeyDown == KEY_DOWN && actions::kKeyLeft == KEY_LEFT && actions::kKeyRight == KEY_RIGHT);
static_assert(actions::kStatusPressed == std::to_underlying(KS_PRESSED) && actions::kStatusReleased == std::to_underlying(KS_RELEASED));

// Legacy edit-box dialogs confirm/cancel on release even while ImGui owns text.
static bool isDialogKey(int scancode) {
    return scancode == SDL_SCANCODE_RETURN || scancode == SDL_SCANCODE_KP_ENTER || scancode == SDL_SCANCODE_ESCAPE;
}

static void applyInputFocus(bool focused) {
    g_pointer_capture.setFocus(focused);
    s_keyEdges.events.clear();
    s_mouseEdges.events.clear();
    if (!focused) {
        memset(g_keyboard_info.last_state_, 0, sizeof(g_keyboard_info.last_state_));
        resetKeypress();
        s_actions.focusLost();
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// MC2_INPUT_SCRIPT=<file>: a scripted player for the player-path harness (scripts/run_player_path.py).
// It feeds the SAME state the engine reads: the mouse position/button state behind gos_GetMouseInfo / gos_GetKeyStatus
// (GUI hit-testing and button handlers run for real) and the keyboard state behind gos_GetKey. It never touches the OS:
// no SendInput, no cursor, no focus, so it works with the window unfocused, minimised or parked off-screen.
// The file is tailed every frame, so the harness can append commands as it sees log markers. One command per line:
//   wait N | move X Y | down [l|r] | up [l|r] | click X Y [l|r] | wheel Y | focus lost|gained | keydown KEY | keyup KEY | key KEY | text WORD | shot PATH.tga | mark TEXT
// X Y are full-window fractions expressed on an 800x600 grid; KEY is an SDL
// key name (Return, Escape, Space, F1, A). Every executed command logs `[INPUT_SCRIPT v1] frame=N cmd=...`.
// Inert (one cached string test per frame) when the variable is unset.
// ---------------------------------------------------------------------------------------------------------------------
namespace {
void runSDLAcceptance();
struct ScriptPlayer {
    std::string path;
    bool inited = false, active = false;
    long readOff = 0;
    std::string partial;
    std::deque<std::string> q;
    std::deque<std::string> textEvents;
    int waitFrames = 0;
    long frame = 0;
    bool mouseSet = false;
    float nx = 0.f, ny = 0.f;
    bool btn[2] = {false, false};      // left, right
    bool keys[512] = {};
    char lineBuf[256];

    void init() {
        inited = true;
        path = mc2::gate::str<"MC2_INPUT_SCRIPT">();
        active = !path.empty();
        if (active) {
            applyInputFocus(true); // a parked window may have lost focus before script initialization
            mc2::fmt::print_out("[INPUT_SCRIPT v1] frame=0 script={}\n", mc2::fmt::safe(path.c_str()));
        }
    }
    void pull() {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return;
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        if (size > readOff) {
            fseek(f, readOff, SEEK_SET);
            std::string chunk(static_cast<size_t>(size - readOff), '\0');
            const size_t got = fread(chunk.data(), 1, chunk.size(), f);
            chunk.resize(got);
            readOff += static_cast<long>(got);
            partial += chunk;
            size_t nl;
            while ((nl = partial.find('\n')) != std::string::npos) {
                std::string line = partial.substr(0, nl);
                partial.erase(0, nl + 1);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.empty() || line[0] == '#') continue;
                q.push_back(line);
            }
        }
        fclose(f);
    }
    static bool key_of(std::string_view name, int* sc) {
        const std::string z(name);
        const int v = static_cast<int>(SDL_GetScancodeFromName(z.c_str()));
        if (v <= 0 || v >= 512) return false;
        *sc = v;
        return true;
    }
    void exec(std::string_view lineView) {
        const std::string line(lineView);
        char verb[32] = {}, a[96] = {}, b[96] = {}, c[32] = {};
        const int n = sscanf(line.c_str(), "%31s %95s %95s %31s", verb, a, b, c);
        const std::string v = verb;
        auto push_front = [&](std::initializer_list<std::string> l) { q.insert(q.begin(), l.begin(), l.end()); };
        auto btn_idx = [](char c0) { return (c0 == 'r' || c0 == 'R') ? 1 : 0; };
        mc2::fmt::print_out("[INPUT_SCRIPT v1] frame={:d} cmd={}\n", mc2::fmt::as_i32(static_cast<int>(frame)), mc2::fmt::safe(line.c_str()));
        if (v == "wait" && n >= 2) waitFrames = atoi(a);
        else if (v == "move" && n >= 3) { nx = static_cast<float>(atof(a)) / 800.f; ny = static_cast<float>(atof(b)) / 600.f; mouseSet = true; }
        else if (v == "down") btn[n >= 2 ? btn_idx(a[0]) : 0] = true;
        else if (v == "up") btn[n >= 2 ? btn_idx(a[0]) : 0] = false;
        else if (v == "focus" && n >= 2) {
            // Also queue the SDL window event, so the off-screen proof runs the same focus handler an alt-tab runs (process_events).
            const bool gained = std::string_view(a) == "gained";
            applyInputFocus(gained);
            SDL_Event event = {};
            event.type = gained ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
            event.window.windowID = g_sdl_window ? SDL_GetWindowID(g_sdl_window) : 0;
            SDL_PushEvent(&event);
        }
        else if (v == "wheel" && n >= 2) {
            SDL_Event event = {};
            event.type = SDL_EVENT_MOUSE_WHEEL;
            event.wheel.y = atoi(a);
            event.wheel.integer_y = atoi(a);
            handleMouseWheel(&event);
        }
        else if (v == "click" && n >= 3) {
            const std::string bn = n >= 4 ? c : "l";
            push_front({std::string("move ") + a + " " + b, "wait 4", "down " + bn, "wait 4", "up " + bn, "wait 4"});
        }
        else if (v == "keydown" && n >= 2) { int sc; if (key_of(std::string_view(line).substr(line.find(' ') + 1), &sc)) keys[sc] = true; }
        else if (v == "keyup" && n >= 2) { int sc; if (key_of(std::string_view(line).substr(line.find(' ') + 1), &sc)) keys[sc] = false; }
        else if (v == "key" && n >= 2) {
            const std::string name = line.substr(line.find(' ') + 1);
            push_front({"keydown " + name, "wait 4", "keyup " + name, "wait 4"});
        }
        else if (v == "sdlkey" && n >= 2) {   // a real SDL key press and release (the game's own key handlers see it, unlike keydown/keyup)
            int sc;
            if (key_of(std::string_view(line).substr(line.find(' ') + 1), &sc)) {
                for (const bool down : {true, false}) {
                    SDL_Event event = {};
                    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                    event.key.windowID = g_sdl_window ? SDL_GetWindowID(g_sdl_window) : 0;
                    event.key.scancode = static_cast<SDL_Scancode>(sc);
                    event.key.down = down;
                    SDL_PushEvent(&event);
                }
            }
        }
        else if (v == "text" && n >= 2) {   // typed text: a real SDL_EVENT_TEXT_INPUT event, the way a keyboard reaches an ImGui InputText
            SDL_Event event = {};
            event.type = SDL_EVENT_TEXT_INPUT;
            event.text.windowID = g_sdl_window ? SDL_GetWindowID(g_sdl_window) : 0;   // ImGui drops events for an unknown window
            textEvents.emplace_back(a);
            event.text.text = textEvents.back().c_str();
            SDL_PushEvent(&event);
        }
        else if (v == "shot" && n >= 2) {   // a TGA of the next presented frame (the Vulkan readback the capture harness trusts)
            const std::string p = line.substr(line.find(' ') + 1);
            gos::screenshot::request(p.c_str());
        }
        else if (v == "uicmd" && n >= 2) {   // append one line to the UI command channel file (MC2_UI_COMMAND_FILE) at this script frame: the channel verbs run in script time
            const std::string chan = mc2::gate::str<"MC2_UI_COMMAND_FILE">();
            if (!chan.empty()) {
                if (FILE* o = fopen(chan.c_str(), "ab")) {   // path-audit: loose-only (env-supplied fixture channel, not game data)
                    const std::string text = line.substr(line.find(' ') + 1) + '\n';
                    fwrite(text.data(), 1, text.size(), o);
                    fclose(o);
                }
            }
        }
        else if (v == "sdlcheck") runSDLAcceptance();
        else if (v != "mark")
            mc2::fmt::print_out("[INPUT_SCRIPT v1] frame={:d} unknown command\n", mc2::fmt::as_i32(static_cast<int>(frame)));
    }
    void tick() {
        if (!inited) init();
        if (!active) return;
        textEvents.clear(); // process_events consumed the previous frame before this tick
        ++frame;
        if (waitFrames > 0) { --waitFrames; return; }
        if (q.empty()) pull();
        while (waitFrames == 0 && !q.empty()) {
            const std::string line = q.front();
            q.pop_front();
            exec(line);
        }
    }
};
ScriptPlayer g_script;
} // namespace

bool scriptMouseNorm(float* nx, float* ny, bool* buttons) {
    if (!g_script.active || !g_script.mouseSet) return false;
    *nx = g_script.nx;
    *ny = g_script.ny;
    if (buttons) { buttons[0] = g_script.btn[0]; buttons[1] = g_script.btn[1]; }
    return true;
}

bool scriptActive() { return g_script.active; }

bool inputFocused() { return g_pointer_capture.focused; }

const MouseInfo* getMouseInfo() {
    return &g_mouse_info;
}

// MC2_VK_PICK_PROBE test hook: inject a synthetic raw SDL mouse point (window-
// points space, i.e. the space event->motion.x lives in). Lets the pick probe
// drive the exact production normalize path (gos_GetMouseInfo) deterministically.
void setMouseInfoRaw(float x, float y) {
    g_mouse_info.x_ = x;
    g_mouse_info.y_ = y;
}

const KeyboardInfo* getKeyboardInfo() {
    return &g_keyboard_info;
}

void resetKeypress() {
    g_keyboard_info.first_pressed_ = UINT32_MAX;
}

void setInputFocus(bool focused) {
    // Off-screen scripts supply their own focus events, independent of the desktop.
    if (!g_script.active) applyInputFocus(focused);
}

static std::optional<int> sdl2idx(int button) {
    // Slot order is the GameOS button-bit order: left, middle, right, X1, X2.
    static constexpr int kSlotButtons[] = {SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT, SDL_BUTTON_X1, SDL_BUTTON_X2};
    const auto found = std::find(std::begin(kSlotButtons), std::end(kSlotButtons), button);
    if (found == std::end(kSlotButtons))
        return std::nullopt;
    return static_cast<int>(found - std::begin(kSlotButtons));
}

static capture::PadPointerKeep s_padKeep;   // the pad's menu pointer holds until the physical mouse moves
static capture::PadPress press;

void handleMouseMotion(const SDL_Event* event) {
    assert(event);
    const auto& motion = event->motion;
    s_padKeep.mouseMoved();
    press.pending = false;
    g_mouse_info.x_ = motion.x;
    g_mouse_info.y_ = motion.y;
    // Every motion event of the frame counts; beginUpdateMouseState starts the next frame at zero.
    g_mouse_info.rel_x_ += motion.xrel;
    g_mouse_info.rel_y_ += motion.yrel;
}

void handleMouseButton(const SDL_Event* event) {
    if (g_script.active || !g_pointer_capture.focused) return;
    if (const auto idx = sdl2idx(event->button.button))
        s_mouseEdges.events.push_back({static_cast<std::size_t>(*idx), event->button.down});
}

static bool s_imguiHoversMouse = false;
void setImguiHoversMouse(bool v) { s_imguiHoversMouse = v; }
bool imguiOwnsMouse() {
    return !capture::wheelReachesGame({s_imguiWantsMouse, s_imguiHoversMouse, s_gameModalActive});
}

// (hoisted above handleMouseWheel for the wheel guard; see comment at the
// original site below for the IMGUI-PAUSE-INPUT-FIX-1 rationale)
void setGameModalActive(bool v) { s_gameModalActive = v; }

void handleMouseWheel(const SDL_Event* event) {
    assert(event);

    // Captured or hovered ImGui windows own the wheel, including over pause.
    if (!g_pointer_capture.focused || !capture::wheelReachesGame({ s_imguiWantsMouse, s_imguiHoversMouse, s_gameModalActive }))
        return;

    MouseInfo* mi = &g_mouse_info;
    mi->wheel_vert_ += static_cast<float>(event->wheel.integer_y);
    mi->wheel_notches_ += event->wheel.y;
    mi->wheel_hor_ += static_cast<float>(event->wheel.integer_x);
}

static int frameWidth, frameHeight;
void beginUpdateMouseState() {
    s_actions.beginFrame();
    frameWidth = Environment.drawableWidth;
    frameHeight = Environment.drawableHeight;
    g_mouse_info.rel_x_ = 0;
    g_mouse_info.rel_y_ = 0;
    g_mouse_info.wheel_vert_ = 0;
    g_mouse_info.wheel_notches_ = 0;
    g_mouse_info.wheel_hor_ = 0;
}
void setImguiWantsMouse(bool v) {
    s_imguiWantsMouse = v;
    if (!v) {   // a press refused by last frame's capture, now over the game: it is the game's, pressed for this frame
        const unsigned handed = g_pointer_capture.yield();
        for (int i = 0; i < MouseInfo::NUM_BUTTONS; ++i)
            if (handed & SDL_BUTTON_MASK(i + 1)) g_mouse_info.button_state_[i] = KS_PRESSED;
    }
    if (v && !s_gameModalActive) {
        g_pointer_capture.claim();
        // NewFrame claims after sampling, before game logic consumes the edges.
        for (int i = 0; i < MouseInfo::NUM_BUTTONS; ++i)
            if (g_pointer_capture.blocked & SDL_BUTTON_MASK(i + 1)) g_mouse_info.button_state_[i] = KS_FREE;
    }
}
void setImguiWantsKeyboard(bool v) {
    s_imguiWantsKeyboard = v;
    if (v) {
        for (int i = 0; i < 512; ++i) {
            if (isDialogKey(i)) continue;
            s_blockedKeys[i] = s_blockedKeys[i] || g_keyboard_info.last_state_[i] == 1 || g_keyboard_info.last_state_[i] == 2;
            g_keyboard_info.last_state_[i] = 0;
        }
        resetKeypress();
    }
}

// OPT-14: the pad, translated once per frame into the keys / buttons / pointer motion the game already reads.
// Pilot mode = the game owns the camera (pilot_drive sets gameOwnsCamera for the pilot views).
static gos::gamepad::Synth s_padSynth;
static Uint64 s_padLastTicks = 0;
static float s_padWheelAcc = 0.0f;

static void stepGamepad(MouseInfo* mi) {
    s_padSynth = gos::gamepad::Synth{};
    if (SmokeMode::state().headless) return;   // a windowless run has no pad: the poll would start the SDL gamepad subsystem and its helper window
    if (g_script.active || !g_pointer_capture.focused) { press = {}; gos::joystick::idle(); gos::gamepad::setRumbleAllowedByInput(false); return; }   // focus lost: the motors stop now
    gos::gamepad::setRumbleAllowedByInput(gos::visual_capture::gameOwnsCamera);   // the tactical map and the menus own no rumble
    gos::gamepad::poll();
    gos::joystick::poll();
    gos::gamepad::g_heldSource = gos::gamepad::firstSourceDown(gos::gamepad::state());
    if (gos::gamepad::g_capturing) { press = {}; return; }
    const Uint64 now = SDL_GetTicks();
    const float dt = s_padLastTicks ? std::min(0.1f, static_cast<float>(now - s_padLastTicks) * 0.001f) : 0.0f;
    s_padLastTicks = now;
    int winW = 0, winH = 0;
    if (g_sdl_window) SDL_GetWindowSize(g_sdl_window, &winW, &winH);
    const float uiScale = winH > 0 ? static_cast<float>(winH) / 1080.0f : 1.0f;
    auto pad = gos::gamepad::state();
    const bool pilot = gos::visual_capture::gameOwnsCamera;
    // A held pilot button must be released before it can act on the map or menu.
    static gos::gamepad::State pilotHeld;
    if (pilot) pilotHeld = pad;
    else if (pad.id != pilotHeld.id) pilotHeld = {};
    else {
        pilotHeld.buttons &= pad.buttons;
        pad.buttons &= ~pilotHeld.buttons;
        if (pad.lt <= 0.5f) pilotHeld.lt = 0;
        if (pad.rt <= 0.5f) pilotHeld.rt = 0;
        if (pilotHeld.lt > 0.5f) pad.lt = 0;
        if (pilotHeld.rt > 0.5f) pad.rt = 0;
    }
    gos::gamepad::synthesize(pad, pilot, uiScale, dt, &s_padSynth, gos::gamepad::g_bindings);
    if (pilot || !pad.connected) press = {};
    else {
        s_padSynth.mouse[0] = press.sample(s_padSynth.mouse[0],
            frameWidth != Environment.drawableWidth || frameHeight != Environment.drawableHeight || ::gos_RendererResizePending());
        s_padSynth.any |= s_padSynth.mouse[0];
        if (s_padSynth.cursorDx != 0.f || s_padSynth.cursorDy != 0.f || s_padSynth.mouse[0]) s_padKeep.padActed();
    }
    if (!s_padSynth.any) return;
    mi->rel_x_ += s_padSynth.aimDx;
    mi->rel_y_ += s_padSynth.aimDy;
    if ((s_padSynth.cursorDx != 0.0f || s_padSynth.cursorDy != 0.0f) && winW > 0 && winH > 0) {
        mi->x_ = std::clamp(mi->x_ + s_padSynth.cursorDx, 0.0f, static_cast<float>(winW - 1));
        mi->y_ = std::clamp(mi->y_ + s_padSynth.cursorDy, 0.0f, static_cast<float>(winH - 1));
    }
    if (s_padSynth.wheel != 0.0f && capture::wheelReachesGame({ s_imguiWantsMouse, s_imguiHoversMouse, s_gameModalActive })) {
        s_padWheelAcc += s_padSynth.wheel;
        const float ticks = std::trunc(s_padWheelAcc);
        s_padWheelAcc -= ticks;
        mi->wheel_vert_ += ticks;
        mi->wheel_notches_ += ticks;
    }
}

bool padOwnsPointer() {
    return !g_script.active && !gos::visual_capture::gameOwnsCamera && s_padKeep.kept;
}

// The pad's menu pointer for the ImGui layer: true while the pad drives a menu cursor (never in pilot view).
bool padPointerNorm(float* nx, float* ny, bool* down) {
    if (!padOwnsPointer() || !g_sdl_window) return false;
    int winW = 0, winH = 0;
    SDL_GetWindowSize(g_sdl_window, &winW, &winH);
    if (winW <= 0 || winH <= 0) return false;
    *nx = g_mouse_info.x_ / static_cast<float>(winW);
    *ny = g_mouse_info.y_ / static_cast<float>(winH);
    *down = s_padSynth.mouse[0];
    return true;
}

void updateMouseState() {
    MouseInfo* mi = &g_mouse_info;
    g_script.tick();   // MC2_INPUT_SCRIPT: once per frame, before this frame's state is read
    const auto oldPad = gos::gamepad::state().id;
    Uint32 padButtons = 0;
    for (int i = 0; i < MouseInfo::NUM_BUTTONS; ++i)
        if (s_padSynth.mouse[i]) padButtons |= SDL_BUTTON_MASK(i + 1);
    stepGamepad(mi);

    Uint32 button_state = mc2::platform::InputMouseButtons();

    // Route each gesture at its press; keep that ownership through release.
    if (g_script.active) {   // Desktop input must not leak into off-screen proofs.
        button_state = 0;
        if (g_script.btn[0]) button_state |= SDL_BUTTON_MASK(SDL_BUTTON_LEFT);
        if (g_script.btn[1]) button_state |= SDL_BUTTON_MASK(SDL_BUTTON_RIGHT);
    }

    const auto edges = s_mouseEdges.take();
    for (int i = 0; i < MouseInfo::NUM_BUTTONS; ++i) {
        const auto mask = SDL_BUTTON_MASK(i + 1);
        if (edges.down(i, (button_state & mask) != 0, (g_pointer_capture.held & mask) != 0))
            button_state |= mask;
        else
            button_state &= ~mask;
    }
    for (int i = 0; i < MouseInfo::NUM_BUTTONS; ++i)
        if (s_padSynth.mouse[i]) button_state |= SDL_BUTTON_MASK(i + 1);
    if (oldPad && oldPad != gos::gamepad::state().id) {
        // Cancel only gestures that lost their last source with the old pad.
        const Uint32 lost = padButtons & ~button_state;
        for (int i = 0; i < MouseInfo::NUM_BUTTONS; ++i)
            if (lost & SDL_BUTTON_MASK(i + 1)) mi->button_state_[i] = KS_FREE;
#ifdef MC2_IMGUI
        if ((lost & SDL_BUTTON_LMASK) && GImGui && GImGui->ActiveIdSource == ImGuiInputSource_Mouse &&
            GImGui->ActiveIdMouseButton == 0)
            ImGui::ClearActiveID();
#endif
    }
    button_state = g_pointer_capture.sample(button_state,
        capture::mouseButtonsReachGame({ s_imguiWantsMouse, s_imguiHoversMouse, s_gameModalActive }));

    for (int slot = 0; slot < MouseInfo::NUM_BUTTONS; ++slot) {
        const auto prev = static_cast<capture::Edge>(mi->button_state_[slot]);
        const auto next = g_pointer_capture.edge(prev, SDL_BUTTON_MASK(slot + 1), button_state);
        mi->button_state_[slot] = static_cast<KeyState>(next);
    }
}
void handleKeyEvent(const SDL_Event* event) {
    const int scancode = static_cast<int>(event->key.scancode);
    if (!g_script.active && !event->key.repeat && scancode > 0 && scancode < 512)
        s_keyEdges.events.push_back({static_cast<std::size_t>(scancode), event->key.down});
}
void pushLayer(const layers::Layer& layer) { s_actions.push(layer); }
bool took(actions::Action action, const void* id) { return s_actions.take(action, id); }

static layers::Frame s_layers;
const layers::Frame& frameLayers() { return s_layers; }

// Diagnostic only: the old flags and the one answer side by side, one line per second per kind.
static void fillFrameLayers() {
    using layers::Kind;
    constexpr float kBig = 1e9f;
    static const char tag[5] = {};
    auto layer = [](const char* id, Kind k, bool pointer, bool modal, bool keys) {
        return layers::Layer{id, k, -kBig, -kBig, kBig, kBig, pointer, modal, keys};
    };
    s_layers = {};
    const bool pilot = gos::visual_capture::gameOwnsCamera;
    s_layers.push(layer(tag, pilot ? Kind::Pilot : Kind::Battle, true, false, true));
    if (s_imguiWantsMouse || s_imguiHoversMouse) s_layers.push(layer(tag + 1, Kind::Window, s_imguiWantsMouse, s_imguiWantsMouse, false));
    if (s_gameModalActive) s_layers.push(layer(tag + 2, Kind::Dialog, true, true, true));
    if (s_imguiWantsKeyboard) s_layers.push(layer(tag + 3, Kind::TextField, false, false, true));

    static unsigned long long frame = 0;
    ++frame;
    const auto kindAtLeastDialog = [](const layers::Layer* l) { return l && l->kind >= Kind::Dialog; };
    const capture::PolicyState ps{s_imguiWantsMouse, s_imguiHoversMouse, s_gameModalActive};
    const layers::Layer* key = s_layers.keyOwner();
    const bool keyOld = s_imguiWantsKeyboard, keyNew = key && key->kind == Kind::TextField;
    const bool flags[3][2] = {
        {capture::mouseButtonsReachGame(ps), kindAtLeastDialog(s_layers.buttonOwner(0, 0))},
        {capture::wheelReachesGame(ps), kindAtLeastDialog(s_layers.wheelOwner(0, 0))},
        {keyOld, keyNew}};
    static const char* const what[3] = {"buttons", "wheel", "keys"};
    static std::chrono::steady_clock::time_point last[3];
    const auto now = std::chrono::steady_clock::now();
    for (int i = 0; i < 3; ++i) {
        if (flags[i][0] == flags[i][1] || now - last[i] < std::chrono::seconds(1)) continue;
        last[i] = now;
        mc2::fmt::print_out("[INPUT_OWNER v1] what={} frame={} old={} new={}\n", what[i], frame, flags[i][0] ? 1 : 0, flags[i][1] ? 1 : 0);
    }
}

void updateKeyboardState() {
    KeyboardInfo* ki = &g_keyboard_info;
    if (!g_pointer_capture.focused) {
        std::memset(ki->last_state_, 0, sizeof(ki->last_state_));
        resetKeypress();
        return;
    }

    int keyCount = 0;
    const bool* state = SDL_GetKeyboardState(&keyCount);
    assert(keyCount <= static_cast<int>(sizeof(ki->last_state_)));

    ki->first_pressed_ = static_cast<std::uint32_t>(-1);
    const auto edges = s_keyEdges.take(true);

    for (int i = 0; i < keyCount; ++i) {

        const capture::Edge prev = static_cast<capture::Edge>(ki->last_state_[i]);
        bool polled = state[i] || s_padSynth.key[i];
#ifdef PLATFORM_WINDOWS
        // The MFC parent owns the keyboard for a foreign SDL child.
        if (i >= SDL_SCANCODE_LCTRL && i <= SDL_SCANCODE_RGUI &&
            g_sdl_window && (SDL_GetWindowFlags(g_sdl_window) & SDL_WINDOW_EXTERNAL))
            polled = mc2::platform::InputKeyDown(i);
#endif
        const bool down = g_script.active ? g_script.keys[i] :
            edges.down(i, polled, prev == capture::Edge::Pressed ||
                prev == capture::Edge::Held || s_blockedKeys[i]);
        static bool tuneEscapeHeld = false;
        bool consumeEscape = false;
        if (i == SDL_SCANCODE_ESCAPE) {
            bool active = tune_mode::active();
            consumeEscape = capture::consumePanelEscape(active, down, tuneEscapeHeld);
            tune_mode::setActive(active);
        }
        const capture::Edge next = capture::keyboardEdge(prev, down, s_imguiWantsKeyboard || consumeEscape, s_blockedKeys[i], isDialogKey(i) && !consumeEscape);
        ki->last_state_[i] = static_cast<uint8_t>(next);
        const bool firstCandidate = ki->first_pressed_ == static_cast<std::uint32_t>(-1) || i == edges.firstPress;
        if (next == capture::Edge::Pressed && firstCandidate)
            ki->first_pressed_ = static_cast<std::uint32_t>(i);
    }
    s_actions.poll([](int key) { return static_cast<int>(gos_GetKeyStatus(static_cast<gosEnum_KeyIndex>(key))); },
                   gos_GetKeyStatus(KEY_LSHIFT) != KEY_FREE);
    fillFrameLayers();
}
namespace {
// Runs only when requested by the existing off-screen input script. Exercise
// production polling and GOS queries, then restore the player's complete state.
void runSDLAcceptance() {
    const auto keyboard = g_keyboard_info;
    const auto mouse = g_mouse_info;
    const auto pointer = g_pointer_capture;
    const auto script = g_script;
    const bool wantsMouse = s_imguiWantsMouse, wantsKeyboard = s_imguiWantsKeyboard;
    const bool hoversMouse = s_imguiHoversMouse, modal = s_gameModalActive;
    bool blocked[512];
    memcpy(blocked, s_blockedKeys, sizeof(blocked));
    memset(s_blockedKeys, 0, sizeof(s_blockedKeys));
    memset(g_script.keys, 0, sizeof(g_script.keys));
    s_imguiWantsMouse = s_imguiWantsKeyboard = s_imguiHoversMouse = s_gameModalActive = false;
    g_keyboard_info = KeyboardInfo{};
    g_mouse_info = MouseInfo{};
    g_pointer_capture = capture::PointerCapture{};
    applyInputFocus(true);
    // Nested mouse polling must not execute the next player command.
    g_script.waitFrames = 1000;
    auto check = [](std::string_view name, bool ok) {
        g_script.exec(std::format("mark SDL_ACCEPT {} {}", name, ok ? "PASS" : "FAIL"));
    };
#ifdef MC2_IMGUI
    if (ImGui::GetCurrentContext() && ImGui::GetIO().BackendPlatformUserData) {
        const int queued = GImGui->InputEventsQueue.Size;
        SDL_Event text = {};
        text.type = SDL_EVENT_TEXT_INPUT;
        text.text.windowID = SDL_GetWindowID(g_sdl_window);
        text.text.text = "z";
        const bool handled = ImGui_ImplSDL3_ProcessEvent(&text);
        check("text-input", handled && GImGui->InputEventsQueue.Size == queued + 1 &&
            GImGui->InputEventsQueue.back().Type == ImGuiInputEventType_Text &&
            GImGui->InputEventsQueue.back().Text.Char == 'z');
        GImGui->InputEventsQueue.resize(queued);
    }
#endif
    auto key = [](SDL_Scancode sc, bool down) { g_script.keys[sc] = down; updateKeyboardState(); };
    key(SDL_SCANCODE_A, true);
    const std::uint32_t a = gos_GetKey();
    check("key-edge-repeat", a == ((KEY_A << 8) | 'a') && gos_GetKey() == a && g_keyboard_info.last_state_[SDL_SCANCODE_A] == 1);
    gos_KeyboardFlush();
    check("flush-held", gos_GetKey() == 0 && g_keyboard_info.last_state_[SDL_SCANCODE_A] == 1);
    updateKeyboardState();
    check("key-held", gos_GetKey() == 0 && g_keyboard_info.last_state_[SDL_SCANCODE_A] == 2);
    key(SDL_SCANCODE_A, false);
    check("key-release", g_keyboard_info.last_state_[SDL_SCANCODE_A] == 3);
    updateKeyboardState();
    check("key-free", g_keyboard_info.last_state_[SDL_SCANCODE_A] == 0);
    g_script.keys[SDL_SCANCODE_B] = true;
    key(SDL_SCANCODE_A, true);
    check("key-tie", gos_GetKey() == a);
    key(SDL_SCANCODE_A, false);
    key(SDL_SCANCODE_B, false);
    key(SDL_SCANCODE_LSHIFT, true);
    key(SDL_SCANCODE_A, true);
    check("key-shift", gos_GetKey() == ((KEY_A << 8) | 'A'));
    key(SDL_SCANCODE_A, false);
    key(SDL_SCANCODE_LSHIFT, false);
    key(SDL_SCANCODE_RETURN, true);
    check("key-return", gos_GetKey() == ((KEY_RETURN << 8) | '\r'));
    key(SDL_SCANCODE_RETURN, false);
    key(SDL_SCANCODE_ESCAPE, true);
    check("key-escape", gos_GetKey() == ((KEY_ESCAPE << 8) | 27));
    key(SDL_SCANCODE_ESCAPE, false);
    key(SDL_SCANCODE_A, true);
    applyInputFocus(false);
    updateKeyboardState();
    check("focus-loss", gos_GetKey() == 0 && g_keyboard_info.last_state_[SDL_SCANCODE_A] == 0);
    applyInputFocus(true);
    updateKeyboardState();
    check("focus-regain", gos_GetKey() == a);
    key(SDL_SCANCODE_A, false);
    SDL_Event event = {};
    beginUpdateMouseState();
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = 120; event.motion.y = 75; event.motion.xrel = 7; event.motion.yrel = -3;
    handleMouseMotion(&event);
    check("mouse-absolute-relative", g_mouse_info.x_ == 120 && g_mouse_info.y_ == 75 && g_mouse_info.rel_x_ == 7 && g_mouse_info.rel_y_ == -3);
    beginUpdateMouseState();
    event.motion.x = 130; event.motion.xrel = 4; event.motion.yrel = 0;
    handleMouseMotion(&event);
    event.motion.x = 135; event.motion.xrel = 5;
    handleMouseMotion(&event);
    event.motion.x = 138; event.motion.xrel = 3;
    handleMouseMotion(&event);
    check("mouse-motion-accumulates", g_mouse_info.rel_x_ == 12 && g_mouse_info.x_ == 138);
    beginUpdateMouseState();
    check("mouse-motion-next-frame-zero", g_mouse_info.rel_x_ == 0 && g_mouse_info.x_ == 138);
    event = {};
    event.type = SDL_EVENT_MOUSE_WHEEL; event.wheel.y = -2; event.wheel.integer_y = -2;
    handleMouseWheel(&event);
    check("mouse-wheel", g_mouse_info.wheel_vert_ == -2);
    event.wheel.y = -0.5f; event.wheel.integer_y = 0;
    handleMouseWheel(&event);
    event.wheel.integer_y = -1;
    handleMouseWheel(&event);
    check("mouse-wheel-accumulation", g_mouse_info.wheel_vert_ == -3);
    check("mouse-wheel-notches", g_mouse_info.wheel_notches_ == -3.0f);
    beginUpdateMouseState();
    check("mouse-frame-reset", g_mouse_info.wheel_vert_ == 0 && g_mouse_info.wheel_notches_ == 0 && g_mouse_info.rel_x_ == 0);
    g_script.btn[0] = true; g_script.btn[1] = false;
    updateMouseState();
    check("mouse-focus-quarantine", g_mouse_info.button_state_[0] == KS_FREE);
    g_script.btn[0] = false;
    updateMouseState();
    g_script.btn[0] = true;
    updateMouseState();
    check("mouse-down", g_mouse_info.button_state_[0] == KS_PRESSED);
    updateMouseState();
    check("mouse-held", g_mouse_info.button_state_[0] == KS_HELD);
    setImguiWantsMouse(true);
    updateMouseState();
    check("mouse-drag-ownership", g_mouse_info.button_state_[0] == KS_HELD);
    g_script.btn[0] = false;
    updateMouseState();
    g_script.btn[0] = true;
    updateMouseState();
    check("mouse-capture", g_mouse_info.button_state_[0] == KS_FREE);
    setImguiWantsMouse(false);
    updateMouseState();
    check("mouse-capture-held", g_mouse_info.button_state_[0] == KS_FREE);
    g_script.btn[0] = false;
    updateMouseState();
    g_script.btn[0] = true;
    updateMouseState();
    check("mouse-capture-rearm", g_mouse_info.button_state_[0] == KS_PRESSED);
    g_script.btn[0] = false;
    updateMouseState();
    check("mouse-up", g_mouse_info.button_state_[0] == KS_RELEASED);
    bool fiveButtons = true;
    for (int button = 1; button <= 5; ++button) {
        event = {};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.button = static_cast<Uint8>(button);
        handleMouseButton(&event);
        // Characterize the existing inverted event transient separately from
        // polling, which is the actual game button path above.
        fiveButtons &= g_mouse_info.button_state_[button - 1] == KS_RELEASED;
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        handleMouseButton(&event);
        fiveButtons &= g_mouse_info.button_state_[button - 1] == KS_PRESSED;
    }
    check("mouse-five-buttons", fiveButtons);
    int width = 0, height = 0;
    SDL_GetWindowSize(g_sdl_window, &width, &height);
    g_script.mouseSet = false;
    g_mouse_info.x_ = width * .5f; g_mouse_info.y_ = height * .5f;
    const auto drawableWidth = Environment.drawableWidth, drawableHeight = Environment.drawableHeight;
    Environment.drawableWidth = width * 2; Environment.drawableHeight = height * 2;
    float nx = 0, ny = 0;
    gos_GetMouseInfo(&nx, &ny, nullptr, nullptr, nullptr, nullptr);
    check("dpi-scaling", width > 0 && height > 0 && nx > .499f && nx < .501f && ny > .499f && ny < .501f);
    Environment.drawableWidth = drawableWidth; Environment.drawableHeight = drawableHeight;
    // A never-shown window exercises SDL's resize and fullscreen state without
    // moving the game onto a monitor or changing the desktop display mode.
    SDL_Window* hidden = SDL_CreateWindow("SDL acceptance", 320, 200, SDL_WINDOW_HIDDEN);
    if (hidden) {
        mc2::platform::g_windowsOpened.fetch_add(1);
        Uint32 id = SDL_GetWindowID(hidden);
        SDL_SetWindowSize(hidden, 400, 240);
        SDL_GetWindowSize(hidden, &width, &height);
        check("window-hidden-resize", width == 400 && height == 240 && (SDL_GetWindowFlags(hidden) & SDL_WINDOW_HIDDEN));
        const bool entered = SDL_SetWindowFullscreen(hidden, true) &&
            (SDL_GetWindowFlags(hidden) & SDL_WINDOW_FULLSCREEN) == SDL_WINDOW_FULLSCREEN;
        const bool left = SDL_SetWindowFullscreen(hidden, false) && !(SDL_GetWindowFlags(hidden) & SDL_WINDOW_FULLSCREEN);
        check("fullscreen-hidden-toggle", entered && left && (SDL_GetWindowFlags(hidden) & SDL_WINDOW_HIDDEN));
        SDL_DestroyWindow(hidden);
        // The game window handler has no window-ID filter. Do not let this
        // isolated probe's window events resize the real presentation surface.
        SDL_FilterEvents([](void* data, SDL_Event* queued) -> bool {
            return !(queued->type >= SDL_EVENT_WINDOW_FIRST && queued->type <= SDL_EVENT_WINDOW_LAST) || queued->window.windowID != *static_cast<Uint32*>(data);
        }, &id);
    } else {
        check("window-hidden-resize", false);
        check("fullscreen-hidden-toggle", false);
    }
    g_keyboard_info = keyboard;
    g_mouse_info = mouse;
    g_pointer_capture = pointer;
    g_script = script;
    s_imguiWantsMouse = wantsMouse; s_imguiWantsKeyboard = wantsKeyboard;
    s_imguiHoversMouse = hoversMouse; s_gameModalActive = modal;
    memcpy(s_blockedKeys, blocked, sizeof(blocked));
    fflush(stdout);
}
} // namespace

} // namespace input

const gos::gamepad::Synth& gos::gamepad::frameInput() {
    return input::s_padSynth;
}
