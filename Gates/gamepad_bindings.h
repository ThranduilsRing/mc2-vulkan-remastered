// Gamepad bindings: action -> pad button, and the options.cfg string (Preferences GamepadBindings) that stores the player's changes.
// Pure (no SDL): the options screen, CPrefs and gos_gamepad.cpp share it. Sticks stay fixed (move / aim / cursor); every
// digital action below can sit on any button or trigger.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace gos::gamepad {

// Pad sources. 0..13 are the button bits of gos_gamepad.h (BTN_A = 1 << 0 ...); 14 and 15 are the triggers (held when past half travel).
enum Source : int { kSrcA, kSrcB, kSrcX, kSrcY, kSrcLB, kSrcRB, kSrcStart, kSrcBack, kSrcDUp, kSrcDDown, kSrcDLeft, kSrcDRight, kSrcLStick, kSrcRStick, kSrcLT, kSrcRT, kSourceCount };
inline constexpr const char* kSourceTokens[kSourceCount] = {"A", "B", "X", "Y", "LB", "RB", "START", "BACK", "DUP", "DDOWN", "DLEFT", "DRIGHT", "LSTICK", "RSTICK", "LT", "RT"};
inline constexpr const char* kSourceNames[kSourceCount] = {"A", "B", "X", "Y", "LB", "RB", "Start", "Back", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Left stick click", "Right stick click", "Left trigger", "Right trigger"};

// The name printed on the connected pad's own button (Cross, Circle, ...), else kSourceNames. Defined in gos_gamepad.cpp.
const char* sourceLabel(int source);

enum Action : int { kFire1, kFire2, kFire3, kChangeView, kTakeMech, kSelect, kCommand, kRotateLeft, kRotateRight, kJump, kTargetLock, kMenu,
                    kTactSelectAll, kTactPause, kTactRangeShort, kTactRangeMedium, kTactRangeLong, kTactStop, kTactJump, kActionCount };
// Token in the saved string, and the label of the options row.
inline constexpr const char* kActionTokens[kActionCount] = {"FIRE1", "FIRE2", "FIRE3", "VIEW", "TAKE", "SELECT", "COMMAND", "ROTL", "ROTR", "JUMP", "LOCK", "MENU",
                                                            "TACTSEL", "TACTPAUSE", "TACTSHRT", "TACTMED", "TACTLONG", "TACTSTOP", "TACTJUMP"};
inline constexpr const char* kActionNames[kActionCount] = {"Pilot: fire 1", "Pilot: fire 2", "Pilot: fire 3", "Pilot: change view", "Pilot: take / release mech",
                                                           "Tactical: select", "Tactical: command", "Tactical: rotate left", "Tactical: rotate right",
                                                           "Pilot: jump jets", "Pilot: target lock", "Menu / pause",
                                                           "Tactical: select visible", "Tactical: pause", "Tactical: short range", "Tactical: medium range",
                                                           "Tactical: long range", "Tactical: stop", "Tactical: jump"};

struct Bindings {
    std::array<int, kActionCount> src{kSrcRT, kSrcLT, kSrcRB, kSrcY, kSrcBack, kSrcA, kSrcB, kSrcLB, kSrcRB, kSrcDUp, kSrcDRight, kSrcStart,
                                      kSrcX, kSrcY, kSrcDLeft, kSrcDUp, kSrcDRight, kSrcDDown, kSrcLStick};   // the shipped defaults
    bool operator==(const Bindings&) const = default;
};
inline constexpr Bindings kDefaultBindings{};

// Can take / release mech work from the tactical view on `take`: not a trigger (they zoom there) and not a button another tactical action reads.
inline constexpr bool takeMechTacticalEligible(const Bindings& b, int take) {
    return take != kSrcLT && take != kSrcRT && take != b.src[kSelect] && take != b.src[kCommand] &&
           take != b.src[kRotateLeft] && take != b.src[kRotateRight] && take != b.src[kMenu] &&
           take != b.src[kTactSelectAll] && take != b.src[kTactPause] && take != b.src[kTactRangeShort] &&
           take != b.src[kTactRangeMedium] && take != b.src[kTactRangeLong] && take != b.src[kTactStop] &&
           take != b.src[kTactJump];
}

// MissionInterfaceManager::commands[] rows (code/missiongui.cpp) the tactical actions press. No tactical-map command exists in the table.
inline constexpr int kCmdShortRange = 0, kCmdMediumRange = 1, kCmdLongRange = 2, kCmdJump = 5, kCmdSelectVisible = 10, kCmdStop = 24, kCmdPause = 62;
// The camera rows the left stick (pan) and the rotate buttons press; resolved through the player's bindings like the tactical actions.
inline constexpr int kCmdScrollUp = 30, kCmdScrollDown = 31, kCmdScrollLeft = 32, kCmdScrollRight = 33, kCmdRotateLeft = 38, kCmdRotateRight = 39;
inline constexpr int commandForAction(int action) {
    switch (action) {
        case kTactSelectAll: return kCmdSelectVisible;
        case kTactPause: return kCmdPause;
        case kTactRangeShort: return kCmdShortRange;
        case kTactRangeMedium: return kCmdMediumRange;
        case kTactRangeLong: return kCmdLongRange;
        case kTactStop: return kCmdStop;
        case kTactJump: return kCmdJump;
        default: return -1;
    }
}
// The player's current keyboard binding of a command row: SDL scancode (or -1) and modifier keys. The mission code publishes it
// (code/missiongui_support.cpp); tests/tools leave it null and gos_gamepad.cpp falls back to the shipped keys.
struct Hotkey { int scancode = -1; bool shift = false, ctrl = false, alt = false; };
inline Hotkey (*g_commandHotkey)(int command) = nullptr;
// True while a mission's tactical view is live (published in code/missiongui_support.cpp); tests/tools leave it null (always live).
inline bool (*g_tacticalLive)() = nullptr;

inline int sourceFromToken(std::string_view t) {
    for (int i = 0; i < kSourceCount; ++i) if (t == kSourceTokens[i]) return i;
    return -1;
}
inline int actionFromToken(std::string_view t) {
    for (int i = 0; i < kActionCount; ++i) if (t == kActionTokens[i]) return i;
    return -1;
}
inline constexpr unsigned actionModes(int action) {
    switch (action) {
        case kFire1: case kFire2: case kFire3: case kChangeView: case kTakeMech: case kJump: case kTargetLock: return 1u;
        case kSelect: case kCommand: case kRotateLeft: case kRotateRight: return 2u;
        case kTactSelectAll: case kTactPause: case kTactRangeShort: case kTactRangeMedium: case kTactRangeLong: case kTactStop: case kTactJump: return 2u;
        case kMenu: return 3u;
        default: return 0u;
    }
}

inline bool tacticalConflict(const Bindings& b, int action, int source) {
    if (!(actionModes(action) & 2u)) return false;
    if (source == b.src[kTakeMech]) return true;
    for (int i = 0; i < kActionCount; ++i)
        if (i != action && (actionModes(i) & 2u) && b.src[static_cast<size_t>(i)] == source) return true;
    return false;
}

// True when another action that shares a mode with `action` (pilot, tactical, menu) already holds `source`: a rebind onto it would
// silently unbind that action when the text is parsed, so the options page refuses it.
inline bool rebindConflict(const Bindings& b, int action, int source) {
    for (int i = 0; i < kActionCount; ++i)
        if (i != action && (actionModes(i) & actionModes(action)) && b.src[static_cast<size_t>(i)] == source) return true;
    return false;
}

// "FIRE1=X;VIEW=B": only the actions that differ from the defaults. Empty text = the defaults; an unknown action or button is skipped.
inline Bindings parseBindings(std::string_view text) {
    Bindings b;
    std::array<bool, kActionCount> saved{};
    while (!text.empty()) {
        const size_t end = text.find(';');
        const std::string_view item = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) continue;
        const int a = actionFromToken(item.substr(0, eq)), s = sourceFromToken(item.substr(eq + 1));
        if (a >= 0 && s >= 0) {
            b.src[static_cast<size_t>(a)] = s;
            saved[static_cast<size_t>(a)] = true;
        }
    }
    for (int a = 0; a < kActionCount; ++a) {
        if (saved[static_cast<size_t>(a)] && !(actionModes(a) & 2u)) continue;
        for (int o = 0; o < kActionCount; ++o) {
            if (!saved[static_cast<size_t>(o)] || a == o) continue;
            if (saved[static_cast<size_t>(a)] && a != kSelect && a != kMenu && (o > a || !(actionModes(o) & 2u))) continue;
            if (a == kSelect || a == kMenu) {
                // The primary menu click and the pause button are never lost to a saved action on their button (an older TACTSEL=A save): the saved one gives way.
                if (b.src[static_cast<size_t>(o)] == b.src[static_cast<size_t>(a)] && (actionModes(a) & actionModes(o)) != 0) {
                    b.src[static_cast<size_t>(o)] = -1;
                }
                continue;
            }
            // A saved take-mech also clears a new tactical default on its button (synthesize() presses F8 in both views for it).
            const bool takeVsNew = o == kTakeMech && a >= kTactSelectAll;
            if (b.src[static_cast<size_t>(o)] == b.src[static_cast<size_t>(a)] &&
                ((actionModes(a) & actionModes(o)) != 0 || takeVsNew)) {
                b.src[static_cast<size_t>(a)] = -1;
                break;
            }
        }
    }
    return b;
}
inline std::string formatBindings(const Bindings& b) {
    std::string out;
    for (int a = 0; a < kActionCount; ++a) {
        const int s = b.src[static_cast<size_t>(a)];
        if (s == kDefaultBindings.src[static_cast<size_t>(a)] || s < 0 || s >= kSourceCount) continue;
        if (!out.empty()) out += ';';
        out += kActionTokens[a];
        out += '=';
        out += kSourceTokens[s];
    }
    return out;
}

// The bindings in force: CPrefs::applyPrefs publishes the saved string here, gos_gamepad.cpp reads them every frame.
inline Bindings g_bindings;
// Rebinding: while the options screen waits for a pad button it sets g_capturing (the pad then drives no game input) and reads g_heldSource,
// the first source held this frame (-1 none), which gos_input.cpp refreshes every frame.
inline bool g_capturing = false;
inline int g_heldSource = -1;

}  // namespace gos::gamepad
