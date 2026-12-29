// Mission results (salvage, pilot promotion) are 800x600-era screens drawn by Logistics::render for log_RESULTS.
// They must draw on the centred 16:9 UI canvas (gos_SetUiCanvasActive) or they stretch across a 21:9 drawable.
// Source-level guard: the engine render path needs a window, so this pins the assertion in the call site.

#include "doctest.h"
#include "economy_rules.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

using namespace mc2::rules;

namespace {
std::string readSourceFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

long numberAfter(const std::string& src, const std::string& key) {
    const auto at = src.find(key);
    REQUIRE(at != std::string::npos);
    const char* begin = src.c_str() + at + key.size();
    char* end = nullptr;
    const long value = std::strtol(begin, &end, 10);
    REQUIRE(end != begin);
    return value;
}

struct PanelRect { long left, top, right, bottom; };
struct BoxRect { long left, top, width, height; };

BoxRect summaryBox(const std::string& fit) {
    const auto section = fit.find("legacySection = \"SalvageAreaRect2\"");
    REQUIRE(section != std::string::npos);
    const auto rectAt = fit.find("rect = \"", section);
    REQUIRE(rectAt != std::string::npos);
    const char* p = fit.c_str() + rectAt + std::string("rect = \"").size();
    char* end = nullptr;
    const long x = std::strtol(p, &end, 10);
    REQUIRE(*end == ',');
    const long y = std::strtol(end + 1, &end, 10);
    REQUIRE(*end == ',');
    const long w = std::strtol(end + 1, &end, 10);
    REQUIRE(*end == ',');
    const long h = std::strtol(end + 1, &end, 10);
    return {x, y, w, h};
}

bool insideWithMargin(const PanelRect& r, const BoxRect& box, long margin) {
    return r.left >= box.left + margin && r.top >= box.top + margin
        && r.right <= box.left + box.width - margin
        && r.bottom <= box.top + box.height - margin;
}

bool overlaps(const PanelRect& a, const PanelRect& b) {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}
}

TEST_CASE("Salvage screen: interface font bridge, unknown variant text, ALL THAT FITS") {
    const std::string src = readSourceFile(std::filesystem::path(MC2_RESULTS_SOURCE_ROOT) / "code" / "salvagemecharea.cpp");
    CHECK(src.find("beginTextBridge") != std::string::npos);
    CHECK(src.find("\"unknown variant\"") != std::string::npos);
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

TEST_CASE("Salvage summary: cost lines and ALL THAT FITS stay inside the black box") {
    const std::filesystem::path root(MC2_RESULTS_SOURCE_ROOT);
    const std::string src = readSourceFile(root / "code" / "salvagemecharea.cpp");
    const std::string fit = readSourceFile(root / "data" / "defs" / "ui" / "game" / "legacy_imgui" / "mcui_mr_layout.fit");
    const BoxRect box = summaryBox(fit);
    CHECK(box.left == 24);
    CHECK(box.top == 515);
    CHECK(box.width == 519);
    CHECK(box.height == 56);
    auto constant = [&](const char* name) {
        return numberAfter(src, std::string("constexpr long ") + name + " = ");
    };
    const PanelRect allFits{
        constant("ALL_FITS_LEFT"), constant("ALL_FITS_TOP"),
        constant("ALL_FITS_LEFT") + constant("ALL_FITS_WIDTH"),
        constant("ALL_FITS_TOP") + constant("ALL_FITS_HEIGHT")};
    const PanelRect cost{
        constant("SUMMARY_COST_LEFT"), constant("SUMMARY_COST_TOP"),
        constant("SUMMARY_COST_LEFT") + constant("SUMMARY_COST_WIDTH"),
        constant("SUMMARY_COST_TOP") + constant("SUMMARY_COST_HEIGHT")};
    const PanelRect money{
        constant("SUMMARY_LEFT_LEFT"), constant("SUMMARY_COST_TOP"),
        constant("SUMMARY_LEFT_LEFT") + constant("SUMMARY_LEFT_WIDTH"),
        constant("SUMMARY_COST_TOP") + constant("SUMMARY_COST_HEIGHT")};
    const PanelRect shortfall{
        constant("SUMMARY_LEFT_LEFT"), constant("SUMMARY_LEFT_TOP"),
        constant("SUMMARY_LEFT_LEFT") + constant("SUMMARY_LEFT_WIDTH"),
        constant("SUMMARY_LEFT_TOP") + constant("SUMMARY_LEFT_HEIGHT")};
    constexpr long margin = 4;
    CHECK(insideWithMargin(allFits, box, margin));
    CHECK(insideWithMargin(cost, box, margin));
    CHECK(insideWithMargin(money, box, margin));
    CHECK(insideWithMargin(shortfall, box, margin));
    CHECK_FALSE(overlaps(allFits, cost));
    CHECK_FALSE(overlaps(allFits, money));
    CHECK_FALSE(overlaps(allFits, shortfall));
    CHECK(src.find("X( SUMMARY_COST_LEFT )") != std::string::npos);
    CHECK(src.find("X( SUMMARY_LEFT_LEFT )") != std::string::npos);
    CHECK(src.find("Y( SUMMARY_LEFT_TOP )") != std::string::npos);
    CHECK(src.find("X( ALL_FITS_LEFT )") != std::string::npos);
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
