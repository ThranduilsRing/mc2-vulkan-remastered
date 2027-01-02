#pragma once
#include "MissionDocument.h"

namespace editor::document {
// Control-building links a moved or erased record must keep: rewrites the linked records in `placements`, or rejects.
// `move` null = the record is being erased.
std::expected<void, LoadError> updateLinks(const MissionDocument& doc, const Entity& entity,
    std::vector<std::byte>& placements, const Transform* move);
// Validates one building and appends its record (and marker block) to `fit` and `placements`; `count` is the number of
// records before it. Rejects as insertBuilding does; on a reject the two buffers are not to be used.
std::expected<void, LoadError> appendBuilding(std::string& fit, std::vector<std::byte>& placements,
    std::size_t count, const BuildingPlacement& building);
}
