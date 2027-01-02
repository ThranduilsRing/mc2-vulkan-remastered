// Trigger: code/career_contracts.h, State::start's seed (code/career_state.h), LogisticsData::careerOffers / launchCareerContract random
// order (code/logisticsdata_career.cpp). GAMEPLAY-18.12 career C4: random contracts from the qualified Carver V catalog.
#include "doctest.h"
#include "career_contracts.h"
#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

using namespace mc2::career;

namespace {
std::vector<MissionSource> carverCatalog(int n = 20) {
    std::vector<MissionSource> c;
    for (int i = 1; i <= n; ++i)
        c.push_back({"carver-v-marik-intervention-4d783818", std::format("acb_carver_{:02}", i), std::format("cv-fp-{}", i),
            "Campaign employer", "Complete the authored mission objectives", 0, true});
    return c;
}
State randomCompany(const char* name = "Random Company") {
    State s; REQUIRE(s.start(name, 100000, Order::random));
    return s;
}
bool payAndSettle(State& s, long id) { return s.settle(id, s.funds + s.settlementDelta()); }
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("Career random contracts: the seed comes from the company name; campaign order keeps the default seed") {
    CHECK(seedFor("Random Company") == seedFor("Random Company"));
    CHECK(seedFor("Random Company") != seedFor("Other Company"));
    CHECK(seedFor("x") >= 0);
    CHECK(seedFor("x") <= maxSeed);
    CHECK(randomCompany().seed == seedFor("Random Company"));
    State campaign; REQUIRE(campaign.start("Random Company", 1));
    CHECK(campaign.seed == State{}.seed);
    CHECK(campaign.order == Order::campaign);
}

TEST_CASE("Career random contracts: a board is up to three distinct, qualified, unwon missions; same inputs, same board") {
    const auto catalog = carverCatalog();
    const RandomContractGenerator generator(catalog);
    State s = randomCompany();
    const auto board = generator.offers(s);
    REQUIRE(board.size() == offersPerBoard);
    std::set<std::string> missions;
    for (const auto& c : board) {
        CAPTURE(c.source.mission);
        CHECK(missions.insert(c.source.mission).second);
        CHECK(c.id == s.nextId);
        CHECK(c.source.approved);
        CHECK(c.source.payout >= minBonus);
        CHECK(c.source.payout <= minBonus + bonusStep * (bonusSteps - 1));
        CHECK(c.days >= 1);
        CHECK(c.days <= maxContractDays);
        CHECK(std::find(employers.begin(), employers.end(), c.source.employer) != employers.end());
        State copy = s;
        CHECK(copy.accept(c));
    }
    const auto again = generator.offers(s);
    REQUIRE(again.size() == board.size());
    for (std::size_t i = 0; i < board.size(); ++i) {
        CHECK(again[i].source.mission == board[i].source.mission);
        CHECK(again[i].source.payout == board[i].source.payout);
    }
    // Boards move with the contract number: across ten boards at least two differ.
    std::set<std::string> firsts;
    for (long id = 1; id <= 10; ++id) { State t = s; t.nextId = id; firsts.insert(generator.offers(t).at(0).source.mission); }
    CHECK(firsts.size() >= 2);
    // Unqualified sources never appear.
    auto mixed = catalog; for (auto& m : mixed) m.approved = false;
    mixed[4].approved = true;
    const auto one = RandomContractGenerator(mixed).offers(s);
    REQUIRE(one.size() == 1);
    CHECK(one[0].source.mission == "acb_carver_05");
}

TEST_CASE("Career random contracts: a won mission leaves the board for good; the bonus is paid once at settle") {
    const auto catalog = carverCatalog(4);
    const RandomContractGenerator generator(catalog);
    State s = randomCompany();
    std::set<std::string> won;
    for (int round = 0; round < 3; ++round) {   // 4 missions, the opening one is never on a random board
        const auto board = generator.offers(s);
        REQUIRE_FALSE(board.empty());
        for (const auto& c : board) CHECK_FALSE(won.contains(c.source.mission));
        const auto pick = board.front();
        REQUIRE(s.accept(pick));
        REQUIRE(s.launch(pick.source));
        REQUIRE(s.finish(pick.id, {true, 0}));
        const long before = s.funds;
        REQUIRE(payAndSettle(s, pick.id));
        CHECK(s.funds == before + pick.source.payout);
        won.insert(pick.source.mission);
        CHECK(hasWon(s, pick.source.mission));
    }
    CHECK(generator.offers(s).empty());   // every mission won: the board is empty
    CHECK(valid(s));
    // A loss pays no bonus and the mission stays on offer.
    State l = randomCompany("Loser Company");
    const auto c = generator.offers(l).front();
    REQUIRE(l.accept(c)); REQUIRE(l.launch(c.source)); REQUIRE(l.finish(c.id, {false, 0}));
    REQUIRE(payAndSettle(l, c.id));
    CHECK(l.funds == 100000);
    CHECK_FALSE(hasWon(l, c.source.mission));
}

TEST_CASE("Career random contracts: the adapter launches any stage only in random order and never resets the company") {
    const std::string src = readSource("/code/logisticsdata_career.cpp");
    CHECK(src.find("if ( career.order == cr::Order::random ) return shown( deployable ? cr::RandomContractGenerator( catalog ).offers( career )") != std::string::npos);
    CHECK(src.find("random ? setCurrentMissionAnyStage( mission.c_str() ) : setCurrentMission( mission.c_str() )") != std::string::npos);
    CHECK(src.find("random ? !cr::hasWon( career, mission ) : missionInfo && missionInfo->isMissionOpen( mission.c_str() )") != std::string::npos);
    CHECK(src.find("setSingleMission") == std::string::npos);
    CHECK(src.find("resetCampaignRoster") == std::string::npos);
    const std::string menu = readSource("/code/mainmenu.cpp");
    CHECK(menu.find("named == \"random\" ? mc2::career::Order::random : named == \"allmaps\" ? mc2::career::Order::allMaps : mc2::career::Order::campaign") != std::string::npos);
}

TEST_CASE("Career random contracts (astra r3): the opening mission is never generated, accepted or launched on a random board") {
    const auto catalog = carverCatalog(3);
    State s = randomCompany();
    for (long salt = 0; salt < 40; ++salt) {   // every board of many seeds/ids: the opening mission never appears
        s.seed = salt; s.nextId = 1 + salt;
        for (const auto& c : RandomContractGenerator(catalog).offers(s)) CHECK(c.source.mission != openingMission);
    }
    const auto board = RandomContractGenerator(catalog).offers(s);
    CHECK(board.size() == 2);                                                  // 3 missions, the opening one removed
    Contract opening{s.nextId, catalog[0], 1};
    REQUIRE(opening.source.mission == openingMission);
    CHECK_FALSE(s.accept(opening));
    State campaign; REQUIRE(campaign.start("Campaign Co", 100000));
    CHECK(campaign.accept({campaign.nextId, catalog[0], 1}));                   // campaign order still starts on it
}
