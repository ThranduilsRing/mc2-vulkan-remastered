#pragma once
#include "MissionDocument.h"

namespace editor::document {
// Control-building links a moved or erased record must keep: rewrites the linked records in `placements`, or rejects.
// `move` null = the record is being erased.
std::expected<void, LoadError> updateLinks(const MissionDocument& doc, const Entity& entity,
    std::vector<std::byte>& placements, const Transform* move);
}
