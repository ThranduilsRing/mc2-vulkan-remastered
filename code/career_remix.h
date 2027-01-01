// career_remix.h -- the planner that moves a mission's enemy battle value toward a target percent by swapping free mechs.
//
// WHY: the career's strength setting is only a number until a plan says which part becomes which mech. Pure and engine-free:
// the caller reads the facts (mission_facts.h, the chassis files, the logistics data) and verifies each candidate; the planner
// only chooses. Whole numbers only, so the same inputs give the same plan on every machine.
// RULE: any change of the choice (candidate order, tie-break, the search bound) raises plannerVersion; it travels in Remix.planner.
#pragma once

#include "mission_facts.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <tuple>
#include <vector>

namespace mc2::career {

inline constexpr std::uint16_t plannerVersion = 1;

// Above this many combinations the search stops being exhaustive and the answer says "best found". The bound keeps the
// mission-start pause to a few milliseconds; 64 passes of the fallback search cap its work well past any real lance.
inline constexpr std::uint64_t exhaustiveBudget = 200000;

// A mech the caller could mount in place of a part. The caller fills the two refusal flags from the engine's own fallbacks:
// a missing variant loads variant zero, and a salvaged mech must resolve to exactly one logistics variant.
struct Candidate {
    std::uint32_t objectNumber = 0;
    std::string csv;
    std::uint32_t variantNumber = 0;
    std::uint32_t battleValue = 0;
    std::uint32_t jumpRange = 0;
    std::uint8_t movement = 0, role = 0;
    bool mounted = false;              // the caller verified that object, file and variant load together
    bool fallsBackToVariantZero = false;
    bool notOneLogisticsVariant = false;
};

// One part of the mission with everything the planner needs that the facts record does not carry.
struct PlanUnit {
    facts::Unit unit;
    bool enemy = false;                // explicit ownership from the caller; friendly and unresolved parts are not part of the force
    bool battleValueKnown = false;
    std::uint32_t battleValue = 0;
    std::string csv;
    std::uint32_t variantNumber = 0;
    std::uint32_t jumpRange = 0;
    std::uint8_t movement = 0, role = 0;
    bool combatMech = false;
    bool specialBrain = false, capturable = false, dormantReinforcement = false;
};

struct Row {
    std::uint32_t part = 0, objectNumber = 0;
    std::string csv;
    std::uint32_t variantNumber = 0;
    auto operator<=>(const Row&) const = default;
};

struct Plan {
    std::vector<Row> rows;
    std::int64_t fixedBv = 0, eligibleBv = 0, reinforcementBv = 0;
    std::uint32_t unknownParts = 0;   // enemy parts with no battle value: their share is unknown, not zero
    std::int64_t targetBv = 0, achievedBv = 0, error = 0;   // target and achieved count the known force only
    bool exhaustive = false;          // the whole space was checked: "closest possible"; otherwise "best found"
    bool partial = false;             // some battle value is unknown, so the percent is of the known part only
    std::uint16_t version = plannerVersion;
    std::string label() const {
        std::string s = exhaustive ? "closest possible" : "best found";
        return partial ? s + " (known part only)" : s;
    }
};

namespace detail {

inline bool isEligible(const PlanUnit& p) {
    const facts::Unit& u = p.unit;
    return p.enemy && p.battleValueKnown && u.verdict == facts::Verdict::Free && u.bindings == 0 && u.alternatives.empty()
        && u.moverClass == facts::MoverClass::Mech && u.active && u.exists && !u.destroyed && p.combatMech
        && !p.specialBrain && !p.capturable && !p.dormantReinforcement;
}

inline bool allowed(const PlanUnit& p, const Candidate& c) {
    return c.mounted && !c.fallsBackToVariantZero && !c.notOneLogisticsVariant && c.jumpRange == p.jumpRange
        && c.movement == p.movement && c.role == p.role
        && !(c.objectNumber == p.unit.objectNumber && c.csv == p.csv && c.variantNumber == p.variantNumber);
}

struct Option {
    std::int64_t bv = 0;
    bool swap = false;
    Row row;
};

struct Slot {
    std::uint32_t part = 0;
    std::vector<Option> options;   // [0] keeps the authored mech, the rest in row order
};

inline std::int64_t absDiff(std::int64_t a, std::int64_t b) { return a > b ? a - b : b - a; }

inline std::vector<Row> rowsOf(const std::vector<Slot>& slots, const std::vector<std::size_t>& pick) {
    std::vector<Row> rows;
    for (std::size_t i = 0; i < slots.size(); ++i)
        if (slots[i].options[pick[i]].swap) rows.push_back(slots[i].options[pick[i]].row);
    return rows;   // slots are in part order, so the rows are too
}

}   // namespace detail

inline Plan plan(const std::vector<PlanUnit>& units, const std::vector<Candidate>& candidates, std::uint32_t targetPercent) {
    using namespace detail;
    Plan out;

    std::vector<Candidate> cands;
    for (const Candidate& c : candidates) cands.push_back(c);
    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        return std::tie(a.objectNumber, a.csv, a.variantNumber) < std::tie(b.objectNumber, b.csv, b.variantNumber);
    });
    cands.erase(std::unique(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        return a.objectNumber == b.objectNumber && a.csv == b.csv && a.variantNumber == b.variantNumber;
    }), cands.end());

    std::vector<const PlanUnit*> order;
    for (const PlanUnit& p : units) if (p.enemy) order.push_back(&p);
    std::sort(order.begin(), order.end(), [](const PlanUnit* a, const PlanUnit* b) {
        return std::tie(a->unit.part, a->csv, a->variantNumber) < std::tie(b->unit.part, b->csv, b->variantNumber);
    });

    std::vector<Slot> slots;
    for (const PlanUnit* p : order) {
        if (!p->battleValueKnown) { out.partial = true; ++out.unknownParts; continue; }
        const std::int64_t bv = p->battleValue;
        if (p->dormantReinforcement) { out.reinforcementBv += bv; continue; }
        if (!isEligible(*p)) { out.fixedBv += bv; continue; }
        out.eligibleBv += bv;
        Slot s;
        s.part = p->unit.part;
        s.options.push_back({bv, false, {}});
        for (const Candidate& c : cands)
            if (allowed(*p, c)) s.options.push_back({static_cast<std::int64_t>(c.battleValue), true,
                                                     {p->unit.part, c.objectNumber, c.csv, c.variantNumber}});
        slots.push_back(std::move(s));
    }

    const std::int64_t total = out.fixedBv + out.eligibleBv + out.reinforcementBv;
    out.targetBv = (total * static_cast<std::int64_t>(targetPercent) + 50) / 100;
    const std::int64_t base = out.fixedBv + out.reinforcementBv;   // fixed and reinforcements never move

    std::uint64_t space = 1;
    bool fits = true;
    for (const Slot& s : slots) {
        space *= s.options.size();
        if (space > exhaustiveBudget) { fits = false; break; }
    }
    out.exhaustive = fits;

    std::vector<std::size_t> pick(slots.size(), 0), best(slots.size(), 0);
    std::int64_t bestErr = absDiff(total, out.targetBv);
    std::vector<Row> bestRows;

    if (targetPercent != 100 && !slots.empty()) {
        if (fits) {
            std::vector<std::int64_t> sums(slots.size() + 1, base);
            // depth-first over every combination; a tie on error goes to the smaller row list
            std::size_t depth = 0;
            pick.assign(slots.size(), 0);
            bool running = true;
            while (running) {
                while (depth < slots.size()) {
                    sums[depth + 1] = sums[depth] + slots[depth].options[pick[depth]].bv;
                    ++depth;
                }
                const std::int64_t err = absDiff(sums[depth], out.targetBv);
                if (err <= bestErr) {
                    std::vector<Row> rows = rowsOf(slots, pick);
                    if (err < bestErr || rows < bestRows) { bestErr = err; bestRows = std::move(rows); best = pick; }
                }
                for (;;) {
                    if (depth == 0) { running = false; break; }
                    --depth;
                    if (++pick[depth] < slots[depth].options.size()) break;
                    pick[depth] = 0;
                }
            }
        } else {
            std::int64_t sum = total;
            for (int pass = 0; pass < 64; ++pass) {
                bool moved = false;
                for (std::size_t i = 0; i < slots.size(); ++i) {
                    const std::int64_t without = sum - slots[i].options[pick[i]].bv;
                    std::size_t bestOpt = pick[i];
                    std::int64_t optErr = absDiff(sum, out.targetBv);
                    for (std::size_t o = 0; o < slots[i].options.size(); ++o) {
                        const std::int64_t e = absDiff(without + slots[i].options[o].bv, out.targetBv);
                        if (e < optErr) { optErr = e; bestOpt = o; }
                    }
                    if (bestOpt != pick[i]) { sum = without + slots[i].options[bestOpt].bv; pick[i] = bestOpt; moved = true; }
                }
                if (!moved) break;
            }
            bestErr = absDiff(sum, out.targetBv);
            bestRows = rowsOf(slots, pick);
        }
    }

    const std::vector<std::size_t>& chosen = fits ? best : pick;
    out.rows = std::move(bestRows);
    out.error = bestErr;
    out.achievedBv = base;
    for (std::size_t i = 0; i < slots.size(); ++i) out.achievedBv += slots[i].options[chosen[i]].bv;
    return out;
}

}   // namespace mc2::career
