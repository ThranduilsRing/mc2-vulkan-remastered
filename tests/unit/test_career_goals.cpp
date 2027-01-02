// Trigger: code/career_goals.h, data/career/goals.fit.
#include "doctest.h"
#include "career_goals.h"
#include <fstream>
#include <iterator>

using namespace mc2::career::goals;

namespace {
std::string shippedText() {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/career/goals.fit", std::ios::binary);
    REQUIRE(in);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
std::vector<Goal> shipped() {
    const auto g = readGoals(shippedText());
    REQUIRE(g.has_value());
    return *g;
}
// What one settlement adds per goal, so that the counter climbs by `stepOf` a settlement; the totals are those after settlement n.
long stepOf(const Goal& g) {
    switch (g.count) {
    case Count::pay: return g.target / 5;
    case Count::funds: return g.target / 10;
    case Count::standing: return standingPercent(1);
    default: return 1;
    }
}
PilotFacts settlement(const Goal& g, long n) {
    PilotFacts f;
    f.flew = true; f.won = true;
    f.level = g.min; f.rank = g.min;
    f.opponent = 3; f.partner = 7;
    f.mechKills = f.kills = f.missions = f.medals = f.flownClass = n;
    f.mechKillLead = 1;
    f.payReceived = n * stepOf(g);
    f.funds = n * stepOf(g);
    f.homeStanding = n * stepOf(g);
    f.salvage = 1;
    return f;
}
long settlementsToEnd(const Goal& g) { return (g.target + stepOf(g) - 1) / stepOf(g); }
Progress run(const Goal& g, long n) {
    Progress p;
    for (long i = 1; i <= n; ++i) advance(g, p, settlement(g, i));
    return p;
}
}

TEST_CASE("Career goals: every counter fed to its target ends at the target and warns one settlement ahead") {
    for (const Goal& g : shipped()) {
        CAPTURE(g.id);
        const long end = settlementsToEnd(g);
        REQUIRE(end >= 2);
        for (long n = 1; n < end; ++n) CHECK_FALSE(ended(g, run(g, n)).done);
        const Ending e = ended(g, run(g, end));
        CHECK(e.done);
        CHECK(e.kind == g.end);
        CHECK(e.choices == g.choices);
        if (g.count != Count::missions) {
            CHECK(warning(g, run(g, end - 1)));
            CHECK_FALSE(warning(g, run(g, end - 2)));
        }
    }
}

TEST_CASE("Career goals: the last tour warns at the seventeenth mission, not the sixteenth") {
    const auto all = shipped();
    const auto it = std::find_if(all.begin(), all.end(), [](const Goal& g) { return g.count == Count::missions; });
    REQUIRE(it != all.end());
    Progress p;
    PilotFacts f = settlement(*it, 1);
    f.missions = 16; advance(*it, p, f);
    CHECK_FALSE(warning(*it, p));
    f.missions = 17; advance(*it, p, f);
    CHECK(warning(*it, p));
    CHECK(p.stage == Stage::warned);
}

TEST_CASE("Career goals: a settlement that jumps past the target gives notice and the choice waits for the next") {
    for (const Goal& g : shipped()) {
        CAPTURE(g.id);
        Progress p;
        PilotFacts f = settlement(g, g.target + 1);
        f.salvage = g.target;
        f.homeStanding = f.payReceived = f.funds = g.target;
        f.flownClass = f.medals = f.mechKills = f.missions = f.kills = g.target;
        advance(g, p, f);
        if (g.count == Count::against || g.count == Count::streakNoDeath || g.count == Count::winsHard || g.count == Count::together) continue;   // one contract a step
        CHECK(p.stage == Stage::warned);
        CHECK_FALSE(ended(g, p).done);
        advance(g, p, f);
        CHECK(ended(g, p).done);
    }
}

TEST_CASE("Career goals: a dead pilot counts nothing") {
    for (const Goal& g : shipped()) {
        CAPTURE(g.id);
        Progress p;
        PilotFacts f = settlement(g, g.target);
        f.dead = true;
        advance(g, p, f);
        CHECK(p.value == 0);
        CHECK(p.stage == Stage::open);
    }
}

TEST_CASE("Career goals: streak resets on a loss, against counts one power, the partner leaving gives notice then the choice") {
    const auto all = shipped();
    const auto find = [&](Count c) { return *std::find_if(all.begin(), all.end(), [c](const Goal& g) { return g.count == c; }); };
    {
        const Goal g = find(Count::streakNoDeath);
        Progress p = run(g, 5);
        CHECK(p.value == 5);
        PilotFacts f = settlement(g, 6);
        f.companyDeaths = 1;
        advance(g, p, f);
        CHECK(p.value == 0);
        CHECK(p.stage == Stage::open);
    }
    {
        const Goal g = find(Count::against);
        Progress p = run(g, 2);
        PilotFacts f = settlement(g, 3);
        f.opponent = 4;
        advance(g, p, f);
        CHECK(p.value == 2);
        CHECK(p.partner == 3);
    }
    {
        const Goal g = find(Count::together);
        Progress p = run(g, 2);
        PilotFacts f = settlement(g, 3);
        f.partnerGone = true;
        advance(g, p, f);
        CHECK(p.stage == Stage::warned);
        CHECK(warning(g, p));
        advance(g, p, f);
        CHECK(ended(g, p).done);
    }
}

TEST_CASE("Career goals: rows round trip in each stage and a damaged row is refused") {
    for (const Stage s : {Stage::open, Stage::warned, Stage::ended}) {
        PilotGoal x{"pair", {123456, -1, s, s == Stage::warned}};
        const auto back = fromRows(toRows(x));
        REQUIRE(back.has_value());
        CHECK(back->id == x.id);
        CHECK(back->progress.value == x.progress.value);
        CHECK(back->progress.partner == x.progress.partner);
        CHECK(back->progress.stage == x.progress.stage);
        CHECK(back->progress.lost == x.progress.lost);
    }
    Rows rows = toRows({"pair", {}});
    rows.push_back({"GoalStage", "1"});
    CHECK_FALSE(fromRows(rows).has_value());
    rows = toRows({"pair", {}});
    rows[2].second = "3";
    CHECK_FALSE(fromRows(rows).has_value());
}

TEST_CASE("Career goals: a file with an unknown Count is refused with the block named") {
    std::string text = shippedText();
    const auto at = text.find("\"standing\"");
    REQUIRE(at != std::string::npos);
    text.replace(at, 10, "\"heroics\"");
    const auto g = readGoals(text);
    REQUIRE_FALSE(g.has_value());
    CHECK(g.error().starts_with("goal3"));
    CHECK(g.error().find("heroics") != std::string::npos);
    std::string twice = shippedText();
    twice += "\n[Goal99]\nst Id = \"debt\"\nst Count = \"pay\"\nl Target = 5\nl WarnAt = 80\nst End = \"stay\"\n";
    CHECK_FALSE(readGoals(twice).has_value());
}
