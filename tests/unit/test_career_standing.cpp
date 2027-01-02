// Trigger: code/career_standing.h and its row in code/career_features.h.
#include "doctest.h"
#include "career_archive.h"
#include "career_features.h"
#include "inifile.h"
#include <cstdio>
#include <fstream>
#include <iterator>

using namespace mc2::career;

namespace {
std::string repoFile(const char* path) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
State zoneCompany() {
    REQUIRE(zg::setWorld(repoFile("data/career/sector/home.fit"), repoFile("data/career/clock.fit")).empty());
    auto& w = zg::world();
    w.maps.clear();
    for (std::size_t i = 0; i < mc2::difficulty::kMissions.size(); ++i) {
        const std::string name = std::string("mc2_") + (i + 1 < 10 ? "0" : "") + std::to_string(i + 1);
        w.maps.push_back({name, name, i % 3 == 0 ? 20.0 : 25.0 + 5.0 * static_cast<double>(i), 30000, {}});
    }
    w.lightest = 30;
    State s;
    REQUIRE(s.start("Zone Co", 100000, Order::allMaps));
    s.seed = 11;
    runStarted(features, s, {homeCampaign, Order::allMaps, true});
    const auto zs = zg::zoneList(s);
    REQUIRE_FALSE(zs.empty());
    s.location = zs.front().system;
    return s;
}
Contract offerOf(const State& s) {
    const auto board = zg::board(s).offers;
    REQUIRE_FALSE(board.empty());
    Contract c = board.front().contract;
    c.source.fingerprint = "f"; c.source.approved = true;
    return c;
}
std::string sign(State& s, const Contract& c) {
    if (auto why = firstRefusal(features, s, c); !why.empty()) return why;
    auto trial = s;
    REQUIRE(trial.accept(c));
    runSigned(features, trial, c);
    s = trial;
    return {};
}
void cancel(State& s) {
    REQUIRE(s.cancel());
    runCancelled(features, s);
}
// Plays the frozen contract and settles it the way the game does; returns the net that reached the ledger.
long play(State& s, bool won) {
    REQUIRE(s.launch(s.contract->source));
    REQUIRE(s.finish(s.contract->id, {won, 0}));
    const long id = s.contract->id;
    const long delta = netDelta(s, runPay(features, s, contractPay(s)), s.funds);
    auto trial = s;
    REQUIRE(trial.settle(id, s.funds));
    runSettled(features, trial, {id, won, delta, trial.day});
    s = trial;
    return delta;
}
long standing(const State& s, const std::string& power) { return cs::standingOf(s, power); }
State throughFile(const State& s) {
    const char* path = "career_standing_file.fit";
    std::remove(path);
    { FitIniFile f; REQUIRE(f.create(path) == NO_ERR); f.writeBlock("General"); f.writeIdLong("PilotCount", 3); REQUIRE(save(f, s, "") == Save::wrote); f.close(); }
    State back;
    FitIniFile f; REQUIRE(f.open(path) == NO_ERR);
    REQUIRE(read(f, back) == Read::ok);
    f.close();
    std::remove(path);
    return back;
}
}

TEST_CASE("Career standing: a company without terms or standing settles as before") {
    State s;
    REQUIRE(s.start("Plain", 100000, Order::campaign));
    Contract c; c.id = s.nextId; c.days = 1;
    c.source = {"", "mc2_01", "f", "Ember Quay Cooperative", "obj", 37500, true};
    REQUIRE(sign(s, c).empty());
    REQUIRE(s.launch(s.contract->source));
    REQUIRE(s.finish(c.id, {true, 800}));
    CHECK(netDelta(s, runPay(features, s, contractPay(s)), s.funds) == s.settlementDelta(s.funds));
    CHECK(s.blocks.empty());
}

TEST_CASE("Career standing: four points on pay raise the payout by forty percent") {
    State s;
    REQUIRE(s.start("Plain", 100000, Order::campaign));
    Contract c; c.id = s.nextId; c.days = 1;
    c.source = {"", "mc2_01", "f", "Ember Quay Cooperative", "obj", 37500, true};
    State base = s;
    REQUIRE(sign(base, c).empty());
    REQUIRE(cs::chooseTerms(s, {4, 0, 0, 0}));
    REQUIRE(sign(s, c).empty());
    CHECK(play(s, true) - play(base, true) == 15000);
    CHECK_FALSE(findBlock(s, cs::termsBlock));
}

TEST_CASE("Career standing: a win moves standing and renown once, a replay moves nothing") {
    State s = zoneCompany();
    const Contract c = offerOf(s);
    REQUIRE(sign(s, c).empty());
    const Block signedRows = *findBlock(s, cs::standingBlock);
    const std::string employer = *findRow(signedRows, "Sign_employer"), enemy = *findRow(signedRows, "Sign_enemy");
    const long level = number(signedRows, "Sign_level", 0);
    REQUIRE(level > 0);
    play(s, true);
    CHECK(standing(s, employer) == 1);
    CHECK(standing(s, enemy) == -1);
    CHECK(cs::renown(s) == level);
    State back = throughFile(s);
    const long id = s.nextId - 1;
    *blockFor(back, cs::standingBlock) = [&] { Block b = *findBlock(back, cs::standingBlock); for (const auto& r : signedRows.rows) if (r.first.starts_with("Sign_")) set(b, r.first, r.second); return b; }();
    runSettled(features, back, {id, true, 0, back.day});   // the same contract id again, with its signing rows back
    CHECK(standing(back, employer) == 1);
    CHECK(standing(back, enemy) == -1);
    CHECK(cs::renown(back) == level);
}

TEST_CASE("Career standing: a loss lowers the employer only") {
    State s = zoneCompany();
    REQUIRE(sign(s, offerOf(s)).empty());
    const Block rows = *findBlock(s, cs::standingBlock);
    const std::string employer = *findRow(rows, "Sign_employer"), enemy = *findRow(rows, "Sign_enemy");
    play(s, false);
    CHECK(standing(s, employer) == -1);
    CHECK(standing(s, enemy) == 0);
    CHECK(cs::renown(s) == 0);
}

TEST_CASE("Career standing: terms beyond the points of the standing refuse the signing") {
    State s = zoneCompany();
    const Contract c = offerOf(s);
    Block& b = *blockFor(s, cs::standingBlock);
    REQUIRE(set(b, cs::powerKey(c.source.employer), "1"));
    const auto phase = s.phase;
    REQUIRE(cs::chooseTerms(s, {2, 3, 0, 0}));
    CHECK(sign(s, c) == mc2::career::refusal(Terms{2, 3, 0, 0}, points(1)));
    CHECK(s.phase == phase);
    REQUIRE(set(b, cs::powerKey(c.source.employer), "2"));
    CHECK(sign(s, c).empty());
    CHECK(cs::salvageCredit(s) == 3);
    CHECK(cs::support(s) == 0);
}

TEST_CASE("Career standing: cancel and accept again with other terms") {
    State s = zoneCompany();
    const Contract c = offerOf(s);
    REQUIRE(cs::chooseTerms(s, {4, 0, 0, 0}));
    REQUIRE(sign(s, c).empty());
    cancel(s);
    CHECK_FALSE(findBlock(s, cs::termsBlock));
    CHECK_FALSE(findRow(*findBlock(s, cs::standingBlock), "Sign_enemy"));
    REQUIRE(cs::chooseTerms(s, {1, 0, 0, 0}));
    REQUIRE(sign(s, c).empty());
    CHECK(cs::termsOf(s)->pay == 1);
    const long plain = c.source.payout;
    CHECK(play(s, true) == payout(plain, Terms{1, 0, 0, 0}));
}
