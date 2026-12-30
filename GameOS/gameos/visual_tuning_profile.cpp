// L1 compatibility environment: preserve legacy renderer values and color interpretation.
#include "mc2_czstring.h"
#include "visual_tuning_profile.h"
#include "cloud_threshold_band.h"
#include "../../GameAdapters/MissionEnvironmentAdapter.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options.h"
#include "ibl_sh_runtime.h"
#include "gos_postprocess.h"
void mc2SetCloudWaterScale(float v);   // vulkan_post_screenfx_native.cpp
extern "C" void gos_SetFogOfWarStrength(float strength);   // vulkan_post_screenfx_native.cpp
#include "../../RenderCore/IblHdriRegistry.h"
#include "../../RenderCore/IblShRegistry.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <nlohmann/json.hpp>
#include "mc2fmt.h"

float g_waterWaveBreakup = 0.0f;  // waterWaveBreakup key: 0 = legacy uniform wave field (read by vulkan_water_island_run.cpp)
float g_waterAtoll = 0.0f;  // waterAtoll key: 0 = the normal sea; > 0 = lagoon, reef and a few long swells of this strength (read by vulkan_water_island_run.cpp)
float g_waterGlintWarm = 0.0f;  // waterGlintWarm key: 0 = legacy additive sun glint (read by vulkan_water_island_run.cpp)
// shore* keys: the terrain shoreline wet/foam band knobs (read by gos_TerrainShorelineKnobs), defaults = the former constants.
float g_shoreStrength = 1.0f, g_shoreWetRun = 16.0f, g_shoreFoamRun = 5.0f, g_shoreEdgeJitter = 4.0f;
// Swash and shore foam (tune mode, owner 11-29): the former water_geom.frag / terrain_tier1.frag constants. Foam 0 = kShoreFoam off.
float g_shoreFoamStrength = 0.0f, g_shoreSwashSpeed = 1.05f, g_shoreSwashRun = 24.0f, g_shoreSwashRunAmp = 7.0f;
float g_waterSwashFront = 18.0f, g_waterSwashAmp = 14.0f, g_waterSwashPulse = 16.0f, g_waterFoamLine = 0.42f, g_waterFoamWash = 0.10f;

// Renderer function forward declarations.
// Definitions in gameos_graphics.cpp / gos_postprocess.cpp / gos_particle_bridge.cpp.
extern float gos_GetWaterSkyTintStrength();
extern void  gos_SetWaterSkyTintStrength(float v);
extern int   gos_GetWaterReflectionLegacy();
extern void  gos_SetWaterReflectionQuality(int quality);
extern float gos_GetExposure();
extern void  gos_SetExposure(float v);
// Water material knobs (gameos_graphics_water.cpp).
float gos_GetWaterAbsorptionDensity(); void gos_SetWaterAbsorptionDensity(float v);
// Terrain material knobs (gameos_graphics_tparams.cpp): saveable from tune mode.
void gos_GetTerrainMatNormalBoost(float* r, float* g, float* d, float* c); void gos_SetTerrainMatNormalBoost(float r, float g, float d, float c);
void gos_GetTerrainMatTiling(float* r, float* g, float* d, float* c, float* s); void gos_SetTerrainMatTiling(float r, float g, float d, float c, float s);
void gos_SetTerrainTintStrengthScale(float s);
void gos_SetTerrainShadowSoftness(float s);
float gos_GetWaterMaxAlpha();          void gos_SetWaterMaxAlpha(float v);
float gos_GetWaterRippleGain();        void gos_SetWaterRippleGain(float v);
float gos_GetWaterGlintGain();         void gos_SetWaterGlintGain(float v);
void gos_GetWaterDeepColor(float* rgb);    void gos_SetWaterDeepColor(float r, float g, float b);
void gos_GetWaterShallowColor(float* rgb); void gos_SetWaterShallowColor(float r, float g, float b);
void gos_GetWaterSkyTintColor(float* rgb); void gos_SetWaterSkyTintColor(float r, float g, float b);
extern "C" void  gos_vfx_setBrightness(float v);
extern "C" void  gos_vfx_setAdditiveBrightness(float v);
extern "C" float gos_vfx_getBrightness(void);
extern "C" float gos_vfx_getAdditiveBrightness(void);
extern "C" void  gos_vfx_setLitStrength(float v);   // VFX-LIT-PARTICLES-MVP-1
extern "C" float gos_vfx_getLitStrength(void);      // VFX-LIT-PARTICLES-MVP-1
// Getters for the post-stack keys (reader already had the setters above) so the
// writer can round-trip the full reader vocabulary (fixes the 8-vs-13 asymmetry).
// Mech specular tuning.
extern "C" void  batcher_setMechSpecularStrength(float s);
extern "C" float batcher_getMechSpecularStrength();
// TERRAIN-CLASSIFY-TUNING-1: RGB classifier thresholds (defined in gameos_graphics.cpp).
extern void gos_SetTerrainClassGrass(float gMinusRLo, float gMinusRHi, float gBrightLo, float gBrightHi);
extern void gos_GetTerrainClassGrass(float* gMinusRLo, float* gMinusRHi, float* gBrightLo, float* gBrightHi);
extern void gos_SetTerrainClassDirt(float rMinusGLo, float rMinusGHi, float rBrightLo, float rBrightHi);
extern void gos_GetTerrainClassDirt(float* rMinusGLo, float* rMinusGHi, float* rBrightLo, float* rBrightHi);


namespace {
using Json = nlohmann::json;
using Environment = RenderCore::MissionEnvironment;
Environment s_environment;
std::map<std::string, float> s_sunBaseline;
VisualTuningSource s_editableSource;
std::string s_profilePath = "data/visual_tuning.json";
std::string s_profileLogicalPath = "data/visual_tuning.json";
bool s_hasFile = false;
int s_appliedKeys = 0;

float g_moverShadowSharpness = 3.0f;
constexpr float kSunAbsent = -1000.0f;  // sun* keys: absent = keep the mission's own sun

std::map<std::string, float> engineDefaults() {
    return {{"gradeR",1}, {"gradeG",1}, {"gradeB",1},
        {"gradeShadowsR",1}, {"gradeShadowsG",1}, {"gradeShadowsB",1},
        {"gradeHighlightsR",1}, {"gradeHighlightsG",1}, {"gradeHighlightsB",1},
        {"topWarmthR",1}, {"topWarmthG",1}, {"topWarmthB",1},
        {"vignette",0}, {"topWarmthStrength",0},
        {"sunPitch",kSunAbsent}, {"sunYaw",kSunAbsent}, {"sunColorR",kSunAbsent}, {"sunColorG",kSunAbsent}, {"sunColorB",kSunAbsent}, {"sunAmbientScale",kSunAbsent},
        {"unitAmbientScale",1.2f}, {"buildingSpillIntensityScale",1.0f},
        {"mechNightLightIntensityScale",2.4f}, {"beamNightLightScale",4.0f},
        {"exposure",1}, {"shadowSoftness",2.5f}, {"staticPropIblStrength",0.5f}, {"moverShadowSharpness",3.0f},
        {"waterSkyTintStrength",0}, {"waterGlintWarm",0}, {"waterWaveBreakup",0}, {"waterAtoll",0}, {"waterReflections",static_cast<float>(mc2::options::current().waterReflections)},
        {"vfxBrightness",1}, {"vfxAdditiveBrightness",1}, {"fogOfWarStrength",0.15f},
        {"vfxLitStrength",0.7f}, {"mechSpecularStrength",0.05f},
        {"cloudStrength",0.30f}, {"cloudCoverage",0.20f}, {"cloudSoftness",0.12f}, {"cloudWaterScale",0.5f},
        {"atmoDensity",1.0f}, {"atmoHeightFalloff",8e-4f}, {"atmoSunScatter",0.35f}, {"atmoAnisotropy",0.55f},
        {"nightFogDensity",0.0005f}, {"nightFogAnisotropy",0.32f}, {"nightFogShaftIntensity",720.0f},
        {"valleyFogThickness",0}, {"valleyFogSigma",0.05f}, {"valleyFogCoverage",0.45f},
        {"valleyFogColorR",0.86f}, {"valleyFogColorG",0.9f}, {"valleyFogColorB",0.98f},
        {"terrainNormalFlatPeriod",768}, {"terrainNormalFlatStrength",1},
        {"terrainNormalSlopePeriod",320}, {"terrainNormalSlopeStrength",1},
        {"terrainNormalCliffPeriod",320}, {"terrainNormalCliffStrength",1},
        {"terrainNormalCementPeriod",48}, {"terrainNormalCementStrength",1},
        {"terrainGroundAoShape",1}, {"terrainGroundAoMaterial",1}, {"terrainGroundAoSource",1},
        {"terrainClassGrassGmRLo",-0.02f}, {"terrainClassGrassGmRHi",0.06f},
        {"terrainClassGrassBrLo",0.22f}, {"terrainClassGrassBrHi",0.40f},
        {"terrainClassDirtRmGLo",-0.02f}, {"terrainClassDirtRmGHi",0.06f},
        {"terrainClassDirtBrLo",0.22f}, {"terrainClassDirtBrHi",0.45f},
        // Terrain material boost/tiling/tint (tune mode), at the renderer's defaults.
        {"terrainMatBoostRock",0.9f}, {"terrainMatBoostGrass",0.5f}, {"terrainMatBoostDirt",1.1f}, {"terrainMatBoostConcrete",2.5f},
        {"terrainMatTilingRock",3}, {"terrainMatTilingGrass",2}, {"terrainMatTilingDirt",1}, {"terrainMatTilingConcrete",6},
        {"terrainMatTilingSnow",1}, {"terrainTintStrengthScale",1},
        // Tune mode (owner 11-29): the live water material and shoreline band knobs, at the values they had as constants.
        {"waterAbsorption",0.022f}, {"waterMaxAlpha",0.87f}, {"waterRippleGain",0.22f}, {"waterGlintGain",0.30f},
        {"waterDeepColorR",0.03f}, {"waterDeepColorG",0.13f}, {"waterDeepColorB",0.20f},
        {"waterShallowColorR",0.22f}, {"waterShallowColorG",0.45f}, {"waterShallowColorB",0.38f},
        {"waterSkyTintColorR",0.55f}, {"waterSkyTintColorG",0.70f}, {"waterSkyTintColorB",0.85f},
        {"shoreStrength",1}, {"shoreWetRun",16}, {"shoreFoamRun",5}, {"shoreEdgeJitter",4},
        {"shoreFoamStrength",0}, {"shoreSwashSpeed",1.05f}, {"shoreSwashRun",24}, {"shoreSwashRunAmp",7},
        {"shoreSwashFront",18}, {"shoreSwashAmp",14}, {"shoreSwashPulse",16}, {"shoreFoamLine",0.42f}, {"shoreFoamWash",0.10f}};
}

constexpr const char* thresholdPrefixes[] = {"terrainClassGrassGmR", "terrainClassGrassBr", "terrainClassDirtRmG", "terrainClassDirtBr"};

bool validValue(std::string_view key, double value) {
    if (!std::isfinite(value)) return false;
    float hi = 64;
    float lo = 0;
    if (key == "sunPitch") { lo = 26; hi = 90; }
    else if (key == "sunYaw") { lo = -360; hi = 360; }
    else if (key.starts_with("sunColor")) hi = 255;
    else if (key == "sunAmbientScale") hi = 2;
    else if (key == "waterReflections") return value == 0 || value == 1 || value == 2;
    else if (key == "waterWaveBreakup" || key == "waterAtoll") hi = 1;
    else if (key == "vignette" || key == "topWarmthStrength") hi = 1;
    else if (key.starts_with("grade") || key.starts_with("topWarmth")) hi = 2;
    else if (key == "unitAmbientScale" || key == "buildingSpillIntensityScale") hi = 2;
    else if (key == "mechNightLightIntensityScale" || key == "beamNightLightScale") hi = 4;
    else if (key == "staticPropIblStrength" || key == "moverShadowSharpness") hi = 3;
    else if (key == "mechSpecularStrength") hi = 4;
    else if (key == "vfxBrightness" || key == "vfxAdditiveBrightness") hi = 8;
    else if (key == "fogOfWarStrength") hi = 0.5f;
    else if (key == "vfxLitStrength" || key == "cloudStrength" || key == "cloudCoverage" || key == "cloudSoftness" || key == "cloudWaterScale") hi = 1;
    else if (key == "atmoHeightFalloff") hi = 0.01f;
    else if (key == "atmoAnisotropy") hi = 0.95f;
    else if (key == "atmoSunScatter") hi = 4;
    else if (key == "nightFogDensity") hi = 0.002f;
    else if (key == "nightFogAnisotropy") hi = 0.85f;
    else if (key == "nightFogShaftIntensity") hi = 1024;
    else if (key == "valleyFogThickness") hi = 2000;
    else if (key == "valleyFogSigma") hi = 1;
    else if (key == "valleyFogCoverage") hi = 2;
    else if (key.starts_with("valleyFogColor")) hi = 1.2f;
    else if (key == "terrainGroundAoShape" || key == "terrainGroundAoMaterial") hi = 4;
    else if (key == "terrainGroundAoSource") hi = 1;
    else if (key == "waterAbsorption" || key == "waterMaxAlpha" || key.starts_with("waterDeepColor") ||
             key.starts_with("waterShallowColor") || key.starts_with("waterSkyTintColor")) hi = 1;
    else if (key == "waterRippleGain" || key == "waterGlintGain") hi = 4;
    else if (key == "shoreStrength") hi = 2;
    else if (key == "shoreSwashSpeed") hi = 8;
    else if (key == "shoreFoamStrength" || key == "shoreFoamLine" || key == "shoreFoamWash") hi = 2;
    else if (key.starts_with("shoreSwash")) hi = 128;
    else if (key == "shoreEdgeJitter") hi = 32;
    else if (key == "shoreWetRun" || key == "shoreFoamRun") { lo = 0.01f; hi = 256; }   // band widths divide: never 0
    else if (key.find("terrainNormal") == 0) {
        if (key.substr(key.size() - 6) == "Period") { lo = 16; hi = 4096; }
        else hi = 4;
    }
    else if (key.starts_with("terrainMatBoost") || key == "terrainTintStrengthScale") hi = 4;
    else if (key.starts_with("terrainMatTiling")) { lo = 0.05f; hi = 16; }
    else if (key.find("terrainClass") == 0) {
        hi = 1;
        if (key.find("GmR") != std::string::npos || key.find("RmG") != std::string::npos) lo = -1;
    }
    return value >= lo && value <= hi;
}

Json environmentDocument(const Environment& env) {
    const auto& l = env.lighting;
    Json output{{"exposureMultiplier",env.output.exposureMultiplier}, {"transform",env.output.transform}};
    output["exposureEV"] = env.output.exposureEV ? Json(*env.output.exposureEV) : Json(nullptr);
    output["grade"] = env.output.grade;
    output["shadows"] = env.output.shadows;
    output["highlights"] = env.output.highlights;
    output["topWarmth"] = env.output.topWarmth;
    output["vignette"] = env.output.vignette;
    output["topWarmthStrength"] = env.output.topWarmthStrength;
    return {{"schemaVersion",Environment::kSchemaVersion}, {"sourceSchemaVersion",env.sourceSchemaVersion},
        {"mission",env.mission}, {"colorContract",env.colorContract}, {"directionalSource",env.directionalSource},
        {"lighting",{{"cameraDirection",l.cameraDirection}, {"effectiveDirection",l.effectiveDirection},
            {"directionalColor",l.directionalColor}, {"ambientColor",l.ambientColor}, {"flatLight",l.flatLight},
            {"authoredPitch",l.authoredPitch}, {"night",l.night}, {"nightFactor",l.nightFactor},
            {"daylightLevel",l.daylightLevel}, {"skyNumber",l.skyNumber}}},
        {"sky",{{"asset",env.sky.asset}, {"provider",env.sky.provider}, {"shIdentity",env.sky.shIdentity},
            {"shConvention",env.sky.shConvention}, {"orientation",env.sky.orientation}, {"diffuseSh",env.sky.diffuseSh},
            {"hemisphereSky",env.sky.hemisphereSky}, {"hemisphereGround",env.sky.hemisphereGround}}},
        {"unitAmbientScale",env.unitAmbientScale},
        {"buildingSpillIntensityScale",env.buildingSpillIntensityScale},
        {"output",output}, {"atmosphere",env.atmosphere}, {"localLights",env.localLights},
        {"clouds",env.clouds}, {"cacheStatus",env.cacheStatus}, {"legacyTuning",env.legacyTuning},
        {"providers",env.providers}};
}

void finish(Environment& env) {
    const auto rgb = [&](std::string_view prefix) {
        const std::string key(prefix);
        return std::array<float,3>{env.legacyTuning.at(key+"R"),
            env.legacyTuning.at(key+"G"),env.legacyTuning.at(key+"B")};
    };
    env.unitAmbientScale = env.legacyTuning.at("unitAmbientScale");
    env.buildingSpillIntensityScale = env.legacyTuning.at("buildingSpillIntensityScale");
    env.mechNightLightIntensityScale = env.legacyTuning.at("mechNightLightIntensityScale");
    env.output.grade = rgb("grade");
    env.output.shadows = rgb("gradeShadows");
    env.output.highlights = rgb("gradeHighlights");
    env.output.topWarmth = rgb("topWarmth");
    env.output.vignette = env.legacyTuning.at("vignette");
    env.output.topWarmthStrength = env.legacyTuning.at("topWarmthStrength");
    env.output.exposureMultiplier = env.legacyTuning.at("exposure");
    env.output.exposureEV = env.output.exposureMultiplier > 0
        ? std::optional<float>(std::log2(env.output.exposureMultiplier)) : std::nullopt;
    env.sky.asset = RenderCore::lookupHdriForSkyNumber(env.lighting.skyNumber, mc2::options::current().brightDaySky).exrPath;
    const auto& sh = RenderCore::lookupShSet(env.mission.c_str());
    env.sky.shIdentity = sh.name;
    for (size_t i=0; i<9; ++i)
        std::copy_n(sh.coeffs[i],3,env.sky.diffuseSh[i].begin());
    // Weak mission-colored sky at night, never the daylight HDRI coefficients.
    const float night = env.lighting.night ? 1.0f : std::clamp(env.lighting.nightFactor,0.0f,1.0f);
    for (size_t c=0; c<3; ++c) {
        const float ambient = env.lighting.ambientColor[c];
        env.sky.hemisphereSky[c] = ambient * (1.0f - 0.75f*night);
        env.sky.hemisphereGround[c] = env.sky.hemisphereSky[c]*0.5f;
        for (size_t i=0; i<9; ++i) {
            const float nightSh = i==0 ? ambient*0.25f*0.75f/0.886227f
                : i==1 ? ambient*0.25f*0.25f/(2.0f*0.511664f) : 0.0f;
            env.sky.diffuseSh[i][c] = env.sky.diffuseSh[i][c]*(1.0f-night) + nightSh*night;
        }
    }
    if (night > 0) env.sky.shIdentity = "mission-ambient-night";
    // FNV-1a over canonical JSON, never struct padding or addresses. No bake cache yet.
    uint64_t hash = 14695981039346656037ull;
    auto values = environmentDocument(env);
    values.erase("sourceSchemaVersion");
    values.erase("providers");
    for (unsigned char c : values.dump()) { hash ^= c; hash *= 1099511628211ull; }
    env.effectiveHash = hash;
}

std::optional<Json> parseSource(const VisualTuningSource& source, std::vector<std::string>& diagnostics) {
    if (source.text.empty()) {
        diagnostics.push_back(source.error.empty() ? "missing profile: " + source.path : source.error);
        return std::nullopt;
    }
    auto doc = Json::parse(source.text, nullptr, false);
    if (!doc.is_object()) {
        diagnostics.push_back("invalid JSON profile: " + source.path);
        return std::nullopt;
    }
    const auto version = doc.find("schemaVersion");
    if (version != doc.end() && (!version->is_number_integer() ||
        (*version != 1 && *version != Environment::kSchemaVersion))) {
        diagnostics.push_back("unsupported schemaVersion: " + source.path);
        return std::nullopt;
    }
    if (doc.contains("colorContract") && doc["colorContract"] != "legacy-authored-v1") {
        diagnostics.push_back("unsupported colorContract: " + source.path);
        return std::nullopt;
    }
    return doc;
}

void overlay(Environment& env, const Json& values, std::string_view providerView) {
    const std::string provider(providerView);
    if (!values.is_object()) { env.diagnostics.push_back("expected object: " + provider); return; }
    for (auto it=values.begin(); it!=values.end(); ++it) {
        if (it.key() == "terrainLightingV1Strength" || it.key() == "terrainLightingV2Floor") continue;
        if (it.key() == "timeOfDay") {   // optional time-of-day curve block: kept as JSON text, parsed by mclib/lighting_tod_json.h
            if (it->is_boolean() && *it == false) env.timeOfDay.clear();
            else if (it->is_object()) env.timeOfDay = it->dump();
            else env.diagnostics.push_back("invalid value: " + provider + ":timeOfDay");
            continue;
        }
        if (!env.legacyTuning.contains(it.key())) {
            env.diagnostics.push_back("unknown key: " + provider + ":" + it.key());
        } else if (!it->is_number() || !validValue(it.key(), it->get<double>())) {
            env.diagnostics.push_back("invalid value: " + provider + ":" + it.key());
        } else {
            env.legacyTuning[it.key()] = it->get<float>();
        }
    }
}

VisualTuningSource readProfileSource(std::string_view path) {
    return GameAdapters::Environment::readProfileSource(path);
}

} // namespace

RenderCore::MissionEnvironment visualTuning_resolve(std::string_view mission,
    const std::vector<VisualTuningSource>& sources, const std::map<std::string,float>& sessionOverrides) {
    Environment env;
    env.mission = mission;
    env.legacyTuning = engineDefaults();
    env.providers = {"engine-defaults", "mission.fit:legacy-camera"};
    for (const auto& source : sources) {
        auto parsed = parseSource(source,env.diagnostics);
        if (!parsed) continue;
        const auto& doc = *parsed;
        env.sourceSchemaVersion = doc.value("schemaVersion",1u);
        const auto provider = source.provider + ":" + source.path;
        env.providers.push_back(provider);
        if (doc.contains("defaults")) overlay(env,doc["defaults"],provider+":defaults");
        if (doc.contains("missions")) {
            const auto& missions = doc["missions"];
            if (!missions.is_object()) env.diagnostics.push_back("expected missions object: " + provider);
            else if (missions.contains(env.mission)) overlay(env,missions[env.mission],provider+":"+env.mission);
        }
    }
    if (!sessionOverrides.empty()) {
        overlay(env,Json(sessionOverrides),"explicit-session");
        env.providers.push_back("explicit-session");
    }
    for (const auto& prefix : thresholdPrefixes) {
        const std::string lo = std::string(prefix)+"Lo", hi = std::string(prefix)+"Hi";
        if (env.legacyTuning[lo] >= env.legacyTuning[hi]) {
            const auto defaults = engineDefaults();
            env.legacyTuning[lo] = defaults.at(lo); env.legacyTuning[hi] = defaults.at(hi);
            env.diagnostics.push_back("invalid threshold order: " + std::string(prefix));
        }
    }
    finish(env);
    return env;
}

const Environment& visualTuning_environment() { return s_environment; }

void visualTuning_setMissionLighting(const RenderCore::LegacyMissionLighting& lighting) {
    if (s_environment.lighting == lighting) return;
    s_environment.lighting = lighting;
    if (!s_environment.legacyTuning.empty()) finish(s_environment);
}

std::string visualTuning_environmentJson() {
    auto doc = environmentDocument(s_environment);
    doc["effectiveHash"] = s_environment.effectiveHash;
    doc["hashAlgorithm"] = "fnv1a64-canonical-json";
    doc["diagnostics"] = s_environment.diagnostics;
    return doc.dump();
}

namespace {

static void applyKey(mc2::czstring key, float val, int& count) {
    if (strcmp(key, "exposure") == 0) {
        gos_SetExposure(val);
        count++;

    } else if (strcmp(key, "terrainLightingV1Strength") == 0 ||
               strcmp(key, "terrainLightingV2Floor") == 0) {
        // Retired keys: shipped installs still carry them; ignored silently.
    } else if (strncmp(key, "sun", 3) == 0) {
        // sunPitch/sunYaw/sunColor*: read by Camera::init via visualTuning_sunValue, not applied here.
    } else if (strcmp(key, "staticPropIblStrength") == 0) {
        // This is the shipped value of the SH-IBL probe strength: it runs on
        // every mission load and replaces the batcher's pre-mission fallback.
        g_iblShStrength = val < 0.0f ? 0.0f : (val > 3.0f ? 3.0f : val);
        count++;
    } else if (strcmp(key, "shadowSoftness") == 0) {
        // Seeded in engineDefaults and authored in visual_tuning.json: route it to the renderer's stored value
        // (the F-key nudge in mission_update reads it back) instead of the unknown-key warning.
        gos_SetTerrainShadowSoftness(val);
        count++;
    } else if (strcmp(key, "moverShadowSharpness") == 0) {
        g_moverShadowSharpness = val < 0.0f ? 0.0f : (val > 3.0f ? 3.0f : val);
        count++;
    } else if (strcmp(key, "waterReflections") == 0) {
        if (val >= 0 && val <= 2 && std::floor(val) == val) {
            gos_SetWaterReflectionQuality(static_cast<int>(val));
            count++;
        }
    } else if (strcmp(key, "waterGlintWarm") == 0) {
        // W3 default (owner 11-20): 0.8 wherever the afternoon sun (sunPitch key) applies and the key is unset (0); no sun key = legacy 0.
        g_waterGlintWarm = (val == 0.0f && visualTuning_sunValue("sunPitch")) ? 0.8f : val;
        count++;
    } else if (strcmp(key, "waterWaveBreakup") == 0) {
        // B1 default (owner 11-21): 0.2 wherever the afternoon sun (sunPitch key) applies and the key is unset (0); no sun key = legacy 0.
        g_waterWaveBreakup = (val == 0.0f && visualTuning_sunValue("sunPitch")) ? 0.2f : val;
        count++;
    } else if (strcmp(key, "waterAtoll") == 0) {
        g_waterAtoll = val;
        count++;
    } else if (strcmp(key, "waterSkyTintStrength") == 0) {
        {
            gos_SetWaterSkyTintStrength(val);
            count++;
        }
    } else if (strcmp(key, "fogOfWarStrength") == 0) {
        gos_SetFogOfWarStrength(val);
        count++;
    } else if (strcmp(key, "vfxBrightness") == 0) {
        gos_vfx_setBrightness(val);
        count++;
    } else if (strcmp(key, "vfxAdditiveBrightness") == 0) {
        gos_vfx_setAdditiveBrightness(val);
        count++;
    } else if (strcmp(key, "vfxLitStrength") == 0) {
        // VFX-LIT-PARTICLES-MVP-1: per-mission lit-smoke strength (0..1). Gate
        // MC2_VFX_LIT_PARTICLES still controls whether lighting is applied.
        gos_vfx_setLitStrength(val);
        count++;
    } else if (strcmp(key, "mechSpecularStrength") == 0) {
        {
            batcher_setMechSpecularStrength(val);
            count++;
        }
    } else if (strcmp(key, "cloudStrength") == 0) {
        if (gosPostProcess* pp = getGosPostProcess()) pp->setCloudStrength(val);
        count++;
    } else if (strcmp(key, "cloudCoverage") == 0 || strcmp(key, "cloudSoftness") == 0) {
        // band math: cloud_threshold_band.h (pure, unit-tested)
        static float s_cov = 0.20f, s_soft = 0.12f;
        (strcmp(key, "cloudCoverage") == 0 ? s_cov : s_soft) = val;
        if (gosPostProcess* pp = getGosPostProcess()) {
            const CloudThreshBand band = cloudThreshBand(s_cov, s_soft);
            pp->setCloudThreshLo(band.lo);
            pp->setCloudThreshHi(band.hi);
        }
        count++;
    } else if (strcmp(key, "cloudWaterScale") == 0) {
        mc2SetCloudWaterScale(val);
        count++;
    } else if (strncmp(key, "atmo", 4) == 0) {
        if (gosPostProcess* pp = getGosPostProcess()) {
            if (strcmp(key, "atmoDensity") == 0) pp->atmoDensity_ = val;
            else if (strcmp(key, "atmoHeightFalloff") == 0) pp->atmoFalloff_ = val;
            else if (strcmp(key, "atmoSunScatter") == 0) pp->atmoSunScatter_ = val;
            else if (strcmp(key, "atmoAnisotropy") == 0) pp->atmoAnisotropy_ = val;
        }
        count++;
    } else if (strncmp(key, "valleyFog", 9) == 0) {
        if (gosPostProcess* pp = getGosPostProcess()) {
            if (strcmp(key, "valleyFogThickness") == 0) pp->valleyFogThickness_ = val;
            else if (strcmp(key, "valleyFogSigma") == 0) pp->valleyFogSigma_ = val;
            else if (strcmp(key, "valleyFogCoverage") == 0) pp->valleyFogCoverage_ = val;
            else if (strcmp(key, "valleyFogColorR") == 0) pp->valleyFogColor_[0] = val;
            else if (strcmp(key, "valleyFogColorG") == 0) pp->valleyFogColor_[1] = val;
            else if (strcmp(key, "valleyFogColorB") == 0) pp->valleyFogColor_[2] = val;
        }
        count++;
    // TERRAIN-CLASSIFY-TUNING-1: per-mission RGB classifier thresholds.
    } else if (strcmp(key, "terrainClassGrassGmRLo") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassGrass(&a, &b, &c, &d);
        gos_SetTerrainClassGrass(val, b, c, d); count++;
    } else if (strcmp(key, "terrainClassGrassGmRHi") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassGrass(&a, &b, &c, &d);
        gos_SetTerrainClassGrass(a, val, c, d); count++;
    } else if (strcmp(key, "terrainClassGrassBrLo") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassGrass(&a, &b, &c, &d);
        gos_SetTerrainClassGrass(a, b, val, d); count++;
    } else if (strcmp(key, "terrainClassGrassBrHi") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassGrass(&a, &b, &c, &d);
        gos_SetTerrainClassGrass(a, b, c, val); count++;
    } else if (strcmp(key, "terrainClassDirtRmGLo") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassDirt(&a, &b, &c, &d);
        gos_SetTerrainClassDirt(val, b, c, d); count++;
    } else if (strcmp(key, "terrainClassDirtRmGHi") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassDirt(&a, &b, &c, &d);
        gos_SetTerrainClassDirt(a, val, c, d); count++;
    } else if (strcmp(key, "terrainClassDirtBrLo") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassDirt(&a, &b, &c, &d);
        gos_SetTerrainClassDirt(a, b, val, d); count++;
    } else if (strcmp(key, "terrainClassDirtBrHi") == 0) {
        float a, b, c, d;
        gos_GetTerrainClassDirt(&a, &b, &c, &d);
        gos_SetTerrainClassDirt(a, b, c, val); count++;
    } else if (strcmp(key, "waterAbsorption") == 0) { gos_SetWaterAbsorptionDensity(val); count++;
    } else if (strcmp(key, "waterMaxAlpha") == 0) { gos_SetWaterMaxAlpha(val); count++;
    } else if (strcmp(key, "waterRippleGain") == 0) { gos_SetWaterRippleGain(val); count++;
    } else if (strcmp(key, "waterGlintGain") == 0) { gos_SetWaterGlintGain(val); count++;
    } else if (strncmp(key, "waterDeepColor", 14) == 0 || strncmp(key, "waterShallowColor", 17) == 0 ||
               strncmp(key, "waterSkyTintColor", 17) == 0) {
        const bool deep = key[5] == 'D', shallow = key[5] == 'S' && key[6] == 'h';
        float rgb[3];
        if (deep) gos_GetWaterDeepColor(rgb); else if (shallow) gos_GetWaterShallowColor(rgb); else gos_GetWaterSkyTintColor(rgb);
        const char channel = key[strlen(key) - 1];
        rgb[channel == 'R' ? 0 : channel == 'G' ? 1 : 2] = val;
        if (deep) gos_SetWaterDeepColor(rgb[0], rgb[1], rgb[2]);
        else if (shallow) gos_SetWaterShallowColor(rgb[0], rgb[1], rgb[2]);
        else gos_SetWaterSkyTintColor(rgb[0], rgb[1], rgb[2]);
        count++;
    } else if (strncmp(key, "shore", 5) == 0) {
        // Read by gos_TerrainShorelineKnobs each frame; an explicit MC2_TERRAIN_SHORELINE_* env value still wins there.
        if (strcmp(key, "shoreStrength") == 0) g_shoreStrength = val;
        else if (strcmp(key, "shoreWetRun") == 0) g_shoreWetRun = val;
        else if (strcmp(key, "shoreFoamRun") == 0) g_shoreFoamRun = val;
        else if (strcmp(key, "shoreEdgeJitter") == 0) g_shoreEdgeJitter = val;
        else if (strcmp(key, "shoreFoamStrength") == 0) g_shoreFoamStrength = val;
        else if (strcmp(key, "shoreSwashSpeed") == 0) g_shoreSwashSpeed = val;
        else if (strcmp(key, "shoreSwashRun") == 0) g_shoreSwashRun = val;
        else if (strcmp(key, "shoreSwashRunAmp") == 0) g_shoreSwashRunAmp = val;
        else if (strcmp(key, "shoreSwashFront") == 0) g_waterSwashFront = val;
        else if (strcmp(key, "shoreSwashAmp") == 0) g_waterSwashAmp = val;
        else if (strcmp(key, "shoreSwashPulse") == 0) g_waterSwashPulse = val;
        else if (strcmp(key, "shoreFoamLine") == 0) g_waterFoamLine = val;
        else if (strcmp(key, "shoreFoamWash") == 0) g_waterFoamWash = val;
        count++;
    } else if (strncmp(key, "terrainMat", 10) == 0) {
        static const char* const kMats[5] = {"Rock", "Grass", "Dirt", "Concrete", "Snow"};
        const bool boost = strncmp(key, "terrainMatBoost", 15) == 0;
        const char* mat = key + (boost ? 15 : 16);
        float v[5] = {};
        if (boost) gos_GetTerrainMatNormalBoost(&v[0], &v[1], &v[2], &v[3]);
        else gos_GetTerrainMatTiling(&v[0], &v[1], &v[2], &v[3], &v[4]);
        for (int i = 0; i < (boost ? 4 : 5); ++i)
            if (strcmp(mat, kMats[i]) == 0) { v[i] = val; count++; }
        if (boost) gos_SetTerrainMatNormalBoost(v[0], v[1], v[2], v[3]);
        else gos_SetTerrainMatTiling(v[0], v[1], v[2], v[3], v[4]);
    } else if (strcmp(key, "terrainTintStrengthScale") == 0) {
        gos_SetTerrainTintStrengthScale(val);
        count++;
    } else if (strncmp(key, "terrainNormal", 13) == 0 || strncmp(key, "terrainGroundAo", 15) == 0) {
        // Vulkan consumes the resolved values directly in fill_frame_ubo.
        count++;
    } else {
        static std::map<std::string,bool> s_warned;
        if (!s_warned[key]) {
            s_warned[key] = true;
            mc2::fmt::print_err("[VisualTuning] unknown key '{}' -- ignored\n", mc2::fmt::safe(key));
        }
    }
}


} // namespace

namespace {
// The profile files plus the env-derived session layer, exactly as a mission load reads them.
std::vector<VisualTuningSource> loadSources(std::map<std::string,float>& session) {
    const auto base = readProfileSource("data/visual_tuning.json");
    std::vector<VisualTuningSource> sources{base};
    s_editableSource = base;
    const auto sessionPath = mc2::gate::str<"MC2_VISUAL_TUNING_FILE">();
    s_profileLogicalPath = sessionPath.empty() ? std::string("data/visual_tuning.json") : std::string(sessionPath);
    if (!sessionPath.empty()) {
        s_editableSource = readProfileSource(sessionPath);
        if (s_editableSource.provider == "base-loose") s_editableSource.editable = true;
        sources.push_back(s_editableSource);
    }
    s_profilePath = s_editableSource.path;
    if (mc2::gate::get<"MC2_WATER_SKYTINT">()) session["waterSkyTintStrength"] = 0.15f;
    if (mc2::gate::isNonEmpty<"MC2_MECH_SPECULAR_STRENGTH">())
        session["mechSpecularStrength"] = mc2::gate::get<"MC2_MECH_SPECULAR_STRENGTH">();
    return sources;
}
} // namespace

void visualTuning_applyProfile(mc2::czstring missionName) {
    s_sunBaseline.clear();
    std::map<std::string,float> session;
    const auto sources = loadSources(session);
    s_environment = visualTuning_resolve(missionName ? missionName : "",sources,session);
    s_hasFile = s_environment.providers.size() > (session.empty() ? 2u : 3u);
    int count = 0;
    for (const auto& [key,value] : s_environment.legacyTuning) applyKey(key.c_str(),value,count);
    s_appliedKeys = count;
    const auto& waterOptions = mc2::options::current();
    mc2::fmt::print_err("[WATER_QUALITY] reflection={} detail={} legacy={} apply=live\n",
        waterOptions.reflectionQuality, waterOptions.waterDetail, gos_GetWaterReflectionLegacy());
    for (const auto& diagnostic : s_environment.diagnostics)
        mc2::fmt::print_err("[VisualTuning] {}\n",diagnostic);
    mc2::fmt::print_err("[MissionEnvironment] mission='{}' schema=2 sourceSchema={} hash={} color={} providers={} keys={}\n",
        s_environment.mission,s_environment.sourceSchemaVersion,s_environment.effectiveHash,
        s_environment.colorContract,Json(s_environment.providers).dump(),count);
}

std::optional<float> visualTuning_sunValue(std::string_view key) {
    const auto& tuning = s_environment.legacyTuning;
    const std::string k(key);
    const float v = tuning.contains(k) ? tuning.at(k) : kSunAbsent;
    return v > kSunAbsent ? std::optional<float>(v) : std::nullopt;
}

float visualTuning_moverShadowSharpness() { return g_moverShadowSharpness; }

const std::string& visualTuning_timeOfDay() { return s_environment.timeOfDay; }

const char* visualTuning_getProfilePath() { return s_profilePath.c_str(); }
const char* visualTuning_getActiveMission() { return s_environment.mission.c_str(); }
bool visualTuning_hasProfileFile() { return s_hasFile; }
int visualTuning_getAppliedKeyCount() { return s_appliedKeys; }

namespace {
bool writeProfileEntry(std::string_view mission, const Json& changes) {
    // Re-read the logical name so a mod's physical path is never resolved as base data.
    auto source = readProfileSource(s_profileLogicalPath);
    if (!s_editableSource.editable || source.path != s_profilePath || !source.error.empty()) return false;
    Json doc = Json::object();
    if (!source.text.empty()) {
        std::vector<std::string> diagnostics;
        auto parsed = parseSource(source, diagnostics);
        if (!parsed) return false;
        doc = std::move(*parsed);
    }
    if (doc.contains("missions") && !doc["missions"].is_object()) return false;
    auto& entry = mission.empty() ? doc["defaults"] : doc["missions"][std::string(mission)];
    if (!entry.is_null() && !entry.is_object()) return false;
    entry.update(changes);
    doc["schemaVersion"] = Environment::kSchemaVersion;
    doc["colorContract"] = "legacy-authored-v1";
    const auto bytes = doc.dump(2) + "\n";
    const auto temporary = s_profilePath + ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (output) output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    std::error_code error;
    if (output) std::filesystem::rename(temporary, s_profilePath, error);
    if (!output || error) {
        std::filesystem::remove(temporary, error);
        return false;
    }
    s_hasFile = true;
    return true;
}

bool saveCurrent(const std::vector<std::string>* only, bool toDefaults) {
    if (s_environment.mission.empty() && !toDefaults) return false;
    if (!s_editableSource.editable) {
        mc2::fmt::print_err("[VisualTuning] '{}' is not an active editable override; preserve its provider\n",s_profilePath);
        return false;
    }

    // Snapshot all current tunable values.
    std::map<std::string,float> current = s_environment.legacyTuning;
    current["exposure"]                  = gos_GetExposure();
    current["staticPropIblStrength"]     = g_iblShStrength;
    current["waterSkyTintStrength"]      = gos_GetWaterSkyTintStrength();
    current["waterReflections"]         = static_cast<float>(gos_GetWaterReflectionLegacy());
    current["vfxBrightness"]             = gos_vfx_getBrightness();
    current["vfxAdditiveBrightness"]     = gos_vfx_getAdditiveBrightness();
    current["vfxLitStrength"]            = gos_vfx_getLitStrength();  // VFX-LIT-PARTICLES-MVP-1
    current["waterAbsorption"]           = gos_GetWaterAbsorptionDensity();
    current["waterMaxAlpha"]             = gos_GetWaterMaxAlpha();
    current["waterRippleGain"]           = gos_GetWaterRippleGain();
    current["waterGlintGain"]            = gos_GetWaterGlintGain();
    {
        float rgb[3];
        const char* channels[3] = {"R", "G", "B"};
        gos_GetWaterDeepColor(rgb);    for (int c = 0; c < 3; ++c) current[std::string("waterDeepColor") + channels[c]] = rgb[c];
        gos_GetWaterShallowColor(rgb); for (int c = 0; c < 3; ++c) current[std::string("waterShallowColor") + channels[c]] = rgb[c];
        gos_GetWaterSkyTintColor(rgb); for (int c = 0; c < 3; ++c) current[std::string("waterSkyTintColor") + channels[c]] = rgb[c];
    }
    // Post-stack keys the reader already accepts but the writer used to drop
    // (8-vs-13 asymmetry) -- round-trip them so "Set as Mission Defaults" keeps
    // any live bloom/AO tuning instead of silently losing it.
    // MISSION-LIGHTING-PROFILE-FIELDS-1 mech lane.
    current["mechSpecularStrength"]      = batcher_getMechSpecularStrength();
    // TERRAIN-CLASSIFY-TUNING-1: RGB classifier thresholds.
    {
        float a, b, c, d;
        gos_GetTerrainClassGrass(&a, &b, &c, &d);
        current["terrainClassGrassGmRLo"] = a;
        current["terrainClassGrassGmRHi"] = b;
        current["terrainClassGrassBrLo"]  = c;
        current["terrainClassGrassBrHi"]  = d;
    }
    {
        float a, b, c, d;
        gos_GetTerrainClassDirt(&a, &b, &c, &d);
        current["terrainClassDirtRmGLo"] = a;
        current["terrainClassDirtRmGHi"] = b;
        current["terrainClassDirtBrLo"]  = c;
        current["terrainClassDirtBrHi"]  = d;
    }


    Json changes = Json::object();
    for (const auto& [key,value] : current) {
        if (only && std::find(only->begin(), only->end(), key) == only->end()) continue;   // per-panel save
        if (key.starts_with("sun") && value == kSunAbsent) continue; // absent sun keys keep whatever the profile holds
        if (!validValue(key,value)) return false;
        changes[key] = value;
    }
    for (const auto* prefix : thresholdPrefixes) {
        const std::string lo = std::string(prefix)+"Lo", hi = std::string(prefix)+"Hi";
        if ((changes.contains(lo) || changes.contains(hi)) && current.at(lo) >= current.at(hi)) return false;
    }
    return writeProfileEntry(toDefaults ? std::string_view{} : s_environment.mission, changes);
}
} // namespace

bool visualTuning_saveLighting(std::string_view mission, const std::map<std::string, float>& sun,
                               const std::optional<std::string>& timeOfDay) {
    if (mission.empty()) return false;
    Json changes = Json::object();
    for (const auto& [key, value] : sun) {
        if (!key.starts_with("sun") || !validValue(key, value)) return false;
        changes[key] = value;
    }
    if (timeOfDay) {
        const auto block = timeOfDay->empty() ? Json(false) : Json::parse(*timeOfDay, nullptr, false);
        if (!timeOfDay->empty() && !block.is_object()) return false;
        changes["timeOfDay"] = block;
    }
    return writeProfileEntry(mission, changes);
}

bool visualTuning_saveCurrentToMission() { return saveCurrent(nullptr, false); }

bool visualTuning_saveKeys(const std::vector<std::string>& keys, bool toDefaults) { return saveCurrent(&keys, toDefaults); }

static std::optional<float> lookup(const std::map<std::string,float>& values, std::string_view key) {
    const auto it = values.find(std::string(key));
    if (it == values.end()) return std::nullopt;
    const auto& [name, value] = *it;
    return value;
}

void visualTuning_setSunBaseline(const std::array<float, 6>& values) {
    constexpr const char* keys[] = {"sunPitch", "sunYaw", "sunColorR", "sunColorG", "sunColorB", "sunAmbientScale"};
    for (size_t i = 0; i < values.size(); ++i) s_sunBaseline[keys[i]] = values[i];
}

static std::optional<float> resolvedSun(std::string_view key, std::optional<float> value) {
    return value == kSunAbsent ? lookup(s_sunBaseline, key) : value;
}

std::optional<float> visualTuning_value(std::string_view key) { return resolvedSun(key, lookup(s_environment.legacyTuning, key)); }

std::optional<float> visualTuning_defaultValue(std::string_view key) {
    if (auto sun = lookup(s_sunBaseline, key)) return sun;
    static const auto defaults = engineDefaults();
    return lookup(defaults, key);
}

std::optional<float> visualTuning_savedValue(std::string_view key) {
    std::map<std::string,float> session;
    const auto sources = loadSources(session);
    return lookup(visualTuning_resolve(s_environment.mission, sources, session).legacyTuning, key);
}

static void (*s_sunListener)() = nullptr;
void visualTuning_setSunListener(void (*fn)()) { s_sunListener = fn; }

bool visualTuning_setLive(std::string_view keyView, float value) {
    const std::string key(keyView);
    const bool sun = key.starts_with("sun");   // absent (Revert/Reset to no key) returns the mission's own sun
    if (sun && !validValue(key, value) && lookup(s_sunBaseline, key) == value) value = kSunAbsent;
    if (!s_environment.legacyTuning.contains(key) || !((sun && value == kSunAbsent) || validValue(key, value))) return false;
    s_environment.legacyTuning[key] = value;
    int count = 0;
    applyKey(key.c_str(), value, count);
    if (key == "sunPitch") {
        for (const char* water : {"waterGlintWarm", "waterWaveBreakup"})
            applyKey(water, s_environment.legacyTuning.at(water), count);
    }
    finish(s_environment);   // grade/output, ambient scales and the hash follow the edit this frame
    if (sun && s_sunListener) s_sunListener();   // the sun keys live on the camera (Camera::retuneSunKeys)
    return true;
}

