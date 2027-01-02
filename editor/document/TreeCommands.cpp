#include "TreeCommands.h"
#include "CommandSupport.h"

#include <algorithm>
#include <unordered_set>

namespace editor::document {
namespace {
std::unexpected<LoadError> refuse(std::string reason) { return std::unexpected(LoadError{"placement", std::move(reason), 0}); }
}

std::expected<EraseCount, LoadError> eraseMany(CommandHistory& history, std::span<const EntityId> ids)
{
    const auto& document = history.document();
    std::unordered_set<std::uint64_t> wanted;
    for (const auto id : ids) wanted.insert(id.value);
    std::unordered_set<std::uint64_t> named;
    for (const auto& objective : document.objectives()) for (const auto& list : objective.entries) for (const auto& entry : list)
        if (entry.reference.status == ReferenceStatus::Resolved && entry.reference.target && wanted.contains(entry.reference.target->value))
            named.insert(entry.reference.target->value);
    EraseCount count;
    std::unordered_set<std::uint64_t> removing;
    const std::vector<std::byte> intact(document.placementBytes().begin(), document.placementBytes().end());
    auto placements = intact;
    std::vector<std::size_t> records;
    for (const auto value : wanted) {
        const auto* entity = document.entity(EntityId{value});
        if (!entity || !entity->packetRecord) return refuse("missing_entity");
        if (named.contains(value)) { ++count.kept; continue; }
        const auto marker = document.markerReference(entity->id);
        if (!marker) return std::unexpected(marker.error());
        if (*marker) return refuse("marker_record");
        removing.insert(value);
        records.push_back(*entity->packetRecord);
    }
    // Against the intact records, once the whole set is known: record numbers only shift once, below.
    for (const auto value : removing)
        if (auto links = updateLinks(document, *document.entity(EntityId{value}), placements, nullptr, &removing); !links)
            return std::unexpected(links.error());
    count.removed = removing.size();
    if (records.empty()) return count;
    std::ranges::sort(records);
    std::vector<std::byte> compact(intact.begin(), intact.begin() + 4);
    for (std::size_t record = 0; 4 + record * 40 < intact.size(); ++record) {
        if (std::ranges::binary_search(records, record)) continue;
        compact.insert(compact.end(), intact.begin() + 4 + record * 40, intact.begin() + 4 + (record + 1) * 40);
    }
    const auto left = static_cast<std::uint32_t>((compact.size() - 4) / 40);
    for (unsigned i = 0; i < 4; ++i) compact[i] = static_cast<std::byte>(left >> (8 * i));
    std::vector<EntityId> kept;
    for (const auto& entity : document.entities()) if (!removing.contains(entity.id.value)) kept.push_back(entity.id);
    if (auto done = history.commitStructure(document.fitBytes(), std::move(compact), kept, "Delete entities"); !done)
        return std::unexpected(done.error());
    return count;
}

std::expected<std::vector<EntityId>, LoadError> insertMany(CommandHistory& history,
    std::span<const BuildingPlacement> buildings)
{
    if (buildings.empty()) return std::vector<EntityId>{};
    const auto& document = history.document();
    const auto records = static_cast<std::size_t>(std::ranges::count_if(document.entities(),
        [](const Entity& e) { return e.packetRecord.has_value(); }));
    auto fit = document.fitBytes();
    std::vector<std::byte> placements(document.placementBytes().begin(), document.placementBytes().end());
    for (std::size_t i = 0; i < buildings.size(); ++i)
        if (auto added = appendBuilding(fit, placements, records + i, buildings[i]); !added)
            return refuse("item_" + std::to_string(i + 1) + ":" + added.error().reason);
    std::vector<EntityId> all;
    for (const auto& entity : document.entities()) all.push_back(entity.id);
    all.insert(all.begin() + static_cast<std::ptrdiff_t>(records), buildings.size(), EntityId{0});
    auto applied = history.commitStructureInserting(std::move(fit), std::move(placements), std::move(all), "Place buildings");
    if (!applied) return std::unexpected(applied.error());
    return std::vector<EntityId>(applied->begin() + static_cast<std::ptrdiff_t>(records),
        applied->begin() + static_cast<std::ptrdiff_t>(records + buildings.size()));
}
}
