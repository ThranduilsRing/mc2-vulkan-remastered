#include "doctest.h"
#include "group_goals_core.h"

#include <algorithm>
#include <array>
#include <random>
#include <set>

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

namespace {
struct RandomMap {
    int height = 9, width = 9;
    std::array<bool, 81> open{};
    bool getPassable(long r, long c) { return open[static_cast<std::size_t>(r * 9 + c)]; }
};
}

TEST_CASE("group goals: spawn cells are passable, free and different, and fewer open cells give fewer points") {
    std::mt19937 rng(7);
    TestLand land;
    for (int round = 0; round < 200; ++round) {
        RandomMap grid;
        long freeCells = 0;
        std::array<bool, 81> busy{};
        for (std::size_t i = 0; i < 81; ++i) {
            grid.open[i] = rng() % 3 != 0;
            busy[i] = rng() % 5 == 0;
            freeCells += grid.open[i] && !busy[i];
        }
        const auto occupied = [&busy](long r, long c) { return busy[static_cast<std::size_t>(r * 9 + c)]; };
        const long want = 1 + static_cast<long>(rng() % 6);
        const auto cells = mc2::goal_search::spawnCells(4, 4, want, grid, land, occupied);
        CHECK(static_cast<long>(cells.size()) <= std::min(want, freeCells));
        std::set<std::pair<int, int>> seen;
        for (const auto& cell : cells) {
            const int r = static_cast<int>(cell.y), c = static_cast<int>(cell.x);
            CHECK(grid.getPassable(r, c));
            CHECK_FALSE(occupied(r, c));
            CHECK(seen.emplace(r, c).second);
        }
        CHECK(cells == mc2::goal_search::spawnCells(4, 4, want, grid, land, occupied));
    }
}

TEST_CASE("group goals: a group jump gives each jumper an open cell in its own range, all different, and names the refused") {
    std::mt19937 rng(11);
    TestLand land;
    for (int round = 0; round < 200; ++round) {
        std::array<long, 81> jumpMap{};
        for (auto& cell : jumpMap) cell = rng() % 3 == 0 ? -2 : -1;
        const auto before = jumpMap;
        std::array<glm::vec3, 6> from{}, goals{};
        std::array<float, 6> range{};
        std::array<bool, 6> refused{};
        const long n = 1 + static_cast<long>(rng() % 6);
        for (long i = 0; i < n; ++i) {
            from[i] = glm::vec3(float(rng() % 9), float(rng() % 9), 0.0f);
            range[i] = static_cast<float>(rng() % 8);
        }
        const long placed = mc2::goal_search::calcJumpGoals(jumpMap.data(), 9, 0, 0, 4, 4, n, goals.data(), from.data(), range.data(), land, refused.data());
        std::set<std::pair<int, int>> seen;
        long count = 0;
        for (long i = 0; i < n; ++i) {
            if (refused[i]) { CHECK(goals[i].x == -99999.0f); continue; }
            ++count;
            const int r = static_cast<int>(goals[i].y), c = static_cast<int>(goals[i].x);
            CHECK(before[r * 9 + c] == -1);
            CHECK(jumpInRange(from[i], goals[i], range[i]));
            CHECK(seen.emplace(r, c).second);
        }
        CHECK(count == placed);
        for (long i = 0; i < n; ++i) {
            if (!refused[i]) continue;
            for (int r = 0; r < 9; ++r)
                for (int c = 0; c < 9; ++c)
                    if (jumpMap[r * 9 + c] == -1) CHECK_FALSE(jumpInRange(from[i], glm::vec3(float(c), float(r), 0.0f), range[i]));
        }
    }
}

TEST_CASE("group goals: spawn cells pass a ring of movers") {
    RandomMap grid;
    grid.open.fill(true);
    TestLand land;
    const auto ring = [](long r, long c) { return (r == 4 && c == 4) || (r == 3 && c == 4) || (r == 5 && c == 4) || (r == 4 && c == 3) || (r == 4 && c == 5); };
    const auto cells = mc2::goal_search::spawnCells(4, 4, 2, grid, land, ring);
    REQUIRE(cells.size() == 2);
    for (const auto& cell : cells) CHECK_FALSE(ring(static_cast<long>(cell.y), static_cast<long>(cell.x)));
    CHECK(mc2::goal_search::spawnCells(4, 4, 3, grid, land, [](long, long) { return false; }).size() == 3);
}

TEST_CASE("group goals: spawn cells use adjacent remaining free cells") {
    RandomMap grid;
    grid.open.fill(true);
    TestLand land;
    const auto busy = [](long r, long c) { return !(r == 4 && (c == 5 || c == 6)); };
    const auto cells = mc2::goal_search::spawnCells(4, 4, 2, grid, land, busy);
    REQUIRE(cells.size() == 2);
    CHECK(cells[0].x != cells[1].x);
}
