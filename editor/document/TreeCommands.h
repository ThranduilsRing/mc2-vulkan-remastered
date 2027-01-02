#pragma once
#include "CommandHistory.h"

namespace editor::document {
struct EraseCount { std::size_t removed{}, kept{}; };

// Removes many placement records (trees) as ONE history step. A record an objective names stays and is counted in
// `kept`; a record with a marker block, a missing id or a unit record, or one a surviving record is linked to, refuses the
// whole call. An empty list or nothing removable adds no step.
std::expected<EraseCount, LoadError> eraseMany(CommandHistory& history, std::span<const EntityId> ids);

// Appends many buildings as ONE history step and returns their ids in the order given. Each item gets the checks of
// insertBuilding, the count limit applies to the whole batch, and any refusal changes nothing: the error's reason starts
// with `item_<n>:` (1-based).
std::expected<std::vector<EntityId>, LoadError> insertMany(CommandHistory& history,
    std::span<const BuildingPlacement> buildings);
}
