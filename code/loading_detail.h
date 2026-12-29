#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mc2::loaddetail {

inline std::string goalKey(std::string_view mission) {
    std::string key(mission);
    if (key.size() > 4 && key.compare(key.size() - 4, 4, ".fit") == 0) key.resize(key.size() - 4);
    for (char& c : key)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return key;
}

inline std::string& cachedGoalsMission() { static std::string key; return key; }
inline std::vector<std::string>& cachedGoalLines() { static std::vector<std::string> goals; return goals; }

inline void setGoals(std::string_view mission, std::vector<std::string> goals) {
    cachedGoalsMission() = goalKey(mission);
    cachedGoalLines() = std::move(goals);
}

inline const std::vector<std::string>& goalsFor(std::string_view mission) {
    static const std::vector<std::string> none;
    const std::string key = goalKey(mission);
    return !key.empty() && key == cachedGoalsMission() ? cachedGoalLines() : none;
}

// Visible goals (active, not hidden triggers), primary objectives first in their list order, then the rest.
template <class Objectives>
inline void cacheGoalsFrom(const Objectives& objectives, std::string_view mission) {
    std::vector<std::string> primary, secondary;
    for (auto* objective : objectives) {
        if (!objective || objective->IsHiddenTrigger() || !objective->IsActive()) continue;
        (objective->Priority() == 1 ? primary : secondary).push_back(objective->LocalizedDescription());
    }
    primary.insert(primary.end(), std::make_move_iterator(secondary.begin()), std::make_move_iterator(secondary.end()));
    setGoals(mission, std::move(primary));
}

// The panel stays up from the wrapper's begin until its doors have opened; the load phase can go empty first.
inline bool goalPanelUp(bool phaseActive, bool doorsOpen) { return phaseActive || !doorsOpen; }

// About 2x the old label-height/3 detail size; both terms scale with the fitted resolution (the UI font snaps to 10 px at 1280x800, 22 px at 1920x1080).
inline int goalTextSize(float labelHeightPx, float scaleY) {
    const float old = labelHeightPx * scaleY / 3.f;
    return std::max(1, static_cast<int>(old * 2.f + 0.5f));
}

// Free width of the black panel: between the inner edges of the left and right door columns.
inline float panelFreeWidth(float leftInner, float rightInner) { return rightInner > leftInner ? rightInner - leftInner : 0.f; }

// Percent right beside the LOADING label only while a real load is in progress (0 and 100 show nothing).
inline std::string loadingLabelWithProgress(std::string_view label, float progress) {
    std::string out(label);
    if (progress > 0.f && progress < 100.f) {
        char percent[16];
        std::snprintf(percent, sizeof(percent), " %d%%", static_cast<int>(progress));
        out += percent;
    }
    return out;
}

// The LOADING label stays on its black panel while the doors slide: no door-animation offset moves it.
inline int loadingLabelTop(int labelY, int screenHeight, int lineHeight) {
    return std::min(labelY, screenHeight - 2 * lineHeight);
}

// One goal per "- goal" item, wrapped, then cut to `room` lines; a cut line or dropped goal ends with "...".
template <class Wrap, class Elide>
inline std::vector<std::string> layoutGoalLines(const std::vector<std::string>& goals, std::size_t room, Wrap&& wrap, Elide&& elide) {
    std::vector<std::string> out;
    for (const std::string& goal : goals) {
        std::vector<std::string> lines = wrap("- " + goal);
        out.insert(out.end(), lines.begin(), lines.end());
    }
    const bool cut = out.size() > room;
    if (cut) out.resize(room);
    if (out.empty()) return out;
    if (cut) out.back() = elide(out.back(), true);
    else for (std::string& line : out) line = elide(line, false);
    return out;
}

struct Info {
    std::string_view stage;                      // display label of the load phase; empty = none
    std::string_view mission;                    // mission name shown with the plain Mission label; empty = none
    std::string_view status;                     // player-language line for the step in progress (mc2::load::statusText); empty = none
    std::string_view preset = "Custom";
    bool hasProgress = false;                    // the coarse 0..100 load percent is known
    float progress = 0.f;
    std::uint64_t ramUsed = 0, ramTotal = 0;     // system RAM, bytes; a zero total = unavailable
    std::int64_t vramUsed = -1, vramBudget = -1; // bytes; negative = unavailable
    int width = 0, height = 0;                   // render resolution
    int quality = 2, shadows = 2, textures = 3, antiAliasing = 1; // option levels
};

inline constexpr const char* kQuality[] = {"Potato", "Low", "High"};
inline constexpr const char* kShadows[] = {"Potato", "Medium", "High"};
inline constexpr const char* kTextures[] = {"Low", "Medium", "High", "Ultra"};
inline constexpr const char* kAntiAliasing[] = {"Off", "SMAA 1x", "FXAA", "CMAA2", "FSR 3.1"};

template <std::size_t N>
inline std::string pick(int level, const char* const (&names)[N]) {
    return names[level >= 0 && level < static_cast<int>(N) ? level : 0];
}

inline std::string gib(std::int64_t bytes) {
    char text[24];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / 1073741824.0);
    return text;
}

// Five lines: stage, RAM, VRAM, resolution/preset and graphics options.
inline std::string format(const Info& i) {
    const bool plainStage = i.stage.empty() || i.stage == "Mission";
    std::string out = plainStage && !i.mission.empty()
        ? "Mission: " + std::string(i.mission)
        : (i.stage.empty() ? "Mission" : std::string(i.stage));
    if (i.hasProgress) {
        const float clamped = i.progress < 0.f ? 0.f : i.progress > 100.f ? 100.f : i.progress;
        char percent[16];
        std::snprintf(percent, sizeof(percent), " %d%%", static_cast<int>(clamped));
        out += percent;
    }
    out += "\nRAM   ";
    if (i.ramTotal) out += gib(static_cast<std::int64_t>(i.ramUsed)) + " / " + gib(static_cast<std::int64_t>(i.ramTotal)) + " GB";
    else out += "n/a";
    out += "\nVRAM  ";
    if (i.vramUsed >= 0 && i.vramBudget > 0) out += gib(i.vramUsed) + " / " + gib(i.vramBudget) + " GB";
    else out += "n/a";
    out += "\n";
    if (i.width > 0 && i.height > 0) {
        char resolution[32];
        std::snprintf(resolution, sizeof(resolution), "%dx%d  ", i.width, i.height);
        out += resolution;
    }
    out += "Preset " + std::string(i.preset) + "\nQuality " + pick(i.quality, kQuality) + "  Shadows " + pick(i.shadows, kShadows) +
           "  Textures " + pick(i.textures, kTextures) + "  AA " + pick(i.antiAliasing, kAntiAliasing);
    if (!i.status.empty()) out += "\n" + std::string(i.status);   // last, so nothing above moves when it appears
    return out;
}
} // namespace mc2::loaddetail
