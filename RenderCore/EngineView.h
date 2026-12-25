#pragma once
#include "ViewUniforms.h"
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace RenderCore {

using ViewId = uint32_t;
constexpr ViewId kInvalidViewId            = 0;
constexpr ViewId kMainSceneViewId          = 1;
constexpr ViewId kShadowDirectional0ViewId = 2;  // static directional shadow
constexpr ViewId kShadowDynamicViewId      = 3;  // per-frame dynamic shadow
constexpr ViewId kWaterReflectionViewId    = 4;  // WATER-REFLECTION-RESOURCE-1: mirrored reflection view (substrate; no producer yet)

// NOTE: ViewKind ordinals are NOT required to match ViewId constants.
// ViewId is a per-frame slot identifier; ViewKind is a classification tag.
// The numeric overlap (MainScene=1/kMainSceneViewId=1, ShadowStatic=2/kShadowDirectional0ViewId=2)
// is coincidental — do not rely on it.
enum class ViewKind : uint32_t {
    MainScene       = 1,
    ShadowStatic    = 2,
    ShadowDynamic   = 3,
    WaterReflection = 4,  // WATER-REFLECTION-RESOURCE-1: mirrored-across-water-plane view
};

inline const char* toString(ViewKind k) {
    switch (k) {
        case ViewKind::MainScene:       return "MainScene";
        case ViewKind::ShadowStatic:    return "ShadowStatic";
        case ViewKind::ShadowDynamic:   return "ShadowDynamic";
        case ViewKind::WaterReflection: return "WaterReflection";
    }
    return "unknown";
}

// ViewMode: what kind of output a view produces. Visual is the lit default; the
// debug modes (Clay..LightingOnly) are the shared scene debug views read by the
// scene shaders through EnvironmentUBO.debugView (editor View dropdown, game too).
enum class ViewMode : uint8_t {
    Visual          = 0,  // normal rendered output (Lit)
    ObjectIdDebug   = 1,  // future: object-ID debug overlay (no implementer yet)
    TacticalOverlay = 2,  // future: tactical/UI overlay view (no implementer yet)
    Thermal         = 3,  // future: thermal sensor view (no implementer yet)
    Infrared        = 4,  // future: IR sensor view (no implementer yet)
    LowLight        = 5,  // future: low-light sensor view (no implementer yet)
    Clay            = 6,  // lit, albedo replaced by neutral grey: shapes only
    AlbedoOnly      = 7,  // unlit albedo
    Normals         = 8,  // world shading normal, n*0.5+0.5
    LightingOnly    = 9,  // lit with a middle-grey albedo: the light alone, through the same exposure/tonemap as Lit
    Wireframe       = 10, // lit, line-fill pipelines (devices with fillModeNonSolid only)
    MechDamage      = 11, // lit; a mech's albedo replaced by its damage (GpuMechInstance.visualDamage01: green pristine -> red wrecked)
    LightSun        = 12, // light parts, shown as light (no albedo, linear 0..1 = irradiance/pi): the sun term with its shadow
    LightSky        = 13, // the sky (SH ambient) term with its occlusion
    LightBounce     = 14, // the ground bounce term
    LightStoredSun  = 15, // the stored (baked) sun share, 1 = none stored
    LightLiveShadow = 16, // the live shadow (shadow map / ray), 1 = lit
    LightSkyOcc     = 17, // sky occlusion, all factors multiplied
};

inline const char* toString(ViewMode m) {
    switch (m) {
        case ViewMode::Visual:          return "Visual";
        case ViewMode::ObjectIdDebug:   return "ObjectIdDebug";
        case ViewMode::TacticalOverlay: return "TacticalOverlay";
        case ViewMode::Thermal:         return "Thermal";
        case ViewMode::Infrared:        return "Infrared";
        case ViewMode::LowLight:        return "LowLight";
        case ViewMode::Clay:            return "Clay";
        case ViewMode::AlbedoOnly:      return "AlbedoOnly";
        case ViewMode::Normals:         return "Normals";
        case ViewMode::LightingOnly:    return "LightingOnly";
        case ViewMode::Wireframe:       return "Wireframe";
        case ViewMode::MechDamage:      return "MechDamage";
        case ViewMode::LightSun:        return "LightSun";
        case ViewMode::LightSky:        return "LightSky";
        case ViewMode::LightBounce:     return "LightBounce";
        case ViewMode::LightStoredSun:  return "LightStoredSun";
        case ViewMode::LightLiveShadow: return "LightLiveShadow";
        case ViewMode::LightSkyOcc:     return "LightSkyOcc";
    }
    return "unknown";
}

// Shader code of a scene debug view (EnvironmentUBO.debugView.x, debug_view_vk.glsl):
// 0 lit, 1 clay, 2 albedo, 3 normals, 4 lighting only, 5 wireframe (lit shading, line-fill pipelines),
// 6 mech damage (lit; mechs shade their damage ramp instead of their paint; mech_tier1.frag.slang).
// Non-scene modes render lit.
inline int sceneDebugShaderCode(ViewMode m) {
    switch (m) {
        case ViewMode::Clay:         return 1;
        case ViewMode::AlbedoOnly:   return 2;
        case ViewMode::Normals:      return 3;
        case ViewMode::LightingOnly: return 4;
        case ViewMode::Wireframe:    return 5;
        case ViewMode::MechDamage:   return 6;
        case ViewMode::LightSun:        return 7;    // 7..12: one light part of trees and prop materials (debug_view.slang dvLightTerm); other shaders render lit
        case ViewMode::LightSky:        return 8;
        case ViewMode::LightBounce:     return 9;
        case ViewMode::LightStoredSun:  return 10;
        case ViewMode::LightLiveShadow: return 11;
        case ViewMode::LightSkyOcc:     return 12;
        default:                     return 0;
    }
}

// Scene categories a debug view can hide (one bit each; a cleared bit skips that category's draws).
constexpr uint32_t kSceneTerrain = 1u << 0;
constexpr uint32_t kSceneWater   = 1u << 1;
constexpr uint32_t kSceneProps   = 1u << 2;   // buildings and other static props
constexpr uint32_t kSceneTrees   = 1u << 3;   // trees, foliage and grass
constexpr uint32_t kSceneMechs   = 1u << 4;   // mechs and vehicles
constexpr uint32_t kSceneSky     = 1u << 5;
constexpr uint32_t kSceneFogPost = 1u << 6;   // fog and post effects
constexpr uint32_t kSceneAllCategories = (1u << 7) - 1u;

// The one shared scene debug-view state (game and editor). Default = lit, everything visible,
// which renders exactly as without a debug view. `persist` false = set for this session only
// (command line / fixture command), never written to the settings file.
struct SceneDebugView {
    ViewMode mode    = ViewMode::Visual;
    uint32_t visible = kSceneAllCategories;
    bool     persist = true;
};
inline SceneDebugView& sceneDebugView() { static SceneDebugView s; return s; }
inline bool sceneCategoryVisible(uint32_t category) { return (sceneDebugView().visible & category) != 0; }
// True while any shader-side debug view is needed (a mode other than lit, or a hidden category). Pipelines specialized on it compile the debug_view helpers out otherwise.
inline bool sceneDebugShaderActive() {
    const SceneDebugView& dv = sceneDebugView();
    return sceneDebugShaderCode(dv.mode) != 0 || (dv.visible & kSceneAllCategories) != kSceneAllCategories;
}

// The one list of view modes and category toggles. The editor's View dropdown and the game's
// Renderer Features window (dev ImGui) both read it: same labels, same keys, same order.
struct SceneDebugMode { const char* label; const char* key; ViewMode mode; };
inline constexpr SceneDebugMode kSceneDebugModes[] = {
    { "Lit",                  "lit",       ViewMode::Visual },
    { "Untextured (clay)",    "clay",      ViewMode::Clay },
    { "Albedo only (unlit)",  "albedo",    ViewMode::AlbedoOnly },
    { "Normals",              "normals",   ViewMode::Normals },
    { "Lighting only",        "lighting",  ViewMode::LightingOnly },
    { "Mech damage",          "damage",    ViewMode::MechDamage },
    { "Light: sun",           "sun",         ViewMode::LightSun },
    { "Light: sky",           "sky-light",   ViewMode::LightSky },
    { "Light: ground bounce", "bounce",      ViewMode::LightBounce },
    { "Light: stored sun",    "stored-sun",  ViewMode::LightStoredSun },
    { "Light: live shadow",   "live-shadow", ViewMode::LightLiveShadow },
    { "Light: sky occlusion", "sky-occ",     ViewMode::LightSkyOcc },
    { "Wireframe",            "wireframe", ViewMode::Wireframe },   // last: listed only where the device can draw it
};
inline constexpr int kSceneDebugModeCount = static_cast<int>(sizeof(kSceneDebugModes) / sizeof(kSceneDebugModes[0]));

struct SceneDebugCategory { const char* label; const char* key; uint32_t bit; };
inline constexpr SceneDebugCategory kSceneDebugCategories[] = {
    { "Terrain",          "terrain", kSceneTerrain },
    { "Water",            "water",   kSceneWater },
    { "Props/buildings",  "props",   kSceneProps },
    { "Trees/foliage",    "trees",   kSceneTrees },
    { "Mechs/vehicles",   "mechs",   kSceneMechs },
    { "Sky",              "sky",     kSceneSky },
    { "Fog/post",         "fog",     kSceneFogPost },
};
inline constexpr int kSceneDebugCategoryCount = static_cast<int>(sizeof(kSceneDebugCategories) / sizeof(kSceneDebugCategories[0]));

// Wireframe draws through VK_POLYGON_MODE_LINE pipelines, which need the device's fillModeNonSolid.
// The Vulkan context sets this once at device creation; the option stays hidden elsewhere.
inline bool& sceneWireframeSupported() { static bool s = false; return s; }
inline bool& sceneWireframeSupportKnown() { static bool s = false; return s; }
// Modes on offer: every one, or all but the last (Wireframe) where the device cannot draw it.
inline int sceneDebugModeCount() { return kSceneDebugModeCount - (!sceneWireframeSupportKnown() || sceneWireframeSupported() ? 0 : 1); }
inline bool sceneDebugModeSupported(int index) { return index >= 0 && index < sceneDebugModeCount(); }
inline int sceneDebugModeIndex(ViewMode mode) {
    for (int i = 0; i < kSceneDebugModeCount; ++i) if (kSceneDebugModes[i].mode == mode) return i;
    return 0;
}
// Case-insensitive key comparison (the keys are ASCII); `a` may carry a trailing separator (command line, fixture line).
inline bool sceneDebugKeyEq(std::string_view a, std::string_view b) {
    while (!a.empty() && !b.empty()) {
        if (tolower(static_cast<unsigned char>(a.front())) != tolower(static_cast<unsigned char>(b.front()))) return false;
        a.remove_prefix(1); b.remove_prefix(1);
    }
    while (!a.empty() && (a.front() == ' ' || a.front() == '\t' || a.front() == '\r' || a.front() == '\n')) a.remove_prefix(1);
    return a.empty() && b.empty();
}
inline std::optional<int> sceneDebugModeFromKey(std::string_view key) {
    for (int i = 0; i < kSceneDebugModeCount; ++i) if (sceneDebugKeyEq(key, kSceneDebugModes[i].key)) return i;
    return std::nullopt;
}
// "<key>[,<key>...]": every other category visible, the named ones hidden (unknown keys ignored).
inline void sceneDebugHideKeys(std::string_view hide) {
    uint32_t visible = kSceneAllCategories;
    constexpr std::string_view kSeparators = " \t\r\n";
    while (!hide.empty()) {
        const std::size_t comma = hide.find(',');
        std::string_view token = hide.substr(0, comma);
        hide = comma == std::string_view::npos ? std::string_view{} : hide.substr(comma + 1);
        const std::size_t first = token.find_first_not_of(kSeparators);
        token = first == std::string_view::npos ? std::string_view{} : token.substr(first, token.find_last_not_of(kSeparators) - first + 1);
        for (const SceneDebugCategory& c : kSceneDebugCategories)
            if (sceneDebugKeyEq(token, c.key)) visible &= ~c.bit;
    }
    sceneDebugView().visible = visible;
}

// Settings file (dev only, never options.cfg): "mode=<key>" and "visible=<bits>" lines.
// `view` / `hide` (command line, fixture command) override the file for the session and are never saved.
inline void loadSceneDebugSettings(std::string_view path, std::string_view view = {}, std::string_view hide = {}) {
    SceneDebugView& dv = sceneDebugView();
    int mode = 0;
    dv.persist = true;
    if (FILE* f = fopen(std::string(path).c_str(), "r")) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            char key[64] = {};
            unsigned visible = 0;
            if (sscanf(line, "mode=%63s", key) == 1) {
                if (const int m = sceneDebugModeFromKey(key).value_or(-1); sceneDebugModeSupported(m)) mode = m;
            } else if (sscanf(line, "visible=%u", &visible) == 1) dv.visible = visible & kSceneAllCategories;
        }
        fclose(f);
    }
    if (!view.empty() || !hide.empty()) {
        dv.persist = false;
        if (!view.empty()) { if (const int m = sceneDebugModeFromKey(view).value_or(-1); sceneDebugModeSupported(m)) mode = m; }
        if (!hide.empty()) sceneDebugHideKeys(hide);
    }
    dv.mode = kSceneDebugModes[mode].mode;
}
inline void saveSceneDebugSettings(std::string_view path) {
    const SceneDebugView& dv = sceneDebugView();
    if (!dv.persist) return;
    if (std::ofstream out{std::string(path)}; out) {
        out << "mode=" << kSceneDebugModes[sceneDebugModeIndex(dv.mode)].key << "\nvisible=" << static_cast<unsigned>(dv.visible) << "\n";
    }
}

// Per-frame view descriptor. GL-free; safe to copy.
// frustumPlanes not present in F1-4A — added when first consumer needs them.
struct alignas(16) EngineView {
    ViewId       id             = kInvalidViewId;
    ViewUniforms viewUniforms   = {};
    int32_t      viewport[4]    = {};  // x, y, w, h in pixels
    uint32_t     renderMask     = 0xFFFFFFFF;
    const char*  debugName      = nullptr;  // must point to a string literal; never heap
    ViewMode     mode           = ViewMode::Visual;  // descriptive; no consumer branches yet
    ViewKind     kind           = ViewKind::MainScene;
};

} // namespace RenderCore
