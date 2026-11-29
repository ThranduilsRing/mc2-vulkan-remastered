// Trigger: code/unit_stance.h (stance -> attack order parameters and the STNC save round trip).
#include "doctest.h"
#include "unit_stance.h"

using namespace mc2::stance;

TEST_CASE("unit stance: default leaves the order, defensive never pursues, aggressive closes to optimal") {
    CHECK(apply(UnitStance::Default, {kRangeShort, true}).pursue);
    CHECK(apply(UnitStance::Default, {kRangeShort, true}).range == kRangeShort);
    const auto d = apply(UnitStance::Defensive, {kRangeOptimal, true});
    CHECK_FALSE(d.pursue);
    CHECK(d.range == kRangeOptimal);
    const auto a = apply(UnitStance::Aggressive, {kRangeDefault, false});
    CHECK(a.pursue);
    CHECK(a.range == kRangeOptimal);
    CHECK(apply(UnitStance::Aggressive, {kRangeLong, true}).range == kRangeLong);   // an explicit range choice wins
    CHECK_FALSE(apply(UnitStance::Aggressive, {kRangeCurrent, false}).pursue);       // fire-from-here stays
}

TEST_CASE("unit stance: save round trip; empty table saves nothing; bad entries reject") {
    std::array<UnitStance, kMaxSlots> t{};
    CHECK(saveSection(t).empty());
    t[3] = UnitStance::Defensive;
    t[17] = UnitStance::Aggressive;
    const auto bytes = saveSection(t);
    REQUIRE_FALSE(bytes.empty());
    std::array<UnitStance, kMaxSlots> back{};
    REQUIRE(restoreSection(bytes, back));
    CHECK(back == t);
    auto bad = bytes;
    bad.back() = 9;   // last entry's stance byte
    std::array<UnitStance, kMaxSlots> untouched{};
    untouched[5] = UnitStance::Aggressive;
    auto copy = untouched;
    CHECK_FALSE(restoreSection(bad, copy));
    CHECK(copy == untouched);
}
