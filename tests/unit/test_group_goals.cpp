#include "doctest.h"
#include "group_goals_core.h"

#include <array>

namespace {
struct TestMap {
    int height = 10, width = 10;
    bool getPassable(long, long) { return true; }
};
struct TestLand {
    void cellToWorld(int r, int c, glm::vec3& out) { out = glm::vec3(float(c), float(r), 0.0f); }
};
}

TEST_CASE("group goals: out-of-map cells stay blocked even when the goal map holds stale data") {
    std::array<GoalMapNode, GOALMAP_DIM * GOALMAP_DIM> map{};
    for (auto& node : map)
        node = GoalMapNode{100, static_cast<unsigned char>(GOALFLAG_AVAILABLE + GOALFLAG_NO_NEIGHBORS), 0};
    TestMap grid;
    TestLand land;
    std::array<glm::vec3, 8> goals{};
    const long n = mc2::goal_search::calcMoveGoals(map.data(), 0, 0, static_cast<long>(goals.size()), goals.data(), grid, land, 10000);
    REQUIRE(n == static_cast<long>(goals.size()));
    for (long i = 0; i < n; ++i) {
        CHECK(goals[i].x >= 0.0f);
        CHECK(goals[i].x < float(grid.width));
        CHECK(goals[i].y >= 0.0f);
        CHECK(goals[i].y < float(grid.height));
    }
}
