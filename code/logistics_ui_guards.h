// code/logistics_ui_guards.h
//
// HIGH-1219 logistics UI UB: fixed arrays vs component counts, uninitialised buffers, signed sentinels.
// Pure helpers so the bounds rules are proven offline (tests/unit/test_logistics_ui_ub_guards.cpp).
#pragma once

#include <algorithm>

namespace mc2::logistics_ui {

// getAllComponents / getVehicles / getHelicopters return NEED_BIGGER_ARRAY and leave the FULL count in the
// in/out argument when the array was too small; only the first `capacity` slots were written.
inline int clampListCount(int reportedCount, int capacity)
{
    return std::max(0, std::min(reportedCount, capacity));
}

// Equipment slot bytes: 255 means "none". Stored in a plain `char` (signed on MSVC) the sentinel becomes -1 and
// `!= 255` never matches, so inventory[-1] is read. The byte must be held and compared as unsigned.
inline bool equipmentSlotPresent(int slotByte)
{
    return static_cast<unsigned char>(slotByte) != 255u;
}

// compbas.csv Ammo[] scratch table: index must be a row counter / Ammo column inside 0..capacity-1.
inline bool ammoIndexValid(long index, int capacity)
{
    return index >= 0 && index < capacity;
}

} // namespace mc2::logistics_ui
