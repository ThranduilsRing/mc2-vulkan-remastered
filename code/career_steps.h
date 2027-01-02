#pragma once
#include "career_state.h"

namespace mc2::career {
// What a company start knows about its ground, so a step need not ask the game for it.
struct Start { std::string_view campaign; Order order = Order::campaign; bool zones = false; };   // zones: an ALL MAPS company started as a War Zones company
// The contract's money before the balance floor: what it paid and what was assessed against it. A step changes either; the net is made after.
struct Pay { long earnedPayout = 0; long assessedFees = 0; };
// What a settlement did: the frozen contract's id, the result, the net that reached the ledger, and the company's day after it.
struct Settled { long contract = 0; bool won = false; long net = 0; long day = 0; };

// One feature's hooks into the career. A null pointer = the feature has no such step. A step that takes State& works on a trial copy and
// may change only the blocks of its own name; funds, day and phase are checked afterwards (stepKept). Money moves only through `pay`.
struct Step {
    std::string_view name;
    void (*started)(State&, const Start&) = nullptr;
    void (*offers)(const State&, std::vector<Contract>&) = nullptr;
    std::string (*refusal)(const State&, const Contract&) = nullptr;    // "" = no objection
    void (*contractSigned)(State&, const Contract&) = nullptr;          // after the contract is frozen, before the save
    void (*cancelled)(State&) = nullptr;                                // after the contract is dropped, before the save
    Pay (*pay)(const State&, Pay) = nullptr;                            // gets what the step before returned
    void (*settled)(State&, const Settled&) = nullptr;                  // on the settled trial state, before the ledger is touched
};

inline void runStarted(std::span<const Step> steps, State& s, const Start& at) { for (const Step& k : steps) if (k.started) k.started(s, at); }
inline void runOffers(std::span<const Step> steps, const State& s, std::vector<Contract>& board) { for (const Step& k : steps) if (k.offers) k.offers(s, board); }
inline std::string firstRefusal(std::span<const Step> steps, const State& s, const Contract& offer) {
    for (const Step& k : steps) if (k.refusal) if (std::string why = k.refusal(s, offer); !why.empty()) return why;
    return {};
}
inline void runSigned(std::span<const Step> steps, State& s, const Contract& offer) { for (const Step& k : steps) if (k.contractSigned) k.contractSigned(s, offer); }
inline void runCancelled(std::span<const Step> steps, State& s) { for (const Step& k : steps) if (k.cancelled) k.cancelled(s); }
inline Pay runPay(std::span<const Step> steps, const State& s, Pay pay) { for (const Step& k : steps) if (k.pay) pay = k.pay(s, pay); return pay; }
inline void runSettled(std::span<const Step> steps, State& s, const Settled& done) { for (const Step& k : steps) if (k.settled) k.settled(s, done); }

// The contract's money as it stands before any step, and the net the ledger gets: ALL MAPS fees never take the balance below zero.
inline Pay contractPay(const State& s) { return {s.contract && s.result.won ? s.contract->source.payout : 0, s.result.fees}; }
inline long netDelta(const State& s, Pay pay, long ledgerFunds) {
    const long net = pay.earnedPayout - pay.assessedFees;
    return s.order == Order::allMaps ? std::max(net, -std::max(ledgerFunds, 0L)) : net;
}

// True when a step left the money, the day and the phase as they were.
inline bool stepKept(const State& before, const State& after) { return before.funds == after.funds && before.day == after.day && before.phase == after.phase; }
// stepKept, and the state still passes valid(): a state the save refuses can never be written again.
inline bool stepSafe(const State& before, const State& after) { return stepKept(before, after) && valid(after); }
}
