// Registered names for tools that write child-process gate settings.
#pragma once
#include "gate.h"

namespace mc2::gate {
template <Name n>
[[nodiscard]] consteval const char* name() noexcept {
    return detail::kEntry<n>.name.data();
}
}
