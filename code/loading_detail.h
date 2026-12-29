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

// Mission name and goals read at about 1.75x the detail text, scaling with resolution and clamped to the UI font range.
inline int goalFontSize(int detailSize) {
    return std::clamp(static_cast<int>(static_cast<float>(detailSize) * 1.75f + 0.5f), 8, 48);
}

inline int minGoalFontSize(int detailSize) {
    return std::clamp(static_cast<int>(static_cast<float>(detailSize) * 1.25f + 0.5f), 8, 48);
}

// Largest goal text size in [1.25x, 1.75x] detailSize whose lines fit availableHeight; 0 when even 1.25x does not.
template <class LinesAt>
inline int goalFontSizeToFit(int detailSize, float availableHeight, LinesAt linesAt) {
    if (availableHeight <= 0.f) return 0;
    const int low = minGoalFontSize(detailSize);
    const int high = goalFontSize(detailSize);
    for (int size = high; size >= low; --size) {
        const std::size_t fit = static_cast<std::size_t>(availableHeight / (static_cast<float>(size) * 1.3f));
        if (linesAt(size) <= fit) return size;
    }
    return 0;
}

inline std::string goalText(std::string_view goal) {
    const bool numbered = !goal.empty() && goal.front() >= '0' && goal.front() <= '9';
    return numbered ? std::string(goal) : "- " + std::string(goal);
}

inline std::string goalCutSuffix(std::size_t omitted) {
    return omitted > 0 ? "... +" + std::to_string(omitted) + " more" : "...";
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
