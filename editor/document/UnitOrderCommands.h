#pragma once
#include "CommandHistory.h"

#include <array>

namespace editor::document {
// One unit's primary order as the game reads it from the Warrior's `Brain { }` block (code/brain_missionfit_oporbd.h).
struct UnitOrder {
    enum class Kind { none, patrol, guard, sentry } kind{Kind::none};
    bool loop{};
    std::vector<std::array<double, 2>> points;     // patrol only, x then y
    std::optional<double> engageRadius;            // unset leaves the block's value alone
    std::optional<bool> returnToPost;              // unset leaves the block's value alone
    bool operator==(const UnitOrder&) const = default;
};
// The reader keeps at most this many waypoints per order (kMissionFitMaxWaypoints).
inline constexpr std::size_t unitOrderMaxPoints = 8;

// Writes, replaces or (kind none) clears the PrimaryOPORD of the unit's Warrior and the switches that go with it. The
// rest of the Brain block, a legacy scalar Brain, and every other byte stay as they are. One history step.
std::expected<void, LoadError> setUnitOrder(CommandHistory& history, EntityId unit, const UnitOrder& order);
// Reads the primary order back, also from a hand-written block; empty when there is none or its type is not one of ours.
std::optional<UnitOrder> unitOrder(const MissionDocument& document, EntityId unit);
// The Part keys of setPatrolPath (old editor, reopen) and the order of the Warriors, in one history step.
std::expected<void, LoadError> setPatrolAndOrder(CommandHistory& history, std::span<const EntityId> units,
    std::optional<PatrolPath> path, const UnitOrder& order);

// Part-key half of setPatrolPath on a FIT text; defined in BrainPathCommands.cpp. `changed` tells whether it edited.
std::expected<std::string, LoadError> patrolPathFit(const MissionDocument& document, std::string fit,
    std::span<const EntityId> units, const std::optional<PatrolPath>& path, bool& changed);
}
