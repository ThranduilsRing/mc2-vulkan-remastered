// Trigger paths: code/mission_start_check.h, code/mission_start.h.
#include "doctest.h"
#include "mission_start_check.h"
#include <string>

using namespace mc2;

namespace {
// Weights in quarter tons.
const start::Lookup content{
    [](std::string_view v) -> std::optional<std::uint32_t> {
        if (v == "q") return 1;
        if (v == "tiny") return 25;
        if (v == "medium") return 200;
        return std::nullopt;
    },
    [](std::string_view p) { return p.starts_with("pilot"); }};

start::Unit unit(const char* variant, const char* pilot) {
    start::Unit u;
    u.variant = variant;
    u.pilot = pilot;
    return u;
}

// Two players in a campaign; the mission's own drop weight is 75, so each has 225 quarters.
start::Record base() {
    start::Record r;
    r.mission.name = "mc2_14";
    r.mode = {start::Frame::Campaign, 2, true};
    r.deployment.seats[0].units = {unit("medium", "pilot01")};
    r.deployment.seats[1].units = {unit("medium", "pilot02")};
    return r;
}
}   // namespace

TEST_CASE("start check shares") {
    for (std::uint8_t halves : {2, 3, 4})
        for (std::uint32_t drop = 75; drop <= 450; drop += 5) {
            auto r = base();
            r.deployment.multiplierHalves = halves;
            r.deployment.seats[0].givenQuarters = 8;
            const auto total = start::totalQuarters(drop, halves);
            CHECK(total == std::uint64_t{drop} * 4 * halves / 2);
            CHECK(start::budgetQuarters(r, drop, 0) + start::budgetQuarters(r, drop, 1) == total);
        }
    CHECK(start::shareQuarters(75, 3) == 225);
}

TEST_CASE("start check answers") {
    struct Row { const char* name; void (*edit)(start::Record&); const char* answer; };
    const Row rows[] = {
        {"passes", [](start::Record&) {}, ""},
        {"five mechs", [](start::Record& r) { r.deployment.seats[0].units.assign(5, unit("tiny", "pilot01")); }, "A lance has at most 4 mechs."},
        {"double pilot", [](start::Record& r) { r.deployment.seats[1].units[0].pilot = "pilot01"; }, "That pilot is already in the other lance."},
        {"no mech", [](start::Record& r) { r.deployment.seats[1].units.clear(); }, "Each player needs at least one mech."},
        {"single with weight", [](start::Record& r) { r.mode = {start::Frame::Single, 1, false}; r.deployment.dropWeight = 5; },
         "A single mission has no drop weight of its own."},
        {"unknown mech", [](start::Record& r) { r.deployment.seats[0].units[0].variant = "nothing"; }, "That mech is not in the game files."},
        {"exactly the share", [](start::Record& r) { r.deployment.seats[0].units.push_back(unit("tiny", "pilot03")); }, ""},
        {"one quarter over", [](start::Record& r) {
            r.deployment.seats[0].units.push_back(unit("tiny", "pilot03"));
            r.deployment.seats[0].units.push_back(unit("q", "pilot04")); }, "Too heavy: 1 tons over your share."},
        {"reciprocal hand-overs", [](start::Record& r) {
            r.deployment.seats[0].givenQuarters = 25;
            r.deployment.seats[1].givenQuarters = 25;
            r.deployment.seats[0].units.push_back(unit("tiny", "pilot03")); }, ""},
        {"hand-over above the unused", [](start::Record& r) { r.deployment.seats[0].givenQuarters = 26; }, "Too heavy: 1 tons over your share."},
        {"hand-over spent twice", [](start::Record& r) {
            r.deployment.seats[0].givenQuarters = 25;
            r.deployment.seats[0].units.push_back(unit("tiny", "pilot03")); }, "Too heavy: 7 tons over your share."},
    };
    for (const auto& row : rows) {
        CAPTURE(row.name);
        auto r = base();
        row.edit(r);
        CHECK(start::check(r, 75, content) == row.answer);
    }
}

TEST_CASE("start check same bytes") {
    auto a = base();
    start::Record b;   // the same record, fields filled in the other order
    b.deployment.seats[1].units = {unit("medium", "pilot02")};
    b.deployment.seats[0].units = {unit("medium", "pilot01")};
    b.mode = {start::Frame::Campaign, 2, true};
    b.mission.name = "mc2_14";
    CHECK(start::encode(a) == start::encode(b));
    CHECK(start::check(a, 75, content) == start::check(b, 75, content));

    a.deployment.seats[0].givenQuarters = 25;
    a.deployment.seats[0].units.push_back(unit("tiny", "pilot03"));
    a.deployment.seats[0].units.pop_back();
    REQUIRE(start::check(a, 75, content).empty());
    start::Record back;
    const auto bytes = start::encode(a);
    REQUIRE(!bytes.empty());
    REQUIRE(start::decode(bytes, back).empty());
    CHECK(start::check(back, 75, content).empty());
}
