#pragma once
// code/career_travel.h -- GAMEPLAY-18.10 (career C2): jumps between the four original-fiction systems of career_state.h. Pure rules.
// A jump takes days (pilots and mechs heal on their readyDay while the company travels) and a fee. The fee is charged to the logistics
// C-bills by the caller (one money source, owner pick 12-17 11:34, GAMEPLAY-18.1 B decision 1); career.funds then mirrors the ledger.
// Jumps happen between contracts only: a held contract pins the company where it took it. Front end only; nothing here runs in a mission.
#include "career_state.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace mc2::career {
struct Route { std::string_view from, to; long days = 0; long cost = 0; };
// Every pair of the four systems is one jump; the table is symmetric (findRoute answers both directions). Original numbers.
inline constexpr std::array<Route, 6> routes{{
    {"ember_quay", "glassmere", 3, 15000},
    {"ember_quay", "quiet_anvil", 5, 25000},
    {"ember_quay", "reedfall", 4, 20000},
    {"glassmere", "quiet_anvil", 2, 10000},
    {"glassmere", "reedfall", 6, 30000},
    {"quiet_anvil", "reedfall", 3, 15000},
}};
inline std::optional<Route> findRoute(std::string_view from, std::string_view to) {
    for (const auto& r : routes)
        if ((r.from == from && r.to == to) || (r.from == to && r.to == from)) return Route{from, to, r.days, r.cost};
    return std::nullopt;
}
// Why a jump to `to` is refused, "" when it is allowed. ledgerFunds = the logistics C-bills before the fee.
inline std::string travelRefusal(const State& s, std::string_view to, long ledgerFunds) {
    if (!s.active()) return "no career is running";
    if (s.phase != Phase::board && s.phase != Phase::settled) return "finish or settle the contract before jumping";
    if (!findSector(to)) return "unknown system";
    if (to == s.location) return "the company is already there";
    const auto route = findRoute(s.location, to);
    if (!route) return "no jump route";
    if (ledgerFunds < route->cost) return "not enough C-bills for the jump";
    if (s.day > maxDay - route->days) return "the calendar would pass the save bound";
    return {};
}
// Applies a jump whose fee the caller has ALREADY taken from the ledger. ledgerAfter = the C-bills after the fee. All or nothing.
inline bool travel(State& s, std::string_view to, long ledgerAfter) {
    const auto route = findRoute(s.location, to);
    if (!route || !travelRefusal(s, to, ledgerAfter + route->cost).empty() || ledgerAfter < 0 || ledgerAfter > maxMoney) return false;
    s.location = std::string(to);
    s.day += route->days;
    s.funds = ledgerAfter;
    return true;
}
}
