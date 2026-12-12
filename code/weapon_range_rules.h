// code/weapon_range_rules.h -- per weapon class Short / Medium / Long ranges for the Advanced rules (real meters, not a percent).
//
// WHAT: the weapon classes a player can tune (Laser, PPC, LRM, SRM, Streak, Autocannon, Gauss, Machine gun, Cannon, Flamer), the master IDs
// each covers, the limits of a value, and the pure maths that turns a class's chosen Short / Medium / Long maximum reach into the
// [min, max] firing window a weapon uses. Standard library only; unit-tested by tests/unit/test_game_rules.cpp.
// WHY: stock MC2 has ONE gamesys.fit [WeaponRanges] window per band (Short / Medium / Long) and every weapon points at one band through
// the compbas Range column, so "the range of a laser" is whatever band it sits in. A class override replaces the band's maximum reach
// for the weapons of that class only; the band's minimum range scales with it (min * newMax / stockMax), and 0 means "not overridden:
// the gamesys.fit value". At all zeros every function here returns the stock window, bit for bit.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <initializer_list>
#include <string_view>

namespace mc2::rules {

inline constexpr int kRangeClassCount = 10;
inline constexpr int kRangeBands = 3;   // Short, Medium, Long: WEAPON_RANGE_SHORT / MEDIUM / LONG
inline constexpr int kRangeSlots = kRangeClassCount * kRangeBands;
// A custom maximum reach, in meters (the unit the mech lab shows). 0 = stock.
inline constexpr long kRangeMin = 10, kRangeMax = 600, kRangeStep = 5;

inline constexpr std::string_view kRangeClassKeys[kRangeClassCount]   = {"Laser", "PPC", "LRM", "SRM", "Streak", "Autocannon", "Gauss", "MachineGun", "Cannon", "Flamer"};
inline constexpr std::string_view kRangeClassLabels[kRangeClassCount] = {"Laser", "PPC", "LRM", "SRM", "Streak SRM", "Autocannon", "Gauss rifle", "Machine gun", "Cannon", "Flamer"};
// What each class covers, shown beside the row.
inline constexpr std::string_view kRangeClassHelp[kRangeClassCount] = {
    "lasers, pulse and ER lasers", "PPC and ER PPC", "LRM racks", "SRM packs", "Streak SRM packs", "autocannons, ultras and LBX",
    "Gauss rifles and the Rail Gun", "machine guns and the MG array", "Long Tom and Thunderbolt missiles", "flamer array"};
inline constexpr std::string_view kRangeBandKeys[kRangeBands]   = {"Short", "Medium", "Long"};
inline constexpr std::string_view kRangeBandLabels[kRangeBands] = {"Short", "Medium", "Long"};

using RangeValues = std::array<long, kRangeSlots>;   // class * 3 + band; 0 = stock

constexpr int rangeSlot(int cls, int band) { return cls * kRangeBands + band; }

namespace detail {
struct ClassTable {
    signed char of[256]{};
    constexpr ClassTable() {
        for (auto& c : of) c = -1;
        const auto put = [this](int cls, std::initializer_list<int> ids) { for (int id : ids) of[id] = static_cast<signed char>(cls); };
        // The stock table plus the rows the magic-ballistic-weapons mod (opt-in since 12-11; was on by default) puts back (98, 105, 107, 116-118,
        // 121, 122, 126, 131-134, 136, 148); the Anti-Missile Systems (106, 115) have no range band.
        put(0, {139, 140, 141, 142, 143, 144, 147, 148, 150, 151, 152, 153, 156});   // lasers
        put(1, {145, 146, 154});                                                     // PPC, ER PPC
        put(2, {120, 121, 122, 123, 130, 131, 132});                                 // LRM racks
        put(3, {124, 133, 134});                                                     // SRM packs
        put(4, {125, 135, 136});                                                     // Streak SRM
        put(5, {100, 101, 102, 103, 107, 108, 109, 110, 111, 112, 116, 117, 118});   // autocannons, ultras, LBX
        put(6, {98, 99, 104, 113});                                                  // Gauss and the Rail Gun
        put(7, {105, 114});                                                          // machine guns
        put(8, {126, 160, 161});                                                     // Long Tom, Thunderbolts
        put(9, {155});                                                               // flamer array
    }
};
inline constexpr ClassTable kClassTable{};
}  // namespace detail

// The class of a component master ID (the compbas row number), -1 for anything else (a mod's new weapon keeps its band's stock window).
constexpr int rangeClassOf(long masterId) { return masterId >= 0 && masterId < 256 ? detail::kClassTable.of[masterId] : -1; }

// The gamesys.fit [WeaponRanges] windows: per band the minimum and maximum range in meters.
struct StockBands {
    float lo[kRangeBands] = {0.0f, 30.0f, 60.0f};
    float hi[kRangeBands] = {60.0f, 120.0f, 180.0f};
};

constexpr bool rangesAreStock(const RangeValues& r) {
    for (long v : r) if (v != 0) return false;
    return true;
}
constexpr bool rangeClassIsStock(const RangeValues& r, int cls) {
    for (int b = 0; b < kRangeBands; ++b) if (r[rangeSlot(cls, b)] != 0) return false;
    return true;
}

// A stored value is acceptable when it is 0 (stock) or inside [kRangeMin, kRangeMax].
constexpr bool rangeValueValid(long v) { return v == 0 || (v >= kRangeMin && v <= kRangeMax); }

// The three maximum reaches of a class with the stock ones filling every slot left at 0, forced strictly increasing (Short < Medium < Long):
// a hand-edited or stale value that breaks the order is pushed up by one step instead of being refused, so the simulation never sees an
// inverted band.
struct ClassReach { float hi[kRangeBands]; };
constexpr ClassReach resolveClassReach(const RangeValues& r, int cls, const StockBands& stock) {
    ClassReach out{};
    for (int b = 0; b < kRangeBands; ++b) {
        const long v = r[rangeSlot(cls, b)];
        out.hi[b] = v > 0 ? static_cast<float>(v) : stock.hi[b];
    }
    const float step = static_cast<float>(kRangeStep);
    if (rangesAreStock(r) || rangeClassIsStock(r, cls)) return out;
    if (!(out.hi[1] > out.hi[0])) out.hi[1] = out.hi[0] + step;
    if (!(out.hi[2] > out.hi[1])) out.hi[2] = out.hi[1] + step;
    return out;
}

// The [min, max] firing window of `band` for a weapon of master ID `masterId`, in meters. Stock (class unknown, class untouched, band outside
// Short..Long) gives the stock window exactly; otherwise the chosen maximum, and the stock minimum scaled by newMax / stockMax.
struct Window { float lo, hi; };
constexpr Window weaponWindow(const RangeValues& r, long masterId, long band, const StockBands& stock) {
    if (band < 0 || band >= kRangeBands) return {0.0f, 0.0f};
    const int cls = rangeClassOf(masterId);
    if (cls < 0 || rangeClassIsStock(r, cls)) return {stock.lo[band], stock.hi[band]};
    const float hi = resolveClassReach(r, cls, stock).hi[band];
    const float lo = stock.hi[band] > 0.0f ? stock.lo[band] * (hi / stock.hi[band]) : stock.lo[band];
    return {lo, hi};
}

// The maximum reach a class override gives `masterId` in `band`, or -1 when the weapon is not overridden (Battle Value then keeps its profile reach).
constexpr float overriddenReach(const RangeValues& r, long masterId, long band, const StockBands& stock) {
    const int cls = rangeClassOf(masterId);
    if (cls < 0 || band < 0 || band >= kRangeBands || rangeClassIsStock(r, cls)) return -1.0f;
    return resolveClassReach(r, cls, stock).hi[band];
}

// One slot after a player edit, with the neighbours respected: Short stays below Medium and Medium below Long by at least one step, every
// value within [kRangeMin, kRangeMax]; a value equal to the stock one is stored as 0 so the row shows "MC2 Default" again. `effective` holds
// the row's current three reaches (stock filled in), `band` is the one being edited.
constexpr long editedRangeValue(long wanted, int band, const float effective[kRangeBands], float stockHi) {
    const long step = kRangeStep;
    const long lo = std::clamp(band > 0 ? static_cast<long>(effective[band - 1]) + step : kRangeMin, kRangeMin, kRangeMax);
    const long hi = std::clamp(band < kRangeBands - 1 ? static_cast<long>(effective[band + 1]) - step : kRangeMax, lo, kRangeMax);
    long v = std::clamp(wanted, lo, hi);
    v = std::clamp(((v + step / 2) / step) * step, lo, hi);   // the grid of the slider
    return v == static_cast<long>(stockHi + 0.5f) ? 0 : v;
}

}  // namespace mc2::rules
