#include "doctest.h"
#include "../../GuiRuntime/AutoQuality.h"
#include "../../Gates/ground_looks.h"
#include <string>
#include <utility>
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

TEST_CASE("An integrated Intel chip is a weak card whatever memory it reports") {
    const auto before = mo::g_device;
    auto hd = dev("Intel(R) HD Graphics 630", 1, 16321, false, true);
    hd.vendorId = 0x8086;
    mo::setDevice(hd);
    CHECK(mo::leanDevice());
    CHECK_FALSE(mo::loadWornLook());
    CHECK_FALSE(mo::wornLook());
    hd.type = 2; hd.unifiedMemory = false;   // an Arc card of its own keeps the full ground
    mo::setDevice(hd);
    CHECK_FALSE(mo::leanDevice());
    mo::setDevice(before);
}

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

TEST_CASE("auto quality/the new trees start on by the card's name") {
    for (const char* n : {"AMD Radeon RX 7900 XTX", "AMD Radeon RX 6800 XT (RADV NAVI21)", "AMD Radeon RX 9070 XT", "AMD Radeon RX 7800 XT", "NVIDIA GeForce RTX 3080",
                          "NVIDIA GeForce RTX 4070", "NVIDIA GeForce RTX 5070 Ti", "NVIDIA GeForce RTX 4090 Laptop GPU"})
        CHECK_MESSAGE(aq::startsWithNewTrees(dev(n, 2, 10240, true)), n);
    for (const char* n : {"NVIDIA GeForce RTX 2070 SUPER", "NVIDIA GeForce RTX 3060", "NVIDIA GeForce RTX 3070 Ti", "NVIDIA GeForce RTX 4060 Ti", "NVIDIA GeForce RTX 4070 Laptop GPU",
                          "NVIDIA RTX A4000", "AMD Radeon RX 6800", "AMD Radeon RX 7600 XT", "AMD Radeon RX 7900M", "AMD Radeon RX 9060 XT", "Intel(R) Arc(TM) B580 Graphics", "RTX ", ""})
        CHECK_FALSE_MESSAGE(aq::startsWithNewTrees(dev(n, 2, 16368, true)), n);
    CHECK_FALSE(aq::startsWithNewTrees(dev("NVIDIA GeForce RTX 4090", 2, 24576, false)));
    for (const auto& d : {dev("GTX 1050 Ti", 2, 4096, false), dev("RTX 2060", 2, 6144, true), dev("GTX 1080", 2, 8192, false),
                          dev("Radeon 780M", 1, 16384, true, true), dev("Apple M2", 1, 16384, true, true, true), mo::DeviceInfo{}})
        CHECK_FALSE(aq::startsWithNewTrees(d));
    mo::RenderOptions r; r.updatedTrees = r.restoredLeaves = r.rtSunShadows = true;
    CHECK(mo::newTrees(r)); r.rtSunShadows = false; CHECK_FALSE(mo::newTrees(r));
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

TEST_CASE("auto quality/Intel HD 630 by device id gets Low above the memory line only") {
    auto hd = dev("Intel(R) HD Graphics 630", 1, 16321, false, true);
    hd.vendorId = 0x8086; hd.deviceId = 0x591B;
    const aq::Pick p = aq::pickPreset(hd);
    CHECK(p.tier == aq::Tier::IntelHd630);
    CHECK(p.preset == gp::Preset::Low);
    mo::RenderOptions r; gp::Toggles t;
    aq::applyPick(p, r, t);
    CHECK(r.renderScale == doctest::Approx(0.75f));
    CHECK(r.waterDetail == 0);
    mo::clampToDevice(r, hd);
    CHECK(aq::shownPreset(r, t, hd).preset == gp::Preset::Low);
    auto small = hd; small.vramBytes = 8192 * aq::kMiB;   // 2048 MiB share: SmallMemory keeps Low
    CHECK(aq::pickPreset(small).tier == aq::Tier::SmallMemory);
    CHECK(aq::pickPreset(small).preset == gp::Preset::Low);
    auto edge = hd; edge.vramBytes = 4 * aq::kUltraMiB * aq::kMiB;   // exactly the line
    CHECK(aq::pickPreset(edge).tier == aq::Tier::IntelHd630);
    edge.vramBytes -= 4 * aq::kMiB;
    CHECK(aq::pickPreset(edge).tier == aq::Tier::SmallMemory);
    auto xe = dev("Intel(R) Iris(R) Xe Graphics", 1, 16321, true, true);   // another Intel chip: unchanged
    xe.vendorId = 0x8086; xe.deviceId = 0x9A49;
    CHECK(aq::pickPreset(xe).tier == aq::Tier::Standard);
    CHECK(aq::pickPreset(xe).preset == gp::Preset::High);
    auto sameIdOtherVendor = hd; sameIdOtherVendor.vendorId = 0x1002;
    CHECK(aq::pickPreset(sameIdOtherVendor).tier == aq::Tier::Standard);
    const std::string saved = "FITini\r\n[MechCommander2]\r\nf RenderScale = 1\r\nFITend\r\n";
    CHECK(aq::hasSavedGraphics(saved));   // a player who saved High keeps High: the pick is never applied then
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
    CHECK(rtRows == 3);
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

TEST_CASE("auto quality/Apple automatic Grass is off, player choice wins and survives reload") {
    const auto m1 = dev("Apple M1", 1, 10922, false, true, true); mo::RenderOptions r; gp::Toggles t; aq::applyPick(aq::pickPreset(m1), r, t);
    mo::publish(r); CHECK_FALSE(r.grass); CHECK_FALSE(mo::terrainLadder(2));
    r.grass = true; mo::publish(r); CHECK(mo::terrainLadder(2)); r.grass = false; mo::publish(r); CHECK_FALSE(mo::terrainLadder(2));
    std::string cfg = "FITini\r\n[MechCommander2]\r\nFITend\r\n"; const auto* g = mo::find("Grass"); const auto* l = mo::find("TerrainLadder"); mo::RenderOptions reloaded;
    cfg = mc2::options::cfg::set(cfg, *g, "TRUE"); cfg = mc2::options::cfg::set(cfg, *l, "61"); mc2::options::cfg::loadFromText(reloaded, cfg); mo::publish(reloaded); CHECK(reloaded.grass); CHECK(mo::terrainLadder(2));
    cfg = mc2::options::cfg::set(cfg, *g, "FALSE"); mc2::options::cfg::loadFromText(reloaded, cfg); mo::publish(reloaded); CHECK_FALSE(reloaded.grass); CHECK_FALSE(mo::terrainLadder(2));
    const auto m1low = dev("Apple M1, 8 GB", 1, 5461, false, true, true);
    mo::setDevice(m1low);
    mo::RenderOptions low8; gp::Toggles t8; aq::applyPick(aq::pickPreset(m1low), low8, t8);
    mo::publish(low8); CHECK(low8.baseQuality == 1); CHECK_FALSE(low8.grass); CHECK_FALSE(mo::terrainLadder(2));
    low8.grass = true; mo::publish(low8); CHECK(mo::terrainLadder(2)); CHECK(mo::terrainImages());
    low8.grass = false; mo::publish(low8); CHECK_FALSE(mo::terrainLadder(2));
    const auto* bq = mo::find("BaseQuality"); std::string lowCfg = "FITini\r\n[MechCommander2]\r\nFITend\r\n"; const auto* l2 = mo::find("TerrainLadder");
    lowCfg = mc2::options::cfg::set(lowCfg, *g, "TRUE"); lowCfg = mc2::options::cfg::set(lowCfg, *l2, "61"); lowCfg = mc2::options::cfg::set(lowCfg, *bq, "1");
    mo::RenderOptions lowSaved; mc2::options::cfg::loadFromText(lowSaved, lowCfg); mo::publish(lowSaved);
    CHECK(mo::lowCost()); CHECK(lowSaved.grass); CHECK(mo::terrainLadder(2)); CHECK(mo::terrainImages());
    lowCfg = mc2::options::cfg::set(lowCfg, *g, "FALSE"); mc2::options::cfg::loadFromText(lowSaved, lowCfg); mo::publish(lowSaved); CHECK_FALSE(mo::terrainLadder(2));
    mo::g_device = {};
}

TEST_CASE("auto quality/a mission loaded on Low still loads the ground layers a raised budget needs, except on a weak card") {
    mo::RenderOptions low;
    low.baseQuality = 1;
    mo::publish(low);
    mo::setDevice(dev("RX 7900 XTX", 2, 24560, true));
    const auto mission = std::exchange(mc2::canopy::currentMission, "mc2_15");
    CHECK((mo::leanGround() && mo::loadEarthLayers() && mo::loadSnowLayers() && mo::loadWornLook() && mo::loadForestLayers() && !mo::wornLook()));
    mo::setDevice(dev("GTX 1050", 2, 2048, false));
    CHECK_FALSE((mo::loadEarthLayers() || mo::loadSnowLayers() || mo::loadWornLook() || mo::loadForestLayers()));
    mc2::canopy::currentMission = mission;
    mo::g_device = {};
}

TEST_CASE("tune look: worn is the only name, ranges, pending until the ground is drawn, default restores, no options text") {
    namespace tl = mo::tunelook;
    const std::string before = mo::toJson(mo::current());
    const bool wornBefore = mo::wornLook();
    const char* const flip = wornBefore ? "0" : "1";
    CHECK(tl::prepare("nothing", "1") == tl::Result::Blocked);
    CHECK(tl::prepare("RenderScale", "0.75") == tl::Result::Blocked);   // an option stays out of reach
    CHECK(tl::prepare("worn", "2") == tl::Result::Blocked);
    CHECK(tl::prepare("worn", "junk") == tl::Result::Blocked);
    tl::g_awaitFrames = 0;
    if (tl::prepare("worn", flip) != tl::Result::Latched) {
        CHECK(mo::wornLook() != wornBefore);
        CHECK(tl::prepare("WORN", flip) == tl::Result::Pending);   // the island has not reported ready yet
        tl::g_awaitFrames = 0;                                     // what the island does after its ready frames
        CHECK(tl::prepare("worn", flip) == tl::Result::Ok);
        CHECK(tl::prepare("worn", "default") == tl::Result::Pending);
        tl::g_awaitFrames = 0;
        tl::g_awaitExpired = true;                                 // the cap ran out before the ground was ready
        CHECK(tl::prepare("worn", "default") == tl::Result::Unready);
        tl::g_awaitExpired = false;
    }
    CHECK(tl::prepare("worn", "default") == tl::Result::Ok);
    CHECK(mo::wornLook() == wornBefore);
    CHECK(mo::find("worn") == nullptr);
    CHECK(mo::toJson(mo::current()) == before);   // the override is no option: the options text is unchanged
}

TEST_CASE("The fog pass is never drawn on a Steam Deck, and is on another card with the same settings") {
    const auto before = mo::g_device;
    const int savedShadow = mo::g_appliedShadowQuality, savedBase = mo::g_appliedBaseQuality;
    mo::g_appliedShadowQuality = 2; mo::g_appliedBaseQuality = 2;   // the renderer started on a full preset
    for (const unsigned id : {0x163Fu, 0x1435u}) {   // LCD and OLED
        auto d = dev("AMD Custom GPU 0405", 1, 8192, true, true);
        d.vendorId = 0x1002; d.deviceId = id;
        mo::setDevice(d);
        CHECK_FALSE(mo::lowCost());
        CHECK_FALSE(mo::fogDrawn());
        for (const auto& row : gp::kRows) if (row.ri == &mo::RenderOptions::valleyFog) CHECK(gp::rowFogUndrawn(row));
        d.deviceId = 0x1234;
        mo::setDevice(d);
        CHECK(mo::fogDrawn());
        for (const auto& row : gp::kRows) if (row.ri == &mo::RenderOptions::valleyFog) CHECK_FALSE(gp::rowFogUndrawn(row));
    }
    mo::g_appliedShadowQuality = savedShadow; mo::g_appliedBaseQuality = savedBase;
    mo::setDevice(before);
}

TEST_CASE("auto quality/chips that share the processor's power start on match-the-display, other devices keep the limit") {
    const auto limitAfter = [](const mo::DeviceInfo& d, int put) {
        mo::RenderOptions r; gp::Toggles t;
        r.frameRateLimit = put;
        aq::applyPick(aq::pickPreset(d), r, t);
        return r.frameRateLimit;
    };
    auto deck = dev("AMD Custom GPU 0405", 1, 8192, true, true);
    deck.vendorId = 0x1002;
    for (const unsigned id : {0x163Fu, 0x1435u}) { deck.deviceId = id; CHECK(limitAfter(deck, 0) == 6); }
    auto intel = dev("Intel(R) HD Graphics 630", 1, 16321, false, true);
    intel.vendorId = 0x8086; intel.deviceId = 0x591B;
    CHECK(limitAfter(intel, 0) == 6);
    intel.deviceId = 0x9A49;
    for (const unsigned long long mib : {1024ull, 16321ull}) { intel.vramBytes = mib * aq::kMiB; CHECK(limitAfter(intel, 0) == 6); }
    CHECK(limitAfter(dev("Apple M1", 1, 16384, false, true, true), 0) == 6);
    auto other = dev("AMD Radeon Graphics", 1, 16384, false, true);
    other.vendorId = 0x1002; other.deviceId = 0x1234;
    for (const int put : {0, 2}) {
        CHECK(limitAfter(other, put) == put);
        CHECK(limitAfter(dev("d8", 2, 8192, true), put) == put);
        CHECK(limitAfter(dev("d4", 2, 4096, true), put) == put);
        CHECK(limitAfter(dev("sw", 4, 100, true), put) == put);
        CHECK(limitAfter(mo::DeviceInfo{}, put) == put);
    }
}

TEST_CASE("auto quality/a Deck or Mac still shows its tuned preset whatever the frame limit is") {
    auto deck = dev("AMD Custom GPU 0405", 1, 8192, true, true);
    deck.vendorId = 0x1002; deck.deviceId = 0x163F;
    for (const auto& d : {deck, dev("Apple M1", 1, 16384, false, true, true)}) {
        mo::RenderOptions r; gp::Toggles t;
        const aq::Pick p = aq::pickPreset(d);
        aq::applyPick(p, r, t);
        for (const int limit : {0, 2, 6}) {
            r.frameRateLimit = limit;
            CHECK(aq::shownPreset(r, t, d).preset == p.preset);
        }
    }
}
