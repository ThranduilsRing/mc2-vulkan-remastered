#pragma once
// One result record for every side of a battle, read from end-of-run roster state only.
#include <algorithm>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::battle_result {

struct UnitState {
    int team, commander;
    bool exists, disabled, destroyed;
    float strength;
};

struct Side {
    int team, commander, units, lost, left;
    float strengthLeft;
};

// Armor left as a fraction; a unit with no armor to lose counts whole.
inline float armorFraction(float cur, float max) {
    return max > 0.0f ? std::clamp(cur / max, 0.0f, 1.0f) : 1.0f;
}

// A unit that is gone, disabled or destroyed is lost; only units left add strength.
inline std::vector<Side> sides(std::span<const UnitState> units) {
    std::vector<Side> rows;
    for (const auto& unit : units) {
        auto row = std::ranges::find_if(rows, [&](const Side& s) { return s.team == unit.team && s.commander == unit.commander; });
        if (row == rows.end()) row = rows.insert(rows.end(), Side{unit.team, unit.commander, 0, 0, 0, 0.0f});
        ++row->units;
        if (!unit.exists || unit.disabled || unit.destroyed) {
            ++row->lost;
        } else {
            ++row->left;
            row->strengthLeft += unit.strength;
        }
    }
    std::ranges::sort(rows, [](const Side& a, const Side& b) {
        return a.team != b.team ? a.team < b.team : a.commander < b.commander;
    });
    return rows;
}

// std::format without a locale argument is locale-independent, so the text is the same on every machine.
inline std::string line(std::string_view mission, unsigned seed, double time, int result, std::span<const Side> rows) {
    std::string text = std::format("[BATTLE_RESULT v1] mission={} seed={} time={:.2f} result={} sides=", mission, seed, time, result);
    bool first = true;
    for (const auto& s : rows) {
        if (!first) text += ',';
        first = false;
        text += std::format("{}:{}:{}:{}:{}:{:.1f}", s.team, s.commander, s.units, s.lost, s.left, s.strengthLeft);
    }
    return text;
}

}  // namespace mc2::battle_result
