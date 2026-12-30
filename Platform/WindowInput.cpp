// Platform R0 (design: .claude/cleanup/platform-module-design.md): the keyboard/key-status seam behind
// gos_GetKey / gos_DescribeKey / gos_KeyboardFlush / gos_GetKeyStatus (the gos_* wrappers in gameos_input.cpp
// forward here). The bodies and the SDL scancode <-> game key table were rewritten from a description during
// the clean-room rewrite, so they are no longer a verbatim move of the former code.
#include "WindowInput.hpp"

#include "gameos.hpp"

#include "mc2_czstring.h"
#include "Gates/gate.h"
#include "mc2fmt.h"
#include "utils/mc2log.h"

#include <tracy/Tracy.hpp>

#include <cassert>
#include <cstdint>
#include <iterator>
#include <SDL3/SDL.h>
#include "gos_input.h"
#include "../GameOS/gameos/input_capture_policy.h"

// The one SDL window, owned by gos_render (gos_render.cpp / EditorGosRender.cpp). Platform reads it through
// window() below and never stores a copy.
extern SDL_Window* g_sdl_window;

// sebi 2026-04-22: when ExitGameOS/gos_TerminateApplication fires, the game
// quietly stops at the top of the next frame with no visible error. This
// shim logs the caller's stack so silent exits are debuggable. Gated on
// env var MC2_TRACE_EXIT so release builds stay quiet by default.
// (R1-window: moved unchanged from GameOS/gameos/gameos.cpp.)
#include "Platform/Crash.hpp"

namespace mc2::platform {
namespace {

SDL_Window* window() { return g_sdl_window; }

// One table drives both directions between SDL's physical keys and the game's key numbers (mostly Windows virtual
// key codes). Several game names share a number, so for a number the FIRST row in the table is the key that comes
// back in the game -> SDL direction: keep the usual US-keyboard key ahead of its aliases. SDL scancodes are unique.
struct KeyPair {
    SDL_Scancode scancode;
    int key;
};

constexpr KeyPair kKeyPairs[] = {
    // letters
    {SDL_SCANCODE_A, KEY_A}, {SDL_SCANCODE_B, KEY_B}, {SDL_SCANCODE_C, KEY_C}, {SDL_SCANCODE_D, KEY_D},
    {SDL_SCANCODE_E, KEY_E}, {SDL_SCANCODE_F, KEY_F}, {SDL_SCANCODE_G, KEY_G}, {SDL_SCANCODE_H, KEY_H},
    {SDL_SCANCODE_I, KEY_I}, {SDL_SCANCODE_J, KEY_J}, {SDL_SCANCODE_K, KEY_K}, {SDL_SCANCODE_L, KEY_L},
    {SDL_SCANCODE_M, KEY_M}, {SDL_SCANCODE_N, KEY_N}, {SDL_SCANCODE_O, KEY_O}, {SDL_SCANCODE_P, KEY_P},
    {SDL_SCANCODE_Q, KEY_Q}, {SDL_SCANCODE_R, KEY_R}, {SDL_SCANCODE_S, KEY_S}, {SDL_SCANCODE_T, KEY_T},
    {SDL_SCANCODE_U, KEY_U}, {SDL_SCANCODE_V, KEY_V}, {SDL_SCANCODE_W, KEY_W}, {SDL_SCANCODE_X, KEY_X},
    {SDL_SCANCODE_Y, KEY_Y}, {SDL_SCANCODE_Z, KEY_Z},
    // digit row
    {SDL_SCANCODE_1, KEY_1}, {SDL_SCANCODE_2, KEY_2}, {SDL_SCANCODE_3, KEY_3}, {SDL_SCANCODE_4, KEY_4},
    {SDL_SCANCODE_5, KEY_5}, {SDL_SCANCODE_6, KEY_6}, {SDL_SCANCODE_7, KEY_7}, {SDL_SCANCODE_8, KEY_8},
    {SDL_SCANCODE_9, KEY_9}, {SDL_SCANCODE_0, KEY_0},
    // editing and whitespace
    {SDL_SCANCODE_ESCAPE, KEY_ESCAPE}, {SDL_SCANCODE_BACKSPACE, KEY_BACK}, {SDL_SCANCODE_TAB, KEY_TAB},
    {SDL_SCANCODE_SPACE, KEY_SPACE},
    {SDL_SCANCODE_RETURN, KEY_RETURN},          // main Enter first, the pad Enter shares the number
    {SDL_SCANCODE_KP_ENTER, KEY_NUMPADENTER},
    // punctuation of a US keyboard (the usual key before its look-alikes)
    {SDL_SCANCODE_MINUS, KEY_MINUS}, {SDL_SCANCODE_EQUALS, KEY_EQUALS},
    {SDL_SCANCODE_LEFTBRACKET, KEY_LBRACKET}, {SDL_SCANCODE_RIGHTBRACKET, KEY_RBRACKET},
    {SDL_SCANCODE_SEMICOLON, KEY_SEMICOLON}, {SDL_SCANCODE_KP_COLON, KEY_COLON},
    {SDL_SCANCODE_APOSTROPHE, KEY_APOSTROPHE},
    {SDL_SCANCODE_GRAVE, KEY_GRAVE}, {SDL_SCANCODE_KP_AT, KEY_AT},
    {SDL_SCANCODE_BACKSLASH, KEY_BACKSLASH}, {SDL_SCANCODE_INTERNATIONAL3, KEY_YEN},
    {SDL_SCANCODE_COMMA, KEY_COMMA}, {SDL_SCANCODE_PERIOD, KEY_PERIOD}, {SDL_SCANCODE_SLASH, KEY_SLASH},
    // function keys
    {SDL_SCANCODE_F1, KEY_F1}, {SDL_SCANCODE_F2, KEY_F2}, {SDL_SCANCODE_F3, KEY_F3}, {SDL_SCANCODE_F4, KEY_F4},
    {SDL_SCANCODE_F5, KEY_F5}, {SDL_SCANCODE_F6, KEY_F6}, {SDL_SCANCODE_F7, KEY_F7}, {SDL_SCANCODE_F8, KEY_F8},
    {SDL_SCANCODE_F9, KEY_F9}, {SDL_SCANCODE_F10, KEY_F10}, {SDL_SCANCODE_F11, KEY_F11},
    {SDL_SCANCODE_F12, KEY_F12}, {SDL_SCANCODE_F13, KEY_F13}, {SDL_SCANCODE_F14, KEY_F14},
    {SDL_SCANCODE_F15, KEY_F15},
    // modifiers: either side gives the shared Ctrl / Shift number, the left one comes back
    {SDL_SCANCODE_LCTRL, KEY_LCONTROL}, {SDL_SCANCODE_RCTRL, KEY_RCONTROL},
    {SDL_SCANCODE_LSHIFT, KEY_LSHIFT}, {SDL_SCANCODE_RSHIFT, KEY_RSHIFT},
    {SDL_SCANCODE_LALT, KEY_LALT}, {SDL_SCANCODE_RALT, KEY_RALT},
    {SDL_SCANCODE_MENU, KEY_LMENU},             // the shared Alt number belongs to the menu key
    {SDL_SCANCODE_LGUI, KEY_LWIN}, {SDL_SCANCODE_RGUI, KEY_RWIN}, {SDL_SCANCODE_APPLICATION, KEY_APPS},
    // locks, pause
    {SDL_SCANCODE_CAPSLOCK, KEY_CAPITAL}, {SDL_SCANCODE_NUMLOCKCLEAR, KEY_NUMLOCK},
    {SDL_SCANCODE_PAUSE, KEY_PAUSE}, {SDL_SCANCODE_STOP, KEY_STOP},
    {SDL_SCANCODE_SYSREQ, KEY_SYSRQ},
    // the block above the arrows, and the arrows
    {SDL_SCANCODE_INSERT, KEY_INSERT}, {SDL_SCANCODE_DELETE, KEY_DELETE},
    {SDL_SCANCODE_HOME, KEY_HOME}, {SDL_SCANCODE_END, KEY_END},
    {SDL_SCANCODE_PAGEUP, KEY_PRIOR}, {SDL_SCANCODE_PAGEDOWN, KEY_NEXT},
    {SDL_SCANCODE_UP, KEY_UP}, {SDL_SCANCODE_DOWN, KEY_DOWN},
    {SDL_SCANCODE_LEFT, KEY_LEFT}, {SDL_SCANCODE_RIGHT, KEY_RIGHT},
    // number pad
    {SDL_SCANCODE_KP_0, KEY_NUMPAD0}, {SDL_SCANCODE_KP_1, KEY_NUMPAD1}, {SDL_SCANCODE_KP_2, KEY_NUMPAD2},
    {SDL_SCANCODE_KP_3, KEY_NUMPAD3}, {SDL_SCANCODE_KP_4, KEY_NUMPAD4}, {SDL_SCANCODE_KP_5, KEY_NUMPAD5},
    {SDL_SCANCODE_KP_6, KEY_NUMPAD6}, {SDL_SCANCODE_KP_7, KEY_NUMPAD7}, {SDL_SCANCODE_KP_8, KEY_NUMPAD8},
    {SDL_SCANCODE_KP_9, KEY_NUMPAD9},
    {SDL_SCANCODE_KP_PLUS, KEY_ADD}, {SDL_SCANCODE_KP_MINUS, KEY_SUBTRACT},
    {SDL_SCANCODE_KP_MULTIPLY, KEY_MULTIPLY}, {SDL_SCANCODE_KP_DIVIDE, KEY_DIVIDE},
    {SDL_SCANCODE_KP_PERIOD, KEY_DECIMAL}, {SDL_SCANCODE_KP_COMMA, KEY_NUMPADCOMMA},
    {SDL_SCANCODE_KP_EQUALS, KEY_NUMPADEQUALS}, {SDL_SCANCODE_CLEAR, KEY_CENTER},
    // Japanese keyboards
    {SDL_SCANCODE_LANG3, KEY_KANA}, {SDL_SCANCODE_LANG2, KEY_KANJI},
    {SDL_SCANCODE_INTERNATIONAL4, KEY_CONVERT}, {SDL_SCANCODE_INTERNATIONAL5, KEY_NOCONVERT},
};

// The lookups report absence; the translations below decide how loudly.
bool findGameKey(SDL_Scancode scancode, int& key)
{
    for (const KeyPair& pair : kKeyPairs) {
        if (pair.scancode == scancode) {
            key = pair.key;
            return true;
        }
    }
    return false;
}

bool findScancode(int key, SDL_Scancode& scancode)
{
    for (const KeyPair& pair : kKeyPairs) {
        if (pair.key == key) {
            scancode = pair.scancode;
            return true;
        }
    }
    return false;
}

int gameKeyFromScancode(SDL_Scancode scancode)
{
    int key = 0;
    if (!findGameKey(scancode, key)) {
        PAUSE(("No game key for SDL scancode %d", static_cast<int>(scancode)));
        return 0;   // No game key (the ISO key beside left Shift, media keys): never Escape.
    }
    return key;
}

SDL_Scancode scancodeFromGameKey(int key)
{
    SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
    if (!findScancode(key, scancode)) {
        PAUSE(("No SDL scancode for game key %d", key));
        return SDL_SCANCODE_UNKNOWN;
    }
    return scancode;
}

} // namespace

int ScancodeFromGameKey(int keyIndex)
{
    SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
    if (!findScancode(keyIndex & 0xFF, scancode)) return -1;
    return static_cast<int>(scancode);
}

std::uint32_t GetKey()
{
    const input::KeyboardInfo* keyboard = input::getKeyboardInfo();
    const std::uint32_t scancode = keyboard->first_pressed_;
    if (scancode == UINT32_MAX || scancode >= std::size(keyboard->last_state_)) return 0;

    const auto sdlScancode = static_cast<SDL_Scancode>(scancode);
    const std::uint32_t gameKey = static_cast<std::uint32_t>(gameKeyFromScancode(sdlScancode));

    // The character the key types on the player's own layout; Shift counts, Caps Lock does not.
    SDL_Keymod modifiers = SDL_KMOD_NONE;
    const auto down = [keyboard](SDL_Scancode key) {
        const auto state = keyboard->last_state_[key];
        return state == KEY_PRESSED || state == KEY_HELD;
    };
    if (down(SDL_SCANCODE_LSHIFT) || down(SDL_SCANCODE_RSHIFT))
        modifiers = SDL_KMOD_SHIFT;
    if (down(SDL_SCANCODE_RALT))
        modifiers |= SDL_KMOD_MODE;   // AltGr
    SDL_Keycode keycode = SDL_GetKeyFromScancode(sdlScancode, modifiers, false);
    if (keycode > 127 && (modifiers & SDL_KMOD_MODE))
        keycode = SDL_GetKeyFromScancode(sdlScancode, modifiers & ~SDL_KMOD_MODE, false);
    const bool isCharacter = (keycode & SDLK_SCANCODE_MASK) == 0 && keycode >= 1 && keycode <= 127;

    return (gameKey << 8) | (isCharacter ? static_cast<std::uint32_t>(keycode) : 0u);
}

const char* DescribeKey(std::uint32_t key)
{
    const SDL_Scancode scancode = scancodeFromGameKey(static_cast<int>((key >> 8) & 0xFF));
    const char* name = SDL_GetKeyName(SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, true));
    if (!name) return SDL_GetScancodeName(scancode);
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p;) {
        if (*p < 0x80) { ++p; continue; }
        if ((*p == 0xC2 || *p == 0xC3) && (p[1] & 0xC0) == 0x80) { p += 2; continue; }
        return SDL_GetScancodeName(scancode);
    }
    return name;
}

void KeyboardFlush()
{
    input::resetKeypress();
}

int GetKeyStatus(int key)
{
    using input::capture::Edge;

    if (key >= KEY_LMOUSE && key <= KEY_MOUSEX2) {
        const input::MouseInfo* mouse = input::getMouseInfo();
        const int button = key - KEY_LMOUSE;
        if (button >= static_cast<int>(input::MouseInfo::NUM_BUTTONS)) return KEY_FREE;
        return static_cast<int>(mouse->button_state_[button]);
    }
    // Bindings carry Ctrl and waypoint flags in the other high bits; only the joystick bit means "not a keyboard key".
    if ((static_cast<unsigned>(key) & static_cast<unsigned>(KEYDEV_JOYSTICK)) != 0) return KEY_FREE;

    SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
    if (!findScancode(key & 0xFF, scancode)) return KEY_FREE;

    const std::uint8_t* state = input::getKeyboardInfo()->last_state_;
    // The shared Ctrl and Shift numbers stand for both sides.
    SDL_Scancode left = SDL_SCANCODE_UNKNOWN;
    SDL_Scancode right = SDL_SCANCODE_UNKNOWN;
    if ((key & 0xFF) == KEY_LCONTROL) {
        left = SDL_SCANCODE_LCTRL;
        right = SDL_SCANCODE_RCTRL;
    } else if ((key & 0xFF) == KEY_LSHIFT) {
        left = SDL_SCANCODE_LSHIFT;
        right = SDL_SCANCODE_RSHIFT;
    } else if ((key & 0xFF) == KEY_RETURN) {
        left = SDL_SCANCODE_RETURN;
        right = SDL_SCANCODE_KP_ENTER;
    }
    if (left != SDL_SCANCODE_UNKNOWN) {
        return static_cast<int>(input::capture::combinedModifierEdge(
            static_cast<Edge>(static_cast<int>(state[left])),
            static_cast<Edge>(static_cast<int>(state[right]))));
    }
    return static_cast<int>(state[scancode]);
}

////////////////////////////////////////////////////////////////////////////////
// R1-window: termination flag (was the static in gameos.cpp shared by ExitGameOS / gos_TerminateApplication /
// gosExitGameOS). Once set it stays set; the main loop reads it at the end of every frame.
static bool s_exitRequested = false;

void RequestExit(const char* caller)
{
    s_exitRequested = true;
    TraceExitCaller(caller);
}

bool ExitRequested()
{
    return s_exitRequested;
}

void TerminateApplication()
{
    RequestExit("gos_TerminateApplication");
}

////////////////////////////////////////////////////////////////////////////////
// R1-window: display queries (bodies unchanged from gos_render.cpp graphics::get_*; the window comes from g_sdl_window,
// which is the window the renderer's handle wraps).
static SDL_DisplayID displayId(int index) {
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    const SDL_DisplayID id = displays && index >= 0 && index < count ? displays[index] : 0;
    SDL_free(displays);
    return id;
}
int GetWindowDisplayIndex()
{
    SDL_Window* w = window();
    assert(w);
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    const SDL_DisplayID current = SDL_GetDisplayForWindow(w);
    int index = -1;
    for (int i = 0; displays && i < count; ++i) if (displays[i] == current) { index = i; break; }
    SDL_free(displays);
    return index;
}

int GetNumDisplayModes(int displayIndex)
{
    int count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(displayId(displayIndex), &count);
    SDL_free(modes);
    return count;
}

bool GetDisplayModeByIndex(int displayIndex, int modeIndex, int* width, int* height, int* bpp)
{
    assert(width && height && bpp);

    int count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(displayId(displayIndex), &count);
    const bool found = modes && modeIndex >= 0 && modeIndex < count;
    SDL_DisplayMode selected{};
    if (found) selected = *modes[modeIndex];
    SDL_free(modes);
    if (found) {
        *width = selected.w;
        *height = selected.h;
        *bpp = SDL_BITSPERPIXEL(selected.format);   // colour bits (XRGB8888 is 24), not the storage size
    }
    return found;
}

bool GetDesktopSize(int displayIndex, int* width, int* height)
{
    assert(width && height);
    const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(displayId(displayIndex));
    if (!dm || dm->w <= 0 || dm->h <= 0) return false;
    *width = dm->w;
    *height = dm->h;
    return true;
}

// gos_ProbeDrawableSize body (was renderer probeDrawableSize -> graphics::drawable_extent): fresh SDL drawable size.
bool ProbeDrawableSize(int* w, int* h)
{
    SDL_Window* win = window();
    if (!win)
        return false;
    assert(w && h);
    SDL_GetWindowSizeInPixels(win, w, h);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// R1-window: IME. The engine never implemented these; they are empty by design (the appearance struct is a GameOS
// type, so it crosses this header as an opaque pointer).
void EnableIME(bool) {}
void ToggleIME(bool) {}
void GetIMEAppearance(void*) {}
void SetIMEAppearance(const void*) {}
void PositionIME(std::uint32_t, std::uint32_t) {}
void SetIMELevel(std::uint32_t) {}
void FinalizeStringIME() {}


} // namespace mc2::platform
