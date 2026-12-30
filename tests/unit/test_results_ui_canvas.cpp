// Mission results (salvage, pilot promotion) are 800x600-era screens drawn by Logistics::render for log_RESULTS.
// They must draw on the centred 16:9 UI canvas (gos_SetUiCanvasActive) or they stretch across a 21:9 drawable.
// Source-level guard: the engine render path needs a window, so this pins the assertion in the call site.

#include "doctest.h"
#include "economy_rules.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

using namespace mc2::rules;

TEST_CASE("Salvage screen: interface font bridge, unknown variant text, ALL THAT FITS") {
    std::ifstream in(std::filesystem::path(MC2_RESULTS_SOURCE_ROOT) / "code" / "salvagemecharea.cpp");
    REQUIRE(in.good());
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(src.find("beginTextBridge") != std::string::npos);
    CHECK(src.find("\"Unknown variant\"") != std::string::npos);
    CHECK(src.find("\"ALL THAT FITS\"") != std::string::npos);
    CHECK(src.find("salvageShortOnCash") != std::string::npos);
}

TEST_CASE("Salvage screen: ALL THAT FITS takes top rows while the money reaches, skipping unknown rows") {
    const std::vector<long> prices{10, 20, 0, 40};
    const std::vector<bool> selectable{true, true, false, true};
    CHECK(salvageAllThatFits(prices, selectable, 35, false) == std::vector<bool>{true, true, false, false});
    CHECK(salvageAllThatFits(prices, selectable, 100, false) == std::vector<bool>{true, true, false, true});
    CHECK(salvageAllThatFits(prices, selectable, 0, true) == std::vector<bool>{true, true, false, true});
    CHECK(salvageAllThatFits(prices, selectable, 5, false) == std::vector<bool>{false, false, false, false});
    CHECK_FALSE(salvageShortOnCash(10, 5, false));
    CHECK(salvageShortOnCash(5, 10, false));
    CHECK_FALSE(salvageShortOnCash(5, 10, true));
    CHECK(salvageShortOnCash(-1, -1, false));
}

TEST_CASE("Logistics::render asserts the UI canvas before drawing log_RESULTS") {
    const auto path = std::filesystem::path(MC2_RESULTS_SOURCE_ROOT) / "code" / "logistics.cpp";
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string src = ss.str();

    const size_t fn = src.find("void Logistics::render");
    REQUIRE(fn != std::string::npos);
    const size_t res = src.find("log_RESULTS", fn);
    REQUIRE(res != std::string::npos);
    const size_t draw = src.find("missionResults->render()", res);
    REQUIRE(draw != std::string::npos);
    const size_t assertAt = src.find("gos_SetUiCanvasActive( true )", res);
    REQUIRE(assertAt != std::string::npos);
    CHECK(assertAt < draw);
}
