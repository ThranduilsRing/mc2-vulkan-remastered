// early_cfg.h - options.cfg string values the engine needs before CPrefs exists (it reads the file text itself at startup).
#pragma once
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace mc2::earlycfg {

// The text after '=' of a cfg line without the surrounding blanks and one pair of double quotes; "-" (what the game writes for an empty string) is empty.
inline std::string stringValue(std::string_view afterEq)
{
    while (!afterEq.empty() && (afterEq.front() == ' ' || afterEq.front() == '\t')) afterEq.remove_prefix(1);
    while (!afterEq.empty() && (afterEq.back() == ' ' || afterEq.back() == '\t' || afterEq.back() == '\r' || afterEq.back() == '\n')) afterEq.remove_suffix(1);
    if (afterEq.size() >= 2 && afterEq.front() == '"' && afterEq.back() == '"') afterEq = afterEq.substr(1, afterEq.size() - 2);
    return afterEq == "-" ? std::string() : std::string(afterEq);
}

// What startup needs from options.cfg's [MechCommander2] block before CPrefs exists. width/height 0 = key absent (and not picked).
struct StartupCfg {
    int width = 0, height = 0;
    bool fullscreenSet = false, fullscreen = false;
    bool picked = false;   // ResolutionPicked: the player chose the size in the options screen
    std::string monitor, gpuUuid, audioDevice;
};

// The size a fullscreen entry applies as the exclusive mode: what the player picked, else 0,0 (the desktop size). No stored size, and the built-in
// 800x600 default that v0.4-beta wrote on every save, are not picks; a size picked in the options screen carries the ResolutionPicked mark, and any other
// stored size (harness installs) is kept. The one rule for the early reader (before the window exists) and for CPrefs.
struct SavedPick { long w = 0, h = 0; };
constexpr SavedPick savedPick(long w, long h, bool picked) {
    if (w <= 0 || h <= 0) return {};
    if (w == 800 && h == 600 && !picked) return {};
    return {w, h};
}

// The size the game really runs at for a saved setting: the pick, or the desktop size when none is saved. Options shows and compares this one.
// Only a fullscreen start runs at desktop size without a pick; a windowed start keeps the window's own (stored) size.
constexpr SavedPick effectivePick(long w, long h, bool picked, long desktopW, long desktopH, bool fullscreen) {
    const SavedPick p = savedPick(w, h, picked);
    if (p.w != 0) return p;
    if (fullscreen && desktopW > 0 && desktopH > 0) return {desktopW, desktopH};
    return {w > 0 ? w : 0, h > 0 ? h : 0};
}
// Options writes the size only for a deliberate change: the selection moved off the entry the screen showed. A saved pick the list cannot show
// (larger than this display) stays saved when the screen is accepted unchanged.
constexpr bool selectionIsPick(int selected, int shown) { return selected != shown; }
// The saved size fields Options owns, and what ACCEPT does with the selected list entry: a pick writes the size and the mark, anything else keeps them.
struct SizeFields { long x = 0, y = 0; bool picked = false; };
constexpr SizeFields selectedSize(SizeFields current, int selected, int shown, long selectedW, long selectedH) {
    return selectionIsPick(selected, shown) ? SizeFields{selectedW, selectedH, true} : current;
}
// A live apply is needed when the size or the mark changed (a fresh install choosing the listed 800x600 changes only the mark).
constexpr bool optionsApplyNeeded(SizeFields before, SizeFields after) { return before.x != after.x || before.y != after.y || before.picked != after.picked; }

// The saved pick the window is created with (initResolutionFromConfig); 0,0 = desktop size.
inline int g_startupSavedW = 0, g_startupSavedH = 0;
// fittedW/H: the pick fitted to the display (the window size). An MC2_WIDTH/MC2_HEIGHT override is not a pick.
inline void setStartupPick(const StartupCfg& cfg, bool envSize, int fittedW, int fittedH) {
    const SavedPick pick = savedPick(cfg.width, cfg.height, cfg.picked);
    g_startupSavedW = (!envSize && pick.w > 0) ? fittedW : 0;
    g_startupSavedH = (!envSize && pick.w > 0) ? fittedH : 0;
}
inline std::pair<unsigned, unsigned> startupSavedSize() { return {static_cast<unsigned>(g_startupSavedW), static_cast<unsigned>(g_startupSavedH)}; }

// Scans the cfg text for the [MechCommander2] block. Lines look like "lg ResolutionX = 1920"; the key is the last word before '='.
inline StartupCfg parseStartup(std::string_view text)
{
    StartupCfg cfg;
    bool inBlock = false;
    std::unordered_set<std::string_view> seen;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
        if (line.find("[MechCommander2]") != std::string_view::npos) { inBlock = true; continue; }
        if (inBlock && !line.empty() && line[0] == '[') break;
        if (!inBlock) continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq >= 63) continue;
        std::string_view before = line.substr(0, eq);
        while (!before.empty() && (before.back() == ' ' || before.back() == '\t')) before.remove_suffix(1);
        const size_t sp = before.find_last_of(" \t");
        const std::string_view key = sp == std::string_view::npos ? before : before.substr(sp + 1);
        const auto first = before.find_first_not_of(" \t");
        if (first == std::string_view::npos || before.substr(first).starts_with("//") || before[first] == ';' || before[first] == '#') continue;
        if (key.empty() || !seen.insert(key).second) continue;
        const std::string rest(line.substr(eq + 1));
        if (key == "Monitor") { cfg.monitor = stringValue(rest); continue; }
        if (key == "GpuUuid") { cfg.gpuUuid = stringValue(rest); continue; }
        if (key == "AudioDevice") { cfg.audioDevice = stringValue(rest); continue; }
        const int val = std::atoi(rest.c_str());
        if (key == "ResolutionX" && val > 0) cfg.width = val;
        else if (key == "ResolutionY" && val > 0) cfg.height = val;
        else if (key == "FullScreen" || key == "ResolutionPicked") {
            bool sawTrue = false;   // the game writes "b FullScreen = TRUE"
            for (size_t i = 0; i + 4 <= rest.size() && !sawTrue; ++i)
                sawTrue = (rest[i] | 32) == 't' && (rest[i + 1] | 32) == 'r' && (rest[i + 2] | 32) == 'u' && (rest[i + 3] | 32) == 'e';
            if (key == "FullScreen") { cfg.fullscreenSet = true; cfg.fullscreen = val != 0 || sawTrue; }
            else cfg.picked = val != 0 || sawTrue;
        }
    }
    // The writer leaves out a value equal to its default (a picked 800x600 is the mark alone, a pick of 1024x600 has only ResolutionX): a size key or
    // the mark makes the missing one its default, as CPrefs reads it.
    if (cfg.picked || cfg.width > 0 || cfg.height > 0) { if (cfg.width <= 0) cfg.width = 800; if (cfg.height <= 0) cfg.height = 600; }
    return cfg;
}

// MC2_WIDTH / MC2_HEIGHT override only their own axis and never stop the device, monitor and fullscreen settings from being read.
inline void applySizeOverride(int& width, int& height, const StartupCfg& cfg, int envW, int envH)
{
    if (cfg.width > 0) width = cfg.width;
    if (cfg.height > 0) height = cfg.height;
    if (envW > 0) width = envW;
    if (envH > 0) height = envH;
}

// Playback device name from options.cfg AudioDevice; read by gos_CreateAudioOn at startup. Empty = the system default.
inline std::string g_audioDevice;

}  // namespace mc2::earlycfg
