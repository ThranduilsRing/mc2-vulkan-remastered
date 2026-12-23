#pragma once
// code/career_contracts.h -- GAMEPLAY-18.12 (career C4): random contracts from the qualified missions of a campaign. Pure rules.
// A random-order company (State::order == Order::random) is offered up to three qualified missions it has not won yet, each with an
// original-fiction employer and a bonus. The board is a pure function of (seed, nextId, location): the same company sees the same board
// on every PC and after a reload. The bonus is the contract's payout: settle pays it into the logistics C-bills once, on a win
// (settlementDelta). The mission's own objectives are still paid by the campaign (setMissionCompleted). No MW5/BattleTech data.
#include "career_state.h"
#include "mc2str.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace mc2::career {
// Original fiction only (the four systems of career_state.h).
inline constexpr std::array<std::string_view, 8> employers{{
    "Ember Quay Cooperative", "Glassmere Water Board", "Quiet Anvil Foundry Guild", "Reedfall Growers Union",
    "Copper Desert Salvage Trust", "Mirror Ridge Survey Office", "Marsh Weather Service", "Free Haulers of the Quay"}};
inline constexpr long offersPerBoard = 3;
inline constexpr long minBonus = 10000, bonusStep = 5000, bonusSteps = 7;   // 10000 .. 40000 C-bills
inline constexpr long maxContractDays = 3;

inline std::uint64_t splitmix(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
inline bool hasWon(const State& s, std::string_view mission) {
    return std::any_of(s.completed.begin(), s.completed.end(), [&](std::string_view m) { return mc2::str::iequals(m, mission); });
}

// Up to offersPerBoard different missions of `open`, each with an employer, a bonus and a length: a pure function of the company's seed,
// contract number and place, and of the list. firstAmong: the first offer is one of that many at the head of the list (0 = any).
inline std::vector<Contract> drawBoard(const State& state, std::vector<const MissionSource*> open, std::size_t firstAmong = 0) {
    std::uint64_t rng = splitmix(static_cast<std::uint64_t>(state.seed) * 0x100000001b3ull + static_cast<std::uint64_t>(state.nextId));
    for (unsigned char c : state.location) rng = splitmix(rng ^ c);
    std::vector<Contract> board;
    for (long i = 0; i < offersPerBoard && !open.empty(); ++i) {
        rng = splitmix(rng);
        const auto pick = static_cast<std::size_t>(rng % (i == 0 && firstAmong > 0 ? std::min(firstAmong, open.size()) : open.size()));
        Contract c{state.nextId, *open[pick], 1};
        open.erase(open.begin() + static_cast<std::ptrdiff_t>(pick));
        const std::uint64_t r = splitmix(rng ^ 0x5bd1e995ull);
        c.source.employer = std::string(employers[r % employers.size()]);
        c.source.payout = minBonus + bonusStep * static_cast<long>((r >> 8) % bonusSteps);
        c.days = 1 + static_cast<long>((r >> 16) % maxContractDays);
        board.push_back(std::move(c));
    }
    return board;
}

class RandomContractGenerator final : public ContractGenerator {
    std::span<const MissionSource> catalog;
public:
    explicit RandomContractGenerator(std::span<const MissionSource> qualified) : catalog(qualified) {}
    std::vector<Contract> offers(const State& state) const override {
        if (state.phase != Phase::board && state.phase != Phase::settled) return {};
        std::vector<const MissionSource*> open;
        for (const auto& source : catalog)
            // The company flies its own mechs: a mission that starts with authored units is not for a random board.
            if (source.approved && !source.fingerprint.empty() && !source.authoredUnits && !randomExcludes(state.order, source.mission) && !hasWon(state, source.mission)) open.push_back(&source);
        return drawBoard(state, std::move(open));
    }
};
}
