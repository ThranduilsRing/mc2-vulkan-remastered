// Trigger: code/career_content.h (GAMEPLAY-18.4 career B1: which Carver V missions a career may offer). Engine-free: the facts are
// built here the way code/career_content.cpp gathers them from the mounted VFS.
#include "doctest.h"
#include "career_content.h"

using namespace mc2::career;

namespace {
MissionFacts served(const char* mission, std::uint64_t fit = 0x1111, std::uint64_t pak = 0x2222) {
    return {mission, fit, pak, std::string(carverMod), std::string(carverMod)};
}
const std::string mod(carverMod), campaign(carverCampaign);
}

TEST_CASE("Career content: a Carver V mission served by the mounted mod is approved with a stable fingerprint") {
    const auto q = qualify(mod, campaign, served("acb_carver_01"), carverKnownBad);
    CHECK(q.reason.empty());
    REQUIRE(q.source.approved);
    CHECK(q.source.mod == mod);
    CHECK(q.source.mission == "acb_carver_01");
    CHECK(q.source.payout == 0);                     // decision 1: logistics C-bills are the only money; no contract payout on top
    CHECK(q.source.fingerprint.starts_with("cv1-"));
    CHECK(q.source.fingerprint.size() == 20);
    CHECK(q.source.fingerprint == qualify(mod, campaign, served("acb_carver_01"), carverKnownBad).source.fingerprint);   // deterministic
    CHECK(fnv1a(0xcbf29ce484222325ull, "a") == 0xaf63dc4c8601ec8cull);                                                  // FNV-1a 64 test vector
}

TEST_CASE("Career content: any byte, name or layer change gives another fingerprint") {
    const auto base = qualify(mod, campaign, served("acb_carver_01"), carverKnownBad).source.fingerprint;
    CHECK(qualify(mod, campaign, served("acb_carver_01", 0x1112), carverKnownBad).source.fingerprint != base);   // FIT edited
    CHECK(qualify(mod, campaign, served("acb_carver_01", 0x1111, 0x2223), carverKnownBad).source.fingerprint != base);   // PAK edited
    CHECK(qualify(mod, campaign, served("acb_carver_02"), carverKnownBad).source.fingerprint != base);
    // A contract frozen on one edition cannot launch on another (State::launch compares the fresh fingerprint).
    State s; REQUIRE(s.start("Co", 0));
    const auto frozen = qualify(mod, campaign, served("acb_carver_01"), carverKnownBad).source;
    REQUIRE(s.accept({1, frozen, 1}));
    CHECK_FALSE(s.launch(qualify(mod, campaign, served("acb_carver_01", 0x9999), carverKnownBad).source));
    CHECK(s.launch(frozen));
}

TEST_CASE("Career content: refusals name their reason and never approve") {
    struct Case { const char* why; std::string active, camp; MissionFacts facts; };
    MissionFacts stockFit = served("acb_carver_01"); stockFit.fitOwner.clear();
    MissionFacts otherPak = served("acb_carver_01"); otherPak.pakOwner = "mco-compat";
    const std::vector<Case> cases{
        {"stock mounted", "", campaign, served("acb_carver_01")},
        {"other mod", "carver-v-original-2d20d839", campaign, served("acb_carver_01")},
        {"other campaign", mod, "campaign", served("acb_carver_01")},
        {"no fit", mod, campaign, served("acb_carver_01", 0)},
        {"no pak", mod, campaign, served("acb_carver_01", 0x1111, 0)},
        {"fit from base", mod, campaign, stockFit},
        {"pak from a dependency", mod, campaign, otherPak},
        {"bad name", mod, campaign, served("bad\"name")},
        {"empty name", mod, campaign, served("")},
    };
    for (const auto& c : cases) {
        CAPTURE(c.why);
        const auto q = qualify(c.active, c.camp, c.facts, carverKnownBad);
        CHECK_FALSE(q.source.approved);
        CHECK_FALSE(q.reason.empty());
        CHECK(q.source.fingerprint.empty());
        State s; REQUIRE(s.start("Co", 0));
        CHECK_FALSE(s.accept({1, q.source, 1}));      // an unqualified source can never be frozen into a contract
    }
    const std::array<KnownBad, 1> bad{{{"acb_carver_02", "probe load failed: 3 content errors"}}};
    const auto q = qualify(mod, campaign, served("acb_carver_02"), bad);
    CHECK_FALSE(q.source.approved);
    CHECK(q.reason == "probe load failed: 3 content errors");
}

TEST_CASE("Career content: the catalog keeps campaign order, drops duplicates and offers only approved missions") {
    std::vector<MissionFacts> facts{served("acb_carver_01"), served("acb_carver_02", 0), served("acb_carver_03"), served("acb_carver_01")};
    const auto verdicts = qualifyAll(mod, campaign, facts, carverKnownBad);
    REQUIRE(verdicts.size() == 3);
    CHECK(verdicts[0].source.mission == "acb_carver_01");
    CHECK(verdicts[1].source.mission == "acb_carver_02");
    CHECK_FALSE(verdicts[1].source.approved);
    const auto sources = approvedSources(verdicts);
    REQUIRE(sources.size() == 2);
    CHECK(sources[1].mission == "acb_carver_03");
    State board; REQUIRE(board.start("Co", 0));
    const auto offers = CatalogGenerator(sources).offers(board);
    CHECK(offers.size() == 2);                       // the existing generator accepts the qualified catalog as is
    CHECK(qualifyAll("", campaign, facts, carverKnownBad).size() == 3);
    CHECK(approvedSources(qualifyAll("", campaign, facts, carverKnownBad)).empty());
}
