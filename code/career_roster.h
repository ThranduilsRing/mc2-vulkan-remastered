#pragma once
// GAMEPLAY-18.3 r4: a random-order company always has a deployable roster, and a hub transaction always has a save file to go to. Pure rules;
// the LogisticsData career adapter (code/logisticsdata_career.cpp) gathers the facts and applies the result.
#include "career_launch.h"
#include <algorithm>
#include <cstddef>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
// The campaign's opening mission quickstarts its authored units (PlayLogistics = FALSE), which a random company skips; the company starts
// with this many stock mechs instead.
inline constexpr std::size_t starterLanceSize = 4;
struct VariantFact { long cost = 0; bool vehicle = false; bool available = true; };
// Indices of the starter lance: the cheapest available BattleMech variants, ties in catalog order. Empty when the catalog has none.
inline std::vector<std::size_t> pickStarterLance(std::span<const VariantFact> variants, std::size_t size = starterLanceSize) {
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < variants.size(); ++i)
        if (!variants[i].vehicle && variants[i].available) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return variants[a].cost < variants[b].cost; });
    if (order.size() > size) order.resize(size);
    return order;
}
// Something the player can put in a mission: at least one owned mech, and a pilot for it (a pilot already seated, or one still free).
inline bool rosterDeployable(const RosterFacts& roster) {
    if (roster.mechs.empty()) return false;
    const bool seated = std::any_of(roster.mechs.begin(), roster.mechs.end(), [](const std::string& m) { return !m.ends_with("/-"); });
    return seated || !roster.pilots.empty();
}
// A random company with nothing to deploy gets the starter lance (at its start, and again if sales or losses ever emptied the roster).
inline bool needsStarterLance(Order order, const RosterFacts& roster) { return order == Order::random && !rosterDeployable(roster); }
// The starter grant, decided before anything is touched: the lance, cut to the pilots that can actually be seated (alive, available, not
// already in a mech). Empty when nothing is needed or the grant could not make the roster deployable: then the caller changes nothing, so
// repeated calls can never grow the inventory.
inline std::vector<std::size_t> planStarterGrant(Order order, const RosterFacts& roster, std::span<const VariantFact> variants, std::size_t seatablePilots) {
    if (!needsStarterLance(order, roster) || seatablePilots == 0) return {};
    return pickStarterLance(variants, std::min(starterLanceSize, seatablePilots));
}
// The staged file a hub transaction is saved to: the last finished mission's autosave name when there is one, else the mission the campaign
// is on (a loaded career has no last mission: loading clears it), else the company name. Never empty, so a save always has a destination.
inline std::string hubSaveStem(std::string_view lastMission, std::string_view currentMission, std::string_view company) {
    if (!lastMission.empty()) return std::string(lastMission);
    if (!currentMission.empty()) return std::string(currentMission);
    return company.empty() ? std::string("career") : std::string(company);
}
}
