#include "doctest.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include "Gates/preferences_cfg.h"
#include "Gates/render_options_cfg.h"
#include "Gates/pilot_mouse.h"
#include "Gates/camera_smooth.h"
#include "Gates/health_bars.h"
#include "Gates/sim_speed_memory.h"
#include "Gates/zoom_out.h"
#include <algorithm>
#include <cmath>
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
        const int targets = (row.rb ? 1 : 0) + (row.ri ? 1 : 0) + (row.rf ? 1 : 0) + (row.tb ? 1 : 0) + (row.tf ? 1 : 0);
        CHECK(targets == 1);
        if (row.tb || row.tf) {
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
        "WaterReflections", "ShorelineLegacySuppress", "CpuPhongRetire", "StaticPropAmbient",
        "StaticPropIblSh", "StaticPropIblSunRotate", "StaticPropIblSunRotateFloor", "StaticPropPbr", "SunAxisFix", "SunElevationFix",
        "MechLabLocations", "OmniMechRules", "MechBayExperimental", "LastGameSpeed", "TerrainLadder", "TerrainLowKeep", "GroundSlopeLook",
        "BrightDaySky", "DaylightBoost",
        "VfxSoftParticles", "VfxLitParticles"};   // the Vulkan renderer never applies them: no row, the keys still load   // look candidates awaiting the owner OK; they get a row when accepted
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
        if (row.rf || row.tf) continue;
        int top = row.rb || row.tb ? 1 : row.first + row.count - 1;
        while (top > row.first && !gp::choiceAvailable(row, top)) --top;   // the highest choice this build offers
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

TEST_CASE("graphics panel/main DEFAULT returns every quality and effect row and the classic look members") {
    const mo::RenderOptions d;
    mo::RenderOptions r; gp::Toggles t;
    gp::applyClassicLook(r);
    r.screenBrightness = -2.f; r.drawDistance = 2;
    for (const auto& row : gp::kRows) {   // every Quality and Effects row moved off its default
        if (row.section != gp::Section::Quality && row.section != gp::Section::Effects) continue;
        if (row.rb) r.*row.rb = !(d.*row.rb);
        if (row.ri) r.*row.ri = d.*row.ri == row.first ? row.first + 1 : row.first;
    }
    gp::resetQualityEffects(r);
    for (const auto& row : gp::kRows) {
        if (row.section != gp::Section::Quality && row.section != gp::Section::Effects) continue;
        INFO(row.key);
        if (row.rb) CHECK(r.*row.rb == d.*row.rb);
        if (row.ri) CHECK(r.*row.ri == d.*row.ri);
    }
    CHECK(r.screenBrightness == d.screenBrightness); CHECK(r.drawDistance == d.drawDistance);
    CHECK(r.proceduralBeams == d.proceduralBeams); CHECK(r.shorelineLook == d.shorelineLook); CHECK(r.updatedTrees == d.updatedTrees);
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

TEST_CASE("graphics panel/Day colours row: four grades, ships Painted ground, a saved choice is kept, next mission") {
    const gp::Row* found = nullptr;
    for (const auto& row : gp::kRows) if (std::strcmp(row.key, "ColourGrade") == 0) found = &row;
    REQUIRE(found != nullptr);
    CHECK(std::string_view(found->label) == "Day colours");
    CHECK(found->ri == &mo::RenderOptions::colourGrade);
    CHECK(found->count == 4);
    CHECK(std::string_view(found->choices[0]) == "Original tint");
    CHECK(std::string_view(found->choices[1]) == "Painted ground");
    CHECK(std::string_view(found->choices[2]) == "Warm afternoon");
    CHECK(std::string_view(found->choices[3]) == "Fully painted");
    CHECK(gp::rowApplies(*found, 0, 1) == gp::Applies::NextMission);   // latched at mission load
    CHECK(mo::RenderOptions{}.colourGrade == 1);   // owner 12-22 "Yeah 1 is fine"
    mo::RenderOptions loaded{};
    CHECK(mo::cfg::loadFromText(loaded, "[MechCommander2]\nl ColourGrade = 0\n") == 1);
    CHECK(loaded.colourGrade == 0);   // a player who saved Original tint keeps it
}

TEST_CASE("graphics panel/every row says when it applies; four rows need a restart and Shadow quality only with Low") {
    int restart = 0;
    const gp::Row* shadow = nullptr;
    for (const auto& row : gp::kRows) {
        const int now = gp::rowValue(row, mo::RenderOptions{}, gp::Toggles{});
        const gp::Applies a = gp::rowApplies(row, now, now);
        CHECK((a == gp::Applies::Now) == (gp::appliesTag(a) == nullptr));
        if (row.tb) CHECK(a == gp::Applies::Accept);
        if (row.tf) CHECK(a == gp::Applies::NextMission);
        const std::string_view k = row.key;   // concrete is cached in static locals; buildings and menu art load at start
        if (a == gp::Applies::Restart) { ++restart; CHECK((k == "StockOverlayConcrete" || k == "RemasteredBuildings" || k == "MenuStyle" || k == "RestoredLeaves")); }   // the leaf pass needs device features
        if (k == "GroundPebbles" || k == "GroundGrass") {
            CHECK(gp::rowApplies(row, 0, 1) == gp::Applies::NextMission);
            CHECK(gp::rowApplies(row, 1, 0) == gp::Applies::NextMission);
        }
        if (k == "ShadowQuality") shadow = &row;
    }
    CHECK(restart == 4);
    REQUIRE(shadow != nullptr);
    CHECK(gp::rowApplies(*shadow, 1, 2) == gp::Applies::Now);
    CHECK(gp::rowApplies(*shadow, 2, 1) == gp::Applies::Now);
    CHECK(gp::rowApplies(*shadow, 0, 1) == gp::Applies::Restart);
    CHECK(gp::rowApplies(*shadow, 1, 0) == gp::Applies::Restart);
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
    for (const char* key : {"PilotMode", "PilotAimAssist", "PilotCamera", "PilotDisplay", "CockpitFrame", "PilotSteering", "PilotRumble", "PilotMouseSens", "PilotInvertY"})
        for (const auto& row : gp::kRows) if (std::strcmp(row.key, key) == 0) CHECK(row.section == gp::Section::Pilot);
    for (const auto& row : gp::kRows) if (std::strcmp(row.key, "WasdLayout") == 0) CHECK(row.section == gp::Section::Camera);
    // DEFAULT on the CONTROLS page resets only those sections
    mo::RenderOptions r; r.pilotMouseSens = 3.f; r.pilotInvertY = true; r.wasdLayout = false; r.shadowQuality = 0;
    gp::resetControls(r);
    CHECK(r.pilotMouseSens == 1.f); CHECK_FALSE(r.pilotInvertY); CHECK(r.wasdLayout);
    CHECK(r.shadowQuality == 0);
    CHECK(r.cockpitFrame);
    CHECK(mo::cfg::loadFromText(r, "[MechCommander2]\nb CockpitFrame = FALSE\n") == 1);
    CHECK_FALSE(r.cockpitFrame);
    gp::resetControls(r);
    CHECK(r.cockpitFrame);
}

TEST_CASE("graphics panel/camera smoothing: the default is today's alpha, 0 is the legacy snap, env wins") {
    namespace cs = mc2::camsmooth;
    const float tau = cs::tauSeconds(false, 100.f, mo::RenderOptions{}.cameraSmoothMs);
    CHECK(tau == 100.f * 0.001f);
    for (const float dt : {1.f / 60.f, 1.f / 240.f}) CHECK(cs::alpha(tau, dt) == std::min(1.f - std::exp(-dt / (100.f * 0.001f)), 1.f));
    CHECK(cs::alpha(cs::tauSeconds(false, 100.f, 0.f), 1.f / 60.f) == 1.0f);
    CHECK(cs::tauSeconds(true, 250.f, 100.f) == 250.f * 0.001f);   // MC2_CAMERA_SMOOTH still overrides
    CHECK(cs::tauSeconds(true, 9999.f, 100.f) == 2.0f);            // env clamp [0, 2000] kept
}

TEST_CASE("graphics panel/camera and game rows: defaults are today's behaviour and survive a cfg round trip") {
    const mo::RenderOptions d; const gp::Toggles t;
    CHECK(d.edgeScroll); CHECK(d.rotateSpeedMult == 1.f); CHECK_FALSE(d.rememberGameSpeed); CHECK(d.lastGameSpeed == 1.f);
    CHECK(t.scrollSpeed == 2.f); CHECK(t.zoomSpeed == 2.f);
    mo::RenderOptions loaded{};
    CHECK(mo::cfg::loadFromText(loaded, "[MechCommander2]\nb EdgeScroll = FALSE\nf RotateSpeedMult = 2.5\nb RememberGameSpeed = TRUE\nf LastGameSpeed = 2\n") == 4);
    CHECK_FALSE(loaded.edgeScroll); CHECK(loaded.rotateSpeedMult == 2.5f); CHECK(loaded.rememberGameSpeed); CHECK(loaded.lastGameSpeed == 2.f);
}

TEST_CASE("graphics panel/remembered game speed: env > remembered > 1.0; multiplayer never") {
    namespace ss = mc2::sim;
    CHECK(ss::rememberedSeed(true, true, 2.f, false) < 0.f);    // env var wins
    CHECK(ss::rememberedSeed(false, false, 2.f, false) < 0.f);  // option off: the normal 1.0 seed
    CHECK(ss::rememberedSeed(false, true, 2.f, true) < 0.f);    // net active: 1.0
    CHECK(ss::rememberedSeed(false, true, 2.f, false) == 2.f);
    CHECK(ss::rememberedSeed(false, true, 99.f, false) == 4.f);
    CHECK(ss::shouldRecord(true, false, 2.f, 1.f, 1.f));
    CHECK_FALSE(ss::shouldRecord(false, false, 2.f, 1.f, 1.f));
    CHECK_FALSE(ss::shouldRecord(true, true, 2.f, 1.f, 1.f));
    CHECK_FALSE(ss::shouldRecord(true, false, 2.f, 2.f, 1.f));  // unchanged this mission
}

TEST_CASE("graphics panel/health bar modes map to the bar predicates") {
    namespace hb = mc2::healthbars;
    CHECK(mo::RenderOptions{}.healthBars == hb::Targets);   // default = today
    CHECK_FALSE(hb::showTargetBars(hb::Off));
    for (const int m : {hb::Targets, hb::Damaged, hb::Always}) CHECK(hb::showTargetBars(m));
    CHECK_FALSE(hb::showUnitBar(hb::Off, true)); CHECK_FALSE(hb::showUnitBar(hb::Targets, true));
    CHECK(hb::showUnitBar(hb::Damaged, true)); CHECK_FALSE(hb::showUnitBar(hb::Damaged, false));
    CHECK(hb::showUnitBar(hb::Always, false));
    CHECK_FALSE(hb::needsUnitPass(hb::Off)); CHECK_FALSE(hb::needsUnitPass(hb::Targets));
    CHECK(hb::needsUnitPass(hb::Damaged)); CHECK(hb::needsUnitPass(hb::Always));
}

TEST_CASE("graphics panel/classic look touches only the listed members and leaves performance rows alone") {
    mo::RenderOptions d;
    mo::RenderOptions r = d;
    gp::applyClassicLook(r);
    CHECK_FALSE(r.updatedTrees); CHECK_FALSE(r.remasteredBuildings); CHECK(r.stockOverlayConcrete); CHECK(r.shorelineLook == 0);
    CHECK(r.tonemapMode == 0); CHECK(r.screenBrightness == 0.f); CHECK(r.screenGamma == 1.f); CHECK_FALSE(r.skyWeather);
    CHECK_FALSE(r.fogOfWarDarkening); CHECK(r.impactDecals == 0); CHECK_FALSE(r.proceduralBeams); CHECK_FALSE(r.beamLighting);
    CHECK(r.drawDistance == 0);
    CHECK_FALSE(r.groundGrass);
    CHECK_FALSE(r.missileModels); CHECK(r.missileTrail == 0); CHECK(r.missileArc == 0);
    // everything else is exactly as it was: undo the listed members on a copy and compare with the original
    mo::RenderOptions undo = r;
    for (const auto& e : gp::kClassicLook) {
        if (e.b) undo.*e.b = d.*e.b;
        if (e.i) undo.*e.i = d.*e.i;
        if (e.f) undo.*e.f = d.*e.f;
    }
    CHECK(undo == d);
    CHECK(d.missileModels); CHECK(d.missileTrail == 2); CHECK(d.missileArc == 1);   // the default look is unchanged
}

TEST_CASE("graphics panel/ground grass: off by default, the Low preset switches it off, no preset switches it on") {
    mo::RenderOptions r;
    CHECK_FALSE(r.groundGrass);
    gp::Toggles t;
    gp::applyPreset(gp::Preset::Ultra, r, t);
    CHECK_FALSE(r.groundGrass);
    r.groundGrass = true;
    gp::applyPreset(gp::Preset::Low, r, t);
    CHECK_FALSE(r.groundGrass);
}

TEST_CASE("graphics panel/max zoom-out: Stock is x1, Far scales, default is Stock") {
    CHECK(mc2::zoomout::factor(0) == 1.0f);
    CHECK(mc2::zoomout::factor(1) == mc2::zoomout::kFarFactor);
    CHECK(mo::RenderOptions{}.maxZoomOut == 0);
}

TEST_CASE("graphics panel/HDR peak is a Display slider 0..10000 where 0 is Auto") {
    const auto row = std::find_if(std::begin(gp::kRows), std::end(gp::kRows), [](const auto& r) { return std::string_view(r.key) == "HdrPeakNits"; });
    REQUIRE(row != std::end(gp::kRows));
    CHECK(row->section == gp::Section::Display);
    CHECK(row->ctl == gp::Ctl::Slider);
    CHECK(row->lo == 0.f);
    CHECK(row->hi == 10000.f);
    CHECK(mo::RenderOptions{}.hdrPeakNits == 0.f);   // today's behaviour: ask the display
}

TEST_CASE("graphics panel/Upscaling: FSR picks set the render scale they need, Spatial leaves it") {
    const auto row = std::find_if(std::begin(gp::kRows), std::end(gp::kRows), [](const auto& r) { return std::string_view(r.key) == "Upscaler"; });
    REQUIRE(row != std::end(gp::kRows));
    CHECK(row->section == gp::Section::Quality);
    CHECK(row->count == 3);
    CHECK(mo::RenderOptions{}.upscaler == 0);
    mo::RenderOptions r;
    gp::Toggles t;
    r.renderScale = 0.8f;
    gp::setRowValue(*row, r, t, 1);
    if (!gp::kTemporalProvider) {   // POSIX: no FSR provider, the pick is refused before it changes the scale
        CHECK(r.upscaler == 0); CHECK(r.renderScale == doctest::Approx(0.8f));
        return;
    }
    CHECK(r.upscaler == 1);
    CHECK(r.renderScale == doctest::Approx(0.67f));
    gp::setRowValue(*row, r, t, 2);
    CHECK(r.renderScale == doctest::Approx(0.59f));
    r.renderScale = 0.75f;
    gp::setRowValue(*row, r, t, 0);
    CHECK(r.upscaler == 0);
    CHECK(r.renderScale == doctest::Approx(0.75f));   // Spatial leaves Render resolution as is
}

TEST_CASE("graphics panel/rows that cannot work are not offered; the menu style row needs its art") {
    for (const char* key : {"AnimatedMenuPlanet", "Autosave"}) {
        CHECK(gp::rowUnavailable(key, true));
        CHECK(gp::rowUnavailable(key, false));
    }
    CHECK(gp::rowUnavailable("MenuStyle", false));
    CHECK_FALSE(gp::rowUnavailable("MenuStyle", true));
    int hidden = 0;
    for (const auto& row : gp::kRows) hidden += gp::rowUnavailable(row.key, false) ? 1 : 0;
    CHECK(hidden == 3);   // no other row changes
}

TEST_CASE("graphics panel/Autosave is a Game choice Off, Mission start, 5 min, 10 min") {
    const auto row = std::find_if(std::begin(gp::kRows), std::end(gp::kRows), [](const auto& r) { return std::string_view(r.key) == "Autosave"; });
    REQUIRE(row != std::end(gp::kRows));
    CHECK(row->section == gp::Section::Game);
    CHECK(row->count == 4);
    CHECK(mo::RenderOptions{}.autosave == 0);
}

TEST_CASE("graphics panel/ACCESSIBILITY page: its rows ship off, DEFAULT resets only them, presets never touch them") {
    const mo::RenderOptions d;
    int accessRows = 0;
    for (const auto& row : gp::kRows) {
        if (!gp::isAccessibilitySection(row.section)) continue;
        ++accessRows;
        if (row.rb) CHECK_MESSAGE(d.*row.rb == false, row.key);   // every accessibility toggle ships off: the default game is unchanged
        if (row.tb) CHECK_MESSAGE(gp::Toggles{}.*row.tb == false, row.key);
    }
    CHECK(accessRows >= 1);
    mo::RenderOptions r; gp::Toggles t;
    gp::applyPreset(gp::Preset::Ultra, r, t);
    r.reduceFlashes = true;
    t.captions = true;
    r.texAnisoTerrain = 1;   // an ADVANCED row: accessibility DEFAULT leaves it
    CHECK(gp::detectPreset(r, t) == gp::Preset::Ultra);   // an accessibility choice is personal: it does not make the preset Custom
    for (int i = 0; i < 4; ++i) { mo::RenderOptions p = r; gp::Toggles pt = t; gp::applyPreset(static_cast<gp::Preset>(i), p, pt); CHECK(p.reduceFlashes); CHECK(pt.captions); }
    gp::resetAccessibility(r, t);
    CHECK_FALSE(r.reduceFlashes);
    CHECK_FALSE(t.captions);
    CHECK(r.texAnisoTerrain == 1);
    CHECK(std::ranges::count_if(gp::kRows, [](const auto& row) { return std::string_view(row.key) == "Captions" && row.section == gp::Section::AccessVisual; }) == 1);
    gp::resetAdvanced(r);
    CHECK(r.texAnisoTerrain == d.texAnisoTerrain);
}

TEST_CASE("graphics panel/Reduce flashes row: VISUAL column of the ACCESSIBILITY page, a ReduceFlashes check, round-trips options.cfg") {
    const gp::Row* found = nullptr;
    for (const auto& row : gp::kRows) if (std::strcmp(row.key, "ReduceFlashes") == 0) found = &row;
    REQUIRE(found != nullptr);
    CHECK(found->section == gp::Section::AccessVisual);
    CHECK(found->ctl == gp::Ctl::Check);
    CHECK(found->rb == &mo::RenderOptions::reduceFlashes);
    const mo::Option* o = findOption("ReduceFlashes");
    REQUIRE(o != nullptr);
    mo::RenderOptions loaded;
    mo::cfg::loadFromText(loaded, mo::cfg::set("[MechCommander2]\n", *o, "true"));
    CHECK(loaded.reduceFlashes);
}

TEST_CASE("graphics panel/ACCESS-02 map colour and shape rows: ACCESSIBILITY visual column, default the stock map") {
    const gp::Row* colours = nullptr;
    const gp::Row* shapes = nullptr;
    for (const auto& row : gp::kRows) {
        if (std::string(row.key) == "IffPalette") colours = &row;
        if (std::string(row.key) == "IffShapes") shapes = &row;
    }
    REQUIRE(colours != nullptr);
    REQUIRE(shapes != nullptr);
    CHECK(colours->section == gp::Section::AccessVisual);
    CHECK(shapes->section == gp::Section::AccessVisual);
    CHECK(colours->count == 4);
    CHECK(std::string(colours->choices[0]) == "Stock");
    CHECK(mo::RenderOptions{}.iffPalette == 0);
    CHECK_FALSE(mo::RenderOptions{}.iffShapes);
}
