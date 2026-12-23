// Trigger: code/career_launch.h, LogisticsData::startCareer/careerOffers/launchCareerContract (code/logisticsdata_career.cpp),
// GAMEPLAY-18.5 career B2: a career launch keeps the company and plays the Carver V campaign in order.
#include "doctest.h"
#include "career_launch.h"
#include <fstream>
#include <iterator>

using namespace mc2::career;

namespace {
MissionSource source(const char* mission, const char* fp = "cv1-0000000000000001") {
    return {"carver-v-marik-intervention-4d783818", mission, fp, "Ember Quay Cooperative", "Complete the authored mission objectives", 0, true};
}
State readyOn(const MissionSource& s) {
    State st; REQUIRE(st.start("Co", 70000));
    REQUIRE(st.accept({1, s, 1}));
    return st;
}
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("Career launch: the board offers only qualified missions the campaign offers now, in catalog order") {
    const std::vector<MissionSource> catalog{source("acb_carver_01"), source("acb_carver_02"), source("acb_carver_03")};
    State s; REQUIRE(s.start("Co", 70000));
    const std::vector<std::string> group0{"ACB_Carver_01"};                  // the campaign FIT's case need not match
    auto offers = CampaignOrderGenerator(catalog, group0).offers(s);
    REQUIRE(offers.size() == 1);
    CHECK(offers[0].source.mission == "acb_carver_01");
    CHECK(offers[0].id == s.nextId);
    const std::vector<std::string> group2{"acb_carver_03", "acb_carver_02"};
    offers = CampaignOrderGenerator(catalog, group2).offers(s);
    REQUIRE(offers.size() == 2);
    CHECK(offers[0].source.mission == "acb_carver_02");                     // catalog order, not the campaign's listing order
    auto unapproved = catalog; unapproved[0].approved = false;
    CHECK(CampaignOrderGenerator(unapproved, group0).offers(s).empty());
    const std::vector<std::string> none;
    CHECK(CampaignOrderGenerator(catalog, none).offers(s).empty());          // nothing available (campaign over): empty board
    REQUIRE(s.accept(CampaignOrderGenerator(catalog, group0).offers(s).at(0)));
    CHECK(CampaignOrderGenerator(catalog, group0).offers(s).empty());        // a frozen contract: no board until it settles
}

TEST_CASE("Career launch: a frozen contract launches only on the same qualified edition the campaign offers now") {
    const auto frozen = source("acb_carver_01");
    CHECK(launchRefusal(readyOn(frozen), frozen, true).empty());
    CHECK_FALSE(launchRefusal(readyOn(frozen), frozen, false).empty());                       // not offered by the campaign now
    CHECK_FALSE(launchRefusal(readyOn(frozen), source("acb_carver_01", "cv1-0000000000000002"), true).empty());   // edition changed
    CHECK_FALSE(launchRefusal(readyOn(frozen), source("acb_carver_02"), true).empty());       // another mission
    auto unq = frozen; unq.approved = false;
    CHECK_FALSE(launchRefusal(readyOn(frozen), unq, true).empty());
    State board; REQUIRE(board.start("Co", 0));
    CHECK_FALSE(launchRefusal(board, frozen, true).empty());                                  // nothing frozen
}

TEST_CASE("Career launch: every launch the refusal lets through is one State::launch accepts") {
    // launchRefusal runs before setCurrentMission moves the mission, RP and stipend: a launch it passes must not fail afterwards.
    const auto fresh = source("acb_carver_01");
    State unapproved = readyOn(fresh);
    unapproved.contract->source.approved = false;           // a saved Approved=0 contract (the archive accepts it)
    CHECK(valid(unapproved));
    CHECK_FALSE(launchRefusal(unapproved, fresh, true).empty());
    for (State s : {readyOn(fresh), unapproved}) {
        const bool allowed = launchRefusal(s, fresh, true).empty();
        CHECK(allowed == s.launch(fresh));
    }
}

TEST_CASE("Career launch: a solo mission ends the career it was loaded with") {
    // setSingleMission replaces the mission and resets the roster: the old career (and any kept raw block) must not ride into its saves.
    const std::string src = readSource("/code/logisticsdata.cpp");
    const auto at = src.find("void\tLogisticsData::setSingleMission(");
    REQUIRE(at != std::string::npos);
    const std::string body = src.substr(at, src.find("\n}", at) - at);
    CHECK(body.find("career = {};") != std::string::npos);
    CHECK(body.find("careerRaw.clear();") != std::string::npos);
}

TEST_CASE("Career launch: the roster check accepts campaign progression and refuses any loss") {
    RosterFacts before{{"pmw_a", "pmw_b"}, {"Bushwacker/pmw_a", "Raven/-"}, 70000};
    RosterFacts grown = before; grown.pilots.push_back("pmw_c"); grown.cbills = 95000; grown.sort();
    CHECK(rosterKept(before, grown));                       // a new purchase file adds pilots; the stipend moves C-bills
    RosterFacts lostPilot = before; lostPilot.pilots.pop_back();
    CHECK_FALSE(rosterKept(before, lostPilot));
    RosterFacts reset = before; reset.mechs = {"Commando/-"};
    CHECK_FALSE(rosterKept(before, reset));                 // what the solo path's resetCampaignRoster would do
}

TEST_CASE("Career launch: the adapter never goes through the solo reset path") {
    const std::string src = readSource("/code/logisticsdata_career.cpp");
    CHECK(src.find("setSingleMission") == std::string::npos);
    CHECK(src.find("resetCampaignRoster") == std::string::npos);
    CHECK(src.find("setCurrentMission( mission.c_str() )") != std::string::npos);
    CHECK(src.find("qualifyMountedMission( careerGround(), mission )") != std::string::npos);   // the launch qualifies again; never the stored copy
}

TEST_CASE("Career launch (astra r3): a restored random contract naming the opening mission never launches") {
    auto frozen = source("acb_carver_01");
    State st; REQUIRE(st.start("Co", 70000, Order::random));
    st.phase = Phase::ready; st.contract = Contract{1, frozen, 1};             // a frozen contract restored from a save bypasses accept()
    CHECK_FALSE(launchRefusal(st, frozen, true).empty());
    st.contract = Contract{1, source("acb_carver_02"), 1};
    CHECK(launchRefusal(st, source("acb_carver_02"), true).empty());
    CHECK(launchRefusal(readyOn(frozen), frozen, true).empty());               // campaign order keeps the opening mission
}
