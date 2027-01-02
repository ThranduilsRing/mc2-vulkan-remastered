#pragma once
#include "MissionDocument.h"
#include <unordered_set>

namespace editor::document {
// Control-building links a moved or erased record must keep: rewrites the linked records in `placements`, or rejects.
// `move` null = the record is being erased; records in `removed` go with it and need no link upkeep.
std::expected<void, LoadError> updateLinks(const MissionDocument& doc, const Entity& entity,
    std::vector<std::byte>& placements, const Transform* move, const std::unordered_set<std::uint64_t>* removed = nullptr);
// Validates one building and appends its record (and marker block) to `fit` and `placements`; `count` is the number of
// records before it. Rejects as insertBuilding does; on a reject the two buffers are not to be used.
std::expected<void, LoadError> appendBuilding(std::string& fit, std::vector<std::byte>& placements,
    std::size_t count, const BuildingPlacement& building);
}
