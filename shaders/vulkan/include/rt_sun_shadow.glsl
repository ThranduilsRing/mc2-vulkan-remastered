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
bool rtSunRayBlocked(vec3 origin, vec3 dir, uint rayMask) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, rayMask, origin, 0.5, dir, 512.0);
    while (rayQueryProceedEXT(query))
        if (sunCutoutKeeps(rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, false) + uint(rayQueryGetIntersectionGeometryIndexEXT(query, false)),
                           uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, false)), rayQueryGetIntersectionBarycentricsEXT(query, false)))
            rayQueryConfirmIntersectionEXT(query);
    return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}
// Soft sun shadow: rays jittered over the sun disk (half-angle tan = moverFrame.sun.w, the raster mover penumbra's own
// value). The Vogel pattern is rotated by a hash of the world position (quantised to half a world unit), so the noise
// is anchored to the world: spatial only, nothing accumulates or swims with the camera. Four rays decide fully lit or
// fully shadowed texels; only penumbra texels pay for the other four.
float rtSunVisibilityMasked(vec3 worldPos, vec3 N, vec3 sun, uint rayMask) {
    if (dot(N, sun) <= 0.0) return 1.0;
    vec3 L = normalize(sun);
    vec3 T = normalize(cross(L, abs(L.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(L, T);
    uvec3 c = uvec3(ivec3(floor(worldPos * 2.0)));
    uint h = (c.x * 0x8da6b343u) ^ (c.y * 0xd8163841u) ^ (c.z * 0xcb1ab31fu);
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
    float rot = float(h & 0xffffu) * (6.2831853 / 65536.0);
    vec3 origin = worldPos + N * 0.5;
    float tanT = moverFrame.sun.w;
    int blocked = 0;
    for (int i = 0; i < 8; ++i) {
        float a = rot + 2.39996323 * float(i);
        float r = sqrt((float(i) + 0.5) * 0.125);
        vec3 d = normalize(L + tanT * r * (cos(a) * T + sin(a) * B));
        if (rtSunRayBlocked(origin, d, rayMask)) ++blocked;
        if (i == 3 && (blocked == 0 || blocked == 4)) return blocked == 0 ? 1.0 : 0.0;
    }
    return 1.0 - float(blocked) * 0.125;
}
// Props and movers (mask 0x06) fade with the sun at night; a mover keeps the moon like the raster mover shadow (moverShadowFloor).
// The two floors agree by day (one trace); at night only movers are traced, so props gain no moon shadow.
float rtPropSunVisibility(vec3 worldPos, vec3 N, vec3 sun) {
    return sunShadowFloor(0.4) >= 0.999 ? 1.0 : rtSunVisibilityMasked(worldPos, N, sun, 0x06u);
}
float rtMoverSunVisibility(vec3 worldPos, vec3 N, vec3 sun) {   // raw visibility, applied with moverShadowFloor
    if (moverShadowFloor(0.4) >= 0.999) return 1.0;
    return rtSunVisibilityMasked(worldPos, N, sun, sunShadowFloor(0.4) >= 0.999 ? 0x02u : 0x06u);
}
float rtSunShadowFactor(vec3 worldPos, vec3 N, vec3 sun) {      // floors applied
    float sf = sunShadowFloor(0.4), mf = moverShadowFloor(0.4);
    if (abs(sf - mf) < 0.02) return mix(sf, 1.0, rtPropSunVisibility(worldPos, N, sun));
    return min(sf >= 0.999 ? 1.0 : mix(sf, 1.0, rtSunVisibilityMasked(worldPos, N, sun, 0x04u)),
               mf >= 0.999 ? 1.0 : mix(mf, 1.0, rtSunVisibilityMasked(worldPos, N, sun, 0x02u)));
}
