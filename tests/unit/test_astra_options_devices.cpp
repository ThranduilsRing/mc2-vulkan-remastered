// Astra HIGH 12-19: startup options (env size, display list, duplicate monitors), device enumeration, Low shadow restart.
#include "doctest.h"
#include "GameOS/gameos/early_cfg.h"
#include "GameOS/gameos/gos_display_pick.h"
#include "GameOS/gameos/device_enum_pick.h"
#include "Gates/render_options.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include <string_view>

using namespace mc2;

static const char* kCfg =
    "[MechCommander2]\r\n"
    "lg ResolutionX = 1920\r\n"
    "lg ResolutionY = 1080\r\n"
    "b FullScreen = TRUE\r\n"
    "s Monitor = \"DELL U2723QE #2\"\r\n"
    "s GpuUuid = \"abc-123\"\r\n"
    "s AudioDevice = \"Speakers\"\r\n"
    "[Other]\r\n"
    "lg ResolutionX = 640\r\n";

TEST_CASE("astra 11: an MC2_WIDTH/MC2_HEIGHT override keeps the saved devices, monitor and fullscreen") {
    const auto cfg = earlycfg::parseStartup(kCfg);
    CHECK(cfg.monitor == "DELL U2723QE #2");
    CHECK(cfg.gpuUuid == "abc-123");
    CHECK(cfg.audioDevice == "Speakers");
    CHECK(cfg.fullscreenSet);
    CHECK(cfg.fullscreen);
    int w = 800, h = 600;
    earlycfg::applySizeOverride(w, h, cfg, 1280, 0);   // width only: the saved height still applies
    CHECK(w == 1280);
    CHECK(h == 1080);
    earlycfg::applySizeOverride(w, h, cfg, 0, 0);
    CHECK(w == 1920);
}

TEST_CASE("astra 12: no options.cfg gives an empty selection, not a reason to skip the display list") {
    const auto cfg = earlycfg::parseStartup("");
    CHECK(cfg.monitor.empty());
    CHECK_FALSE(cfg.fullscreenSet);
    int w = 800, h = 600;
    earlycfg::applySizeOverride(w, h, cfg, 0, 0);
    CHECK(w == 800);
    CHECK(displaypick::pick(displaypick::labels({"A", "B"}), cfg.monitor).index == -1);
}

TEST_CASE("astra 13: two monitors with the same name restore the one that was saved") {
    const auto names = displaypick::labels({"DELL U2723QE", "DELL U2723QE"});
    REQUIRE(names.size() == 2);
    CHECK(names[0] != names[1]);
    CHECK(names[0] == "DELL U2723QE");   // an unrepeated or first name stays as saved before
    CHECK(displaypick::pick(names, names[1]).index == 1);
    CHECK(displaypick::pick(names, names[0]).index == 0);
    CHECK(displaypick::labels({"A", "B"}) == std::vector<std::string>{"A", "B"});
}

TEST_CASE("astra 5: device index 0 names the accepted device at 0, not the active one") {
    CHECK(deviceenum::fromAcceptedList(0, 2));
    CHECK(deviceenum::fromAcceptedList(1, 2));
    CHECK_FALSE(deviceenum::fromAcceptedList(2, 2));
    CHECK_FALSE(deviceenum::fromAcceptedList(-1, 2));
    CHECK_FALSE(deviceenum::fromAcceptedList(0, 0));
}

TEST_CASE("astra 25: selecting Low while High is applied does not turn the lean paths on until restart") {
    const auto saved = options::g_current;
    const int savedApplied = options::g_appliedShadowQuality;
    options::g_current = {};
    options::g_current.baseQuality = 2;
    options::g_current.terrainLowKeep = 0;
    options::g_current.shadowQuality = 2;
    options::g_appliedShadowQuality = 2;     // the renderer started at High
    options::g_current.shadowQuality = 0;    // the player picks Low
    CHECK_FALSE(options::lowCost());
    CHECK_FALSE(options::leanShadows());
    options::g_appliedShadowQuality = 0;     // after the restart
    CHECK(options::lowCost());
    CHECK(options::leanShadows());
    options::g_appliedShadowQuality = savedApplied;
    options::g_current = saved;
}

TEST_CASE("Low preset or Rendering budget while Normal is applied keeps the lean paths off until restart") {
    const auto saved = options::g_current;
    const int savedShadow = options::g_appliedShadowQuality, savedBase = options::g_appliedBaseQuality;
    options::g_current = {};
    options::g_current.terrainLowKeep = 0;
    options::g_appliedShadowQuality = 2;
    options::g_appliedBaseQuality = 2;       // the renderer started on Normal
    options::g_current.baseQuality = 1;      // the player picks Low
    CHECK_FALSE(options::lowCost());
    options::g_appliedBaseQuality = 1;       // after the restart
    CHECK(options::lowCost());
    for (const auto& row : mc2::options::gfxpanel::kRows)
        if (std::string_view(row.key) == "BaseQuality") {
            CHECK(mc2::options::gfxpanel::rowApplies(row, 2, 1) == mc2::options::gfxpanel::Applies::Restart);
            CHECK(mc2::options::gfxpanel::rowApplies(row, 1, 0) == mc2::options::gfxpanel::Applies::Now);
        }
    options::g_appliedShadowQuality = savedShadow; options::g_appliedBaseQuality = savedBase;
    options::g_current = saved;
}
