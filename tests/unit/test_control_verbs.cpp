#include "doctest.h"
#include "command_replay.h"
#include "control_verbs.h"
#include <string>
#include <vector>

TEST_CASE("Control verbs: the recordable set is the old allowlist plus observe") {
    const std::vector<std::string> oldList = {"select", "order", "status", "list", "unit", "mission_status", "light_state",
                                              "camera", "camera_follow", "debugview", "screenshot"};
    for (const auto& name : oldList) {
        CAPTURE(name);
        const std::string line = name + " x";
        CHECK_FALSE(mc2::replay::blocksFixtureMutation(line, true));
        CHECK_FALSE(mc2::replay::blocksFixtureMutation(line, false));
    }
    CHECK_FALSE(mc2::replay::blocksFixtureMutation("observe 0 fair", true));
    CHECK(mc2::replay::blocksFixtureMutation("spawn clone 1", true));
    CHECK(mc2::replay::blocksFixtureMutation("no_such_verb 1", true));
    CHECK(mc2::replay::blocksFixtureMutation("", true));
    std::size_t recordable = 0;
    for (const auto& row : kVerbs) recordable += row.recordable ? 1 : 0;
    CHECK(recordable == oldList.size() + 1);
}

TEST_CASE("Control verbs: a read-only row is never refused") {
    for (const auto& row : kVerbs) {
        if (!row.readOnly) continue;
        CAPTURE(row.name);
        CHECK_FALSE(mc2::replay::blocksFixtureMutation(std::string(row.name) + " x", false));
        CHECK(row.recordable);
    }
}

TEST_CASE("Control verbs: a line finds its row by the first word") {
    const VerbRow* row = findVerb("order move 1 2");
    REQUIRE(row);
    CHECK(row->name == "order");
    CHECK(findVerb("order")->name == "order");
    CHECK(findVerb("orderx") == nullptr);
    CHECK(findVerb("") == nullptr);
}
