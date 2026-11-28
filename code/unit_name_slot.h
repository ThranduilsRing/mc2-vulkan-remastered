#pragma once
// A display name for a unit whose own string-table slot is a placeholder. Hover labels and help headers
// print a unit by string ID, so the resolved name gets an ID of its own that cLoadString answers.
#include <string_view>

namespace mc2::names {

// The slot itself when it carries a name, otherwise a runtime ID for `fallback`; the slot unchanged when
// there is no fallback either.
int slotOrFallback(int slot, std::string_view fallback);

} // namespace mc2::names
