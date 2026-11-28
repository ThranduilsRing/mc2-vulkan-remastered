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
layout(std430, set=MC2_SUN_TLAS_SET, binding=3) readonly buffer SunVboParams { uvec2 sunVbo; uint sunVboStride; uint sunMoversPresent; };   // sunMoversPresent: 0 when the TLAS holds no mover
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
// A ray query cannot be a function parameter: the cutout-aware proceed loop is a macro.
#define SUN_QUERY_OCCLUDED(q)     while (rayQueryProceedEXT(q))         if (sunCutoutKeeps(rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, false) + uint(rayQueryGetIntersectionGeometryIndexEXT(q, false)),                            uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, false)), rayQueryGetIntersectionBarycentricsEXT(q, false)))             rayQueryConfirmIntersectionEXT(q);
// One TLAS holds the static sun props (mask 0x04) and the live movers (mask 0x02, rebuilt per frame with the instance list), so a ray is one traversal
// whatever masks it asks for; 0x06 is the union. With no mover in the TLAS the mover bit is dropped from every mask.
bool rtSunRayBlocked(vec3 origin, vec3 dir, uint rayMask) {
    rayMask &= sunMoversPresent != 0u ? 0x06u : 0x04u;
    if (rayMask == 0u) return false;
    rayQueryEXT query;
    rayQueryInitializeEXT(query, sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, rayMask, origin, 0.5, dir, 512.0);
    SUN_QUERY_OCCLUDED(query)
    return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}
// Soft sun shadow: rays jittered over the sun disk (half-angle tan = moverFrame.sun.w, the raster mover penumbra's own
// value). The Vogel pattern is rotated per 2 world-unit cell (>= one pixel at play zoom) by interleaved-gradient noise on
// the cell coordinates: a blue-ish, world-anchored pattern, spatial only, that neither grains per pixel nor swims with the
// camera. An object-anchored receiver (a mech) takes a fixed rotation, so no world pattern slides over it as it moves.
// Four rays spread evenly in angle over the golden-angle spiral and spanning the radius set (0.25 .. 0.97 of the disk) decide fully lit or fully shadowed texels; only
// penumbra texels pay for the other four.
struct SunRing { vec3 L; vec3 T; vec3 B; vec3 origin; float rot; float tanT; };
const int kSunRayOrder[8] = int[8](3, 1, 7, 5, 0, 2, 4, 6);
float rtSunCellNoise(vec3 worldPos) {
    ivec3 c = ivec3(floor(worldPos * 0.5));
    vec2 q = vec2(float(c.x + 37 * c.z), float(c.y + 17 * c.z));
    return fract(52.9829189 * fract(dot(q, vec2(0.06711056, 0.00583715))));
}
SunRing rtSunRing(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored) {
    SunRing g;
    g.L = normalize(sun);
    g.T = normalize(cross(g.L, abs(g.L.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
    g.B = cross(g.L, g.T);
    g.rot = objectAnchored ? 0.0 : rtSunCellNoise(worldPos) * 6.2831853;
    g.origin = worldPos + N * 0.5;
    g.tanT = moverFrame.sun.w;
    return g;
}
vec3 rtSunRayDir(SunRing g, int i) {
    float a = g.rot + 2.39996323 * float(i);
    float r = sqrt((float(i) + 0.5) * 0.125);
    return normalize(g.L + g.tanT * r * (cos(a) * g.T + sin(a) * g.B));
}
float rtSunVisibilityRing(SunRing g, uint rayMask) {
    int blocked = 0;
    for (int k = 0; k < 8; ++k) {
        if (rtSunRayBlocked(g.origin, rtSunRayDir(g, kSunRayOrder[k]), rayMask)) ++blocked;
        if (k == 3 && (blocked == 0 || blocked == 4)) return blocked == 0 ? 1.0 : 0.0;
    }
    return 1.0 - float(blocked) * 0.125;
}
float rtSunVisibilityMasked(vec3 worldPos, vec3 N, vec3 sun, uint rayMask, bool objectAnchored) {
    if (dot(N, sun) <= 0.0) return 1.0;
    return rtSunVisibilityRing(rtSunRing(worldPos, N, sun, objectAnchored), rayMask);
}
// The static-prop (0x04) and mover (0x02) visibilities of one receiver, bit-identical to two rtSunVisibilityMasked calls but with one traversal per
// ray while both are live: a ray the union (0x06) does not hit is clear for both, only a hit ray is split. Each keeps its own four-ray early-out.
void rtSunVisibilityPair(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored, out float visStatic, out float visMover) {
    visStatic = 1.0; visMover = 1.0;
    if (dot(N, sun) <= 0.0) return;
    SunRing g = rtSunRing(worldPos, N, sun, objectAnchored);
    if (sunMoversPresent == 0u) { visStatic = rtSunVisibilityRing(g, 0x04u); return; }
    int bs = 0, bm = 0;
    bool sLive = true, mLive = true;
    for (int k = 0; k < 8; ++k) {
        vec3 d = rtSunRayDir(g, kSunRayOrder[k]);
        if (sLive && mLive) {
            if (rtSunRayBlocked(g.origin, d, 0x06u)) {
                bool s = rtSunRayBlocked(g.origin, d, 0x04u);
                bool m = !s || rtSunRayBlocked(g.origin, d, 0x02u);
                bs += s ? 1 : 0; bm += m ? 1 : 0;
            }
        } else if (sLive) bs += rtSunRayBlocked(g.origin, d, 0x04u) ? 1 : 0;
        else bm += rtSunRayBlocked(g.origin, d, 0x02u) ? 1 : 0;
        if (k == 3) {
            if (bs == 0 || bs == 4) { sLive = false; visStatic = bs == 0 ? 1.0 : 0.0; }
            if (bm == 0 || bm == 4) { mLive = false; visMover = bm == 0 ? 1.0 : 0.0; }
            if (!sLive && !mLive) return;
        }
    }
    if (sLive) visStatic = 1.0 - float(bs) * 0.125;
    if (mLive) visMover = 1.0 - float(bm) * 0.125;
}
// Props and movers (mask 0x06) fade with the sun at night; a mover keeps the moon like the raster mover shadow (moverShadowFloor).
float rtMoverSunVisibility(vec3 worldPos, vec3 N, vec3 sun) {   // raw visibility, applied with moverShadowFloor
    if (moverShadowFloor(0.4) >= 0.999) return 1.0;
    return rtSunVisibilityMasked(worldPos, N, sun, sunShadowFloor(0.4) >= 0.999 ? 0x02u : 0x06u, false);
}
// min(ceiling, the sun shadow factor with floors applied). `ceiling` is what the receiver's raster shadow terms already cap the result at: a term whose
// floor is at or above it cannot lower the result (a term is never below its floor), so its rays are skipped. ceiling = 1.0 is the plain factor.
float rtSunShadowFactorCeil(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored, float ceiling) {
    float sf = sunShadowFloor(0.4), mf = moverShadowFloor(0.4);
    if (abs(sf - mf) < 0.02) {
        if (sf >= ceiling) return ceiling;
        return min(ceiling, mix(sf, 1.0, sf >= 0.999 ? 1.0 : rtSunVisibilityMasked(worldPos, N, sun, 0x06u, objectAnchored)));
    }
    bool needS = sf < ceiling && sf < 0.999, needM = mf < ceiling && mf < 0.999;
    if (needS && needM) {
        float vs, vm;
        rtSunVisibilityPair(worldPos, N, sun, objectAnchored, vs, vm);
        return min(ceiling, min(mix(sf, 1.0, vs), mix(mf, 1.0, vm)));
    }
    float f = ceiling;
    if (needS) f = min(f, mix(sf, 1.0, rtSunVisibilityMasked(worldPos, N, sun, 0x04u, objectAnchored)));
    if (needM) f = min(f, mix(mf, 1.0, rtSunVisibilityMasked(worldPos, N, sun, 0x02u, objectAnchored)));
    return f;
}
float rtSunShadowFactorEx(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored) { return rtSunShadowFactorCeil(worldPos, N, sun, objectAnchored, 1.0); }
float rtSunShadowFactor(vec3 worldPos, vec3 N, vec3 sun) { return rtSunShadowFactorEx(worldPos, N, sun, false); }
