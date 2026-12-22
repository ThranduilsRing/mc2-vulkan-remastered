#pragma once
#include <cstdint>

namespace mc2::target_priority {
inline constexpr std::int32_t armedBit = 128;

// Only MOVER/GAMEOBJECT contact criteria use this rule, never BUILDING
// alignment (-1). Old saves added armedBit on every scan. Explicit ARMED
// in a mod script now means prefer armed, with the script's criteria as fallback.
constexpr std::int32_t baseCriteria(std::int32_t stored) {
    return stored & (armedBit - 1);
}
constexpr std::int32_t armedCriteria(std::int32_t stored) {
    return baseCriteria(stored) | armedBit;
}
constexpr bool bayServes(bool isMech, bool isMechBay) {
    return isMech == isMechBay;
}
} // namespace mc2::target_priority
