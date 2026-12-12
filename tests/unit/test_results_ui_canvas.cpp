// Mission results (salvage, pilot promotion) are 800x600-era screens drawn by Logistics::render for log_RESULTS.
// They must draw on the centred 16:9 UI canvas (gos_SetUiCanvasActive) or they stretch across a 21:9 drawable.
// Source-level guard: the engine render path needs a window, so this pins the assertion in the call site.

#include "doctest.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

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
