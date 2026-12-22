// Native Slang twin of surface_material.hglsl (kept for its remaining GLSL
// consumers) -- SLANG-CONVERT batch 09. Body-for-body identical math:
// vec3 -> float3, mix -> lerp (same argument order), and the GLSL bool-vector
// mix selects become vector selects (selects, no arithmetic change).
#ifndef MC2_SURFACE_MATERIAL_SLANG
#define MC2_SURFACE_MATERIAL_SLANG
// The one runtime material schema (GLSL side of RenderCore/SurfaceMaterial.h).
// Material INPUT evaluators (prop_material_vk, mech_material_vk) fill it;
// lighting composition consumes it and never re-derives material properties.
//   baseColor  linear              normal     render space, normalized
//   roughness  0..1                metallic   0..1 (only metal classes are ever > 0)
//   ao         ambient occlusion; composition applies it to ambient/indirect light only
//   emission   linear              alphaMode  SURF_ALPHA_*
//   materialClass SURF_CLASS_* (explicit authoring metadata; never inferred from colour)
static const uint SURF_CLASS_LEGACY_PRELIT = 0u;   // stock art: keep the vertex-lit look, zero new specular
static const uint SURF_CLASS_DIELECTRIC    = 1u;
static const uint SURF_CLASS_PAINTED_METAL = 2u;
static const uint SURF_CLASS_BARE_METAL    = 3u;
static const uint SURF_CLASS_RUST          = 4u;
static const uint SURF_CLASS_CONCRETE      = 5u;
static const uint SURF_CLASS_GLASS         = 6u;
static const uint SURF_CLASS_GRATING       = 7u;
static const uint SURF_CLASS_WOOD          = 8u;
static const uint SURF_CLASS_FABRIC        = 9u;
static const uint SURF_CLASS_RUBBER        = 10u;
static const uint SURF_CLASS_EMISSIVE      = 11u;

static const uint SURF_ALPHA_STOCK  = 0u;   // stock coverage policy
static const uint SURF_ALPHA_OPAQUE = 1u;
static const uint SURF_ALPHA_MASK   = 2u;   // depth-writing cutout
static const uint SURF_ALPHA_BLEND  = 3u;   // reserved

struct SurfaceMaterial {
    float3 baseColor;
    float3 normal;
    float roughness;
    float metallic;
    float ao;
    float3 emission;
    uint alphaMode;
    uint materialClass;
};

float3 surfaceDecodeSrgb(float3 c) {
    return select(c > float3(0.04045), pow((c + 0.055) / 1.055, float3(2.4)), c / 12.92);
}
float3 surfaceEncodeSrgb(float3 c) {
    c = max(c, float3(0));
    return select(c > float3(0.0031308), 1.055 * pow(c, float3(1.0/2.4)) - 0.055, c * 12.92);
}
#endif
