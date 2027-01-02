// Mission systems with an optional block in the in-mission save, described by rows in mission_systems.inc.
// A system adds a row and a record in mission_systems.cpp; Mission::save and the load do not change.
#pragma once

#include "save_sections.h"

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace mc2::systems {

using Bytes = mc2::save::Bytes;

// Constant data; every pointer may be null.
struct MissionSystem {
    const char* name;
    std::uint32_t tag, version;                 // tag 0 = no save block
    Bytes (*save)();                            // empty bytes = nothing to write
    void (*fresh)();                            // the state a mission start (and a load without the block) gives
    bool (*restore)(std::span<const std::uint8_t>, std::uint32_t version);  // false = payload refused, state untouched
    const char* rejectName;
};

using Rows = std::span<const MissionSystem* const>;

Rows all();

inline void writeBlocks(mc2::save::SectionContainer& sections, Rows rows) {
    for (const auto* row : rows) {
        if (!row->save || !row->tag) continue;
        if (auto bytes = row->save(); !bytes.empty()) sections.add(row->tag, row->version, false, std::move(bytes));
    }
}

template<class Reject>
void readBlocks(const mc2::save::SectionContainer& sections, Rows rows, Reject&& reject) {
    for (const auto* row : rows) {
        if (row->fresh) row->fresh();
        if (!row->tag || !row->restore) continue;
        if (const auto* block = sections.find(row->tag))
            if (!row->restore(block->payload, block->version)) reject(std::string_view(row->rejectName ? row->rejectName : row->name));
    }
}

} // namespace mc2::systems
