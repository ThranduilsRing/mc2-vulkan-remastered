// Player unit stances (owner 11-28: "right click on my lance and select like basic 'defensive, aggressive, default' stances so they stop running away").
// WHAT: a per-unit attack posture applied wherever a home unit receives an attack order (MechWarrior::orderAttackObject, which the player's
//   attack order and the retaliation brain both reach). Default leaves the order as issued. Defensive never pursues: the unit fires from where
//   it stands. Aggressive closes to the optimal ring and pursues, unless the order names a range (short, medium, long, longest, ramming).
// Pure and engine free so the unit tests include it; saved in the optional STNC section (absent = every unit Default).
#pragma once
#include <array>
#include <cstdint>

#include "save_archive.h"

namespace mc2::stance {

enum class UnitStance : std::uint8_t { Default = 0, Aggressive = 1, Defensive = 2 };

inline constexpr std::size_t kMaxSlots = 4096;      // warrior index space; orders cover MAX_WARRIORS (static_assert at the use site)
inline constexpr long kRangeDefault = -4, kRangeRamming = -3, kRangeLongest = -2, kRangeOptimal = -1, kRangeShort = 0, kRangeMedium = 1, kRangeLong = 2,
                      kRangeCurrent = 3;

struct AttackParams { long range; bool pursue; };

constexpr AttackParams apply(UnitStance stance, AttackParams in) {
    if (in.range == kRangeCurrent) return in;       // hold-position fire stays hold-position under any stance
    switch (stance) {
    case UnitStance::Defensive:
        return {in.range, false};
    case UnitStance::Aggressive: {
        const bool explicitRange = in.range == kRangeShort || in.range == kRangeMedium || in.range == kRangeLong || in.range == kRangeRamming ||
                                   in.range == kRangeLongest;   // a ramming or longest-range attack is a choice too
        return {explicitRange ? in.range : kRangeOptimal, true};
    }
    default:
        return in;
    }
}

inline std::array<UnitStance, kMaxSlots>& table() {
    static std::array<UnitStance, kMaxSlots> t{};   // value-initialized: every unit Default
    return t;
}
inline UnitStance get(long index) { return index > 0 && index < static_cast<long>(kMaxSlots) ? table()[static_cast<std::size_t>(index)] : UnitStance::Default; }
inline void set(long index, UnitStance s) { if (index > 0 && index < static_cast<long>(kMaxSlots)) table()[static_cast<std::size_t>(index)] = s; }
inline void clearAll() { table().fill(UnitStance::Default); }   // every mission start: a warrior index is reused by other units next mission
// Only the single-player home team carries a stance: an enemy can sit on a slot a home pilot set, and coop orders must match on every peer.
constexpr UnitStance effective(UnitStance s, bool homeTeam, bool netActive) { return homeTeam && !netActive ? s : UnitStance::Default; }
inline UnitStance getFor(long index, bool homeTeam, bool netActive) { return effective(get(index), homeTeam, netActive); }
inline const char* name(UnitStance s) { return s == UnitStance::Aggressive ? "Aggressive" : s == UnitStance::Defensive ? "Defensive" : "Default"; }

// STNC v1: count, then (warrior index, stance) for every non-Default unit. Empty when nothing is set.
inline constexpr std::uint32_t kSectionVersion = 1;
inline save::Bytes saveSection(const std::array<UnitStance, kMaxSlots>& t) {
    std::vector<std::pair<std::uint32_t, std::uint8_t>> set_;
    for (std::size_t i = 0; i < t.size(); ++i)
        if (t[i] != UnitStance::Default) set_.emplace_back(static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(t[i]));
    if (set_.empty()) return {};
    save::Archive a;
    auto n = static_cast<std::uint32_t>(set_.size());
    a(n);
    for (auto& [i, s] : set_) { a(i); a(s); }
    return a.good() ? a.bytes() : save::Bytes{};
}
inline save::Bytes saveSection() { return saveSection(table()); }
// False leaves the table untouched (parsed into staging first).
inline bool restoreSection(std::span<const std::uint8_t> payload, std::array<UnitStance, kMaxSlots>& out) {
    save::Archive a(payload);
    std::uint32_t n = 0;
    a(n);
    if (a.good() && n > kMaxSlots) a.reject("stance_count");
    std::array<UnitStance, kMaxSlots> staged{};
    for (std::uint32_t k = 0; a.good() && k < n; ++k) {
        std::uint32_t i = 0; std::uint8_t s = 0;
        a(i); a(s);
        if (!a.good()) break;
        if (i == 0 || i >= kMaxSlots || s > static_cast<std::uint8_t>(UnitStance::Defensive)) { a.reject("stance_entry"); break; }
        staged[i] = static_cast<UnitStance>(s);
    }
    if (!a.finish()) return false;
    out = staged;
    return true;
}
inline bool restoreSection(std::span<const std::uint8_t> payload) { return restoreSection(payload, table()); }

}  // namespace mc2::stance
