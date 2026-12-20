#pragma once
// GAMEPLAY-18.5 (career B2): the rules of launching a career contract, engine-free. The company plays the Carver V campaign the stock
// way (LogisticsData::startNewCampaign once, then setCurrentMission per contract): the roster, inventory and C-bills are the campaign's
// and are never reset by a career launch (the solo path's resetCampaignRoster is not on this path). Owner pick 12-17 11:34 (18.1 B):
// in order, roster kept between missions, logistics C-bills the only money.
#include "career_state.h"
#include "mc2str.h"
#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
// The logistics roster as plain ids, sorted: what a career launch must leave untouched.
struct RosterFacts {
    std::vector<std::string> pilots;   // living pilots on the roster (file names)
    std::vector<std::string> mechs;    // inventory mechs as "variant/pilot" ("variant/-" unassigned)
    long cbills = 0;
    void sort() { std::sort(pilots.begin(), pilots.end()); std::sort(mechs.begin(), mechs.end()); }
};
// The company survived a launch: the same mechs and no pilot dropped. The next mission's purchase file may make MORE pilots available
// (stock campaign progression), never fewer; C-bills are logged, not compared: a campaign mission's stipend (additionalCBills) moves
// them on setCurrentMission by design.
inline bool rosterKept(const RosterFacts& before, const RosterFacts& after) {
    return before.mechs == after.mechs && std::includes(after.pilots.begin(), after.pilots.end(), before.pilots.begin(), before.pilots.end());
}

// Why the frozen contract may not launch now; empty = it may. `fresh` is the mission qualified again at click time (never the stored
// copy), `offered` whether the campaign makes the mission available now.
inline std::string launchRefusal(const State& s, const MissionSource& fresh, bool offered) {
    if (s.phase != Phase::ready || !s.contract) return "no contract is ready to launch";
    const auto& frozen = s.contract->source;
    if (randomExcludes(s.order, frozen.mission)) return "the opening mission is not offered on a random board";   // also a restored contract
    // Every State::launch precondition is checked here, before setCurrentMission moves the mission, RP and stipend.
    if (!frozen.approved) return "the contract was frozen from a mission that did not qualify";
    if (!fresh.approved) return "the mission does not qualify any more";
    if (fresh.mod != frozen.mod || fresh.mission != frozen.mission) return "the contract names another mod or mission than the one mounted";
    if (fresh.fingerprint != frozen.fingerprint) return "the mounted Carver V edition changed since the contract was picked";
    if (!offered) return "the campaign does not offer this mission now";
    return {};
}

// GAMEPLAY-18.13 (career C5): hiring from the career hub, between contracts only. The pilot list and the fee are the campaign economy's
// (LogisticsData::hirablePilots / hireCostOf / hirePilot: the MCO Pilot Hire rule Carver V gets through mco-compat). The fee leaves the
// logistics C-bills once; career.funds then mirrors them (B decision 1). Why a hire is refused, "" when it is allowed.
inline std::string hireRefusal(const State& s, bool forHire, long cost, long ledgerFunds) {
    if (!s.active()) return "no career is running";
    if (s.phase != Phase::board && s.phase != Phase::settled) return "finish or settle the contract before hiring";
    if (!forHire) return "this pilot is not for hire";
    if (cost < 0 || cost > maxFee) return "the hire fee is out of range";
    if (ledgerFunds < cost) return "not enough C-bills to hire this pilot";
    return {};
}
// career.funds follows the ledger after any C-bill change made outside a contract (hire, sale). All or nothing.
inline bool mirrorFunds(State& s, long ledgerFunds) {
    if (!s.active() || ledgerFunds < -maxMoney || ledgerFunds > maxMoney) return false;
    s.funds = ledgerFunds;
    return true;
}

// GAMEPLAY-18.6 (career B3): the debrief of a deployed contract. A player can pick another available campaign mission in logistics
// after a launch: only the contract's own mission can win it. GAMEPLAY-18.14 (C6): repairFees = career_repair.h repairFee() of the
// player's mechs at mission end; they are owed win or lose (the damage happened) and settle takes them from the C-bills once.
inline Result debriefResult(const State& s, std::string_view playedMission, bool won, long repairFees = 0) {
    return {won && s.contract && mc2::str::iequals(playedMission, s.contract->source.mission),
        s.contract ? std::clamp(repairFees, 0L, maxFee) : 0L};
}

// In-order offers (B): the qualified catalog, kept to the missions the campaign makes available now (its current group), in
// catalog order. A mission the campaign does not offer yet is never on the board, so the company plays the campaign in order.
class CampaignOrderGenerator final : public ContractGenerator {
    std::span<const MissionSource> catalog;
    std::span<const std::string> available;
public:
    CampaignOrderGenerator(std::span<const MissionSource> qualified, std::span<const std::string> offeredNow) : catalog(qualified), available(offeredNow) {}
    std::vector<Contract> offers(const State& state) const override {
        if (state.phase != Phase::board && state.phase != Phase::settled) return {};
        std::vector<Contract> board;
        for (const auto& source : catalog) {
            if (!source.approved || source.fingerprint.empty()) continue;
            if (std::any_of(available.begin(), available.end(), [&](std::string_view a) { return mc2::str::iequals(a, source.mission); }))
                board.push_back({state.nextId, source, 1});
        }
        return board;
    }
};
}
