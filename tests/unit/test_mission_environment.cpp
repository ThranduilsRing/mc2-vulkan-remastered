#include "doctest.h"
#include "../../GameOS/gameos/visual_tuning_profile.h"
#include "../../GameOS/gameos/mission_environment_gpu.h"
#include "../../GameOS/gameos/tune_mode_state.h"
#include "../../mclib/lighting_tod_json.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options.h"
#include "file.h"
#include "ffile.h"
#include "fastfile.h"
#include "inifile.h"
#include "vfs.h"
#include "../../GameAdapters/MissionEnvironmentAdapter.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#define _dup dup
#define _dup2 dup2
#define _close close
#define _fileno fileno
#endif
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

// Real profile loader/resolver; only the renderer setters are replaced.
namespace {
float exposure=1, softness=2.5f, water=0, brightness=1, additive=1, lit=0.7f, specular=0.05f;
int waterReflections=2;
std::array<float,4> grass{-0.02f,0.06f,0.22f,0.40f}, dirt{-0.02f,0.06f,0.22f,0.45f};
VisualTuningSource source(std::string text) { return {"data/visual_tuning.json","fixture",std::move(text),true}; }
struct TempProfile {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("mc2-environment-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".json");
    explicit TempProfile(const char* text) { write(text); }
    void write(const char* text) { std::ofstream f(path); f << text; REQUIRE(bool(f)); }
    ~TempProfile() { std::error_code ec; std::filesystem::remove(path,ec); }
};
}
float g_iblShStrength=0.5f;
float gos_GetExposure() { return exposure; }
void gos_SetExposure(float v) { exposure=v; }
float gos_GetTerrainShadowSoftness() { return softness; }
void gos_SetTerrainShadowSoftness(float v) { softness=v; }
float gos_GetWaterSkyTintStrength() { return water; }
void gos_SetWaterSkyTintStrength(float v) { water=v; }
int gos_GetWaterReflectionLegacy() { return waterReflections; }
void gos_SetWaterReflectionQuality(int v) { waterReflections=v; }
extern "C" float gos_vfx_getBrightness() { return brightness; }
extern "C" void gos_vfx_setBrightness(float v) { brightness=v; }
extern "C" float gos_vfx_getAdditiveBrightness() { return additive; }
extern "C" void gos_vfx_setAdditiveBrightness(float v) { additive=v; }
extern "C" float gos_vfx_getLitStrength() { return lit; }
extern "C" void gos_vfx_setLitStrength(float v) { lit=v; }
extern "C" float batcher_getMechSpecularStrength() { return specular; }
extern "C" void batcher_setMechSpecularStrength(float v) { specular=v; }
class gosPostProcess;
gosPostProcess* getGosPostProcess() { return nullptr; }  // cloud knobs: no post-process in the unit tier
void mc2SetCloudWaterScale(float) {}
extern "C" void gos_SetFogOfWarStrength(float) {}   // fog-of-war strength knob: no post-process in the unit tier
void gos_SetTerrainClassGrass(float a,float b,float c,float d) { grass={a,b,c,d}; }
void gos_GetTerrainClassGrass(float* a,float* b,float* c,float* d) { *a=grass[0];*b=grass[1];*c=grass[2];*d=grass[3]; }
void gos_SetTerrainClassDirt(float a,float b,float c,float d) { dirt={a,b,c,d}; }
void gos_GetTerrainClassDirt(float* a,float* b,float* c,float* d) { *a=dirt[0];*b=dirt[1];*c=dirt[2];*d=dirt[3]; }
namespace { float waterAbs=0.022f, waterAlpha=0.87f, waterRipple=0.22f, waterGlint=0.30f;
std::array<float,3> waterDeep{}, waterShallow{}, waterSky{}; }
float gos_GetWaterAbsorptionDensity() { return waterAbs; } void gos_SetWaterAbsorptionDensity(float v) { waterAbs=v; }
float gos_GetWaterMaxAlpha() { return waterAlpha; } void gos_SetWaterMaxAlpha(float v) { waterAlpha=v; }
float gos_GetWaterRippleGain() { return waterRipple; } void gos_SetWaterRippleGain(float v) { waterRipple=v; }
float gos_GetWaterGlintGain() { return waterGlint; } void gos_SetWaterGlintGain(float v) { waterGlint=v; }
void gos_GetWaterDeepColor(float* c) { for (int i=0;i<3;++i) c[i]=waterDeep[i]; } void gos_SetWaterDeepColor(float r,float g,float b) { waterDeep={r,g,b}; }
void gos_GetWaterShallowColor(float* c) { for (int i=0;i<3;++i) c[i]=waterShallow[i]; } void gos_SetWaterShallowColor(float r,float g,float b) { waterShallow={r,g,b}; }
void gos_GetWaterSkyTintColor(float* c) { for (int i=0;i<3;++i) c[i]=waterSky[i]; } void gos_SetWaterSkyTintColor(float r,float g,float b) { waterSky={r,g,b}; }
extern float g_shoreWetRun;
extern float g_waterSwashFront;
namespace { std::array<float,4> matBoost{0.9f,0.5f,1.1f,2.5f}; std::array<float,5> matTiling{3,2,1,6,1}; }
void gos_GetTerrainMatNormalBoost(float* r,float* g,float* d,float* c) { *r=matBoost[0];*g=matBoost[1];*d=matBoost[2];*c=matBoost[3]; }
void gos_SetTerrainMatNormalBoost(float r,float g,float d,float c) { matBoost={r,g,d,c}; }
void gos_GetTerrainMatTiling(float* r,float* g,float* d,float* c,float* s) { *r=matTiling[0];*g=matTiling[1];*d=matTiling[2];*c=matTiling[3];*s=matTiling[4]; }
void gos_SetTerrainMatTiling(float r,float g,float d,float c,float s) { matTiling={r,g,d,c,s}; }
void gos_SetTerrainTintStrengthScale(float) {}

TEST_CASE("MissionEnvironment/tune mode live edits save per panel and load back on the next mission load") {
    TempProfile file(R"({"defaults":{"exposure":1.1},"missions":{"other":{"exposure":1.4}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("paradise");
    CHECK(waterRipple==0.22f); CHECK(waterDeep==std::array<float,3>{0.03f,0.13f,0.20f}); CHECK(g_shoreWetRun==16.0f);
    REQUIRE(visualTuning_setLive("waterRippleGain",0.5f));
    REQUIRE(visualTuning_setLive("waterDeepColorG",0.25f));
    REQUIRE(visualTuning_setLive("shoreWetRun",24.0f));
    const auto flatLoaded=visualTuning_value("terrainNormalFlatStrength");   // the base loose profile may author it
    REQUIRE(visualTuning_setLive("terrainNormalFlatStrength",1.5f));
    CHECK_FALSE(visualTuning_setLive("shoreWetRun",0.0f));      // band width divides: refused, value kept
    CHECK_FALSE(visualTuning_setLive("noSuchKey",1.0f));
    CHECK(waterRipple==0.5f); CHECK(waterDeep[1]==0.25f); CHECK(g_shoreWetRun==24.0f);   // live: applied at once
    REQUIRE(visualTuning_setLive("terrainMatTilingGrass",5.0f)); CHECK(matTiling[1]==5.0f); CHECK(matTiling[0]==3.0f);
    REQUIRE(visualTuning_setLive("shoreSwashFront",20.0f)); CHECK(g_waterSwashFront==20.0f);
    CHECK(visualTuning_defaultValue("shoreFoamStrength")==0.0f);   // shore foam stays off by default (owner 11-28)
    REQUIRE(visualTuning_setLive("terrainClassGrassGmRLo", 0.2f));
    REQUIRE(visualTuning_setLive("terrainClassGrassGmRHi", 0.1f));
    CHECK_FALSE(visualTuning_saveKeys({"terrainClassGrassGmRLo","terrainClassGrassGmRHi"},false));
    CHECK(visualTuning_value("terrainNormalFlatStrength")==1.5f);
    // The water panel saves only its keys into this mission's entry; the terrain edit stays unsaved.
    REQUIRE(visualTuning_saveKeys({"waterRippleGain","waterDeepColorR","waterDeepColorG","waterDeepColorB","shoreWetRun"},false));
    CHECK(visualTuning_savedValue("waterRippleGain")==0.5f);
    CHECK(visualTuning_savedValue("terrainNormalFlatStrength")==flatLoaded);
    nlohmann::json saved; { std::ifstream input(file.path); input>>saved; }   // closed before the next save renames over it
    CHECK(saved["missions"]["other"]["exposure"]==1.4);
    CHECK(saved["defaults"]["exposure"]==1.1);
    CHECK_FALSE(saved["missions"]["paradise"].contains("terrainNormalFlatStrength"));
    CHECK(saved["missions"]["paradise"]["shoreWetRun"].get<float>()==24.0f);
    // A fresh mission load reads the saved look back; another mission keeps the defaults.
    visualTuning_applyProfile("other");
    CHECK(waterRipple==0.22f); CHECK(g_shoreWetRun==16.0f);
    visualTuning_applyProfile("paradise");
    CHECK(waterRipple==0.5f); CHECK(waterDeep[1]==0.25f); CHECK(g_shoreWetRun==24.0f);
    CHECK(visualTuning_value("terrainNormalFlatStrength")==flatLoaded);
    // Reset returns to the engine defaults (the former constants); defaults save into the "defaults" block.
    CHECK(visualTuning_defaultValue("waterRippleGain")==0.22f);
    REQUIRE(visualTuning_setLive("waterMaxAlpha",0.6f));
    REQUIRE(visualTuning_saveKeys({"waterMaxAlpha"},true));
    nlohmann::json saved2; { std::ifstream again(file.path); again>>saved2; }
    CHECK(saved2["defaults"]["waterMaxAlpha"].get<float>()==0.6f);
    CHECK(saved2["defaults"]["exposure"]==1.1);
}

TEST_CASE("MissionEnvironment/tune sun rows resolve current mission values and restore them") {
    TempProfile file(R"({"defaults":{},"missions":{}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("tune-sun-fixture");
    const std::array<float,6> baseline{38.f, -20.f, 240.f, 210.f, 180.f, 1.f};
    const char* keys[] = {"sunPitch", "sunYaw", "sunColorR", "sunColorG", "sunColorB", "sunAmbientScale"};
    visualTuning_setSunBaseline(baseline);
    for (size_t i = 0; i < baseline.size(); ++i) {
        CHECK(visualTuning_value(keys[i]) == baseline[i]);
        CHECK(visualTuning_defaultValue(keys[i]) == baseline[i]);
        CHECK(visualTuning_savedValue(keys[i]) == -1000.f);
        REQUIRE(visualTuning_setLive(keys[i], baseline[i] + 0.5f));
        REQUIRE(visualTuning_setLive(keys[i], *visualTuning_savedValue(keys[i])));
        CHECK(visualTuning_value(keys[i]) == baseline[i]);
    }
    visualTuning_setSunBaseline({180.f, 28.75f, 115.f, 115.f, 115.f, 1.f});
    extern float g_waterGlintWarm, g_waterWaveBreakup;
    REQUIRE(visualTuning_setLive("sunPitch", 50.f));
    CHECK(g_waterGlintWarm == 0.8f);
    CHECK(g_waterWaveBreakup == 0.2f);
    REQUIRE(visualTuning_setLive("sunPitch", *visualTuning_defaultValue("sunPitch")));
    CHECK(g_waterGlintWarm == 0.f);
    CHECK(g_waterWaveBreakup == 0.f);
    CHECK(visualTuning_value("sunPitch") == 180.f);
    REQUIRE(visualTuning_setLive("sunPitch", 60.f));
    REQUIRE(visualTuning_setLive("sunPitch", *visualTuning_savedValue("sunPitch")));
    CHECK(visualTuning_value("sunPitch") == 180.f);
    visualTuning_applyProfile("next-mission");
    CHECK_FALSE(visualTuning_value("sunYaw"));
}

TEST_CASE("MissionEnvironment/tune mode scene rect keeps the output aspect inside the central viewport") {
    int x=0,y=0,w=0,h=0;
    REQUIRE(tune_mode::sceneRect(3840,2160,{0.22f,0.05f,0.56f,0.95f},x,y,w,h));
    CHECK(w==static_cast<int>(3840*0.56f)); CHECK(h==static_cast<int>(2160*0.56f));
    CHECK(x>=static_cast<int>(3840*0.22f)); CHECK(x+w<=3840-static_cast<int>(3840*0.22f)+1);
    CHECK(y>=static_cast<int>(2160*0.05f)); CHECK(y+h<=2160);
    REQUIRE(tune_mode::sceneRect(1920,1080,{},x,y,w,h));
    CHECK(x==0); CHECK(y==0); CHECK(w==1920); CHECK(h==1080);   // full frac = the untouched full view
    CHECK_FALSE(tune_mode::sceneRect(0,1080,{},x,y,w,h));
}

TEST_CASE("MissionEnvironment/material normal classes resolve and reject invalid controls") {
    const auto profile = source(R"({"defaults":{"terrainNormalFlatPeriod":384,"terrainNormalFlatStrength":1.5,"terrainNormalSlopePeriod":240,"terrainNormalSlopeStrength":2,"terrainNormalCliffPeriod":256,"terrainNormalCliffStrength":1.2,"terrainNormalCementPeriod":64,"terrainNormalCementStrength":0.8},"missions":{"bad":{"terrainNormalFlatPeriod":0,"terrainNormalSlopeStrength":5},"override":{"terrainNormalFlatPeriod":512}}})");
    const auto env = visualTuning_resolve("override", {profile});
    CHECK(env.legacyTuning.at("terrainNormalFlatPeriod") == 512);
    CHECK(env.legacyTuning.at("terrainNormalFlatStrength") == 1.5f);
    CHECK(env.legacyTuning.at("terrainNormalSlopePeriod") == 240);
    CHECK(env.legacyTuning.at("terrainNormalSlopeStrength") == 2);
    CHECK(env.legacyTuning.at("terrainNormalCliffPeriod") == 256);
    CHECK(env.legacyTuning.at("terrainNormalCliffStrength") == 1.2f);
    CHECK(env.legacyTuning.at("terrainNormalCementPeriod") == 64);
    CHECK(env.legacyTuning.at("terrainNormalCementStrength") == 0.8f);
    const auto bad = visualTuning_resolve("bad", {profile});
    CHECK(bad.legacyTuning.at("terrainNormalFlatPeriod") == 384);
    CHECK(bad.legacyTuning.at("terrainNormalSlopeStrength") == 2);
    CHECK(bad.diagnostics.size() == 2);
    const auto reset = visualTuning_resolve("other", {});
    CHECK(reset.legacyTuning.at("terrainNormalFlatPeriod") == 768);
    CHECK(reset.legacyTuning.at("terrainNormalSlopeStrength") == 1);
}

TEST_CASE("MissionEnvironment/unit fill and building spill profile bounds and mission reset") {
    const auto profile = source(R"({"defaults":{"unitAmbientScale":1.2,"buildingSpillIntensityScale":1},"missions":{"a":{"unitAmbientScale":1.4,"buildingSpillIntensityScale":0.5},"invalid":{"unitAmbientScale":2.1,"buildingSpillIntensityScale":-1}}})");
    const auto a = visualTuning_resolve("a", {profile});
    CHECK(a.unitAmbientScale == 1.4f);
    CHECK(a.buildingSpillIntensityScale == 0.5f);
    const auto b = visualTuning_resolve("b", {profile});
    CHECK(b.unitAmbientScale == 1.2f);
    CHECK(b.buildingSpillIntensityScale == 1.0f);
    CHECK(a.effectiveHash != b.effectiveHash);
    const auto invalid = visualTuning_resolve("invalid", {profile});
    CHECK(invalid.unitAmbientScale == 1.2f);
    CHECK(invalid.buildingSpillIntensityScale == 1.0f);
}

TEST_CASE("MissionEnvironment/version migration preserves exact shipped tuning") {
    std::ifstream file(std::filesystem::path(MC2_REPO_ROOT)/"data/visual_tuning.json");
    REQUIRE(bool(file));
    const std::string text((std::istreambuf_iterator<char>(file)),{});
    auto old=nlohmann::json::parse(text); old.erase("schemaVersion"); old.erase("colorContract");
    for (const auto* mission : {"mc2_01","mc2_10"}) {
        const auto legacy=visualTuning_resolve(mission,{source(old.dump())});
        const auto current=visualTuning_resolve(mission,{source(text)});
        CHECK(legacy.legacyTuning==current.legacyTuning);
        CHECK(legacy.effectiveHash==current.effectiveHash);
        CHECK(legacy.sourceSchemaVersion==1);
        CHECK(current.sourceSchemaVersion==2);
        CHECK(current.legacyTuning.at("staticPropIblStrength")==0.6f);
        CHECK(current.legacyTuning.at("mechSpecularStrength")==0.05f);
        CHECK(current.output.exposureMultiplier==1.0f);
        CHECK_FALSE(current.legacyTuning.contains("mechAmbientStrength"));
    }
}

TEST_CASE("MissionEnvironment/default mission session precedence and missing mission reset") {
    auto layer=source(R"({"defaults":{"exposure":1.2,"vfxBrightness":2},"missions":{"a":{"exposure":1.5,"mechSpecularStrength":0.8}}})");
    const auto a=visualTuning_resolve("a",{layer},{{"exposure",2.0f}});
    CHECK(a.output.exposureMultiplier==2.0f);
    const auto b=visualTuning_resolve("b",{layer});
    CHECK(b.output.exposureMultiplier==1.2f);
    CHECK(b.legacyTuning.at("mechSpecularStrength")==0.05f);
    CHECK(visualTuning_resolve("c",{}).legacyTuning.at("vfxBrightness")==1.0f);
    for (float bad : {0.5f, 3.f})
        CHECK(visualTuning_resolve("a",{source(R"({"defaults":{"waterReflections":1}})")},{{"waterReflections",bad}}).legacyTuning.at("waterReflections")==1.f);
}

TEST_CASE("MissionEnvironment/output defaults neutral and mission grade resets") {
    const auto profile=source(R"({"missions":{"warm":{"gradeR":1.05,"gradeShadowsB":1.04,"vignette":0.18,"topWarmthR":1.1,"topWarmthStrength":0.25}}})");
    const auto warm=visualTuning_resolve("warm",{profile});
    CHECK(warm.output.grade[0]==1.05f);
    CHECK(warm.output.shadows[2]==1.04f);
    CHECK(warm.output.vignette==0.18f);
    CHECK(warm.output.topWarmthStrength==0.25f);
    const auto neutral=visualTuning_resolve("day",{profile});
    for (const auto* rgb : {&neutral.output.grade,&neutral.output.shadows,
             &neutral.output.highlights,&neutral.output.topWarmth})
        CHECK(*rgb==std::array<float,3>{1,1,1});
    CHECK(neutral.output.vignette==0);
    CHECK(neutral.output.topWarmthStrength==0);
    CHECK(neutral.effectiveHash!=warm.effectiveHash);
}


TEST_CASE("MissionEnvironment/reject invalid versions colors types and ranges without stale values") {
    for (const auto* bad : {"{", R"({"schemaVersion":99,"defaults":{"exposure":2}})",
            R"({"schemaVersion":2.5})", R"({"colorContract":"physical-but-not-yet-supported"})"}) {
        const auto env=visualTuning_resolve("b",{source(bad)});
        CHECK(env.output.exposureMultiplier==1.0f); CHECK_FALSE(env.diagnostics.empty());
    }
    const auto env=visualTuning_resolve("b",{source(R"({"defaults":{"exposure":"2","vfxBrightness":-2,"staticPropIblStrength":1e300,"unknown":1,"mechSpecularStrength":0.4}})")},
        {{"exposure",std::numeric_limits<float>::quiet_NaN()}});
    CHECK(env.output.exposureMultiplier==1.0f);
    CHECK(env.legacyTuning.at("vfxBrightness")==1.0f);
    CHECK(env.legacyTuning.at("staticPropIblStrength")==0.5f);
    CHECK(env.legacyTuning.at("mechSpecularStrength")==0.4f);
    CHECK(env.diagnostics.size()==5);
}

TEST_CASE("MissionEnvironment/hash is stable and zero exposure has no invalid logarithm") {
    const auto a=visualTuning_resolve("a",{source(R"({"defaults":{"exposure":0,"mechSpecularStrength":0.3}})")});
    const auto b=visualTuning_resolve("a",{source(R"({"defaults":{"mechSpecularStrength":0.3,"exposure":0}})")});
    CHECK(a.effectiveHash==b.effectiveHash);
    CHECK_FALSE(a.output.exposureEV.has_value());
    CHECK(a.output.exposureMultiplier==0);
    CHECK(a.effectiveHash!=visualTuning_resolve("a",{}).effectiveHash);
}

TEST_CASE("MissionEnvironment/real loader resets renderer state on mission and missing file") {
    TempProfile file(R"({"defaults":{"exposure":2,"mechSpecularStrength":0.8,"terrainClassGrassGmRLo":-0.5}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    mc2::gate::ScopedOverride<"MC2_MECH_SPECULAR_STRENGTH"> specularEnv(nullptr);
    visualTuning_applyProfile("not-authored");
    CHECK(exposure==2.0f); CHECK(specular==0.8f); CHECK(grass[0]==-0.5f);
    RenderCore::LegacyMissionLighting lighting; lighting.skyNumber=14; lighting.night=true;
    visualTuning_setMissionLighting(lighting);
    CHECK(visualTuning_environment().sky.shIdentity=="mission-ambient-night");
    lighting.ambientColor={0.24f,0.20f,0.16f};
    visualTuning_setMissionLighting(lighting);
    const auto& nightSky=visualTuning_environment().sky;
    CHECK(nightSky.hemisphereSky[0]==doctest::Approx(0.06f));
    CHECK(nightSky.hemisphereGround[0]==doctest::Approx(0.03f));
    for (size_t c=0;c<3;++c) {
        CHECK(0.886227f*nightSky.diffuseSh[0][c]+2.0f*0.511664f*nightSky.diffuseSh[1][c]
            ==doctest::Approx(nightSky.hemisphereSky[c]));
        for (size_t i=2;i<9;++i) CHECK(nightSky.diffuseSh[i][c]==0);
    }
    file.write(R"({"defaults":{"exposure":1.5}})");
    visualTuning_applyProfile("also-not-authored");
    CHECK(exposure==1.5f); CHECK(specular==0.05f); CHECK(grass[0]==-0.02f);
    CHECK(visualTuning_environment().lighting.skyNumber==0);
    CHECK_FALSE(visualTuning_environment().lighting.night);
    std::filesystem::remove(file.path);
    visualTuning_applyProfile("not-authored");
    CHECK(exposure==1.0f); CHECK(specular==0.05f);
}

TEST_CASE("MissionEnvironment/save migrates without losing unrelated fields or missions") {
    TempProfile file(R"({"custom":{"retain":true},"defaults":{"exposure":1},"missions":{"other":{"exposure":1.4},"a":{"customField":"retain"}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("a"); exposure=1.7f; waterReflections=1;
    REQUIRE(visualTuning_saveCurrentToMission());
    std::ifstream input(file.path); nlohmann::json saved; input>>saved;
    CHECK(saved["schemaVersion"]==2);
    CHECK(saved["custom"]["retain"]==true);
    CHECK(saved["missions"]["other"]["exposure"]==1.4);
    CHECK(saved["missions"]["a"]["customField"]=="retain");
    CHECK(saved["missions"]["a"]["exposure"].get<float>()==1.7f);
    CHECK(saved["missions"]["a"]["waterReflections"].get<int>()==1);
}

TEST_CASE("MissionEnvironment/lighting authoring round trip") {
    TempProfile file(R"({"missions":{"a":{"sunPitch":30,"exposure":1.4},"other":{"exposure":1.6}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("a");
    const std::string curve = R"({"start":0.25,"rate":0,"keys":[{"t":0,"sunPitch":28},{"t":1,"sunPitch":60}]})";
    REQUIRE(visualTuning_saveLighting("a", {{"sunPitch", 34}}, curve));
    visualTuning_applyProfile("a");
    CHECK(visualTuning_sunValue("sunPitch") == 34);
    CHECK(visualTuning_value("exposure") == 1.4f);
    const auto reopened = mc2::lighting::parseTodCurve(visualTuning_timeOfDay());
    REQUIRE((reopened && *reopened));
    CHECK((*reopened)->start == 0.25f);
    CHECK((*reopened)->keys.size() == 2);
    REQUIRE(visualTuning_saveLighting("a", {}, std::string{}));
    visualTuning_applyProfile("a");
    CHECK(visualTuning_timeOfDay().empty());
    visualTuning_applyProfile("other");
    CHECK(visualTuning_value("exposure") == 1.6f);
}

TEST_CASE("MissionEnvironment/save keeps the raw legacy water value, not the effective one") {
    TempProfile file(R"({"missions":{"a":{}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("a"); waterReflections=2;  // legacy 2 while the Off option would make the effective value 1
    REQUIRE(visualTuning_saveCurrentToMission());
    std::ifstream input(file.path); nlohmann::json saved; input>>saved;
    CHECK(saved["missions"]["a"]["waterReflections"].get<int>()==2);
}

TEST_CASE("MissionEnvironment/save skips absent sun keys and keeps a present one") {
    TempProfile file(R"({"missions":{"a":{"sunPitch":30}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("a");
    REQUIRE(visualTuning_saveCurrentToMission());
    std::ifstream input(file.path); nlohmann::json saved; input>>saved;
    CHECK(saved["missions"]["a"]["sunPitch"].get<float>()==30.0f);
    CHECK_FALSE(saved["missions"]["a"].contains("sunYaw"));
    CHECK_FALSE(saved["missions"]["a"].contains("sunAmbientScale"));
}

TEST_CASE("MissionEnvironment/invalid files cannot be overwritten by save") {
    for (const auto* bad : {"{",R"({"schemaVersion":99})"}) {
        TempProfile file(bad);
        mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
        visualTuning_applyProfile("a");
        CHECK_FALSE(visualTuning_saveCurrentToMission());
        std::ifstream input(file.path);
        CHECK(std::string((std::istreambuf_iterator<char>(input)),{})==bad);
    }
}

namespace {
struct MountedProfiles {
    std::filesystem::path previous = std::filesystem::current_path();
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("mc2-environment-vfs-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    bool owned = false;
    MountedProfiles() {
        REQUIRE_FALSE(std::filesystem::exists(root));
        owned = std::filesystem::create_directory(root);
        std::filesystem::current_path(root);
        put("data/visual_tuning.json",R"({"defaults":{"exposure":1.1}})");
        put("mods/env-a/mod.json",R"({"id":"env-a","name":"A"})");
        put("mods/env-b/mod.json",R"({"id":"env-b","name":"B"})");
        put("mods/env-active/mod.json",R"({"id":"env-active","name":"Active","dependencies":["env-a","env-b"]})");
        put("mods/env-a/data/visual_tuning.json",R"({"defaults":{"exposure":1.2}})");
        put("mods/env-b/data/visual_tuning.json",R"({"defaults":{"exposure":1.3}})");
        put("mods/env-active/data/visual_tuning.json",R"({"defaults":{"exposure":1.4},"missions":{"other":{"exposure":1.6}}})");
    }
    static void put(const std::filesystem::path& path,const char* text) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path); file<<text; REQUIRE(bool(file));
    }
    static std::string read(const std::filesystem::path& path) {
        std::ifstream file(path); return {std::istreambuf_iterator<char>(file),{}};
    }
    ~MountedProfiles() {
        mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> clear(nullptr);
        InitModSearchPaths("");
        std::filesystem::current_path(previous);
        // Only this fixture's newly created dir is owned. (The old parent_path()==temp_directory_path() guard never matched on Windows:
        // the temp path keeps its trailing backslash, so every run leaked one dir: 460 under F:/mc2-tmp on 12-17.)
        if (owned && root.is_absolute() && root.filename().string().starts_with("mc2-environment-vfs-")) {
            std::error_code error; std::filesystem::remove_all(root,error);
        }
    }
};
}

TEST_CASE("MissionEnvironment/real VFS active dependency order base fallback and editable provider") {
    MountedProfiles files;
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active("env-active");
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps(nullptr);
    mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> session(nullptr);
    InitModSearchPaths("mods");
    visualTuning_applyProfile("a");
    CHECK(exposure==1.4f);
    const auto base=files.read("data/visual_tuning.json");
    const auto dep=files.read("mods/env-b/data/visual_tuning.json");
    exposure=1.7f;
    REQUIRE(visualTuning_saveCurrentToMission());
    auto saved=nlohmann::json::parse(files.read("mods/env-active/data/visual_tuning.json"));
    CHECK(saved["missions"]["other"]["exposure"]==1.6);
    CHECK(saved["missions"]["a"]["exposure"].get<float>()==1.7f);
    CHECK(files.read("data/visual_tuning.json")==base);
    CHECK(files.read("mods/env-b/data/visual_tuning.json")==dep);
    for (const auto& [removed,expected] : std::vector<std::pair<std::string,float>>{
            {"env-active",1.2f},{"env-a",1.3f},{"env-b",1.1f}}) {
        std::filesystem::remove("mods/"+removed+"/data/visual_tuning.json");
        InitModSearchPaths("mods");
        visualTuning_applyProfile("a");
        CHECK(exposure==expected);
        CHECK_FALSE(visualTuning_saveCurrentToMission());
    }
}

TEST_CASE("MissionEnvironment/explicit session profile wins over mounted active profile") {
    MountedProfiles files;
    TempProfile overrideFile(R"({"defaults":{"exposure":2.5}})");
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active("env-active");
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps(nullptr);
    mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> session(overrideFile.path.string().c_str());
    InitModSearchPaths("mods");
    visualTuning_applyProfile("a");
    CHECK(exposure==2.5f);
    CHECK(GameAdapters::Environment::readProfileSource("data/visual_tuning.json").provider=="mod:env-active");
}

TEST_CASE("MissionWeather/VFS priority, FIT fallback and saved tick retain wetness") {
    namespace weather = GameAdapters::Environment;
    using C = RenderCore::WeatherConditions;
    const auto fixture = std::filesystem::path(MC2_REPO_ROOT) / "tests/fixtures/mods/weather-sky/data";
    MountedProfiles files;
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active("env-active");
    mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
    const auto sidecar = "data/missions/mc2_01.weather.json";
    const auto clear = "data/weather/presets/fixture/clear.json";
    const auto rain = "data/weather/presets/fixture/cold_rain.json";
    files.put(sidecar, files.read(fixture / "missions/mc2_01.weather.json").c_str());
    files.put(clear, files.read(fixture / "weather/presets/fixture/clear.json").c_str());
    files.put(rain, "{}");
    const std::string winning = std::string("mods/env-active/") + rain;
    files.put(winning, files.read(fixture / "weather/presets/fixture/cold_rain.json").c_str());
    InitModSearchPaths("mods");
    auto game = weather::readMissionWeather("mc2_01");
    REQUIRE(game);
    CHECK(weather::readProfileSource(rain).provider == "mod:env-active");
    CHECK_FALSE(weather::readMissionWeather("missing"));
    CHECK(game->sample(0, 30).conditions[C::Rain] == 0);
    CHECK(game->sample(120, 30).conditions[C::Rain] == doctest::Approx(50));
    const auto midTransition = game->sample(600, 30);
    {
        FitIniFile output;
        REQUIRE(output.create("data/roundtrip.fit") == NO_ERR);
        output.writeBlock("Weather");
        weather::writeSavedWeatherTick(output, 600);
        output.close();
    }
    FitIniFile input;
    REQUIRE(input.open("data/roundtrip.fit") == NO_ERR);
    auto preview = weather::readMissionWeather("data/missions/mc2_01.pak");
    REQUIRE(preview);
    const auto loaded = preview->sample(weather::readSavedWeatherTick(input), 30);
    CHECK(loaded.conditions.values == midTransition.conditions.values);
    CHECK(loaded.conditions.clouds == midTransition.conditions.clouds);
    CHECK(loaded.wetnessMm == midTransition.wetnessMm);
    CHECK(preview->sample(660, 30).conditions[C::Rain] == 0);
    CHECK(preview->sample(660, 30).wetnessMm == doctest::Approx(0.4333555556));
    CHECK(preview->sample(900, 30).wetnessMm < preview->sample(660, 30).wetnessMm);
    files.put(winning, "{}");
    CHECK_FALSE(weather::readMissionWeather("mc2_01"));
}

TEST_CASE("MissionEnvironment/legacy kit mounts only when declared and loses to loose stock") {
    MountedProfiles files;
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active(nullptr);
    mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
    files.put("mods/mc2-industrial-kit/mod.json", R"({"id":"mc2-industrial-kit"})");
    files.put("mods/mc2-industrial-kit/data/tgl/1024/cp_test.ktx2", "kit cooked texture");
    files.put("data/tgl/1024/cp_test.tga", "legacy source texture");
    {
        mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> noDeps(nullptr);
        InitModSearchPaths("mods");
        CHECK(LookupModOwner("data/tgl/1024/cp_test.ktx2") == nullptr);
    }
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps("env-a,mc2-industrial-kit");
    const auto genBefore = mc2::vfs::generation();
    InitModSearchPaths("mods");
    CHECK(mc2::vfs::generation() != genBefore);   // rank caches (icon_registry pilot sheet rank) key on this
    CHECK(LookupModPriority("data/tgl/1024/cp_test.tga") < LookupModPriority("data/tgl/1024/cp_test.ktx2"));
    CHECK(LookupModPriority("data/tgl/1024/cp_test.ktx2") < LookupModPriority("data/tgl/packed_stock.tga"));
    for (const char* key : {"data/tgl/chemicalplant.tgl", "data/tgl/1024/cp_chemicalplant_0.ktx2"}) {
        const std::string kit = std::string("mods/mc2-industrial-kit/") + key;
        files.put(kit, "kit");
        InitModSearchPaths("mods");
        REQUIRE(LookupModOwner(key));
        CHECK(std::string(LookupModOwner(key)) == "mc2-industrial-kit");
        files.put(key, "legacy building override");
        InitModSearchPaths("mods");
        CHECK(LookupModOwner(key) == nullptr);
        CHECK(LookupModAbsolutePath(key) == nullptr);
        CHECK(fileExists(key) == FILE_ON_DISK);
        File input;
        REQUIRE(input.open(key) == NO_ERR);
        std::string bytes(input.fileSize(), '\0');
        input.read(0, reinterpret_cast<MemoryPtr>(bytes.data()), static_cast<long>(bytes.size()));
        CHECK(bytes == "legacy building override");
        input.close();
        files.put(std::string("mods/env-a/") + key, "mounted user building");
        InitModSearchPaths("mods");
        // Stock campaign + add-ons: the stock-props guard keeps the stock (loose) building over a pack override.
        CHECK(LookupModOwner(key) == nullptr);
    }
}

// MODDING-12.5: stock-props guard over loose/packed stock x active/dependency mount x fresh/cached index.
// A pack mounted as a dependency of a stock campaign never re-skins a stock prop (hangar) but keeps a mover
// (atlas, which the pack ships a leftarm for); the same pack as the ACTIVE mod keeps both overrides.
TEST_CASE("MODDING-12.5/stock props guard: loose and packed stock, active and dependency, fresh and cached") {
    for (const bool packed : {false, true})
    for (const bool active : {false, true})
    for (const bool cached : {false, true}) {
        CAPTURE(packed); CAPTURE(active); CAPTURE(cached);
        MountedProfiles files;
        const char* const stockKeys[] = {"data/tgl/hangar.tgl", "data/tgl/atlas.tgl"};
        const std::string fst = "stock_props.fst";
        if (packed) {
            FastFile ff;
            REQUIRE(ff.create(fst.c_str(), true) == NO_ERR);
            REQUIRE(ff.reserve(2) == NO_ERR);
            char payload[] = "stock";
            for (const char* key : stockKeys) REQUIRE(ff.writeFast(key, payload, 5) == NO_ERR);
            ff.close();
            maxFastFiles = 2; numFastFiles = 0;
            fastFiles = static_cast<FastFile**>(malloc(sizeof(FastFile*) * maxFastFiles));
            for (long i = 0; i < maxFastFiles; ++i) fastFiles[i] = nullptr;
            REQUIRE(FastFileInit(fst.c_str()));
        } else {
            for (const char* key : stockKeys) files.put(key, "stock");
        }
        files.put("mods/prop-pack/mod.json", R"({"id":"prop-pack","type":"assets"})");
        for (const char* key : {"data/tgl/hangar.tgl", "data/tgl/atlas.tgl", "data/tgl/atlasleftarm.tgl"})
            files.put(std::string("mods/prop-pack/") + key, "pack");
        mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> activeMod(active ? "prop-pack" : nullptr);
        mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps(active ? nullptr : "prop-pack");
        {
            mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
            InitModSearchPaths("mods");   // fresh index; writes the cache
        }
        if (cached) InitModSearchPaths("mods");   // cache load, no rebuild
        const char* hangar = LookupModOwner("data/tgl/hangar.tgl");
        const char* atlas = LookupModOwner("data/tgl/atlas.tgl");
        if (active) {
            REQUIRE(hangar); CHECK(std::string(hangar) == "prop-pack");
        } else {
            CHECK(hangar == nullptr);                       // stock prop protected, loose or packed
        }
        REQUIRE(atlas); CHECK(std::string(atlas) == "prop-pack");   // mover exception preserved
        if (packed) FastFileFini();
    }
}

namespace {
// Minimal stored (method 0) ZIP in the mc2pak layout: mc2pak.json first, per-entry comment = source FST name.
std::string storedPak(const std::vector<std::pair<std::string,std::string>>& items, const std::string& sourceName) {
    auto crc32 = [](const std::string& data) {
        std::uint32_t crc = 0xFFFFFFFFu;
        for (unsigned char c : data) { crc ^= c; for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u))); }
        return ~crc;
    };
    auto le = [](std::string& out, std::uint64_t v, int n) { for (int i = 0; i < n; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF)); };
    std::vector<std::pair<std::string,std::string>> all{{"mc2pak.json",
        R"({"format":1,"sources":[{"name":")" + sourceName + R"(","size":1,"toc_hash":"0000000000000000","entries":)" + std::to_string(items.size()) + "}]}"}};
    all.insert(all.end(), items.begin(), items.end());
    std::string body, central;
    for (const auto& [name, data] : all) {
        const std::string comment = name == "mc2pak.json" ? "" : sourceName;
        const auto offset = body.size();
        le(body, 0x04034b50, 4); le(body, 20, 2); le(body, 0, 2); le(body, 0, 2); le(body, 0x21, 2); le(body, 0, 2);
        le(body, crc32(data), 4); le(body, data.size(), 4); le(body, data.size(), 4); le(body, name.size(), 2); le(body, 0, 2);
        body += name; body += data;
        le(central, 0x02014b50, 4); le(central, 0x031E, 2); le(central, 20, 2); le(central, 0, 2); le(central, 0, 2);
        le(central, 0x21, 2); le(central, 0, 2); le(central, crc32(data), 4); le(central, data.size(), 4); le(central, data.size(), 4);
        le(central, name.size(), 2); le(central, 0, 2); le(central, comment.size(), 2); le(central, 0, 2); le(central, 0, 2);
        le(central, 0100644u << 16, 4); le(central, offset, 4); central += name; central += comment;
    }
    std::string eocd;
    le(eocd, 0x06054b50, 4); le(eocd, 0, 2); le(eocd, 0, 2); le(eocd, all.size(), 2); le(eocd, all.size(), 2);
    le(eocd, central.size(), 4); le(eocd, body.size(), 4); le(eocd, 0, 2);
    return body + central + eocd;
}
template <class Fn> std::string captureOut(Fn fn) {
    std::fflush(stdout);
    std::FILE* sink = std::tmpfile();
    REQUIRE(sink != nullptr);
    const int saved = _dup(_fileno(stdout));
    REQUIRE(saved >= 0);
    REQUIRE(_dup2(_fileno(sink), _fileno(stdout)) >= 0);   // Windows returns 0, POSIX the new descriptor
    fn();
    std::fflush(stdout);
    _dup2(saved, _fileno(stdout));
    _close(saved);
    std::rewind(sink);
    std::string text; char buf[512]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, sink)) > 0) text.append(buf, n);
    std::fclose(sink);
    return text;
}
std::string readThroughFile(const char* key) {
    File input;
    REQUIRE(input.open(key) == NO_ERR);
    std::string bytes(input.fileSize(), '\0');
    input.read(0, reinterpret_cast<MemoryPtr>(bytes.data()), static_cast<long>(bytes.size()));
    input.close();
    return bytes;
}
}

// MODDING-12.5 S1: stock that lives ONLY in paks/stock.mc2pak (no loose file, no FST entry) is still stock for the
// stock-props guard, so a dependency pack cannot re-skin a packed-only prop but may still override a packed-only mover.
TEST_CASE("MODDING-12.5/stock props guard: stock only in a .mc2pak, dependency pack, cold init, cached hit and active remount") {
    MountedProfiles files;
    std::filesystem::create_directories("paks");
    {
        const auto bytes = storedPak({{"data/tgl/hangar.tgl", "stock-hangar"}, {"data/tgl/atlas.tgl", "stock-atlas"},
                                      {"data/tgl/atlasleftarm.tgl", "stock-arm"}}, "stock_props.fst");
        std::ofstream out("paks/stock.mc2pak", std::ios::binary); out << bytes; REQUIRE(bool(out));
    }
    files.put("mods/prop-pack/mod.json", R"({"id":"prop-pack","type":"assets"})");
    files.put("mods/prop-pack/data/tgl/hangar.tgl", "pack-hangar");
    files.put("mods/prop-pack/data/tgl/atlas.tgl", "pack-atlas");
    // Precondition: stock exists through no loose file and no FST.
    long handle = -1;
    for (const char* key : {"data/tgl/hangar.tgl", "data/tgl/atlas.tgl", "data/tgl/atlasleftarm.tgl"}) {
        CHECK_FALSE(std::filesystem::exists(key));
        CHECK(FastFileFind(key, handle) == nullptr);
    }
    mc2::gate::ScopedOverride<"MC2_PAK"> pakOn("1");
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active(nullptr);
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps("prop-pack");
    const auto stockOnly = [&] {
        const auto chain = mc2::vfs::candidates("data/tgl/hangar.tgl");
        REQUIRE(chain.size() == 1);
        CHECK(chain[0].provider == mc2::vfs::Provider::Pak);
        CHECK(LookupModOwner("data/tgl/hangar.tgl") == nullptr);
        CHECK(readThroughFile("data/tgl/hangar.tgl") == "stock-hangar");
        const char* atlas = LookupModOwner("data/tgl/atlas.tgl");   // packed-only mover stays overridable
        REQUIRE(atlas);
        CHECK(std::string(atlas) == "prop-pack");
        CHECK(readThroughFile("data/tgl/atlas.tgl") == "pack-atlas");
    };
    {
        mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
        InitModSearchPaths("mods");   // cold init, fresh index, writes the cache
    }
    SUBCASE("cold init") { stockOnly(); }
    SUBCASE("cached index hit") {
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        stockOnly();
    }
    SUBCASE("active mod remounted as dependency") {
        {
            mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> asActive("prop-pack");
            mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> noDeps(nullptr);
            InitModSearchPaths("mods");
            const char* hangar = LookupModOwner("data/tgl/hangar.tgl");
            REQUIRE(hangar);
            CHECK(std::string(hangar) == "prop-pack");              // active mod keeps its prop overrides
            CHECK(readThroughFile("data/tgl/hangar.tgl") == "pack-hangar");
        }
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        stockOnly();
    }
}

// MODDING-12.5 S3: the files a tree/effect colour mod ships (model_overrides, fxdef json, effects csv) are NOT collateral
// of the stock-props guard, even when stock holds a twin of every one of them; a data/tgl prop shipped in the same
// dependency pack stays refused. All names are synthetic (not the howto's tm_* files). File-level proof only:
// "mounted and owned", not "rendered" (fxdef defs load only for the active mod, fx_def_registry.cpp:439-446).
TEST_CASE("MODDING-12.5/colour mod keys survive the stock-props guard: pak-only stock twins, dependency pack, cold, cached, remount") {
    MountedProfiles files;
    const char* const colourKeys[] = {"data/model_overrides/models.json", "data/model_overrides/autumn_oak_7001_l0.glb",
                                      "data/model_overrides/autumn_oak_7001_l0.ktx2", "data/effects/defs/Howto_Plasma_hit.fxdef.json",
                                      "data/objects/effects_add.csv", "data/objects/effects.csv"};
    std::filesystem::create_directories("paks");
    {
        std::vector<std::pair<std::string,std::string>> items{{"data/tgl/hangar.tgl", "stock-hangar"}};
        for (const char* key : colourKeys) items.emplace_back(key, std::string("stock-") + key);
        const auto bytes = storedPak(items, "stock_colour.fst");
        std::ofstream out("paks/stock.mc2pak", std::ios::binary); out << bytes; REQUIRE(bool(out));
    }
    files.put("mods/colour-pack/mod.json", R"({"id":"colour-pack","type":"assets"})");
    files.put("mods/colour-pack/data/tgl/hangar.tgl", "pack-hangar");
    for (const char* key : colourKeys) files.put(std::string("mods/colour-pack/") + key, (std::string("mod-") + key).c_str());
    // Preconditions: stock exists through no loose file and no FST entry.
    long handle = -1;
    for (const char* key : colourKeys) { CHECK_FALSE(std::filesystem::exists(key)); CHECK(FastFileFind(key, handle) == nullptr); }
    CHECK_FALSE(std::filesystem::exists("data/tgl/hangar.tgl"));
    CHECK(FastFileFind("data/tgl/hangar.tgl", handle) == nullptr);
    mc2::gate::ScopedOverride<"MC2_PAK"> pakOn("1");
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active(nullptr);
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps("colour-pack");
    mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuildOff(nullptr);
    const auto colourOwned = [&] {
        for (const char* key : colourKeys) {
            CAPTURE(key);
            const char* owner = LookupModOwner(key);
            REQUIRE(owner);
            CHECK(std::string(owner) == "colour-pack");
            CHECK(readThroughFile(key) == std::string("mod-") + key);
        }
    };
    const auto settled = [&] {
        colourOwned();
        const auto chain = mc2::vfs::candidates("data/tgl/hangar.tgl");
        REQUIRE(chain.size() == 1);
        CHECK(chain[0].provider == mc2::vfs::Provider::Pak);
        CHECK(LookupModOwner("data/tgl/hangar.tgl") == nullptr);
        CHECK(readThroughFile("data/tgl/hangar.tgl") == "stock-hangar");
    };
    {
        mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
        InitModSearchPaths("mods");   // cold init, fresh index, writes the cache
    }
    SUBCASE("cold init") { settled(); }
    SUBCASE("cached index hit") {
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        settled();
    }
    SUBCASE("active mod remounted as dependency") {
        {
            mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> asActive("colour-pack");
            mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> noDeps(nullptr);
            InitModSearchPaths("mods");
            colourOwned();
            const char* hangar = LookupModOwner("data/tgl/hangar.tgl");
            REQUIRE(hangar);
            CHECK(std::string(hangar) == "colour-pack");
            CHECK(readThroughFile("data/tgl/hangar.tgl") == "pack-hangar");
        }
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        settled();
    }
}

// MODDING-12.5 S3 probe (observation, deliberately not pinned): a dependency twin of a stock data/tgl/128 texture.
TEST_CASE("MODDING-12.5/probe: dependency twin of a stock prop texture (observation only)") {
    MountedProfiles files;
    std::filesystem::create_directories("paks");
    {
        const auto bytes = storedPak({{"data/tgl/128/palm1.tga", "stock-palm"}}, "stock_probe.fst");
        std::ofstream out("paks/stock.mc2pak", std::ios::binary); out << bytes; REQUIRE(bool(out));
    }
    files.put("mods/colour-pack/mod.json", R"({"id":"colour-pack","type":"assets"})");
    files.put("mods/colour-pack/data/tgl/128/palm1.tga", "mod-palm");
    mc2::gate::ScopedOverride<"MC2_PAK"> pakOn("1");
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active(nullptr);
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps("colour-pack");
    mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
    InitModSearchPaths("mods");
    const char* owner = LookupModOwner("data/tgl/128/palm1.tga");
    std::fprintf(stderr, "[S3-PROBE] palm1.tga owner=%s bytes=%s\n", owner ? owner : "(none)", readThroughFile("data/tgl/128/palm1.tga").c_str());
}

TEST_CASE("MissionEnvironment/visual_tuning timeOfDay overlay round-trip: the mission block overrides the defaults block and parses to the same curve") {
	const std::string block = R"({"start":0.25,"keys":[{"t":0,"sunPitch":12,"sunYaw":20},{"t":1,"sunPitch":50}]})";
	const std::string text = std::string(R"({"defaults":{"timeOfDay":{"keys":[{"t":0,"sunPitch":70}]}},"missions":{"mc2_01":{"timeOfDay":)") + block + "}}}";
	const auto src = source(text);
	const auto env = visualTuning_resolve("mc2_01", {src});
	REQUIRE_FALSE(env.timeOfDay.empty());
	const auto parsed = mc2::lighting::parseTodCurve(env.timeOfDay);
	REQUIRE((parsed && *parsed));
	CHECK((*parsed)->keys.size() == 2);
	CHECK((*parsed)->start == 0.25f);
	CHECK((*parsed)->keys[0].pitch == 12.0f);
	const auto other = mc2::lighting::parseTodCurve(visualTuning_resolve("mc2_05", {src}).timeOfDay);   // another mission: the defaults block only
	REQUIRE((other && *other));
	CHECK((*other)->keys.size() == 1);
	CHECK(visualTuning_resolve("mc2_01", {}).timeOfDay.empty());   // no block: Fixed
}

TEST_CASE("MissionEnvironment/slow long mission float clock exceeds one tick") {
    const auto src=source(R"({"missions":{"mc2_01":{"timeOfDay":{"start":0.5,"rate":0.00000001,"keys":[{"t":0},{"t":1}]}}}})");
    const auto curve=mc2::lighting::parseTodCurve(visualTuning_resolve("mc2_01", {src}).timeOfDay);
    REQUIRE((curve && *curve));
    const double t=double((*curve)->start)+double((*curve)->rate)*39600;
    CHECK(std::abs(double(float(t))-t)>double((*curve)->rate)/30);
}

// MODDING-12.5 S2a: the same guard for a dependency whose files live ONLY in its own mod.mc2pak (no loose copy): a stock prop
// stays stock, a mover (companion arm in stock, or companion packed in the dependency itself) stays overridable, and a
// loose + packed mix is protected on both routes. Asserts through the production File / VFS APIs.
TEST_CASE("MODDING-12.5/stock props guard: dependency files only in mod.mc2pak, cold init, cached hit and active remount") {
    MountedProfiles files;
    std::filesystem::create_directories("paks");
    {
        const auto bytes = storedPak({{"data/tgl/hangar.tgl", "stock-hangar"}, {"data/tgl/atlas.tgl", "stock-atlas"},
                                      {"data/tgl/atlasleftarm.tgl", "stock-arm"}, {"data/tgl/tank.tgl", "stock-tank"},
                                      {"data/tgl/barn.tgl", "stock-barn"}}, "stock_props.fst");
        std::ofstream out("paks/stock.mc2pak", std::ios::binary); out << bytes; REQUIRE(bool(out));
    }
    files.put("mods/prop-pack/mod.json", R"({"id":"prop-pack","type":"assets"})");
    {
        // tank: the companion arm is packed in the dependency only (listed AFTER tank.tgl); onlypack: proves the pack mounted.
        const auto bytes = storedPak({{"data/tgl/hangar.tgl", "pack-hangar"}, {"data/tgl/atlas.tgl", "pack-atlas"},
                                      {"data/tgl/tank.tgl", "pack-tank"}, {"data/tgl/tankleftarm.tgl", "pack-tankarm"},
                                      {"data/tgl/onlypack.tgl", "pack-only"}}, "prop_pack.fst");
        std::ofstream out("mods/prop-pack/mod.mc2pak", std::ios::binary); out << bytes; REQUIRE(bool(out));
    }
    files.put("mods/prop-pack/data/tgl/barn.tgl", "loose-barn");   // loose + packed mix
    mc2::gate::ScopedOverride<"MC2_PAK"> pakOn("1");
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active(nullptr);
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps("prop-pack");
    const auto mounted = [] {
        // An ignored archive proves nothing: the dependency pack must be in the chain before any stock-wins result is read.
        const auto chain = mc2::vfs::candidates("data/tgl/onlypack.tgl");
        REQUIRE(chain.size() == 1);
        CHECK(chain[0].provider == mc2::vfs::Provider::Mod);
        CHECK(chain[0].mountName == "prop-pack");
    };
    const auto stockOnly = [&] {
        mounted();
        CHECK(readThroughFile("data/tgl/hangar.tgl") == "stock-hangar");   // packed prop override refused
        CHECK(readThroughFile("data/tgl/barn.tgl") == "stock-barn");       // loose prop override refused
        CHECK(LookupModOwner("data/tgl/barn.tgl") == nullptr);
        CHECK(readThroughFile("data/tgl/atlas.tgl") == "pack-atlas");      // mover: stock companion arm
        CHECK(readThroughFile("data/tgl/tank.tgl") == "pack-tank");        // mover: companion packed in the dependency
    };
    {
        mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
        InitModSearchPaths("mods");
    }
    SUBCASE("cold init") { stockOnly(); }
    SUBCASE("cached index hit") {
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        stockOnly();
    }
    SUBCASE("active mod remounted as dependency") {
        {
            mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> asActive("prop-pack");
            mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> noDeps(nullptr);
            InitModSearchPaths("mods");
            CHECK(readThroughFile("data/tgl/hangar.tgl") == "pack-hangar");   // active mod keeps its prop overrides
            CHECK(readThroughFile("data/tgl/barn.tgl") == "loose-barn");
        }
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        stockOnly();
    }
}

// MODDING-12.5 S2b: a chassis CSV that lives ONLY in paks/stock.mc2pak (no loose file, no FST entry) is still stock for the
// compat-chassis admission probe, so a compat kit's same-stem CSV (or its alias spelling) is never mounted over it, while a
// compat-only chassis with no stock anywhere still mounts.
TEST_CASE("MODDING-12.5/compat chassis probe: stock chassis CSV only in a .mc2pak, cold init, cached hit and active remount") {
    MountedProfiles files;
    std::filesystem::create_directories("paks");
    {
        const auto bytes = storedPak({{"data/objects/zeus.csv", "stock-zeus"}, {"data/objects/jevelin.csv", "stock-jevelin"}}, "stock_chassis.fst");
        std::ofstream out("paks/stock.mc2pak", std::ios::binary); out << bytes; REQUIRE(bool(out));
    }
    files.put("mods/compat-core/mod.json", R"({"id":"compat-core","type":"assets"})");
    files.put("mods/compat-core/data/objects/zeus.csv", "compat-csv");
    files.put("mods/compat-core/data/tgl/zeusleftarm.tgl", "compat-arm");
    files.put("mods/compat-core/data/objects/javelin.csv", "compat-csv");
    files.put("mods/compat-core/data/tgl/javelinleftarm.tgl", "compat-arm");
    files.put("mods/compat-core/data/objects/newmech.csv", "compat-csv");
    files.put("mods/compat-core/data/tgl/newmechleftarm.tgl", "compat-arm");
    // Preconditions: stock exists through no loose file and no FST; the compat layer owns a model for every stem.
    long handle = -1;
    for (const char* key : {"data/objects/zeus.csv", "data/objects/jevelin.csv", "data/objects/javelin.csv", "data/objects/newmech.csv"}) {
        CHECK_FALSE(std::filesystem::exists(key));
        CHECK(FastFileFind(key, handle) == nullptr);
    }
    mc2::gate::ScopedOverride<"MC2_PAK"> pakOn("1");
    mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> active(nullptr);
    mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> deps("compat-core");
    const auto packedStockWins = [&] {
        const auto chain = mc2::vfs::candidates("data/objects/zeus.csv");
        REQUIRE(chain.size() == 1);
        CHECK(chain[0].provider == mc2::vfs::Provider::Pak);
        CHECK(LookupModOwner("data/objects/zeus.csv") == nullptr);
        CHECK(readThroughFile("data/objects/zeus.csv") == "stock-zeus");
        CHECK(LookupModOwner("data/objects/javelin.csv") == nullptr);   // alias spelling of the packed stock jevelin.csv
        CHECK(readThroughFile("data/objects/jevelin.csv") == "stock-jevelin");
        const char* fresh = LookupModOwner("data/objects/newmech.csv");  // compat-only chassis still mounts
        REQUIRE(fresh);
        CHECK(std::string(fresh) == "compat-core");
        CHECK(readThroughFile("data/objects/newmech.csv") == "compat-csv");
    };
    {
        mc2::gate::ScopedOverride<"MC2_REBUILD_MOD_CACHE"> rebuild("1");
        InitModSearchPaths("mods");   // cold init, fresh index, writes the cache
    }
    SUBCASE("cold init") { packedStockWins(); }
    SUBCASE("cached index hit") {
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        packedStockWins();
    }
    SUBCASE("active mod remounted as dependency") {
        {
            mc2::gate::ScopedOverride<"MC2_ACTIVE_MOD"> asActive("compat-core");
            mc2::gate::ScopedOverride<"MC2_MOD_DEPS"> noDeps(nullptr);
            InitModSearchPaths("mods");
            const char* zeus = LookupModOwner("data/objects/zeus.csv");
            REQUIRE(zeus);
            CHECK(std::string(zeus) == "compat-core");   // an active mod keeps its own chassis CSVs
        }
        const auto out = captureOut([] { InitModSearchPaths("mods"); });
        CHECK(out.find("[mod-cache] hit") != std::string::npos);
        packedStockWins();
    }
}

// 2281: a second mission looks like the first. Mission A is authored (and night, and edited live in tune mode); mission B is not. What the
// system's own JSON writer says of the environment, and what reached the renderer, must be the same for B after A as for B alone.
// Not covered here (needs the game): weather particles and the camera's light state (publishWeather, publishFrameLightState).
namespace {
std::string environmentSeen() {
    return visualTuning_environmentJson() + "|" + std::to_string(exposure) + "," + std::to_string(specular) + "," + std::to_string(softness) + "," +
           std::to_string(waterRipple) + "," + std::to_string(brightness) + "," + std::to_string(lit) + "," + std::to_string(g_iblShStrength) + "," +
           std::to_string(grass[0]) + "," + std::to_string(dirt[0]) + "," + std::to_string(g_shoreWetRun) +
           "|sun=" + std::to_string(visualTuning_value("sunPitch").value_or(-999.f)) + "," + std::to_string(visualTuning_defaultValue("sunPitch").value_or(-999.f));
}

std::string missionSeen(const char* mission, const std::initializer_list<const char*>& before) {
    TempProfile file(R"({"defaults":{"exposure":1.2},"missions":{"a":{"exposure":2.5,"mechSpecularStrength":0.8,"vfxBrightness":1.7,"shadowSoftness":4,"staticPropIblStrength":2,"terrainClassGrassGmRLo":-0.5,"waterRippleGain":0.6,"shoreWetRun":30,"gradeR":1.3,"vignette":0.3},"b":{"exposure":0.9}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    mc2::gate::ScopedOverride<"MC2_MECH_SPECULAR_STRENGTH"> specularEnv(nullptr);
    for (const char* earlier : before) {
        visualTuning_applyProfile(earlier);
        RenderCore::LegacyMissionLighting lighting; lighting.skyNumber=14; lighting.night=true;
        visualTuning_setMissionLighting(lighting);
        visualTuning_setSunBaseline({33.f,44.f,0.5f,0.6f,0.7f,0.8f});   // the mission camera's own sun, read at its start
        REQUIRE(visualTuning_setLive("waterRippleGain",0.45f));   // a tune mode edit that was never saved
        REQUIRE(visualTuning_setLive("exposure",3.0f));
    }
    visualTuning_applyProfile(mission);
    return environmentSeen();
}
}

TEST_CASE("MissionEnvironment/second mission (2281): a mission after another looks like the same mission alone, both orders and A, A") {
    const std::string aloneA = missionSeen("a", {});
    const std::string aloneB = missionSeen("b", {});
    REQUIRE(aloneA != aloneB);
    CHECK(missionSeen("b", {"a"}) == aloneB);
    CHECK(missionSeen("a", {"b"}) == aloneA);
    CHECK(missionSeen("a", {"a"}) == aloneA);
    CHECK(missionSeen("b", {"a", "b"}) == aloneB);
}

TEST_CASE("MissionEnvironment/second mission (2281): the earlier mission does change what is seen, so the comparison is not empty") {
    TempProfile file(R"({"missions":{"a":{"exposure":2.5}}})");
    mc2::gate::ScopedOverride<"MC2_VISUAL_TUNING_FILE"> path(file.path.string().c_str());
    visualTuning_applyProfile("a");
    RenderCore::LegacyMissionLighting night; night.skyNumber=14; night.night=true;
    visualTuning_setMissionLighting(night);
    const std::string inA = environmentSeen();
    CHECK(inA != missionSeen("b", {}));
    CHECK(inA.find("mission-ambient-night") != std::string::npos);
}
