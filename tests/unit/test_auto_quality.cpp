#include "doctest.h"
#include "../../GuiRuntime/AutoQuality.h"
#include <string>
#include <vector>

namespace aq = mc2::options::autoquality;
namespace gp = mc2::options::gfxpanel;
namespace mo = mc2::options;

namespace {
mo::DeviceInfo dev(const char* name, int type, unsigned long long mib, bool rt, bool unified = false, bool apple = false) {
    mo::DeviceInfo d;
    d.known = true; d.name = name; d.type = type; d.vramBytes = mib * aq::kMiB; d.rayQuery = rt; d.unifiedMemory = unified; d.apple = apple;
    return d;
}
}  // namespace

TEST_CASE("FSR modes follow their render scale and hide where no provider exists") {
    mo::RenderOptions r; gp::Toggles t;
    r.upscaler = 2; r.renderScale = 0.59f;
    gp::reconcileUpscaler(r); CHECK(r.upscaler == 2);   // the ratio still stands: the selection stays
    gp::applyPreset(gp::Preset::High, r, t); CHECK(r.upscaler == 0);   // a preset replaces the ratio: back to Spatial
    r.upscaler = 1; r.renderScale = 0.8f; gp::reconcileUpscaler(r); CHECK(r.upscaler == 0);
    const gp::Row* up = nullptr; const gp::Row* aa = nullptr;
    for (const gp::Row& row : gp::kRows) { if (row.ri == &mo::RenderOptions::upscaler) up = &row; if (row.ri == &mo::RenderOptions::spatialAA) aa = &row; }
    REQUIRE((up && aa));
    CHECK_FALSE(gp::choiceAvailable(*up, 2, false)); CHECK(gp::choiceAvailable(*up, 0, false));
    CHECK_FALSE(gp::choiceAvailable(*aa, 4, false)); CHECK(gp::choiceAvailable(*aa, 4, true));
    r.upscaler = 2; r.spatialAA = 4; r.renderScale = 0.59f; gp::resolveUnavailable(r, false);
    CHECK(r.upscaler == 0); CHECK(r.spatialAA == 1); CHECK(r.renderScale == doctest::Approx(0.59f));   // the scale is not reduced again
    for (const gp::Row& row : gp::kRows) CHECK(std::string_view(row.key) != "VfxSoftParticles");
}

TEST_CASE("auto quality/tier table over device descriptions") {
    struct Row { mo::DeviceInfo d; aq::Tier tier; gp::Preset preset; bool textureAuto; };
    const std::vector<Row> rows = {
        {dev("Intel HD 630", 1, 8192, false, true),   aq::Tier::SmallMemory, gp::Preset::Low, false},
        {dev("Radeon 780M, 32 GB RAM", 1, 16384, true, true), aq::Tier::Standard, gp::Preset::High, false},
        {dev("GTX 1050 Ti", 2, 4096, false),           aq::Tier::UltraAutoTextures, gp::Preset::Ultra, true},
        {dev("RTX 2070 SUPER", 2, 8192, true),         aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("RX 7900 XTX", 2, 24576, true),           aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("RTX 4060", 2, 8188, true),               aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("Apple M1", 1, 10922, false, true, true), aq::Tier::Apple, gp::Preset::High, false},
        {dev("Apple M1, 8 GB", 1, 5461, false, true, true), aq::Tier::Apple, gp::Preset::Low, false},
        {dev("2 GB discrete", 2, 2048, false),         aq::Tier::SmallMemory, gp::Preset::Low, false},
        {dev("1 GB discrete", 2, 1024, false),         aq::Tier::SmallMemory, gp::Preset::Low, false},
        {dev("llvmpipe", 4, 16000, false, true),       aq::Tier::Software, gp::Preset::Low, false},
        {dev("GTX 1060 6 GB", 2, 6069, false),         aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("GTX 1060 3 GB", 2, 3072, false),         aq::Tier::UltraAutoTextures, gp::Preset::Ultra, true},
    };
    for (const auto& r : rows) {
        INFO(r.d.name);
        const aq::Pick p = aq::pickPreset(r.d);
        CHECK(p.tier == r.tier);
        CHECK(p.preset == r.preset);
        CHECK(p.textureAuto == r.textureAuto);
    }
    CHECK(aq::pickPreset(mo::DeviceInfo{}).preset == gp::Preset::High);   // unknown device: the shipped default
}

TEST_CASE("auto quality/only a Low pick lowers the render scale; ray tracing stays on in every tier") {
    for (const auto& d : {dev("a", 1, 4096, true), dev("b", 2, 4096, true), dev("c", 2, 8192, true), dev("d", 2, 1024, true), dev("e", 4, 100, true)}) {
        mo::RenderOptions r; gp::Toggles t;
        const aq::Pick p = aq::pickPreset(d);
        aq::applyPick(p, r, t);
        CHECK(r.rtSunShadows);
        CHECK(r.rtTreeShadows);
        CHECK((r.renderScale < 1.f) == (p.preset == gp::Preset::Low));
        CHECK(aq::shownPreset(r, t, d).preset == p.preset);   // the options screen names the pick, not Custom
        CHECK(r.terrainLadder == mo::RenderOptions{}.terrainLadder);
    }
}

TEST_CASE("auto quality/ultra on a 3 to 6 GiB card leaves textures on Auto and still shows as Ultra") {
    mo::RenderOptions r; gp::Toggles t;
    const auto d = dev("GTX 1050 Ti", 2, 4096, false);
    aq::applyPick(aq::pickPreset(d), r, t);
    mo::clampToDevice(r, d);   // what the game reads on a card without ray queries
    CHECK(r.textureQuality == -1);
    const aq::Shown s = aq::shownPreset(r, t, d);
    CHECK(s.preset == gp::Preset::Ultra);
    CHECK(s.textureAuto);
    mo::RenderOptions full; gp::Toggles tf;
    aq::applyPick(aq::pickPreset(dev("x", 2, 8192, true)), full, tf);
    CHECK(full.textureQuality == 3);
    CHECK_FALSE(aq::shownPreset(full, tf, dev("x", 2, 8192, true)).textureAuto);
    r.shadowQuality = 0;
    CHECK(aq::shownPreset(r, t, d).preset == gp::Preset::Custom);   // a changed row is Custom
}

TEST_CASE("auto quality/Steam Deck gets Medium at 75 percent with ray-traced shadows off, shown as Medium") {
    for (const unsigned id : {0x163Fu, 0x1435u}) {   // LCD and OLED
        auto d = dev("AMD Custom GPU 0405", 1, 8192, true, true);
        d.vendorId = 0x1002; d.deviceId = id;
        const aq::Pick p = aq::pickPreset(d);
        CHECK(p.tier == aq::Tier::Deck);
        CHECK(p.preset == gp::Preset::Medium);
        mo::RenderOptions r; gp::Toggles t;
        aq::applyPick(p, r, t);
        CHECK(r.renderScale == doctest::Approx(0.75f));
        CHECK_FALSE(r.rtSunShadows);
        CHECK_FALSE(r.rtTreeShadows);
        CHECK(r.shadowQuality == 1);   // the rest is Medium
        mo::clampToDevice(r, d);
        CHECK(aq::shownPreset(r, t, d).preset == gp::Preset::Medium);
        const std::string saved = "FITini\r\n[MechCommander2]\r\nf RenderScale = 1\r\nFITend\r\n";
        CHECK(aq::hasSavedGraphics(saved));   // saved player settings always win
    }
    auto other = dev("Radeon 780M, 32 GB RAM", 1, 16384, true, true);   // another integrated card keeps today's choice
    other.vendorId = 0x1002; other.deviceId = 0x15BF;
    CHECK(aq::pickPreset(other).preset == gp::Preset::High);
}

TEST_CASE("auto quality/a card without ray queries has RT forced off and its rows disabled, and still matches its preset") {
    const auto noRt = dev("GTX 1050 Ti", 2, 4096, false);
    const auto rt = dev("RTX 4060", 2, 8188, true);
    mo::RenderOptions r;   // RT on, as saved
    mo::clampToDevice(r, noRt);
    CHECK_FALSE(r.rtSunShadows);
    CHECK_FALSE(r.rtTreeShadows);
    mo::RenderOptions r2;
    mo::clampToDevice(r2, rt);
    CHECK(r2.rtSunShadows);
    CHECK(r2.rtTreeShadows);
    CHECK_FALSE(mo::rtSupported(noRt));
    CHECK(mo::rtSupported(rt));
    CHECK(mo::rtSupported(mo::DeviceInfo{}));   // no device (tools): nothing forced
    int rtRows = 0;
    for (const auto& row : gp::kRows) rtRows += gp::rowNeedsRayTracing(row) ? 1 : 0;
    CHECK(rtRows == 2);
    gp::Toggles t;
    CHECK(aq::shownPreset(r, t, noRt).preset == gp::Preset::High);   // High's RT bit is clamped before comparing
}

TEST_CASE("auto quality/publish forces RT off on a card without it and the saved value comes back on an RT card") {
    mo::RenderOptions saved;   // RT on
    mo::g_device = {};
    mo::publish(saved);
    CHECK(mo::current().rtSunShadows);
    mo::setDevice(dev("GTX 1050 Ti", 2, 4096, false));
    CHECK_FALSE(mo::current().rtSunShadows);
    CHECK_FALSE(mo::current().rtTreeShadows);
    mo::publish(saved);   // every later publish clamps too
    CHECK_FALSE(mo::current().rtSunShadows);
    CHECK(saved.rtSunShadows);   // the saved struct is untouched
    mo::setDevice(dev("RTX 4060", 2, 8188, true));
    mo::publish(saved);
    CHECK(mo::current().rtSunShadows);
    mo::g_device = {};
}

TEST_CASE("auto quality/saved graphics settings are detected and never overwritten") {
    CHECK_FALSE(aq::hasSavedGraphics(""));
    CHECK_FALSE(aq::hasSavedGraphics("FITini\r\n[MechCommander2]\r\nb PilotVideos = TRUE\r\nl ResolutionX = 1920\r\nFITend\r\n"));
    // An options.cfg from released 0.1 carries the graphics keys.
    const std::string v01 = "FITini\r\n[MechCommander2]\r\nb PilotVideos = TRUE\r\nl ShadowQuality = 2\r\nl SpatialAA = 1\r\nf RenderScale = 1\r\nFITend\r\n";
    CHECK(aq::hasSavedGraphics(v01));
    mo::RenderOptions o;
    mo::cfg::loadFromText(o, v01);
    const mo::RenderOptions loaded = o;
    // CPrefs::load runs the pick only when hasSavedGraphics is false; with it true the loaded values are what the game uses.
    if (!aq::hasSavedGraphics(v01)) { gp::Toggles t; aq::applyPick(aq::pickPreset(dev("RTX 4060", 2, 8188, true)), o, t); }
    CHECK(o == loaded);
    CHECK(o.textureQuality == -1);   // High's Auto, not Ultra's 3
}

TEST_CASE("auto quality/override channel can ask a harness run for the automatic pick") {
    mo::RenderOptions o;
    std::vector<mo::Reject> rejects;
    mo::g_autoQualityForced = false;
    CHECK(mo::applyOverrides(o, "AutoQuality=1", rejects) == 1);
    CHECK(rejects.empty());
    CHECK(mo::g_autoQualityForced);
    mo::applyOverrides(o, "AutoQuality=0", rejects);
    CHECK_FALSE(mo::g_autoQualityForced);
}

TEST_CASE("auto quality/an Apple GPU starts at 70 percent render scale with the lean terrain ladder, shown as its preset, and no other tier changes") {
    const auto m1 = dev("Apple M1", 1, 10922, false, true, true);
    mo::RenderOptions r; gp::Toggles t;
    const aq::Pick p = aq::pickPreset(m1);
    aq::applyPick(p, r, t);
    CHECK(r.renderScale == doctest::Approx(0.7f));
    CHECK(r.terrainLadder == aq::kAppleTerrainLadder);
    CHECK(r.terrainLadder != mo::RenderOptions{}.terrainLadder);   // the lean cut must differ from the default (it once equalled it)
    CHECK((r.terrainLadder & 2) == 0);                             // bit 2 = detail normals + turf, the measured M1 cost (b79ecdf48)
    mo::clampToDevice(r, m1);   // what the game reads on a card without ray queries
    CHECK(aq::shownPreset(r, t, m1).preset == p.preset);   // the tuned preset still reads as its preset on the options screen
    r.renderScale = 1.f;
    r.terrainLadder = mo::RenderOptions{}.terrainLadder;
    CHECK(aq::shownPreset(r, t, m1).preset == gp::Preset::High);   // scale 1 with the full ladder is the plain preset
    r.renderScale = 0.9f;
    CHECK(aq::shownPreset(r, t, m1).preset == gp::Preset::Custom);   // any other scale is Custom
    for (const auto& d : {dev("RTX 4060", 2, 8188, true), dev("GTX 1050 Ti", 2, 4096, false), dev("Radeon 780M", 1, 16384, true, true), dev("RX 7900 XTX", 2, 24576, true)}) {
        mo::RenderOptions o; gp::Toggles tt;
        aq::applyPick(aq::pickPreset(d), o, tt);
        CHECK(o.renderScale == 1.f);   // Windows and Linux cards keep full scale
        CHECK(o.terrainLadder == mo::RenderOptions{}.terrainLadder);
    }
}

TEST_CASE("auto quality/Apple grass starts off as shown and the player's Grass choice wins, also after a restart") {
    const auto m1 = dev("Apple M1", 1, 10922, false, true, true);
    const auto savedCurrent = mo::g_current;
    const bool savedPublished = mo::g_published;
    const bool savedChanged = mo::g_publishChanged;
    const int savedEarly = mo::g_earlyReads;
    const int savedApplied = mo::g_appliedShadowQuality;
    const auto savedDevice = mo::g_device;
    mo::g_device = m1;
    mo::g_appliedShadowQuality = 2;   // the Apple tier's High preset

    mo::RenderOptions r; gp::Toggles t;
    aq::applyPick(aq::pickPreset(m1), r, t);
    CHECK_FALSE(r.grass);                       // automatic: the Grass row shows off, as it really is
    CHECK((r.terrainLadder & 2) == 0);          // the measured reduction stays the tier's start value
    CHECK(aq::shownPreset(r, t, m1).preset == gp::Preset::High);
    mo::publish(r);
    CHECK_FALSE(mo::terrainLadder(2));          // automatic: the terrain grass is off

    r.grass = true;                             // the player turns Grass on
    mo::publish(r);
    CHECK(mo::terrainLadder(2));                // the player's choice puts the grass bit back

    r.grass = false;                            // and off again
    mo::publish(r);
    CHECK_FALSE(mo::terrainLadder(2));

    // A restart with the player's saved choice: options.cfg carries the Apple ladder and the Grass row; no automatic pick runs.
    const std::string ownOn = "FITini\r\n[MechCommander2]\r\nb Grass = TRUE\r\nl TerrainLadder = 61\r\nFITend\r\n";
    CHECK(aq::hasSavedGraphics(ownOn));
    mo::RenderOptions reloadedOn;
    mo::cfg::loadFromText(reloadedOn, ownOn);
    mo::publish(reloadedOn);
    CHECK(mo::terrainLadder(2));                // own choice on survives the restart

    const std::string ownOff = "FITini\r\n[MechCommander2]\r\nb Grass = FALSE\r\nl TerrainLadder = 61\r\nFITend\r\n";
    mo::RenderOptions reloadedOff;
    mo::cfg::loadFromText(reloadedOff, ownOff);
    mo::publish(reloadedOff);
    CHECK_FALSE(mo::terrainLadder(2));          // own choice off survives the restart

    // Other machines stay exactly as they are: their pick leaves Grass alone and the full ladder.
    for (const auto& d : {dev("RTX 4060", 2, 8188, true), dev("GTX 1050 Ti", 2, 4096, false), dev("Radeon 780M", 1, 16384, true, true)}) {
        mo::RenderOptions o; gp::Toggles tt;
        aq::applyPick(aq::pickPreset(d), o, tt);
        CHECK(o.grass);
        CHECK(o.terrainLadder == 63);
        mo::publish(o);
        CHECK(mo::terrainLadder(2));
    }

    mo::g_current = savedCurrent;
    mo::g_published = savedPublished;
    mo::g_publishChanged = savedChanged;
    mo::g_earlyReads = savedEarly;
    mo::g_appliedShadowQuality = savedApplied;
    mo::g_device = savedDevice;
}
