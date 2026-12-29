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

static std::string readRepoText(const char* rel)
{
    std::ifstream in(std::filesystem::path(MC2_RESULTS_SOURCE_ROOT) / rel, std::ios::binary);
    REQUIRE(in.good());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

TEST_CASE("Salvage screen: preview fills two thirds, values centred on their rows, whole rows, no empty frames") {
    const std::string src = readRepoText("code/salvagemecharea.cpp");
    CHECK(src.find("setFramedPose( 0.66f, -35.f, 15.f )") != std::string::npos);
    CHECK(src.find("{} tons") != std::string::npos);
    CHECK(src.find("setTopSkip( 0 )") != std::string::npos);
    CHECK(src.find("statics[i].moveTo( 519") != std::string::npos);
    CHECK(src.find("rects[11].showGUIWindow( false )") != std::string::npos);
    CHECK(src.find("rects[12].showGUIWindow( false )") != std::string::npos);
    CHECK(src.find("giveNumberBox( pText, cBillsIcon.get() )") != std::string::npos);
    CHECK(src.find("giveNumberBox( pText, weightIcon.get() )") != std::string::npos);
    CHECK(src.find("X( 30 ), Y( ALL_FITS_TOP )") != std::string::npos);
    CHECK(src.find("100 * sx, 30 * sy") != std::string::npos);
    const size_t renderAt = src.find("LogisticsScreen::render(xOffset, yOffset)");
    REQUIRE(renderAt != std::string::npos);
    const size_t bridgeAt = src.rfind("aObject::beginGuiBridge( sx, sy, ox, oy );", renderAt);
    REQUIRE(bridgeAt != std::string::npos);
    const size_t endAt = src.find("aObject::endGuiBridge();", bridgeAt);
    REQUIRE(endAt != std::string::npos);
    CHECK(endAt > renderAt);   // page buttons draw through the bridge too
    CHECK(readRepoText("gui/ascroll.cpp").find("scrollMax <= 0") != std::string::npos);
}

TEST_CASE("Salvage layout copies: one icon edge, centred value texts, centred row numbers, no title deco frame") {
    const char* copies[] = {
        "data/defs/ui/game/legacy_imgui/mcui_mr_layout.fit",
        "data/defs/ui/packages/legacy_imgui/game/mcui_mr_layout.fit",
        "data/defs/ui/packages/default/game/mcui_mr_layout.fit",
    };
    for (const char* rel : copies) {
        const std::string f = readRepoText(rel);
        CHECK(f.find("517,242,96,32") == std::string::npos);
        CHECK(f.find("517,281,96,32") == std::string::npos);
        CHECK(f.find("517,164,96,32") == std::string::npos);
        CHECK(f.find("519,242,96,32") != std::string::npos);
        CHECK(f.find("519,281,96,32") != std::string::npos);
        CHECK(f.find("519,164,96,32") != std::string::npos);
        CHECK(f.find("617,140,220,24") == std::string::npos);
        CHECK(f.find("617,134,220,24") != std::string::npos);
        CHECK(f.find("617,179,220,24") == std::string::npos);
        CHECK(f.find("617,173,220,24") != std::string::npos);
        CHECK(f.find("733,219,220,24") == std::string::npos);
        CHECK(f.find("733,212,220,24") != std::string::npos);
        CHECK(f.find("733,258,220,24") == std::string::npos);
        CHECK(f.find("733,251,220,24") != std::string::npos);
        CHECK(f.find("733,297,220,24") == std::string::npos);
        CHECK(f.find("733,290,220,24") != std::string::npos);
        CHECK(f.find("291,6,220,24") == std::string::npos);
        CHECK(f.find("291,4,220,24") != std::string::npos);
        CHECK(f.find("291,25,220,24") == std::string::npos);
        CHECK(f.find("291,27,220,24") != std::string::npos);
        CHECK(f.find("legacyFontId = 28011") == std::string::npos);
        CHECK(f.find("legacyFontId = 28015") != std::string::npos);
        CHECK(f.find("legacySection = \"SalvageAreaRect11\"\n    visible = false") != std::string::npos);
        CHECK(f.find("legacySection = \"SalvageAreaRect12\"\n    visible = false") != std::string::npos);
    }
    const char* entries[] = {
        "data/defs/ui/game/legacy_imgui/mcui_mr_salvageareaentrybox.fit",
        "data/defs/ui/packages/legacy_imgui/game/mcui_mr_salvageareaentrybox.fit",
        "data/defs/ui/packages/default/game/mcui_mr_salvageareaentrybox.fit",
    };
    for (const char* rel : entries) {
        const std::string f = readRepoText(rel);
        CHECK(f.find("243,5,46,22") == std::string::npos);
        CHECK(f.find("243,26,46,22") == std::string::npos);
        CHECK(f.find("243,7,46,22") != std::string::npos);
        CHECK(f.find("243,29,46,22") != std::string::npos);
    }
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
