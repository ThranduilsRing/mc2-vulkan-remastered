#pragma once
// Pure range checks for values read from mech/vehicle profiles and system.cfg.
#include <cmath>

namespace mc2::mech_load {

inline constexpr int kInventoryCapacity = 72;   // == MAX_MOVER_INVENTORY_ITEMS (mover.h)
inline constexpr long kMaxFastFiles = 256;

// Declared NumOther+NumWeapons+NumAmmo must fit the fixed inventory[] array.
constexpr bool inventoryCountsFit(int numOther, int numWeapons, int numAmmo)
{
    return numOther + numWeapons + numAmmo <= kInventoryCapacity;
}

// A chassis CSV pass may only write inventory[next] while next is inside the array.
constexpr bool inventorySlotAvailable(long next)
{
    return next >= 0 && next < kInventoryCapacity;
}

// A critical-space byte is usable when it is below the populated count; 255 and anything else is "empty".
constexpr unsigned char critSpaceInventoryId(unsigned char raw, int populated)
{
    return raw < populated && raw < kInventoryCapacity ? raw : static_cast<unsigned char>(255);
}

// cur/max armor ratio; a location with no armor (max <= 0) counts as undamaged, never 0/0.
inline float armorRatio(float cur, float max)
{
    return max > 0.0f ? cur / max : 1.0f;
}

// NumFastFiles from system.cfg: 0 .. kMaxFastFiles; anything else (negative, huge) means none.
constexpr long sanitizeFastFileCount(long n)
{
    return n > 0 && n <= kMaxFastFiles ? n : 0;
}

} // namespace mc2::mech_load
