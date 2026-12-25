#include "mission_environment_gpu.h"
#include "../../RenderCore/IblShRegistry.h"
#include "../../RenderCore/EngineView.h"
#include "../../mclib/mission_light_profile.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mc2::environment {
namespace {
float luma(float r, float g, float b) { return 0.2126f*r + 0.7152f*g + 0.0722f*b; }
std::array<float, 4> weatherMaterial{};
}

void setWeatherMaterial(float wetness, float snow, float rain, float seconds) {
    weatherMaterial = {wetness, snow, rain, seconds};
}

void missionL0Chroma(const std::array<float,3>& ambient, float out[3]) {
    out[0] = out[1] = out[2] = 1.0f;
    const float amb = luma(ambient[0], ambient[1], ambient[2]);
    const float* ref = RenderCore::kIblShCoeffs[0];
    const float refL = luma(ref[0], ref[1], ref[2]);
    if (!(amb > 1e-4f) || !(refL > 1e-4f)) return;   // no mission colour: keep the sky's own hue
    for (int c = 0; c < 3; ++c)
        out[c] = std::clamp((ambient[c]/amb) / (ref[c]/refL), 0.6f, 1.6f);
}

void fillGpu(const RenderCore::MissionEnvironment& env, float sceneLightScale, EnvironmentUBO& out,
             const mc2::lighting::LightingState& live, const mc2::lighting::LightingState& bake) {
    out = EnvironmentUBO{};
    const float night = env.lighting.night ? 1.0f : std::clamp(env.lighting.nightFactor, 0.0f, 1.0f);
    float chroma[3];
    missionL0Chroma(env.lighting.ambientColor, chroma);
    // The ambient key moves the legacy bytes (encoded space); the prop SH and its light floors are linear light, so the same move is ratio^2.2.
    const float ambientLin = env.lighting.ambientRatio == 1.0f ? 1.0f : std::pow(env.lighting.ambientRatio, 2.2f);
    for (int i = 0; i < 9; ++i)
        for (int c = 0; c < 3; ++c) {
            float v = env.sky.diffuseSh[i][c];
            if (i == 0) v *= 1.0f + (chroma[c] - 1.0f) * (1.0f - night);
            v *= ambientLin;   // the sun keys' ambient scale reaches the sky fill (1 without keys)
            out.shDiffuse[i][c] = v;
        }
    for (int c = 0; c < 3; ++c) out.hemiSky[c] = env.sky.hemisphereSky[c] * env.unitAmbientScale;
    out.hemiSky[3] = ambientLin;
    out.sceneLight[0] = sceneLightScale;
    for (int c = 0; c < 3; ++c) out.sceneLight[1 + c] = env.lighting.flatRatio[c];   // the sun keys' move of the flat light, applied to prelit art
    const auto& l = env.lighting;
    for (int c = 0; c < 3; ++c) {
        out.sunDirLive[c] = l.effectiveDirection[c];
        for (int col = 0; col < 3; ++col) out.sunAuthFromLive[col][c] = l.authFromLive[col][c];
        out.pitchUndo[c] = l.pitchUndo[c];
        out.ambRelight[c] = l.ambRelight[c];
        out.sunRelight[c] = l.sunRelight[c];
    }
    out.sunDirLive[3] = l.sunZ;
    {   // FOLIAGE-LIGHT lab: the sun the shaders get, once: live direction and the authored direction (authFromLive columns, GLSL M * v)
        static bool logged = false;
        if (!logged) {
            logged = true;
            float a[3]{};
            for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) a[r] += l.authFromLive[k][r] * l.effectiveDirection[k];
            std::fprintf(stderr, "[SUN_LIVE] live=%.3f,%.3f,%.3f sunZ=%.3f authored=%.3f,%.3f,%.3f authoredValid=%d\n", l.effectiveDirection[0], l.effectiveDirection[1],
                         l.effectiveDirection[2], l.sunZ, a[0], a[1], a[2], l.authoredValid ? 1 : 0);
        }
    }
    out.sunAuthFromLive[0][3] = l.authoredValid ? 1.0f : 0.0f;
    for (int c = 0; c < 3; ++c) {
        out.sunLive[c] = live.sun[c] / 255.0f;
        out.sunLiveDir[c] = live.sunDir[c];
        out.ambLive[c] = live.amb[c] / 255.0f;
        out.fog[c] = ((live.fogColor >> (16 - 8*c)) & 255u) / 255.0f;
    }
    out.fog[3] = live.fogStart;
    out.cementSky[0] = 0.58f;
    out.cementSky[1] = 0.65f;
    out.cementSky[2] = 0.75f;
    out.cementSky[3] = 0.18f;
    out.lightingParams[0] = static_cast<float>(live.mode);
    out.lightingParams[1] = live.mode == mc2::lighting::Mode::Fixed ? 0.0f : live.todWeight;
    out.lightingParams[2] = live.fogFull;
    out.nightState[0] = l.night ? 1.0f : 0.0f;
    out.nightState[1] = l.nightFactor;
    out.nightState[2] = env.mission.empty() ? 0.0f : mc2_mission_light::darkness(live.pitch);
    const RenderCore::SceneDebugView& dv = RenderCore::sceneDebugView();
    out.debugView[0] = static_cast<float>(RenderCore::sceneDebugShaderCode(dv.mode));
    out.debugView[1] = static_cast<float>(~dv.visible & RenderCore::kSceneAllCategories);
    if (!env.mission.empty()) {
        out.lightingParams[3] = weatherMaterial[0];  // wet film
        out.nightState[3] = weatherMaterial[1];      // snow water equivalent, normalized for shading
        out.debugView[2] = weatherMaterial[2];       // rain rate, normalized for ripple amplitude
        out.debugView[3] = weatherMaterial[3];       // mission seconds
    }
}

std::array<float,3> skyRadianceScale(const RenderCore::MissionEnvironment& env) {
    EnvironmentUBO gpu{};
    fillGpu(env, 1.0f, gpu);
    const auto& reference = RenderCore::lookupShSet(env.mission.c_str());
    std::array<float,3> scale{};
    for (int c = 0; c < 3; ++c)
        scale[c] = reference.coeffs[0][c] > 1e-6f
            ? std::max(gpu.shDiffuse[0][c] / reference.coeffs[0][c], 0.0f) : 1.0f;
    return scale;
}

std::array<float,3> skyDisplayScale(const RenderCore::MissionEnvironment& env) {
    std::array<float,3> scale = skyRadianceScale(env);
    const float night = env.lighting.night ? 1.0f : std::clamp(env.lighting.nightFactor, 0.0f, 1.0f);
    for (float& v : scale) v = v * (1.0f - night) + kNightSkyExposure * night;
    return scale;
}

}
