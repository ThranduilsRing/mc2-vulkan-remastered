// Trigger: code/battle_result.h (the one end-of-battle record for all sides).
#include "doctest.h"

#include "battle_result.h"

#include <limits>

using namespace mc2::battle_result;

namespace {
std::vector<UnitState> eightUnits() {
    std::vector<UnitState> units;
    for (int i = 0; i < 4; ++i) units.push_back({0, 0, true, false, false, 10.0f});
    units.push_back({1, 1, true, false, false, 5.5f});
    units.push_back({1, 1, false, false, false, 5.0f});
    units.push_back({1, 1, true, true, false, 5.0f});
    units.push_back({1, 1, true, false, true, 5.0f});
    return units;
}
}  // namespace

TEST_CASE("Battle result: two sides are counted apart") {
    const auto rows = sides(eightUnits());
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].lost == 0);
    CHECK(rows[0].left == 4);
    CHECK(rows[1].lost == 3);
    CHECK(rows[1].left == 1);
}

TEST_CASE("Battle result: commanders of one team are ordered") {
    const std::vector<UnitState> units{{2, 5, true, false, false, 1.0f}, {2, 3, true, false, false, 1.0f}};
    const auto rows = sides(units);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].commander == 3);
    CHECK(rows[1].commander == 5);
}

TEST_CASE("Battle result: a disabled unit is lost and adds no strength") {
    const std::vector<UnitState> units{{0, 0, true, true, false, 40.0f}, {0, 0, true, false, false, 2.0f}};
    const auto rows = sides(units);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].lost == 1);
    CHECK(rows[0].strengthLeft == doctest::Approx(2.0f));
}

TEST_CASE("Battle result: the line is fixed text") {
    const auto rows = sides(eightUnits());
    CHECK(line("mc2_01", 7, 12.5, 3, rows) ==
        "[BATTLE_RESULT v1] mission=mc2_01 seed=7 time=12.50 result=3 sides=0:0:4:0:4:40.0,1:1:4:3:1:5.5");
}

TEST_CASE("Battle result: many sides with the longest numbers are not cut") {
    std::vector<Side> rows;
    constexpr int many = 64;
    for (int i = 0; i < many; ++i)
        rows.push_back({std::numeric_limits<int>::max() - i, std::numeric_limits<int>::max(), std::numeric_limits<int>::max(),
            std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), 16777216.0f});
    const auto text = line("a_long_mission_name", std::numeric_limits<unsigned>::max(), 1e7, std::numeric_limits<int>::max(), rows);
    CHECK(std::ranges::count(text, ',') == many - 1);
    CHECK(text.ends_with(":16777216.0"));
    CHECK(text.find(std::to_string(std::numeric_limits<int>::max() - (many - 1)) + ":") != std::string::npos);
}

TEST_CASE("Battle result: armor fraction holds at zero maximum and above it") {
    CHECK(armorFraction(0.0f, 0.0f) == doctest::Approx(1.0f));
    CHECK(armorFraction(5.0f, 10.0f) == doctest::Approx(0.5f));
    CHECK(armorFraction(12.0f, 10.0f) == doctest::Approx(1.0f));
}

TEST_CASE("Battle result: no units give an empty side list") {
    const auto rows = sides({});
    CHECK(rows.empty());
    CHECK(line("m", 1, 0.0, 0, rows) == "[BATTLE_RESULT v1] mission=m seed=1 time=0.00 result=0 sides=");
}
