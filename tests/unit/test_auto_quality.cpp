#include "doctest.h"
#include "../../GuiRuntime/AutoQuality.h"
#include "RenderCore/GpuResidencyPolicy.h"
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

TEST_CASE("auto quality/tier table over device descriptions") {
    struct Row { mo::DeviceInfo d; aq::Tier tier; gp::Preset preset; bool textureAuto; };
    const std::vector<Row> rows = {
        {dev("Intel HD 630", 1, 8192, false, true),   aq::Tier::Standard, gp::Preset::High, false},
        {dev("Intel UHD 620, 8 GB RAM", 1, 4096, false, true), aq::Tier::Minimum, gp::Preset::Low, false},
        {dev("GTX 1050 Ti", 2, 4096, false),           aq::Tier::UltraAutoTextures, gp::Preset::Ultra, true},
        {dev("RTX 2070 SUPER", 2, 8192, true),         aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("RX 7900 XTX", 2, 24576, true),           aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("RTX 4060", 2, 8188, true),               aq::Tier::Ultra, gp::Preset::Ultra, false},
        {dev("Apple M1", 1, 10922, false, true, true), aq::Tier::Apple, gp::Preset::High, false},
        {dev("Apple M1 (not flagged)", 1, 10922, false, true), aq::Tier::Standard, gp::Preset::High, false},
        {dev("2.8 GB discrete", 2, 2899, false),       aq::Tier::Minimum, gp::Preset::Low, false},
        {dev("2 GB discrete", 2, 2048, false),         aq::Tier::Minimum, gp::Preset::Low, false},
        {dev("1 GB discrete", 2, 1024, false),         aq::Tier::Minimum, gp::Preset::Low, false},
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
    for (const auto& d : {dev("RTX 4060", 2, 8188, true), dev("GTX 1050 Ti", 2, 4096, false), dev("Intel HD 630", 1, 8192, false, true), dev("RX 7900 XTX", 2, 24576, true)}) {
        mo::RenderOptions o; gp::Toggles tt;
        aq::applyPick(aq::pickPreset(d), o, tt);
        CHECK(o.renderScale == 1.f);   // Windows and Linux cards keep full scale
        CHECK(o.terrainLadder == mo::RenderOptions{}.terrainLadder);
    }
}

TEST_CASE("auto quality/integrated graphics with a game limit under 2.9 GiB and cards under 2.9 GiB start on Low; the rest as before; a saved choice stays (1185)") {
    for (const auto& d : {dev("Intel UHD 620, 8 GB RAM", 1, 4096, false, true), dev("Radeon 680M, 8 GB RAM", 1, 4096, true, true), dev("GTX 1050 2 GB", 2, 2048, false),
                          dev("2.8 GB discrete", 2, 2899, false), dev("1 GB discrete", 2, 1024, false)}) {
        INFO(d.name);
        mo::RenderOptions r; gp::Toggles t;
        aq::applyPick(aq::pickPreset(d), r, t);
        CHECK(aq::pickPreset(d).preset == gp::Preset::Low);
        CHECK(r.shadowQuality == 0);   // the residency policy's quality 0: the smallest preset ceilings
        mo::clampToDevice(r, d);
        CHECK(aq::shownPreset(r, t, d).preset == gp::Preset::Low);
    }
    CHECK(aq::pickPreset(dev("3 GB discrete", 2, 2900, false)).preset == gp::Preset::Ultra);
    CHECK(aq::pickPreset(dev("4 GB discrete", 2, 4096, false)).preset == gp::Preset::Ultra);
    CHECK(aq::pickPreset(dev("8 GB discrete", 2, 8192, true)).preset == gp::Preset::Ultra);
    CHECK(aq::pickPreset(dev("24 GB discrete", 2, 24576, true)).preset == gp::Preset::Ultra);
    // Not every integrated GPU: the game limit decides (half the shared heap less the margin). 16 GB and 32 GB of RAM stay on High.
    CHECK(aq::gameLimitMiB(dev("Intel UHD 620, 8 GB RAM", 1, 4096, false, true)) == 1792);
    CHECK(aq::gameLimitMiB(dev("Intel HD 630, 16 GB RAM", 1, 8192, false, true)) >= aq::kUltraMiB);
    CHECK(aq::pickPreset(dev("Intel HD 630, 16 GB RAM", 1, 8192, false, true)).preset == gp::Preset::High);
    CHECK(aq::pickPreset(dev("Radeon 780M, 32 GB RAM", 1, 16384, true, true)).preset == gp::Preset::High);
    // A player who saved High on an integrated GPU keeps High: CPrefs::autoPickGraphics picks only when nothing is saved.
    const std::string savedHigh = "FITini\r\n[MechCommander2]\r\nl ShadowQuality = 2\r\nFITend\r\n";
    CHECK(aq::hasSavedGraphics(savedHigh));
    mo::RenderOptions o;
    mo::cfg::loadFromText(o, savedHigh);
    if (!aq::hasSavedGraphics(savedHigh)) { gp::Toggles t; aq::applyPick(aq::pickPreset(dev("Intel UHD 620", 1, 4096, false, true)), o, t); }
    CHECK(o.shadowQuality == 2);
}

TEST_CASE("auto quality/the terrain cache is built only when the driver and the game's own ledger both keep 2 GiB free, on every preset (1185)") {
    namespace rc = RenderCore;
    const uint64_t big = 24 * 1024 * rc::gpuMiB;
    CHECK_FALSE(rc::terrainCacheMemoryEligible(big, 1792 * rc::gpuMiB));   // MC2_GPU_BUDGET_MB=1792 on a 24 GB card: the game's limit decides
    CHECK_FALSE(rc::terrainCacheMemoryEligible(big, 768 * rc::gpuMiB));    // MC2_GPU_BUDGET_MB=768
    CHECK_FALSE(rc::terrainCacheMemoryEligible(2048 * rc::gpuMiB - 1, 8192 * rc::gpuMiB));   // the driver has less free
    CHECK_FALSE(rc::terrainCacheMemoryEligible(0, 0));
    CHECK(rc::terrainCacheMemoryEligible(2048 * rc::gpuMiB, 2048 * rc::gpuMiB));
    CHECK(rc::terrainCacheMemoryEligible(big, 8192 * rc::gpuMiB));   // a large card keeps the cache
}

TEST_CASE("auto quality/a limit under what a Low mission holds ends before the mission with a plain message; 768 MiB and more load (1185)") {
    namespace rc = RenderCore;
    CHECK(rc::missionFits(768 * rc::gpuMiB));    // MC2_GPU_BUDGET_MB=768 must load and play
    CHECK(rc::missionFits(1792 * rc::gpuMiB));
    CHECK_FALSE(rc::missionFits(768 * rc::gpuMiB - 1));
    CHECK_FALSE(rc::missionFits(0));
    // A 4 GB laptop (a ~2 GiB shared heap): the old quarter share gave 384 MiB (refused inside the mission); half gives 768 MiB.
    const uint64_t heap = 2048 * rc::gpuMiB;
    CHECK(rc::missionFits(rc::gpuBudget(rc::gpuHeapAvailable(heap, heap, 0, true, true), UINT64_MAX)));
}

TEST_CASE("auto quality/an integrated GPU on an 8 GB laptop gets more than the 768 MiB limit a Low mission did not fit (1185)") {
    namespace rc = RenderCore;
    const uint64_t heap = 4096 * rc::gpuMiB;   // the shared heap an iGPU reports with 8 GB of system RAM
    const uint64_t limit = rc::gpuBudget(rc::gpuHeapAvailable(heap, heap, 0, true, true), UINT64_MAX);
    CHECK(limit > 768 * rc::gpuMiB);   // a quarter of the heap less the 256 MiB margin was 768 MiB
    CHECK(limit == 1792 * rc::gpuMiB);
    CHECK_FALSE(rc::terrainCacheMemoryEligible(limit, limit));   // still too small to add the terrain cache on top of a mission
    CHECK(aq::pickPreset(dev("Intel UHD 620, 8 GB RAM", 1, 4096, false, true)).preset == gp::Preset::Low);   // and it starts on Low
    CHECK(rc::gpuBudget(rc::gpuHeapAvailable(heap, heap / 4, 0, true, true), UINT64_MAX) <= heap / 4);   // the driver's budget still bounds it
}
