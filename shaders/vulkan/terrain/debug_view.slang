#include "glsl_compat.slang"
// Shared scene debug views (RenderCore::ViewMode -> EnvironmentUBO.debugView.x, see
// RenderCore/EngineView.h sceneDebugShaderCode). 0 = lit: both helpers return their input
// unchanged, so the default renders exactly as without a debug view. 5 = wireframe: lit shading,
// the line-fill pipelines do the rest (RenderCore::ViewMode::Wireframe). 6 = mech damage: lit; only
// mech_tier1.frag.slang reacts (its albedo becomes the damage ramp). Requires uEnv.
#ifndef DEBUG_VIEW_VK_GLSL
#define DEBUG_VIEW_VK_GLSL
// A shader that wants the helpers compiled out of its lit pipelines defines DV_ENABLED (a spec-constant test) before this include; the host
// builds the debug-on variant while a debug view is active. Default: always on.
#ifndef DV_ENABLED
#define DV_ENABLED true
#endif
int dvMode() { return DV_ENABLED ? int(uEnv.debugView.x) : 0; }
// Hidden scene categories (RenderCore::kScene* category bits, set = hidden).
static const uint DV_TERRAIN = 1u, DV_PROPS = 4u, DV_TREES = 8u, DV_MECHS = 16u;
bool dvHidden(uint category) { return DV_ENABLED && (uint(uEnv.debugView.y) & category) != 0u; }
// Albedo the lit path shades with: neutral grey for clay, middle grey for lighting only, so the
// lighting term takes the same exposure / tonemap as a lit surface instead of blowing out.
float3 dvAlbedo(float3 albedo) {
    int m = dvMode();
    return m == 1 ? float3(0.5) : (m == 4 ? float3(0.18) : albedo);
}
// The unlit views replace the final colour with the albedo or the world normal.
bool dvUnlit(float3 albedo, float3 n, out float3 rgb) {
    if (!DV_ENABLED) { rgb = albedo; return false; }
    int m = dvMode();
    rgb = m == 2 ? albedo : normalize(n) * 0.5 + 0.5;
    return m == 2 || m == 3;
}
// Light parts 7..12 (sun, sky, bounce, stored sun, live shadow, sky occlusion): a shader that knows them (tree and prop-material fragments) fills gDv* and
// sets gDvLightKnown in main; dvLightTerm then replaces the colour with the part, as light without albedo (linear, 1.0 = white, then the usual exposure/tonemap).
// A shader that does not fill them (terrain, mechs, vertex-lit props) renders lit.
static float3 gDvSun = float3(0.0), gDvSky = float3(0.0), gDvBounce = float3(0.0), gDvStored = float3(1.0), gDvLive = float3(1.0), gDvOcc = float3(1.0);
static bool gDvLightKnown = false;
bool dvLightTerm(out float3 rgb) {
    rgb = float3(0.0);
    if (!DV_ENABLED || !gDvLightKnown) return false;
    int m = dvMode();
    if (m == 7) rgb = gDvSun; else if (m == 8) rgb = gDvSky; else if (m == 9) rgb = gDvBounce;
    else if (m == 10) rgb = gDvStored; else if (m == 11) rgb = gDvLive; else if (m == 12) rgb = gDvOcc;
    else return false;
    return true;
}
#endif
