#pragma once
// The stock critical-space table: which body location and slot each inventory table index occupies
// (0-15 fixed equipment, 16 jump jet, 17-21 leg crit spaces, 22-71 weapon or ammo spaces).
// Header-only so unit tests exercise the real table; mech_loadout.cpp static_asserts the ids match the engine.
namespace mc2::loadout {
inline constexpr long HEAD = 0, CTORSO = 1, LTORSO = 2, RTORSO = 3, LARM = 4, RARM = 5, LLEG = 6, RLEG = 7;
struct LocationTableEntry {
    bool clearOut;
    long bodyLocation;
    long slotNumber; // starting at zero
};
inline constexpr int kTableSize = 72;
inline constexpr LocationTableEntry kLogisticsTable[kTableSize] = {
    {false, CTORSO, 0},
    {false, CTORSO, 1},
    {false, LARM, 1},
    {false, RARM, 1},
    {false, LLEG, 1},
    {false, RLEG, 1},
    {false, HEAD, 0},
    {false, HEAD, 1},
    {false, LARM, 0},
    {false, RARM, 0},
    {false, LLEG, 0},
    {false, RLEG, 0},
    {false, HEAD, 2},
    {false, HEAD, 3},
    {false, HEAD, 4},
    {false, HEAD, 5},
    {true, LLEG, 3},
    {false, LLEG, 4},
    {false, LLEG, 5},
    {false, RLEG, 3},
    {false, RLEG, 4},
    {false, RLEG, 5},
    {true, LARM, 4},
    {true, LTORSO, 0},
    {true, CTORSO, 2},
    {true, RTORSO, 0},
    {true, RARM, 4},
    {true, LARM, 5},
    {true, LTORSO, 1},
    {true, CTORSO, 3},
    {true, RTORSO, 1},
    {true, RARM, 5},
    {true, LARM, 6},
    {true, LTORSO, 2},
    {true, CTORSO, 4},
    {true, RTORSO, 2},
    {true, RARM, 6},
    {true, LARM, 7},
    {true, LTORSO, 3},
    {true, CTORSO, 5},
    {true, RTORSO, 3},
    {true, RARM, 7},
    {true, LARM, 8},
    {true, LTORSO, 4},
    {true, CTORSO, 6},
    {true, RTORSO, 4},
    {true, RARM, 8},
    {true, LARM, 9},
    {true, LTORSO, 5},
    {true, CTORSO, 7},
    {true, RTORSO, 5},
    {true, RARM, 9},
    {true, LARM, 10},
    {true, LTORSO, 6},
    {true, CTORSO, 8},
    {true, RTORSO, 6},
    {true, RARM, 10},
    {true, LARM, 11},
    {true, LTORSO, 7},
    {true, CTORSO, 9},
    {true, RTORSO, 7},
    {true, RARM, 11},
    {true, LTORSO, 8},
    {true, CTORSO, 10},
    {true, RTORSO, 8},
    {true, LTORSO, 9},
    {true, CTORSO, 11},
    {true, RTORSO, 9},
    {true, LTORSO, 10},
    {true, RTORSO, 10},
    {true, LTORSO, 11},
    {true, RTORSO, 11},
};

// BattleMech::resetComponents mounts a weapon or ammo entry in the location the lab placed it in: first from table index
// kFirstWeaponAmmoSlot, then (when that location is full) from index 0, where only the head's free electronics slots 12-15
// are still empty. This is how many weapon+ammo entries a body location can take, so the lab can refuse what the mission rejects.
inline constexpr int kFirstWeaponAmmoSlot = 17;
inline constexpr int kHeadFreeSlotFirst = 12, kHeadFreeSlotLast = 15;
inline constexpr int weaponAmmoCapacity(long location) {
    int n = 0;
    for (int t = kFirstWeaponAmmoSlot; t < kTableSize; ++t)
        if (kLogisticsTable[t].bodyLocation == location) ++n;
    if (location == HEAD) n += kHeadFreeSlotLast - kHeadFreeSlotFirst + 1;
    return n;
}
}
