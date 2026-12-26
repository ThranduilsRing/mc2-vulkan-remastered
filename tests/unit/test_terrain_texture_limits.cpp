// terrain texture limits: a full table leaves overflowed tiles untextured, keeps loading, and full transitions reuse existing.
#include "doctest.h"
#include <fstream>
#include <sstream>
#include <string>
namespace {
std::string readSource(const char* relative)
{
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relative, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    return all.str();
}
}
TEST_CASE("terrain texture limit reports once, keeps loading, and full transitions reuse existing") {
    const auto txm = readSource("mclib/terrtxm.cpp");
    const auto terrainInit = readSource("mclib/terrain_init.cpp");
    const auto terrain = readSource("mclib/terrain.cpp");
    REQUIRE(!txm.empty());
    REQUIRE(!terrainInit.empty());
    REQUIRE(!terrain.empty());
    CHECK(txm.find("return reportLimit(") == std::string::npos);
    CHECK(txm.find("if (limitReported)") != std::string::npos);
    CHECK(txm.find("remaining terrain textures not loaded") != std::string::npos);
    CHECK(txm.find("terrain tile left blank") == std::string::npos);
    CHECK(txm.find("terrain tile uses slot 0") != std::string::npos);
    CHECK(terrainInit.find("if (terrainTextures->init(") == std::string::npos);
    CHECK(terrainInit.find("if (initTerrainTextures(") == std::string::npos);
    CHECK(terrain.find("return init( realVerticesMapSide,") == std::string::npos);
    const auto create = txm.find("long TerrainTextures::createTransition");
    const auto search = txm.find("for (long i=0;i<nextTransition;i++)", create);
    const auto full = txm.find("if (nextTransition >= MAX_MC2_TRANSITIONS)", create);
    REQUIRE(create != std::string::npos);
    REQUIRE(search != std::string::npos);
    REQUIRE(full != std::string::npos);
    CHECK(search < full);
}
