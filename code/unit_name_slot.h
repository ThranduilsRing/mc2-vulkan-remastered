#pragma once
// A display name for a unit whose own string-table slot is a placeholder. Hover labels and help headers
// print a unit by string ID, so the resolved name gets an ID of its own that cLoadString answers.
#include <string_view>

namespace mc2::names {

// Runtime name IDs sit above every string-table ID and are valid for this session only: never save one.
constexpr unsigned int kRuntimeNameBase = 0x7F000000u;
inline bool isRuntimeNameId(long id) { return static_cast<unsigned long>(id) >= kRuntimeNameBase; }

// The slot itself when it carries a name, otherwise a runtime ID for `fallback`; the slot unchanged when
// there is no fallback either.
int slotOrFallback(int slot, std::string_view fallback);

// The label ID for a unit: its authored slot, or `name` when that slot is missing (negative) or names
// nothing. A save written before slots and labels were split holds a runtime ID; it labels by `name`.
int displaySlot(int savedSlot, std::string_view name);

// The label ID for a building, gate or turret: its authored name slot (a FIT value below the table base is
// relative to it), or a type-based runtime name ("Wall", else `classLabel`) when the slot names nothing.
int objectNameSlot(long typeNameId, std::string_view appearanceName, std::string_view classLabel);

} // namespace mc2::names
