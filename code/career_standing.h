#pragma once
// The contract's terms and the company's standing: block "Terms" (the accepted contract's four numbers, gone at settlement) and block
// "Standing" (one row per power, -5 to +5, and Renown in tenths). They act through one row of the steps table.
#include "career_steps.h"
#include "career_terms.h"
#include "career_zones_game.h"

namespace mc2::career::cs {
inline constexpr std::string_view termsBlock = "Terms", standingBlock = "Standing";
inline constexpr long minStanding = -5, maxStanding = 5, maxRenown = 1000;   // renown in tenths, 0 to 100.0

inline std::optional<Terms> termsOf(const State& s) {
    const Block* b = findBlock(s, termsBlock);
    if (!b) return std::nullopt;
    return fromRows(b->rows);
}
// A power id may hold a character a row key refuses: such an id is stored under its hash, so two ids never share a row.
inline std::string powerKey(std::string_view id) {
    const std::string plain = "S_" + std::string(id);
    return blockNameOk(plain) ? plain : "S_" + zg::tagOf(id);
}
inline long standingOf(const State& s, std::string_view power) {
    const Block* b = findBlock(s, standingBlock);
    return b && !power.empty() ? std::clamp(number(*b, powerKey(power), 0), minStanding, maxStanding) : 0;
}
inline long renown(const State& s) {
    const Block* b = findBlock(s, standingBlock);
    return b ? std::clamp(number(*b, "Renown", 0), 0L, maxRenown) : 0;
}
// Written before the signing; the signing refuses terms the employer's standing cannot carry. Nothing is written for terms the block rules refuse.
inline bool chooseTerms(State& s, const Terms& t) {
    if (!termsLegal(t)) return false;
    State trial = s;
    Block* b = blockFor(trial, termsBlock);
    if (!b) return false;
    b->rows.clear();
    for (const auto& [k, v] : toRows(t)) if (!set(*b, k, v)) return false;
    s = std::move(trial);
    return true;
}
inline void dropTerms(State& s) {
    std::erase_if(s.blocks, [](const Block& b) { return b.name == termsBlock; });
}

inline std::string refusal(const State& s, const Contract& offer) {
    const auto t = termsOf(s);
    if (!t) return {};
    return mc2::career::refusal(*t, points(standingOf(s, offer.source.employer)));
}

inline void dropSign(Block& b) {
    std::erase_if(b.rows, [](const auto& r) { return r.first.starts_with("Sign_"); });
}
// The employer, the enemy and the level come from the offer the company signed; no zone or no such offer = no rows, so nothing moves.
inline void signedOffer(State& s, const Contract& c) {
    if (Block* b = findBlock(s, standingBlock)) dropSign(*b);
    if (!zg::isZones(s)) return;
    const auto board = zg::board(s);
    if (!board.zone) return;
    const std::string key = zg::keyOf(s, c);
    const auto at = std::find_if(board.offers.begin(), board.offers.end(), [&](const ZoneOffer& o) { return o.key == key; });
    if (at == board.offers.end() || at->against.empty()) return;
    const Zone& z = *board.zone;
    const std::string& enemy = at->against;
    const std::string& employer = enemy == z.sideA ? z.sideB : z.sideA;
    if (employer.empty() || employer == enemy) return;
    Block* b = blockFor(s, standingBlock);
    if (!b) return;
    set(*b, "Sign_enemy", enemy);
    set(*b, "Sign_employer", employer);
    set(*b, "Sign_level", std::to_string(at->level));
}
inline void cancelled(State& s) {
    if (Block* b = findBlock(s, standingBlock)) dropSign(*b);
    dropTerms(s);
}

// The contract's pay share on what it paid, the cover on what was assessed; no Terms block = unchanged.
inline Pay pay(const State& s, Pay p) {
    const auto t = termsOf(s);
    if (!t) return p;
    return {payout(p.earnedPayout, *t), repairFee(p.assessedFees, *t)};
}
// Moves once per contract id: the block keeps the last one it settled.
inline void settled(State& s, const Settled& done) {
    dropTerms(s);
    Block* b = findBlock(s, standingBlock);
    if (!b || !findRow(*b, "Sign_employer") || !findRow(*b, "Sign_enemy")) return;
    const std::string employer = text(*b, "Sign_employer", ""), enemy = text(*b, "Sign_enemy", "");
    const long level = std::clamp(number(*b, "Sign_level", 0), 0L, 6L);
    dropSign(*b);
    if (number(*b, "Last", 0) == done.contract) return;
    const auto move = [&](const std::string& power, long by) {
        set(*b, powerKey(power), std::to_string(std::clamp(number(*b, powerKey(power), 0) + by, minStanding, maxStanding)));
    };
    move(employer, done.won ? 1 : -1);
    if (done.won) {
        move(enemy, -1);
        set(*b, "Renown", std::to_string(std::clamp(number(*b, "Renown", 0) + level, 0L, maxRenown)));
    }
    set(*b, "Last", std::to_string(done.contract));
}

// What the salvage page and the mission will read: the steps the accepted contract bought. No Terms block = none.
inline long salvageCredit(const State& s) { const auto t = termsOf(s); return t ? salvageSteps(*t) : 0; }
inline long support(const State& s) { const auto t = termsOf(s); return t ? supportSteps(*t) : 0; }
}   // namespace mc2::career::cs
