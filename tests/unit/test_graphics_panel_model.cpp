#include "doctest.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include "Gates/preferences_cfg.h"
#include "Gates/render_options_cfg.h"
#include "Gates/pilot_mouse.h"
#include <cstring>
#include <set>
#include <string>

namespace gp = mc2::options::gfxpanel;
namespace mo = mc2::options;

namespace {
const mo::Option* findOption(const char* key) {
    for (const auto& o : mo::kOptions) if (std::strcmp(o.key, key) == 0) return &o;
    return nullptr;
}
bool isPreferenceKey(const char* key) {
    mo::Preferences p;
    bool found = false;
    mo::forEachPreference(p, [&](const auto& k, auto&, char) { if (std::string(k) == key) found = true; });
    return found;
}
}  // namespace

TEST_CASE("graphics panel/every row edits a real config key and stays in its range") {
    std::set<std::string> seen;
    for (const auto& row : gp::kRows) {
        CHECK(seen.insert(row.key).second);   // one row per key
        const int targets = (row.rb ? 1 : 0) + (row.ri ? 1 : 0) + (row.rf ? 1 : 0) + (row.tb ? 1 : 0);
        CHECK(targets == 1);
        if (row.tb) {
            CHECK(isPreferenceKey(row.key));
        } else {
            const mo::Option* o = findOption(row.key);
            REQUIRE(o != nullptr);
            if (row.rb) CHECK(o->b == row.rb);
            if (row.ri) CHECK(o->l == row.ri);
            if (row.rf) CHECK(o->f == row.rf);
            if (row.ri) {
                CHECK(row.count > 0);
                CHECK(row.first >= o->lo);
                CHECK(row.first + row.count - 1 <= o->hi);
                CHECK(row.first + row.count - 1 == o->hi);   // every value the engine accepts is offered
                for (int i = 0; i < row.count; ++i) CHECK(row.choices[i] != nullptr);
            }
            if (row.rf) { CHECK(row.lo >= o->lo); CHECK(row.hi <= o->hi); }
        }
    }
}

TEST_CASE("graphics panel/no player option without a row") {
    // options.cfg render keys that are deliberately NOT on the tab: A/B probes and engine tuning, not player choices.
    const std::set<std::string> notPlayerFacing = {
        "HdrPeakNits", "WaterReflections", "ShorelineLegacySuppress", "CpuPhongRetire", "StaticPropAmbient",
        "StaticPropIblSh", "StaticPropIblSunRotate", "StaticPropIblSunRotateFloor", "StaticPropPbr", "SunAxisFix", "SunElevationFix",
        "MechLabLocations", "MechBayExperimental", "MissileModels", "MissileTrail", "MissileArc", "TerrainLadder", "TerrainLowKeep", "GroundRockLook"};
    std::set<std::string> rowKeys;
    for (const auto& row : gp::kRows) rowKeys.insert(row.key);
    for (const auto& o : mo::kOptions) CHECK((rowKeys.count(o.key) == 1 || notPlayerFacing.count(o.key) == 1));
    for (const auto& k : notPlayerFacing) CHECK(findOption(k.c_str()) != nullptr);
}

TEST_CASE("graphics panel/brightness and gamma are Display sliders inside their option range") {
    for (const char* key : {"ScreenBrightness", "ScreenGamma"}) {
        const auto row = std::find_if(std::begin(gp::kRows), std::end(gp::kRows), [&](const auto& entry) { return std::string_view(entry.key) == key; });
        REQUIRE(row != std::end(gp::kRows));
        CHECK(row->ctl == gp::Ctl::Slider);
        CHECK(row->section == gp::Section::Display);
        const mo::Option* o = findOption(key);
        REQUIRE(o != nullptr);
        CHECK(row->lo >= o->lo);
        CHECK(row->hi <= o->hi);
    }
}

TEST_CASE("graphics panel/tree appearance defaults to Classic") {
    const auto row = std::find_if(std::begin(gp::kRows), std::end(gp::kRows), [](const auto& entry) {
        return std::string_view(entry.key) == "UpdatedTrees";
    });
    REQUIRE(row != std::end(gp::kRows));
    mo::RenderOptions options;
    gp::Toggles toggles;
    CHECK(row->ctl == gp::Ctl::Choice);
    CHECK(gp::rowValue(*row, options, toggles) == 0);
    CHECK(std::string_view(row->choices[0]) == "Classic");
    CHECK(std::string_view(row->choices[1]) == "Remastered");
    gp::setRowValue(*row, options, toggles, 1);
    CHECK(options.updatedTrees);
}

TEST_CASE("graphics panel/presets map to values in range and shipped defaults match High quality") {
    for (int i = 0; i < 4; ++i) {
        mo::RenderOptions r; gp::Toggles t;
        gp::applyPreset(static_cast<gp::Preset>(i), r, t);
        for (const auto& row : gp::kRows) {
            if (!row.ri) continue;
            const int v = r.*row.ri;
            CHECK(v >= row.first);
            CHECK(v < row.first + row.count);
        }
        CHECK(gp::detectPreset(r, t) == static_cast<gp::Preset>(i));
    }
    mo::RenderOptions def; gp::Toggles dt;
    mo::RenderOptions high; gp::Toggles ht;
    gp::applyPreset(gp::Preset::High, high, ht);
    CHECK(gp::detectPreset(def, dt) == gp::Preset::High);
    CHECK(high == def);
}

TEST_CASE("graphics panel/presets differ, never touch the player's own display choices, and any edit reads as Custom") {
    mo::RenderOptions r; gp::Toggles t;
    r.frameRateLimit = 3; r.vsync = 0; r.backgroundMode = 1; r.cameraView = 0; r.hdrOutput = 1; r.remasteredBuildings = true;
    t.pilotVideos = false; t.hardwareMouse = false;
    const auto before = r; const auto tBefore = t;
    for (int i = 0; i < 4; ++i) {
        gp::applyPreset(static_cast<gp::Preset>(i), r, t);
        CHECK(r.frameRateLimit == before.frameRateLimit);
        CHECK(r.vsync == before.vsync);
        CHECK(r.backgroundMode == before.backgroundMode);
        CHECK(r.cameraView == before.cameraView);
        CHECK(r.hdrOutput == before.hdrOutput);
        CHECK(r.remasteredBuildings == before.remasteredBuildings);
        CHECK(t.pilotVideos == tBefore.pilotVideos);
        CHECK(t.hardwareMouse == tBefore.hardwareMouse);
        CHECK(gp::detectPreset(r, t) == static_cast<gp::Preset>(i));   // personal choices do not make it Custom
    }
    gp::applyPreset(gp::Preset::Ultra, r, t);
    r.shadowQuality = 1;
    CHECK(gp::detectPreset(r, t) == gp::Preset::Custom);
    gp::applyPreset(gp::Preset::Low, r, t);
    t.nonWeaponFx = true;
    CHECK(gp::detectPreset(r, t) == gp::Preset::Custom);
    // Each pair of presets differs in at least one value.
    for (int a = 0; a < 4; ++a) for (int b = a + 1; b < 4; ++b) {
        mo::RenderOptions ra, rb; gp::Toggles ta, tb;
        gp::applyPreset(static_cast<gp::Preset>(a), ra, ta);
        gp::applyPreset(static_cast<gp::Preset>(b), rb, tb);
        CHECK((!(ra == rb) || !(ta == tb)));
    }
}

TEST_CASE("graphics panel/Low renders below native, High/Ultra stay native, RenderScale round-trips options.cfg") {
    mo::RenderOptions r; gp::Toggles t;
    gp::applyPreset(gp::Preset::Low, r, t);
    CHECK(r.renderScale < 1.0f);
    CHECK(r.renderScale >= 0.5f);
    for (gp::Preset p : {gp::Preset::High, gp::Preset::Ultra}) { gp::applyPreset(p, r, t); CHECK(r.renderScale == 1.0f); }
    const mo::Option* o = findOption("RenderScale");
    REQUIRE(o != nullptr);
    mo::RenderOptions loaded;
    mo::cfg::loadFromText(loaded, mo::cfg::set("[MechCommander2]\n", *o, "0.75"));
    CHECK(loaded.renderScale == 0.75f);
    loaded.renderScale = 1.0f;
    mo::cfg::loadFromText(loaded, mo::cfg::set("[MechCommander2]\n", *o, "0.2"));   // out of range keeps the value
    CHECK(loaded.renderScale == 1.0f);
}

TEST_CASE("graphics panel/rows round-trip through the value accessors") {
    mo::RenderOptions r; gp::Toggles t;
    for (const auto& row : gp::kRows) {
        if (row.rf) continue;
        const int top = row.rb || row.tb ? 1 : row.first + row.count - 1;
        gp::setRowValue(row, r, t, top);
        CHECK(gp::rowValue(row, r, t) == top);
    }
}

TEST_CASE("graphics panel/ADVANCED DEFAULT resets only the advanced rows") {
    mo::RenderOptions r; gp::Toggles t;
    gp::applyPreset(gp::Preset::Low, r, t);
    r.texAnisoTerrain = 0; r.texAnisoProps = 1; r.texAnisoMechs = 2; r.texMipBias = -0.75f; r.propSpecularAA = false; r.tonemapMode = 1;
    gp::resetAdvanced(r);
    const mo::RenderOptions d;
    CHECK(r.texAnisoTerrain == d.texAnisoTerrain); CHECK(r.texAnisoProps == d.texAnisoProps); CHECK(r.texAnisoMechs == d.texAnisoMechs);
    CHECK(r.texMipBias == d.texMipBias); CHECK(r.propSpecularAA == d.propSpecularAA); CHECK(r.tonemapMode == d.tonemapMode);
    CHECK(gp::detectPreset(r, t) == gp::Preset::Low);   // the main page's preset is untouched
}

TEST_CASE("graphics panel/Pilot camera row: Pilot section, three views, default over the shoulder, persisted") {
    const gp::Row* found = nullptr;
    for (const auto& row : gp::kRows) if (std::strcmp(row.key, "PilotCamera") == 0) found = &row;
    REQUIRE(found != nullptr);
    CHECK(found->section == gp::Section::Pilot);
    CHECK(found->ri == &mo::RenderOptions::pilotCamera);
    CHECK(found->count == 3);
    mo::RenderOptions fresh{};
    CHECK(fresh.pilotCamera == 1);   // Over shoulder
    mo::RenderOptions loaded{};
    CHECK(mo::cfg::loadFromText(loaded, "[MechCommander2]\nl PilotCamera = 2\n") == 1);
    CHECK(loaded.pilotCamera == 2);  // a saved Cockpit choice comes back
    CHECK(mo::cfg::loadFromText(loaded, "[MechCommander2]\nl PilotCamera = 0\n") == 1);
    CHECK(loaded.pilotCamera == 0);
}

TEST_CASE("graphics panel/every row says when it applies; only Shadow quality needs a restart") {
    int restart = 0;
    for (const auto& row : gp::kRows) {
        const gp::Applies a = gp::rowApplies(row);
        CHECK((a == gp::Applies::Now) == (gp::appliesTag(a) == nullptr));
        if (row.tb) CHECK(a == gp::Applies::Accept);
        if (a == gp::Applies::Restart) { ++restart; CHECK(std::string_view(row.key) == "ShadowQuality"); }
    }
    CHECK(restart == 1);
    CHECK(std::string_view(gp::appliesTag(gp::Applies::Restart)) == "restart");
    CHECK(std::string_view(gp::appliesTag(gp::Applies::NextMission)) == "next mission");
    CHECK(std::string_view(gp::appliesTag(gp::Applies::Accept)) == "on accept");
}

TEST_CASE("graphics panel/rowDiffers is false at the open values and true after a change") {
    const mo::RenderOptions r0; const gp::Toggles t0;
    mo::RenderOptions r = r0; gp::Toggles t = t0;
    for (const auto& row : gp::kRows) CHECK_FALSE(gp::rowDiffers(row, r, t, r0, t0));
    r.shadowQuality = 0;
    int diff = 0;
    for (const auto& row : gp::kRows) diff += gp::rowDiffers(row, r, t, r0, t0) ? 1 : 0;
    CHECK(diff == 1);
}

TEST_CASE("graphics panel/preset then cancel: the open copies bring back the opening preset") {
    mo::RenderOptions r; gp::Toggles t;
    gp::applyPreset(gp::Preset::High, r, t);
    const mo::RenderOptions r0 = r; const gp::Toggles t0 = t;
    REQUIRE(gp::detectPreset(r, t) == gp::Preset::High);
    gp::applyPreset(gp::Preset::Low, r, t);
    CHECK(gp::detectPreset(r, t) == gp::Preset::Low);
    r = r0; t = t0;   // what OptionsGraphics::cancel does
    CHECK(gp::detectPreset(r, t) == gp::Preset::High);
    CHECK(t == t0);
}

TEST_CASE("graphics panel/pilot mouse gains: sensitivity 1 is today's constants, Invert Y flips only the pitch sign") {
    namespace pm = mc2::pilot::mouse;
    CHECK(pm::twistGain(1.f) == 60.0f);
    CHECK(pm::pitchGain(1.f, false) == 2.0f);
    CHECK(pm::pitchGain(1.f, true) == -2.0f);
    CHECK(pm::twistGain(2.f) == 120.0f);
    CHECK(pm::pitchGain(0.5f, false) == 1.0f);
    CHECK(pm::pitchGain(3.f, true) == -pm::pitchGain(3.f, false));
    const mo::RenderOptions d;
    CHECK(d.pilotMouseSens == 1.0f);
    CHECK_FALSE(d.pilotInvertY);
}

TEST_CASE("graphics panel/Pilot rows sit in Section::Pilot and the CONTROLS sections own the moved rows") {
    for (const char* key : {"PilotMode", "PilotAimAssist", "PilotCamera", "PilotSteering", "PilotMouseSens", "PilotInvertY"})
        for (const auto& row : gp::kRows) if (std::strcmp(row.key, key) == 0) CHECK(row.section == gp::Section::Pilot);
    for (const auto& row : gp::kRows) if (std::strcmp(row.key, "WasdLayout") == 0) CHECK(row.section == gp::Section::Camera);
    // DEFAULT on the CONTROLS page resets only those sections
    mo::RenderOptions r; r.pilotMouseSens = 3.f; r.pilotInvertY = true; r.wasdLayout = false; r.shadowQuality = 0;
    gp::resetControls(r);
    CHECK(r.pilotMouseSens == 1.f); CHECK_FALSE(r.pilotInvertY); CHECK(r.wasdLayout);
    CHECK(r.shadowQuality == 0);
}
