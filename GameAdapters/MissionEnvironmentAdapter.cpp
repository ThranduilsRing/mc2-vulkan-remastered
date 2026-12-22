#include "MissionEnvironmentAdapter.h"
#include "../mclib/file.h"
#include "../mclib/inifile.h"
#include "../mclib/camera.h"
#include "../GameOS/include/gameos.hpp"
#include <filesystem>
#include "mc2_diag_verbose.h"
#include "../GameOS/gameos/mission_environment_gpu.h"
#include "../GameOS/gameos/utils/colour_grade.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../Gates/render_options.h"
#include "../RenderCore/IblHdriRegistry.h"
#include "mc2fmt.h"
#include <string_view>

extern bool g_terrainBiomeActive;   // mclib/terrain_init.cpp

// GameOS terrain/prop light setters without a public header (gameos_graphics_tparams.cpp, gos_static_prop_batcher_shadow.cpp).
void gos_SetNightState(bool isNight, float nightFactor);
void gos_SetTerrainDaylightLevel(float level);
void gos_SetPropLightContract(const float* S, const float* A, float F, const float* D);

namespace GameAdapters::Environment {

VisualTuningSource readProfileSource(std::string_view path) {
    const std::string logical(path);
    const auto binding = ResolveModFileSource(path);
    VisualTuningSource source{logical,"base-loose",{},binding.editable};
    if (binding.path) {
        source.path = *binding.path;
        const char* owner = LookupModOwner(logical.c_str());
        source.provider = "mod:" + std::string(owner ? owner : "unknown");
    }
    const long exists = fileExists(logical.c_str());
    if (!exists) return source;
    if (exists == FILE_ON_FST) { source.provider = "base-fst"; source.editable = false; }
    File file;
    if (file.open(logical.c_str()) != NO_ERR) {
        source.error = "unreadable profile: " + logical;
        return source;
    }
    const auto length = file.getLength();
    if (!length || length > 512*1024) {
        source.error = "invalid profile size: " + logical;
        return source;
    }
    source.text.resize(length);
    if (file.read(reinterpret_cast<MemoryPtr>(source.text.data()),static_cast<long>(length)) != static_cast<long>(length)) {
        source.text.clear(); source.error = "short profile read: " + logical;
    }
    return source;
}

std::optional<RenderCore::MissionWeather> readMissionWeather(std::string_view mission) {
    const auto stem = std::filesystem::path(mission).stem().string();
    if (stem.empty()) return std::nullopt;
    const auto sidecar = readProfileSource("data/missions/" + stem + ".weather.json");
    if (sidecar.text.empty() && sidecar.error.empty()) return std::nullopt;
    std::string path = sidecar.path, provider = sidecar.provider;
    try {
        const auto document = nlohmann::json::parse(sidecar.text);
        auto result = RenderCore::MissionWeather::resolve(document, [&](std::string_view id) {
            auto preset = readProfileSource("data/weather/presets/" + std::string(id) + ".json");
            path = preset.path;
            provider = preset.provider;
            if (preset.text.empty())
                throw std::invalid_argument(preset.error.empty() ? "missing weather preset " + std::string(id) : preset.error);
            auto parsed = nlohmann::json::parse(preset.text);
            MC2_DIAGFE(stderr, "[MISSION_WEATHER] provider=%s path=%s\n", provider.c_str(), path.c_str());
            return parsed;
        });
        MC2_DIAGFE(stderr, "[MISSION_WEATHER] mission=%s provider=%s schema=1\n", stem.c_str(), sidecar.provider.c_str());
        return result;
    } catch (const std::exception& error) {
        MC2_DIAGFE(stderr, "[MISSION_WEATHER] mission=%s sidecar_provider=%s provider=%s path=%s fallback=FIT reason=%s\n",
            stem.c_str(), sidecar.provider.c_str(), provider.c_str(), path.c_str(), error.what());
        return std::nullopt;
    }
}

void publishWeather(const RenderCore::WeatherSample& sample, unsigned long tick) {
    using C = RenderCore::WeatherConditions;
    mc2::environment::setWeatherMaterial(
        static_cast<float>(std::min(sample.wetnessMm, 1.0)),
        static_cast<float>(std::min(sample.snowWaterMm, 1.0)),
        static_cast<float>(std::min(sample.conditions[C::Rain] / 12, 1.0)),
        static_cast<float>(static_cast<double>(tick) / RenderCore::kMissionWeatherTickHz));
}

unsigned long readSavedWeatherTick(FitIniFile& file) {
    DWORD tick = 0;
    if (file.seekBlock("Weather") == NO_ERR)
        file.readIdULong("MissionWeatherTick", tick);
    return tick;
}

void writeSavedWeatherTick(FitIniFile& file, unsigned long tick) {
    file.writeIdULong("MissionWeatherTick", tick);
}

const RenderCore::LegacyMissionLighting& publishLighting(const RenderCore::LegacyMissionLighting& lighting) {
    visualTuning_setMissionLighting(lighting);
    return visualTuning_environment().lighting;
}

void publishFrameLightState(Camera& cam) {
    const glm::vec3 camOrig = cam.getCameraOrigin();
    gos_SetTerrainCameraPos(camOrig.x, camOrig.y, camOrig.z);   // distance LOD in the terrain TCS
    const auto& resolved = publishLighting(cam.missionLightingInputs());
    gos_SetTerrainMissionFlatLight(resolved.flatLight[0], resolved.flatLight[1], resolved.flatLight[2]);
    gos_SetNightState(resolved.night, resolved.nightFactor);
    gos_SetTerrainDaylightLevel(resolved.daylightLevel);
    {   // first publish after Terrain::init latches the grade; later calls are no-ops
        const auto& ro = mc2::options::current();
        const char* skySet = RenderCore::lookupHdriForSkyNumber(resolved.skyNumber, ro.brightDaySky).name;
        const bool nightSky = std::string_view(skySet).starts_with("night");
        const float weight = colour_grade::missionDayWeight(resolved.authoredPitch);
        if (colour_grade::capture(ro.colourGrade, weight, nightSky) && mc2_diag::tagRequested("COLOUR_GRADE")) {
            const auto& s = colour_grade::latched();
            mc2::fmt::print_err("[COLOUR_GRADE] value={} weight={:.3f} pitch={:.1f} sky={} night_sky={} biome={} tint={:.3f} encode={:.3f} gain={:.3f},{:.3f},{:.3f}\n",
                ro.colourGrade, weight, resolved.authoredPitch, skySet, nightSky ? 1 : 0, g_terrainBiomeActive ? 1 : 0,
                colour_grade::effectiveTintScale(g_terrainBiomeActive), s.skyEncode, s.gain[0], s.gain[1], s.gain[2]);
        }
    }
    int S[3], A[3], F; float D[3];
    cam.getPropLightContract(S, A, F, D);
    float Sf[3], Af[3];
    for (int c = 0; c < 3; ++c) { Sf[c] = static_cast<float>(S[c]); Af[c] = static_cast<float>(A[c]); }
    gos_SetPropLightContract(Sf, Af, static_cast<float>(F), D);
    static unsigned diagnosticFrame = 0;
    if (mc2::gate::get<"MC2_DEBUG_STATE_DUMP">() && ++diagnosticFrame == 100) {
        MC2_DIAGFE(stderr, "[PARITY_LIGHT_INPUT] environment=%s\n", visualTuning_environmentJson().c_str());
        MC2_DIAGFE(stderr, "[PARITY_LIGHT_INPUT] prop_sun=%d,%d,%d ambient=%d,%d,%d falloff=%d direction=%g,%g,%g lights=%ld\n",
            S[0], S[1], S[2], A[0], A[1], A[2], F, D[0], D[1], D[2], cam.getNumLights());
        for (long i = 0; i < cam.getNumLights(); ++i) {
            const auto light = cam.getWorldLight(i);
            if (!light) continue;
            MC2_DIAGFE(stderr, "[PARITY_LIGHT_INPUT] light=%ld type=%lu active=%d rgb=%08lx intensity=%g position=%g,%g,%g falloff=%g,%g\n",
                i, light->lightType, light->active, light->GetaRGB(), light->intensity,
                light->position.x, light->position.y, light->position.z, light->closeDistance, light->farDistance);
        }
    }
}
} // namespace GameAdapters::Environment
