// Trigger: code/career_zones_game.h, its row in code/career_features.h, and homeOffers/startCareer/settleCareer in code/logisticsdata_career.cpp.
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
void loadWorld() {
    REQUIRE(zg::setWorld(repoFile("data/career/sector/home.fit"), repoFile("data/career/clock.fit")).empty());
    auto& w = zg::world();
    w.maps.clear();
    for (std::size_t i = 0; i < mc2::difficulty::kMissions.size(); ++i) {
        const std::string name = std::string("mc2_") + (i + 1 < 10 ? "0" : "") + std::to_string(i + 1);
        w.maps.push_back({name, name, i % 3 == 0 ? 20.0 : 25.0 + 5.0 * static_cast<double>(i), 30000, {}});
    }
    w.lightest = 30;
}
State company(long seed, bool zones) {
    State s;
    REQUIRE(s.start("Zone Co", 100000, Order::allMaps));
    s.seed = seed;
    auto trial = s;
    runStarted(features, trial, {homeCampaign, Order::allMaps, zones});
    REQUIRE(stepKept(s, trial));
    s = trial;
    return s;
}
void inAZone(State& s) {
    const auto zs = zg::zoneList(s);
    REQUIRE_FALSE(zs.empty());
    s.location = zs.front().system;
}
Contract signOffer(State& s, std::size_t pick = 0) {
    auto board = zg::board(s).offers;
    REQUIRE(board.size() > pick);
    Contract c = board[pick].contract;
    c.source.fingerprint = "f"; c.source.approved = true;
    REQUIRE(firstRefusal(features, s, c).empty());
    auto trial = s;
    REQUIRE(trial.accept(c));
    const auto frozen = trial;
    runSigned(features, trial, c);
    REQUIRE(stepKept(frozen, trial));
    s = trial;
    return c;
}
void playAndSettle(State& s, bool won) {
    REQUIRE(s.launch(s.contract->source));
    REQUIRE(s.finish(s.contract->id, {won, 0}));
    const long id = s.contract->id;
    auto trial = s;
    REQUIRE(trial.settle(id, s.funds));
    const auto only = trial;
    runSettled(features, trial, {id, won, 0, trial.day});
    REQUIRE(stepKept(only, trial));
    s = trial;
}
struct Scratch {
    std::string path;
    explicit Scratch(const char* name) : path(std::string("career_zones_game_") + name + ".fit") { std::remove(path.c_str()); }
    ~Scratch() { std::remove(path.c_str()); }
};
State throughFile(const char* name, const State& s) {
    Scratch sc(name);
    { FitIniFile f; REQUIRE(f.create(sc.path.c_str()) == NO_ERR); f.writeBlock("General"); f.writeIdLong("PilotCount", 3); REQUIRE(save(f, s, "") == Save::wrote); f.close(); }
    State back;
    FitIniFile f; REQUIRE(f.open(sc.path.c_str()) == NO_ERR);
    REQUIRE(read(f, back) == Read::ok);
    f.close();
    return back;
}
}  // namespace

TEST_CASE("Career war zones: a won contract moves the zone's level, consumes the offer and says so") {
    loadWorld();
    State s = company(7, true);
    REQUIRE(zg::isZones(s));
    inAZone(s);
    const long level = zg::zoneAt(s, s.location)->level;
    const Contract c = signOffer(s);
    const std::string key = zg::keyOf(s, c);
    playAndSettle(s, true);
    CHECK(zg::zoneAt(s, s.location)->level == settledLevel(level, true));
    CHECK(zg::consumed(s, key));
    bool named = false;
    for (const auto& line : zg::changeLines(s)) named = named || line.find(std::format("level {} to {}", level, settledLevel(level, true))) != std::string::npos;
    CHECK(named);
    bool paid = false;   // the offer's figure counts the map's own goals: the settlement line says so
    for (const auto& line : zg::changeLines(s)) paid = paid || line.find("in all, mission goals included") != std::string::npos;
    CHECK(paid);
    CHECK_FALSE(zg::row(s, "Sign_key"));
    for (const auto& o : zg::board(s).offers) CHECK(o.key != key);
}

TEST_CASE("Career war zones: a saved company keeps the frozen offer and the board of its zone") {
    loadWorld();
    State s = company(11, true);
    inAZone(s);
    signOffer(s);
    const State back = throughFile("frozen", s);
    REQUIRE(back.contract);
    CHECK(back.contract->source.mission == s.contract->source.mission);
    CHECK(zg::isZones(back));
    CHECK(*zg::row(back, "Sign_key") == *zg::row(s, "Sign_key"));
    const auto a = zg::board(s).offers, b = zg::board(back).offers;
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) CHECK(a[i].key == b[i].key);
}

TEST_CASE("Career war zones: a company without the block is untouched by the steps") {
    loadWorld();
    State s = company(3, false);
    CHECK_FALSE(zg::isZones(s));
    CHECK(s.blocks.empty());
    s.location = "ember_quay";
    Contract c;
    c.id = s.nextId; c.days = 5; c.source.mission = "mc2_01"; c.source.fingerprint = "f"; c.source.approved = true;
    REQUIRE(s.accept(c));
    runSigned(features, s, c);
    playAndSettle(s, true);
    CHECK(s.blocks.empty());
}

TEST_CASE("Career war zones: fifty companies never meet an empty board in twelve settlements") {
    loadWorld();
    for (long seed = 1; seed <= 50; ++seed) {
        State s = company(seed, true);
        for (int n = 0; n < 12; ++n) {
            if (n % 4 == 0) inAZone(s);
            if (n % 4 == 2) s.location = "reedfall";   // whether or not it is at war: the board is never empty either way
            const auto board = zg::board(s);
            REQUIRE_MESSAGE(!board.offers.empty(), "seed ", seed, " settlement ", n);
            if (board.outside) CHECK(board.offers.size() <= 2);
            signOffer(s);
            playAndSettle(s, n % 3 != 0);
        }
    }
}

TEST_CASE("Career war zones: a pack map whose folder name holds [ and = signs and settles into a savable state") {
    loadWorld();
    for (const std::string& pack : {std::string("Wolf [v2=x]"), std::string(600, 'p')}) {
        State s = company(5, true);
        inAZone(s);
        Contract c;
        c.id = s.nextId; c.days = 4; c.source.mod = pack; c.source.mission = "m[1]=a"; c.source.fingerprint = "f"; c.source.approved = true;
        REQUIRE(s.accept(c));
        const auto frozen = s;
        runSigned(features, s, c);
        CHECK(stepSafe(frozen, s));
        CHECK(valid(s));
        playAndSettle(s, true);
        CHECK(valid(s));
        CHECK(zg::consumed(s, zg::keyOf(s, c)) == false);   // the key carries the later day's month only by chance: the row itself is what must be savable
        Scratch sc("packname");
        FitIniFile f;
        REQUIRE(f.create(sc.path.c_str()) == NO_ERR);
        f.writeBlock("General"); f.writeIdLong("PilotCount", 3);
        CHECK(save(f, s, "") == Save::wrote);
        f.close();
    }
}
