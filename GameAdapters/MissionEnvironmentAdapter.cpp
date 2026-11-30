#include "MissionEnvironmentAdapter.h"
#include "../mclib/file.h"
#include "../mclib/camera.h"
#include "../GameOS/include/gameos.hpp"
#include <filesystem>
#include "mc2_diag_verbose.h"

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
