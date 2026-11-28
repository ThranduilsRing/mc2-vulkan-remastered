// Non-swaying props (scene::kMaskSunProp), alpha-cutout props included. Raster retains trees and the other casters.
// Cutout candidates run the raster's own cut (color_prop_tier1.frag; rt_scene_probe.comp.slang is the reference): fract(uv) * uvScale on the packet's
// alpha layer at mip 0, kept when alpha >= the threshold. Host bindings: vk_rt_descriptors.h kSunShadowBindings.
#ifndef MC2_SUN_TLAS_SET
#define MC2_SUN_TLAS_SET 1
#endif
layout(set=MC2_SUN_TLAS_SET, binding=0) uniform accelerationStructureEXT sunPropTlas;
struct SunMaterialRow { int albedoLayer; uint flags; float alphaCut; int materialId; float uvScaleX; float uvScaleY; uint firstIndex; uint packet; };
layout(std430, set=MC2_SUN_TLAS_SET, binding=1) readonly buffer SunMaterialRows { SunMaterialRow sunRows[]; };
layout(std430, set=MC2_SUN_TLAS_SET, binding=2) readonly buffer SunUvIndex { uint sunUvIndex[]; };
layout(std430, set=MC2_SUN_TLAS_SET, binding=3) readonly buffer SunVboParams { uvec2 sunVbo; uint sunVboStride; uint sunVboPad; };
layout(set=MC2_SUN_TLAS_SET, binding=4) uniform sampler2DArray sunAlphaOff0;
layout(set=MC2_SUN_TLAS_SET, binding=5) uniform sampler2DArray sunAlphaOff1;
layout(set=MC2_SUN_TLAS_SET, binding=6) uniform sampler2DArray sunAlphaOff2;
layout(set=MC2_SUN_TLAS_SET, binding=7) uniform sampler2DArray sunAlphaOff3;
layout(set=MC2_SUN_TLAS_SET, binding=8) uniform sampler2DArray sunAlphaOn0;
layout(set=MC2_SUN_TLAS_SET, binding=9) uniform sampler2DArray sunAlphaOn1;
layout(set=MC2_SUN_TLAS_SET, binding=10) uniform sampler2DArray sunAlphaOn2;
layout(set=MC2_SUN_TLAS_SET, binding=11) uniform sampler2DArray sunAlphaOn3;
layout(set=MC2_SUN_TLAS_SET, binding=12) uniform accelerationStructureEXT sunMoverTlas;   // movers only, rebuilt per frame
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer SunVboFloats { float f[]; };
vec2 sunVertexUv(uint v) {
    return vec2(SunVboFloats(sunVbo).f[(v * sunVboStride + 24u) / 4u], SunVboFloats(sunVbo).f[(v * sunVboStride + 24u) / 4u + 1u]);
}
float sunAlphaAt(int layer, vec2 st, bool alphaOn) {   // PROP-ARRAY-BUCKETS: a layer is (bucket << 16) | layer-in-bucket
    vec3 tc = vec3(st, float(layer & 0xFFFF));
    int b = layer >> 16;
    if (alphaOn) return b == 1 ? textureLod(sunAlphaOn1, tc, 0.0).a : b == 2 ? textureLod(sunAlphaOn2, tc, 0.0).a : b == 3 ? textureLod(sunAlphaOn3, tc, 0.0).a : textureLod(sunAlphaOn0, tc, 0.0).a;
    return b == 1 ? textureLod(sunAlphaOff1, tc, 0.0).a : b == 2 ? textureLod(sunAlphaOff2, tc, 0.0).a : b == 3 ? textureLod(sunAlphaOff3, tc, 0.0).a : textureLod(sunAlphaOff0, tc, 0.0).a;
}
bool sunCutoutKeeps(uint row, uint prim, vec2 bary) {
    if (row >= uint(sunRows.length())) return true;
    SunMaterialRow m = sunRows[row];
    if ((m.flags & 2u) == 0u || m.albedoLayer < 0) return true;   // kMatCutout
    uint i = m.firstIndex + 3u * prim;
    vec2 uv = sunVertexUv(sunUvIndex[i]) * (1.0 - bary.x - bary.y) + sunVertexUv(sunUvIndex[i + 1u]) * bary.x + sunVertexUv(sunUvIndex[i + 2u]) * bary.y;
    return sunAlphaAt(m.albedoLayer, fract(uv) * vec2(m.uvScaleX, m.uvScaleY), (m.flags & 1u) != 0u) >= m.alphaCut;   // kMatAlphaOn
}
// A ray query cannot be a function parameter: the cutout-aware proceed loop is a macro.
#define SUN_QUERY_OCCLUDED(q)     while (rayQueryProceedEXT(q))         if (sunCutoutKeeps(rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, false) + uint(rayQueryGetIntersectionGeometryIndexEXT(q, false)),                            uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, false)), rayQueryGetIntersectionBarycentricsEXT(q, false)))             rayQueryConfirmIntersectionEXT(q);
// Static props (mask 0x04, the static TLAS) then movers (mask 0x02, the small per-frame TLAS): the union of the two is the one merged-TLAS ray.
float rtPropSunVisibility(vec3 worldPos, vec3 N, vec3 sun) {
    if (sunShadowFloor(0.4) >= 0.999 || dot(N, sun) <= 0.0) return 1.0;
    const vec3 o = worldPos + N * 0.5, d = normalize(sun);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, 0x04, o, 0.5, d, 512.0);
    SUN_QUERY_OCCLUDED(query)
    if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT) return 0.0;
    rayQueryEXT movers;
    rayQueryInitializeEXT(movers, sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, 0x02, o, 0.5, d, 512.0);
    SUN_QUERY_OCCLUDED(movers)
    return rayQueryGetIntersectionTypeEXT(movers, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}
