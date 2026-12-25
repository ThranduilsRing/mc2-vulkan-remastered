// 1048 (784 number 85): edge-light row membership is worked out from the mission's fixtures, not from what is in view.
#include "doctest.h"
#include "GameOS/gameos/beacon_row_filter.h"
#include <vector>

namespace {
struct L { float position[3]; };
}

TEST_CASE("beacon row: a row member stays lit when its neighbour is out of view from the first frame") {
    mc2::BeaconRowFilter<L> f(128.0f);
    f.addFixture(0, 0);
    f.addFixture(64, 0);
    std::vector<L> out;
    f.queue({{0, 0, 0}}, 0, 0);   // the neighbour was never queued: both lights never shared a frame on screen
    f.pack(out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].position[0] == 0.0f);
}

TEST_CASE("beacon row: an isolated fixture stays dark") {
    mc2::BeaconRowFilter<L> f(128.0f);
    f.addFixture(0, 0);
    std::vector<L> out;
    f.queue({{0, 0, 0}}, 0, 0);
    f.pack(out);
    CHECK(out.empty());
}

TEST_CASE("beacon row: shutdown drops fixtures, candidates and membership") {
    mc2::BeaconRowFilter<L> f(128.0f);
    f.addFixture(0, 0);
    f.addFixture(64, 0);
    std::vector<L> out;
    f.queue({{0, 0, 0}}, 0, 0);
    f.pack(out);
    REQUIRE(out.size() == 1);
    out.clear();
    f.shutdown();
    CHECK(f.candidateCount() == 0);
    f.queue({{0, 0, 0}}, 0, 0);   // old fixture position, no fixture registered in the new mission
    f.pack(out);
    CHECK(out.empty());
}
