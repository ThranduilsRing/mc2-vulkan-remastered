#include "doctest.h"
#include "../../mclib/building_gameplay_observation.h"
#include <array>
#include <sstream>
TEST_CASE("building_gameplay_observation/gate wall rubble and wrong map write")
{
    struct TerrainCell { bool passable = true, gate = false; int specialType = 0, specialID = 0, lineOfSight = 0; };
    struct Cell { int height = 0; int getLocalHeight() const { return height; } };
    std::array<TerrainCell, 2> terrain{};
    std::array<Cell, 2> runtime{};
    auto observe = [&] {
        std::ostringstream out;
        writeBuildingGameplayState(out, terrain, runtime, 2);
        return out.str();
    };
    for (int type : {1, 2}) { // Gate/wall intact cell beside permanent destroyed rubble.
        terrain[0] = {true, type == 1, type, 7, 4};
        terrain[1] = {false, false, 0, 0, 2};
        runtime[1].height = 2;
        const auto correct = observe();
        CHECK(correct.find("0,1,0,0,0,0,2;") != std::string::npos);
        terrain[1].passable = true; // Deliberately wrong permanent-rubble map write.
        CHECK(observe() != correct);
        terrain[1].passable = false;
        runtime[1].height = 3; // Deliberately wrong actual LOS write.
        CHECK(observe() != correct);
    }
}

// 1048 step 1: a building's second effect starts at activity_node1 (bdactor_update.cpp) and must stay there each frame, in
// update and in render, not jump to the first effect's activity_node. Render path: read from the source.
#include <fstream>
#include <iterator>
#include <string>
TEST_CASE("building_gameplay_observation/the second building effect stays at activity_node1")
{
    for (const char* file : {"/mclib/bdactor_update.cpp", "/mclib/bdactor_render.cpp"}) {
        INFO(file);
        std::ifstream in(std::string(MC2_REPO_ROOT) + file, std::ios::binary);
        REQUIRE(in.good());
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        const auto block = text.find("if (activity1)");
        REQUIRE(block != std::string::npos);
        const auto at = text.find("getNodeIdPosition(", block);
        REQUIRE(at != std::string::npos);
        CHECK(text.compare(at, 34, "getNodeIdPosition(activityNode1Id)") == 0);
        CHECK(text.find("GetNodeNameId(\"activity_node1\")", block) < at);
    }
}
