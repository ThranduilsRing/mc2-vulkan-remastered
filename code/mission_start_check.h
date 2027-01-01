// mission_start_check.h -- the one check of the agreed lance list (Deployment of code/mission_start.h).
//
// Both PCs run it on the same record and must name the same first fault, so it uses whole numbers only (quarter tons), no
// floating point, no locale, and walks seats and units by index, never by a container ordered by address.
// Header-only over mission_start.h; no file is read here: the caller says what exists and what it weighs.
#pragma once

#include "mission_start.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace mc2::start {

// What the checked content knows. `weight` gives a variant's tons in quarters, empty when the variant does not exist.
struct Lookup {
    std::function<std::optional<std::uint32_t>(std::string_view)> weight;
    std::function<bool(std::string_view)> pilot;
};

constexpr std::size_t maxLance = 4;

// Quarter tons: the drop weight in tons x 4 x (halves / 2). Whole tons would lose a quarter (75 x 1.5 / 2 = 56.25).
constexpr std::uint64_t totalQuarters(std::uint32_t dropWeight, std::uint8_t multiplierHalves) {
    return static_cast<std::uint64_t>(dropWeight) * 2 * multiplierHalves;
}
constexpr std::uint64_t shareQuarters(std::uint32_t dropWeight, std::uint8_t multiplierHalves) {
    return totalQuarters(dropWeight, multiplierHalves) / 2;
}

// What a seat may field: its share, less what it hands over, plus what the partner hands over. The two budgets add up to
// the total whatever is handed over; `check` keeps each hand-over within the giver's unused tons.
inline std::uint64_t budgetQuarters(const Record& record, std::uint32_t dropWeight, int seat) {
    const auto& d = record.deployment;
    const auto share = shareQuarters(d.dropWeight != 0 ? d.dropWeight : dropWeight, d.multiplierHalves);
    return share + d.seats[1 - seat].givenQuarters - d.seats[seat].givenQuarters;
}

// ORDER OF THE CHECKS (the first fault is the answer; changing it changes what the two PCs say):
//  1. a single mission that carries a drop weight
//  2. a lance over four mechs, seat 0 then seat 1
//  3. a seat of a present player without a mech
//  4. a variant or pilot the content does not know, seat 0 then seat 1, unit order
//  5. one pilot in both lances
//  6. per seat, seat 0 then seat 1: tons handed over above the unused tons, then mechs above the budget
// A seat the mode does not play (`mode.seats` 1) has no unused tons: it can hand over nothing.
// Empty = fine. The tons in a sentence are whole tons, rounded up from the quarters.
inline std::string check(const Record& record, std::uint32_t dropWeight, const Lookup& lookup) {
    const auto& d = record.deployment;
    const int players = record.mode.seats >= 2 ? 2 : 1;
    if (record.mode.frame == Frame::Single && d.dropWeight != 0) return "A single mission has no drop weight of its own.";
    for (const auto& seat : d.seats)
        if (seat.units.size() > maxLance) return "A lance has at most 4 mechs.";
    for (int s = 0; s < players; ++s)
        if (d.seats[s].units.empty()) return "Each player needs at least one mech.";
    for (const auto& seat : d.seats)
        for (const auto& unit : seat.units) {
            if (!lookup.weight || !lookup.weight(unit.variant)) return "That mech is not in the game files.";
            if (!lookup.pilot || !lookup.pilot(unit.pilot)) return "That pilot is not in the game files.";
        }
    for (const auto& mine : d.seats[0].units)
        for (const auto& theirs : d.seats[1].units)
            if (mine.pilot == theirs.pilot) return "That pilot is already in the other lance.";
    const auto over = [](std::uint64_t quarters) { return "Too heavy: " + std::to_string((quarters + 3) / 4) + " tons over your share."; };
    const auto share = shareQuarters(d.dropWeight != 0 ? d.dropWeight : dropWeight, d.multiplierHalves);
    std::uint64_t used[2] = {0, 0};
    for (int s = 0; s < 2; ++s)
        for (const auto& unit : d.seats[s].units) used[s] += *lookup.weight(unit.variant);
    for (int s = 0; s < 2; ++s) {
        const std::uint64_t unused = s < players && share > used[s] ? share - used[s] : 0;
        if (d.seats[s].givenQuarters > unused) return over(d.seats[s].givenQuarters - unused);
        const auto budget = budgetQuarters(record, dropWeight, s);
        if (used[s] > budget) return over(used[s] - budget);
    }
    return {};
}

}   // namespace mc2::start
