// Pure decisions behind the RAlt+digit debug keys: which value a key press moves to, and the line it logs.
#pragma once
#include "Gates/gate.h"

namespace GuiRuntime { bool IsEditorMode(); }   // GuiRuntime/GuiRuntime.h: true in the editor (menu Editor button, --editor, editor exe)
#include "Gates/own/MC2_DEBUG_KEYS.h"
#include "Gates/render_options.h"
#include "GuiRuntime/AutoQuality.h"

namespace gosdebugkeys {

// RAlt+8 walks terrain debug modes 0..7 and wraps.
inline int nextSurfaceMode(float current)
{
    return (static_cast<int>(current) + 1) % 8;
}

inline const char* surfaceModeLabel(int mode)
{
    static const char* const labels[8] = {
        "OFF",
        "DEPTH (R=actual G=undisplaced)",
        "RAW colormap (all terrain)",
        "BLURRED colormap",
        "MATERIAL weights (RGB=rock/grass/dirt)",
        "NORMAL lighting",
        "TERRAIN shadow factor",
        "CLOUD factor",
    };
    return (mode >= 0 && mode < 8) ? labels[mode] : nullptr;
}

// RAlt+1 flips between the cement-word view (mode 8) and off.
inline float nextCementMode(float current) { return current > 7.5f ? 0.0f : 8.0f; }

inline const char* propModeLabel(int mode)
{
    static const char* const labels[8] = {
        "normal", "addr-gradient", "addr-hash", "WHITE", "ARGB-only", "TEX-only", "HIGHLIGHT-only", "TEX+HIGHLIGHT",
    };
    return (mode >= 0 && mode < 8) ? labels[mode] : "?";
}

// RAlt+5 steps the HUD scale down through three notches, then back to full size.
inline float nextHudScale(float current)
{
    if (current > 0.99f) return 0.90f;
    if (current > 0.88f) return 0.85f;
    if (current > 0.83f) return 0.80f;
    return 1.00f;
}

// RAlt+4: off -> on -> debug view -> off.
struct ScreenShadowState {
    bool enabled;
    int debug;
};
inline ScreenShadowState nextScreenShadow(ScreenShadowState s)
{
    if (!s.enabled) return {true, 0};
    if (s.debug == 0) return {true, 1};
    return {false, 0};
}

// Alt+D steps the draw calls and so stops the game steps; Alt+Shift+C crashes the game on purpose. Either one ends a match for both
// players, so a match refuses them. The other Alt keys only change this PC's picture.
inline bool altKeyAllowed(unsigned key, bool shift, bool match, bool devKeys = true)
{
    if (key == '5') return true;
    if (!devKeys) return false;
    if (!match) return true;
    return key != 'd' && !(key == 'c' && shift);
}

// May developer keys and windows act now? Yes with MC2_DEV=1 (our runs), with MC2_DEBUG_KEYS=1 (also in a player's run), or in the editor.
// Alt+5 (the size of the bottom display) is the one key every player keeps; it does not ask.
// The Steam Deck never opens them, whatever else is set (owner 12-31: the triggers opened ImGui and it could not be closed); the editor keeps its keys.
constexpr bool devKeysOn(bool dev, bool debugKeys, bool editor, bool steamDeck = false) { return editor || (!steamDeck && (dev || debugKeys)); }

// The mission hotkey table: a row the Options screen cannot rebind (no description text) that has Alt, or that moves the sun light,
// is a developer key and acts only with the switch. A rebindable player row stays whatever chord the player gave it, Alt included.
// Ctrl+Alt+Z (hide the interface, for screenshots) has no description but is a player key (playerRow).
constexpr bool isDeveloperRow(bool hasDescription, bool altRow, bool lightRow, bool playerRow = false) { return !playerRow && !hasDescription && (altRow || lightRow); }
constexpr bool hotkeyRowAllowed(bool developerRow, bool devKeys) { return !developerRow || devKeys; }

// The camera's Ctrl+Alt+[ (line-of-sight angle) and Ctrl+Alt+V (view dump to a fixed A: path) are developer keys: they act only with the switch.
constexpr bool cameraDevKeyActs(bool ctrl, bool alt, bool shift, bool devKeys) { return devKeys && ctrl && alt && !shift; }

inline bool devKeysOn()
{
    return devKeysOn(mc2::gate::get<"MC2_DEV">(), mc2::gate::get<"MC2_DEBUG_KEYS">(), GuiRuntime::IsEditorMode(),
                      mc2::options::autoquality::isSteamDeck(mc2::options::g_device));
}

}  // namespace gosdebugkeys
