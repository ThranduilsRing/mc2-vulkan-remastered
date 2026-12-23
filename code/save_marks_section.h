// Save v2 MRK1 section: two marks of a unit that its own record never carried, by object number (GameObject handle).
//   identified - the player has seen this enemy, so it stays a model and not a sensor icon (DisplayContactHold::modelSeen). lastDetected goes
//                with it: it decides when a unit that left the sensors is forgotten, so the mark ends at the same time as without the save.
//   salvaged   - the unit changed teams in this mission (GameObjectManager::tradeMover).
// Pure value codec (no engine types); capture is in saveload.cpp, apply in saveload_load.cpp. Optional section: absent means no marks, a mission
// without marks writes no section, and an older build drops it.
#pragma once

#include "save_archive.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace mc2::save {

inline constexpr std::uint32_t marksSectionVersion = 1;
inline constexpr std::uint32_t marksMaxEntries = 4096;
inline constexpr std::uint8_t markIdentified = 1;
inline constexpr std::uint8_t markSalvaged = 2;

struct UnitMark {
    std::uint32_t handle = 0;   // object number, 1..maxObjects
    std::uint8_t marks = 0;     // markIdentified | markSalvaged
    float lastDetected = 0.0f;  // scenario time of the last sensor contact; 0 when not identified
    bool operator==(const UnitMark&) const = default;
};

inline Bytes encodeMarksSection(std::vector<UnitMark> units) {
    if (units.empty()) return {};
    Archive a;
    a.sequence(units, marksMaxEntries, [](Archive& s, UnitMark& u) { s(u.handle, u.marks, u.lastDetected); });
    return a.good() ? a.bytes() : Bytes{};
}

// Version, bytes and ranges in one step; nullopt means the loader logs one reject and every unit stays unmarked.
// Object numbers ascend strictly, so a unit cannot be named twice and equal state gives equal bytes.
inline std::optional<std::vector<UnitMark>> decodeMarksSection(std::uint32_t version, std::span<const std::uint8_t> bytes, std::uint32_t maxHandle) {
    if (version != marksSectionVersion) return std::nullopt;
    Archive a(bytes);
    std::vector<UnitMark> units;
    a.sequence(units, marksMaxEntries, [](Archive& s, UnitMark& u) { s(u.handle, u.marks, u.lastDetected); });
    if (!a.finish()) return std::nullopt;
    std::uint32_t previous = 0;
    for (const auto& u : units) {
        if (u.handle <= previous || u.handle > maxHandle) return std::nullopt;
        if (u.marks == 0 || u.marks > (markIdentified | markSalvaged) || !std::isfinite(u.lastDetected)) return std::nullopt;
        previous = u.handle;
    }
    return units;
}

} // namespace mc2::save
