// Trigger paths: code/career_remix.h.
#include "doctest.h"
#include "career_remix.h"

#include <algorithm>
#include <cstdlib>
#include <tuple>

using namespace mc2::career;

namespace {

PlanUnit freeUnit(std::uint32_t part, std::uint32_t bv) {
    PlanUnit p;
    p.unit.part = part;
    p.unit.objectNumber = 1000 + part;
    p.unit.moverClass = mc2::facts::MoverClass::Mech;
    p.unit.active = p.unit.exists = true;
    p.unit.verdict = mc2::facts::Verdict::Free;
    p.enemy = p.battleValueKnown = p.combatMech = true;
    p.battleValue = bv;
    p.csv = "own";
    return p;
}

Candidate cand(std::uint32_t object, std::uint32_t bv) {
    Candidate c;
    c.objectNumber = object;
    c.csv = "c";
    c.variantNumber = 1;
    c.battleValue = bv;
    c.mounted = true;
    return c;
}

// n free units and m candidates whose values come from a fixed formula, not typed in.
void fixture(std::size_t n, std::size_t m, std::vector<PlanUnit>& units, std::vector<Candidate>& cs) {
    units.clear();
    cs.clear();
    for (std::size_t i = 0; i < n; ++i) units.push_back(freeUnit(static_cast<std::uint32_t>(i + 1), static_cast<std::uint32_t>(300 + 70 * ((i * 5) % 7))));
    for (std::size_t j = 0; j < m; ++j) cs.push_back(cand(static_cast<std::uint32_t>(50 + j), static_cast<std::uint32_t>(120 + 90 * ((j * 3) % 8))));
}

// Independent check: an odometer over every pick, ties to the smaller row list.
void oracle(const std::vector<PlanUnit>& units, const std::vector<Candidate>& cs, std::int64_t target, std::int64_t& bestErr, std::vector<Row>& bestRows) {
    const std::size_t n = units.size(), m = cs.size();
    std::vector<std::size_t> pick(n, 0);   // 0 keeps, k takes candidate k-1
    bool first = true;
    for (;;) {
        std::int64_t sum = 0;
        std::vector<Row> rows;
        for (std::size_t i = 0; i < n; ++i) {
            if (pick[i] == 0) { sum += units[i].battleValue; continue; }
            const Candidate& c = cs[pick[i] - 1];
            sum += c.battleValue;
            rows.push_back({units[i].unit.part, c.objectNumber, c.csv, c.variantNumber});
        }
        std::sort(rows.begin(), rows.end());
        const std::int64_t err = std::llabs(sum - target);
        if (first || err < bestErr || (err == bestErr && rows < bestRows)) { bestErr = err; bestRows = rows; first = false; }
        std::size_t k = 0;
        while (k < n && ++pick[k] > m) pick[k++] = 0;
        if (k == n) break;
    }
}

std::int64_t totalOf(const std::vector<PlanUnit>& units) {
    std::int64_t t = 0;
    for (const PlanUnit& u : units) t += u.battleValue;
    return t;
}

}   // namespace

TEST_CASE("Career remix: the plan equals the exhaustive optimum") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    for (std::uint32_t pct : {70u, 150u}) {
        for (std::size_t n = 1; n <= 8; n += 3) {
            fixture(n, 3, units, cs);
            const std::int64_t target = (totalOf(units) * pct + 50) / 100;
            std::int64_t err = 0;
            std::vector<Row> rows;
            oracle(units, cs, target, err, rows);
            const Plan p = plan(units, cs, pct);
            CHECK(p.exhaustive);
            CHECK(p.error == err);
            CHECK(p.rows == rows);
            CHECK(p.targetBv == target);
        }
    }
}

TEST_CASE("Career remix: a search past the budget says best found") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    fixture(8, 8, units, cs);
    const Plan p = plan(units, cs, 70);
    CHECK_FALSE(p.exhaustive);
    CHECK(p.label() == "best found");
    CHECK(p.error < std::llabs(totalOf(units) - p.targetBv));
}

TEST_CASE("Career remix: 100 percent is an empty plan") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    fixture(6, 4, units, cs);
    const Plan p = plan(units, cs, 100);
    CHECK(p.rows.empty());
    CHECK(p.error == 0);
}

TEST_CASE("Career remix: fixed, unknown and bound units are never in a plan") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    fixture(4, 4, units, cs);
    units[0].unit.verdict = mc2::facts::Verdict::Fixed;
    units[1].unit.verdict = mc2::facts::Verdict::Unknown;
    units[2].unit.bindings = static_cast<std::uint16_t>(mc2::facts::Binding::ScriptPart);
    PlanUnit vehicle = freeUnit(9, 400);
    vehicle.unit.moverClass = mc2::facts::MoverClass::Vehicle;
    units.push_back(vehicle);
    PlanUnit reserve = freeUnit(10, 400);
    reserve.dormantReinforcement = true;
    units.push_back(reserve);
    const Plan p = plan(units, cs, 40);
    CHECK_FALSE(p.rows.empty());
    for (const Row& r : p.rows) CHECK(r.part == units[3].unit.part);
    CHECK(p.reinforcementBv == 400);
}

TEST_CASE("Career remix: unknown battle value is reported apart and marks the plan partial") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    fixture(3, 3, units, cs);
    units[1].battleValueKnown = false;
    const Plan p = plan(units, cs, 150);
    CHECK(p.partial);
    CHECK(p.unknownParts == 1);
    CHECK(p.label() == "closest possible (known part only)");
    units[1].dormantReinforcement = true;
    CHECK(plan(units, cs, 100).unknownParts == 1);
    for (PlanUnit& u : units) u.battleValueKnown = false;
    CHECK(plan(units, cs, 150).unknownParts == units.size());
    for (const Row& r : p.rows) CHECK(r.part != units[1].unit.part);
}

TEST_CASE("Career remix: refused and mismatched candidates are never chosen") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    fixture(3, 0, units, cs);
    Candidate fallback = cand(70, 1000), ambiguous = cand(71, 1000), unmounted = cand(72, 1000), jumper = cand(73, 1000);
    fallback.fallsBackToVariantZero = true;
    ambiguous.notOneLogisticsVariant = true;
    unmounted.mounted = false;
    jumper.jumpRange = 5;
    cs = {fallback, ambiguous, unmounted, jumper};
    CHECK(plan(units, cs, 300).rows.empty());
    cs.push_back(cand(74, 1000));
    const Plan p = plan(units, cs, 300);
    CHECK_FALSE(p.rows.empty());
    for (const Row& r : p.rows) CHECK(r.objectNumber == 74);
}

TEST_CASE("Career remix: the same inputs in another order give the same plan") {
    std::vector<PlanUnit> units;
    std::vector<Candidate> cs;
    for (std::size_t m : {3u, 8u}) {
        fixture(8, m, units, cs);
        const Plan a = plan(units, cs, 70);
        std::reverse(units.begin(), units.end());
        std::reverse(cs.begin(), cs.end());
        const Plan b = plan(units, cs, 70);
        CHECK(a.rows == b.rows);
        CHECK(a.error == b.error);
        CHECK(a.exhaustive == b.exhaustive);
    }
}
