#pragma once
#include "MissionDocument.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace editor::document {

struct Fault {
    enum class Kind { error, warning } kind{};
    std::string sentence;
    std::optional<EntityId> entity;
    std::optional<NodeId> objective;
    std::optional<std::array<double, 2>> place;
};

// Row and column of the map cell at a world position, in the float arithmetic of the game; empty = off the map.
inline std::optional<std::array<std::uint32_t, 2>> cellRowCol(std::size_t terrainSide, const std::array<double, 3>& position)
{
    const float half = static_cast<float>(terrainSide) * 64.0f;
    const float row = (half - static_cast<float>(position[1])) * (3.0f / 128.0f);
    const float col = (half + static_cast<float>(position[0])) * (3.0f / 128.0f);
    const float side = static_cast<float>(terrainSide * 3);
    if (!(row >= 0 && col >= 0 && row < side && col < side)) return {};
    return std::array{static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(col)};
}
// The map cell as packed in a packet-1 parent link: (row << 16) | column; 0 = outside the map.
// One rule, one place: EntityCommands.cpp updateLinks has its own copy and must switch to this one.
inline std::uint32_t cellOf(std::size_t terrainSide, const std::array<double, 3>& position)
{
    const auto cell = cellRowCol(terrainSide, position);
    return cell ? ((*cell)[0] << 16) | (*cell)[1] : 0;
}

namespace check_detail {
inline std::optional<double> number(const Field* field)
{
    if (!field || field->value.size() != 1) return {};
    if (const auto* real = std::get_if<double>(&field->value[0])) return *real;
    if (const auto* integer = std::get_if<std::int64_t>(&field->value[0])) return static_cast<double>(*integer);
    return {};
}
inline bool isUnit(const Entity& entity) { return !entity.packetRecord.has_value(); }

inline void objectiveTargets(const MissionDocument& doc, std::vector<Fault>& out)
{
    for (const auto& objective : doc.objectives()) {
        for (const auto& list : objective.entries) for (const auto& entry : list) {
            const auto* species = std::get_if<ConditionSpecies>(&entry.species);
            if (!species) continue;
            const auto& schema = conditionSchema();
            const auto spec = std::ranges::find(schema, *species, &ConditionSpec::species);
            const bool needs = spec != schema.end() && spec->reference;
            const bool gone = entry.reference.status == ReferenceStatus::Missing || entry.reference.status == ReferenceStatus::Ambiguous;
            const bool absent = needs && entry.reference.kind == ReferenceKind::none;
            if (!gone && !absent) continue;
            out.push_back({Fault::Kind::error,
                std::format("Team {} objective {} has a condition without a target: pick one or delete the condition.",
                    objective.team, objective.exportedIndex + 1),
                {}, objective.section, {}});
        }
    }
}

inline void missingController(const MissionDocument& doc, std::vector<Fault>& out)
{
    for (const auto& building : doc.entities()) {
        const auto parent = doc.parentCell(building.id);
        if (!parent) continue;
        const std::uint32_t packed = ((*parent)[0] << 16) | (*parent)[1];
        const bool found = std::ranges::any_of(doc.entities(), [&](const Entity& other) {
            return other.packetRecord && other.id != building.id && cellOf(doc.terrainSide(), other.position) == packed;
        });
        if (found) continue;
        out.push_back({Fault::Kind::error,
            "A building is linked to a controller that is gone: move a building into its cell or unlink it.",
            building.id, {}, std::array{building.position[0], building.position[1]}});
    }
}

inline void offMap(const MissionDocument& doc, std::vector<Fault>& out)
{
    for (const auto& unit : doc.entities()) {
        if (!isUnit(unit)) continue;
        if (cellRowCol(doc.terrainSide(), unit.position)) continue;
        out.push_back({Fault::Kind::error, "A unit stands off the map: move it onto the ground.",
            unit.id, {}, std::array{unit.position[0], unit.position[1]}});
    }
}

inline void underWater(const MissionDocument& doc, std::vector<Fault>& out)
{
    const auto level = number(doc.find("Water", "Elevation"));
    if (!level || doc.terrainSide() == 0) return;
    const double side = static_cast<double>(doc.terrainSide()), half = side * 64.0;
    for (const auto& unit : doc.entities()) {
        if (!isUnit(unit)) continue;
        const double col = std::floor((half + unit.position[0]) / 128.0), row = std::floor((half - unit.position[1]) / 128.0);
        if (col < 0 || row < 0 || col >= side || row >= side) continue;
        const auto index = static_cast<std::size_t>(row) * doc.terrainSide() + static_cast<std::size_t>(col);
        if (index >= doc.terrain().size() || doc.terrain()[index].elevation >= *level) continue;
        out.push_back({Fault::Kind::warning, "A unit stands under water: move it to dry ground unless it can hover.",
            unit.id, {}, std::array{unit.position[0], unit.position[1]}});
    }
}

inline bool playerPart(const MissionDocument& doc, const Entity& unit)
{
    if (!unit.section) return false;
    const auto* flag = doc.find(*unit.section, "PlayerPart");
    return flag && flag->value.size() == 1 && std::holds_alternative<bool>(flag->value[0]) && std::get<bool>(flag->value[0]);
}

inline void playerTeam(const MissionDocument& doc, std::vector<Fault>& out)
{
    for (const auto& unit : doc.entities()) {
        if (!isUnit(unit) || !playerPart(doc, unit)) continue;
        const auto commander = number(doc.find(*unit.section, "CommanderID")).value_or(0);
        const auto team = number(doc.find("Player" + std::to_string(static_cast<long long>(commander)), "DefaultTeam"));
        if (team && *team >= 0 && *team < 8 && *team == std::floor(*team)) continue;
        out.push_back({Fault::Kind::error,
            "A player unit has no valid team: set the player's DefaultTeam to 0 through 7.",
            unit.id, {}, std::array{unit.position[0], unit.position[1]}});
    }
}

inline void noPlayerUnit(const MissionDocument& doc, std::vector<Fault>& out)
{
    const bool any = std::ranges::any_of(doc.entities(), [&](const Entity& e) { return isUnit(e) && playerPart(doc, e); });
    if (!any) out.push_back({Fault::Kind::error, "Nobody can play this mission: no unit belongs to a player.", {}, {}, {}});
}

inline void staleMovement(const MissionDocument& doc, std::vector<Fault>& out)
{
    if (doc.needsMapRebuild())
        out.push_back({Fault::Kind::warning,
            "The path grid and small map still show the old ground and placements: save and reopen the mission to rebuild them.",
            {}, {}, {}});
}
}

// Pure: reads the document only. Same input gives the same list: rule order, then document order.
inline std::vector<Fault> checkMission(const MissionDocument& doc)
{
    std::vector<Fault> faults;
    check_detail::objectiveTargets(doc, faults);
    check_detail::missingController(doc, faults);
    check_detail::offMap(doc, faults);
    check_detail::underWater(doc, faults);
    check_detail::playerTeam(doc, faults);
    check_detail::noPlayerUnit(doc, faults);
    check_detail::staleMovement(doc, faults);
    return faults;
}

}
