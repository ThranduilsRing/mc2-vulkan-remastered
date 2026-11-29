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

TEST_CASE("unit stance: only the home team outside coop carries a stance; a mission start clears every slot") {
    clearAll();
    set(7, UnitStance::Defensive);
    CHECK(getFor(7, true, false) == UnitStance::Defensive);
    CHECK(getFor(7, false, false) == UnitStance::Default);   // an enemy reusing the slot fights as issued
    CHECK(getFor(7, true, true) == UnitStance::Default);     // coop: the order is the same on every peer
    const auto order = apply(getFor(7, false, false), {kRangeShort, true});
    CHECK(order.pursue);
    CHECK(order.range == kRangeShort);
    clearAll();
    CHECK(get(7) == UnitStance::Default);
    CHECK(apply(UnitStance::Aggressive, {kRangeRamming, false}).range == kRangeRamming);   // a ramming / longest order keeps its range
    CHECK(apply(UnitStance::Aggressive, {kRangeLongest, false}).range == kRangeLongest);
}
