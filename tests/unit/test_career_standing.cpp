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
    REQUIRE_FALSE(zg::zoneList(s).empty());
    s.location = zg::zoneList(s).front().system;
    return s;
}
Contract plain(State& s) {
    REQUIRE(s.start("Plain", 100000, Order::campaign));
    return {s.nextId, 1, {"", "mc2_01", "f", "Ember Quay Cooperative", "obj", 37500, true}};
}
std::string sign(State& s, const Contract& c) {
    if (auto why = firstRefusal(features, s, c); !why.empty()) return why;
    REQUIRE(s.accept(c));
    runSigned(features, s, c);
    return {};
}
// Plays the frozen contract and settles it the way the game does; returns the net that reached the ledger.
long play(State& s, bool won) {
    REQUIRE(s.launch(s.contract->source));
    REQUIRE(s.finish(s.contract->id, {won, 0}));
    const long id = s.contract->id, delta = netDelta(s, runPay(features, s, contractPay(s)), s.funds);
    REQUIRE(s.settle(id, s.funds));
    runSettled(features, s, {id, won, delta, s.day});
    return delta;
}
struct Sides { std::string employer, enemy; long level; };
Sides signedSides(const State& s) {
    const Block& b = *findBlock(s, cs::standingBlock);
    return {text(b, "Sign_employer", ""), text(b, "Sign_enemy", ""), number(b, "Sign_level", 0)};
}
}

TEST_CASE("Career standing: terms move the pay by their share, none leave it alone") {
    State s, base;
    const Contract c = plain(s);
    plain(base);
    REQUIRE(cs::chooseTerms(s, {4, 0, 0, 0}));
    REQUIRE(sign(s, c).empty());
    REQUIRE(sign(base, c).empty());
    CHECK(runPay(features, base, contractPay(base)).earnedPayout == contractPay(base).earnedPayout);
    CHECK(play(s, true) - play(base, true) == 15000);
    CHECK_FALSE(findBlock(s, cs::termsBlock));
    CHECK(base.blocks.empty());
}

TEST_CASE("Career standing: a win and a loss move standing, a replay moves nothing") {
    State s = zoneCompany(), lost = s;
    const Contract c = [&] { auto b = zg::board(s).offers; REQUIRE_FALSE(b.empty()); auto k = b.front().contract; k.source.fingerprint = "f"; k.source.approved = true; return k; }();
    REQUIRE(sign(s, c).empty());
    REQUIRE(sign(lost, c).empty());
    const Block signedRows = *findBlock(s, cs::standingBlock);
    const auto [employer, enemy, level] = signedSides(s);
    REQUIRE(level > 0);
    play(lost, false);
    CHECK(cs::standingOf(lost, employer) == -1);
    CHECK(cs::standingOf(lost, enemy) == 0);
    CHECK(cs::renown(lost) == 0);
    play(s, true);
    CHECK(cs::standingOf(s, employer) == 1);
    CHECK(cs::standingOf(s, enemy) == -1);
    CHECK(cs::renown(s) == level);
    const char* path = "career_standing_file.fit";
    std::remove(path);
    { FitIniFile f; REQUIRE(f.create(path) == NO_ERR); f.writeBlock("General"); f.writeIdLong("PilotCount", 3); REQUIRE(save(f, s, "") == Save::wrote); f.close(); }
    State back;
    { FitIniFile f; REQUIRE(f.open(path) == NO_ERR); REQUIRE(read(f, back) == Read::ok); f.close(); }
    std::remove(path);
    Block& b = *findBlock(back, cs::standingBlock);
    for (const auto& [k, v] : signedRows.rows) if (k.starts_with("Sign_")) set(b, k, v);   // the signing rows back: only the id guards now
    runSettled(features, back, {s.nextId - 1, true, 0, back.day});
    CHECK(cs::standingOf(back, employer) == 1);
    CHECK(cs::standingOf(back, enemy) == -1);
    CHECK(cs::renown(back) == level);
}

TEST_CASE("Career standing: terms past the points refuse, cancel and accept again with other terms") {
    State s = zoneCompany();
    const Contract c = [&] { auto k = zg::board(s).offers.front().contract; k.source.fingerprint = "f"; k.source.approved = true; return k; }();
    REQUIRE(set(*blockFor(s, cs::standingBlock), cs::powerKey(c.source.employer), "1"));
    REQUIRE(cs::chooseTerms(s, {2, 3, 0, 0}));
    CHECK(sign(s, c) == mc2::career::refusal(Terms{2, 3, 0, 0}, points(1)));
    CHECK(s.phase == Phase::board);
    REQUIRE(set(*findBlock(s, cs::standingBlock), cs::powerKey(c.source.employer), "2"));
    REQUIRE(sign(s, c).empty());
    CHECK(cs::salvageCredit(s) == 3);
    CHECK(cs::support(s) == 0);
    REQUIRE(s.cancel());
    runCancelled(features, s);
    CHECK_FALSE(findBlock(s, cs::termsBlock));
    CHECK_FALSE(findRow(*findBlock(s, cs::standingBlock), "Sign_enemy"));
    REQUIRE(cs::chooseTerms(s, {1, 0, 0, 0}));
    REQUIRE(sign(s, c).empty());
    CHECK(play(s, true) == payout(c.source.payout, Terms{1, 0, 0, 0}));
}
