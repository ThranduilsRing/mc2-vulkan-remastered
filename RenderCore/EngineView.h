#pragma once
#include "ViewUniforms.h"
#include <cstdint>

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
    LightingOnly    = 9,  // lit with a white albedo: the light alone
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
    }
    return "unknown";
}

// Shader code of a scene debug view (EnvironmentUBO.debugView.x, debug_view_vk.glsl):
// 0 lit, 1 clay, 2 albedo, 3 normals, 4 lighting only. Non-scene modes render lit.
inline int sceneDebugShaderCode(ViewMode m) {
    switch (m) {
        case ViewMode::Clay:         return 1;
        case ViewMode::AlbedoOnly:   return 2;
        case ViewMode::Normals:      return 3;
        case ViewMode::LightingOnly: return 4;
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
// which renders exactly as without a debug view.
struct SceneDebugView {
    ViewMode mode    = ViewMode::Visual;
    uint32_t visible = kSceneAllCategories;
};
inline SceneDebugView& sceneDebugView() { static SceneDebugView s; return s; }
inline bool sceneCategoryVisible(uint32_t category) { return (sceneDebugView().visible & category) != 0; }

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
