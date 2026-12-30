// Non-swaying props, two instance-mask sets (scene::kMaskSunProp 0x04 = every geometry OPAQUE, scene::kMaskCutout 0x08 = has a NON-OPAQUE geometry). Raster retains trees and the other casters.
// The ray traces both sets; only the cutout set returns candidates, so the cut below runs for alpha-cutout geometry alone. Cutout candidates run the raster's own cut (color_prop_tier1.frag; rt_scene_probe.comp.slang is the reference): fract(uv) * uvScale on the packet's
// alpha layer at mip 0 for binary queries; surface sun rays filter over the receiver footprint below. Host bindings: vk_rt_descriptors.h kSunShadowBindings.
#ifndef MC2_SUN_TLAS_SET
#define MC2_SUN_TLAS_SET 1
#endif
layout(set=MC2_SUN_TLAS_SET, binding=0) uniform accelerationStructureEXT sunPropTlas;
struct SunMaterialRow { int albedoLayer; uint flags; float alphaCut; int materialId; float uvScaleX; float uvScaleY; uint firstIndex; uint packet; vec4 canopy; };
#ifdef TERRAIN_OVERLAY_RECEIVER
// The GLSL bridge folds unsized .length() to INT_MAX. Use the descriptor range.
[[vk::binding(1, 2)]] StructuredBuffer<SunMaterialRow> sunRows;
#else
layout(std430, set=MC2_SUN_TLAS_SET, binding=1) readonly buffer SunMaterialRows { SunMaterialRow sunRows[]; };
#endif
layout(std430, set=MC2_SUN_TLAS_SET, binding=2) readonly buffer SunUvIndex { uint sunUvIndex[]; };
layout(std430, set=MC2_SUN_TLAS_SET, binding=3) readonly buffer SunVboParams {
    uvec2 sunVbo;
    uint sunVboStride;
    uint sunMoversPresent;   // bits 0-1: the kinds present; bits 8-15: the mover sun-disk half-angle in 1/128 degree (MC2_SHADOW_MOVER_SOFT)
    float sunTreeSwayTime;
    uint sunTreesPresent;
    uint sunLampShadows;     // night and the player's ray-traced lamp shadow option (lpa_rtLampVisibility)
    uint sunLampMoverMask;   // movers a lamp ray traces (mechs included at night), 0 without a mover TLAS
    float sunMaxTreeTopZ;    // world z above which no tree geometry exists (static tree AABB tops incl. sway padding); 1e9 = unbounded
    uint sunEdgeFlags;       // bit 0: eight rays at a soft edge (MC2_SUN_EDGE_RAYS = 8)
    float sunMoverMaskMinZ;  // the lowest receiver z the mover mask holds for (mover_sun_mask.h); below it every mover ray traces
    uint sunMoverMaskSun[4]; // the bits of moverFrame.sun the mask was made for; any other sun traces
    uint sunMoverMask[2048]; // kMaskN x kMaskN bits across the sun, wrapped (mover_sun_mask.h); all set = trace
    uint sunWaterOcc[];      // water island only (PERF-55, vk_rt_scene.h sunCasterOccupancy); empty elsewhere
};
layout(set=MC2_SUN_TLAS_SET, binding=4) uniform sampler2DArray sunAlphaOff0;
layout(set=MC2_SUN_TLAS_SET, binding=5) uniform sampler2DArray sunAlphaOff1;
layout(set=MC2_SUN_TLAS_SET, binding=6) uniform sampler2DArray sunAlphaOff2;
layout(set=MC2_SUN_TLAS_SET, binding=7) uniform sampler2DArray sunAlphaOff3;
layout(set=MC2_SUN_TLAS_SET, binding=8) uniform sampler2DArray sunAlphaOn0;
layout(set=MC2_SUN_TLAS_SET, binding=9) uniform sampler2DArray sunAlphaOn1;
layout(set=MC2_SUN_TLAS_SET, binding=10) uniform sampler2DArray sunAlphaOn2;
layout(set=MC2_SUN_TLAS_SET, binding=11) uniform sampler2DArray sunAlphaOn3;
layout(set=MC2_SUN_TLAS_SET, binding=12) uniform accelerationStructureEXT sunMoverTlas;   // movers (mask 0x02) and live rigid props (mask 0x20)
#include "rt_terrain_sun_cache.glsl"
#include "rt_ray_census.glsl"   // PERF-52 census: compiled out unless MC2_RT_RAY_CENSUS
// The prop vertex buffer is read through its device address. GLSL uses a buffer_reference block; the Slang bridge has no such block,
// so it reads the same address through terrain_sun_vbo.slang (a pointer load).
#ifdef __SLANG__
#define SUN_VBO_F(idx) sunVboLoad(sunVbo, (idx))
#else
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer SunVboFloats { float f[]; };
#define SUN_VBO_F(idx) SunVboFloats(sunVbo).f[(idx)]
#endif
vec2 sunVertexUv(uint v) {
    return vec2(SUN_VBO_F((v * sunVboStride + 24u) / 4u), SUN_VBO_F((v * sunVboStride + 24u) / 4u + 1u));
}
float sunAlphaAt(int layer, vec2 st, bool alphaOn) {   // PROP-ARRAY-BUCKETS: a layer is (bucket << 16) | layer-in-bucket
    vec3 tc = vec3(st, float(layer & 0xFFFF));
    int b = layer >> 16;
    if (alphaOn) return b == 1 ? textureLod(sunAlphaOn1, tc, 0.0).a : b == 2 ? textureLod(sunAlphaOn2, tc, 0.0).a : b == 3 ? textureLod(sunAlphaOn3, tc, 0.0).a : textureLod(sunAlphaOn0, tc, 0.0).a;
    return b == 1 ? textureLod(sunAlphaOff1, tc, 0.0).a : b == 2 ? textureLod(sunAlphaOff2, tc, 0.0).a : b == 3 ? textureLod(sunAlphaOff3, tc, 0.0).a : textureLod(sunAlphaOff0, tc, 0.0).a;
}
vec2 sunAlphaSize(int b, bool alphaOn) {   // base mip of bucket b in texels
    if (alphaOn) return vec2(b == 1 ? textureSize(sunAlphaOn1, 0).xy : b == 2 ? textureSize(sunAlphaOn2, 0).xy : b == 3 ? textureSize(sunAlphaOn3, 0).xy : textureSize(sunAlphaOn0, 0).xy);
    return vec2(b == 1 ? textureSize(sunAlphaOff1, 0).xy : b == 2 ? textureSize(sunAlphaOff2, 0).xy : b == 3 ? textureSize(sunAlphaOff3, 0).xy : textureSize(sunAlphaOff0, 0).xy);
}
bool sunCutoutKeeps(uint row, uint prim, vec2 bary) {
#ifdef TERRAIN_OVERLAY_RECEIVER
    uint rowCount, stride;
    sunRows.GetDimensions(rowCount, stride);
    if (row >= rowCount) return true;
#else
    if (row >= uint(sunRows.length())) return true;
#endif
    SunMaterialRow m = sunRows[row];
    if ((m.flags & 2u) == 0u || m.albedoLayer < 0) return true;   // kMatCutout
    uint i = m.firstIndex + 3u * prim;
    vec2 uv = sunVertexUv(sunUvIndex[i]) * (1.0 - bary.x - bary.y) + sunVertexUv(sunUvIndex[i + 1u]) * bary.x + sunVertexUv(sunUvIndex[i + 2u]) * bary.y;
    return sunAlphaAt(m.albedoLayer, fract(uv) * vec2(m.uvScaleX, m.uvScaleY), (m.flags & 1u) != 0u) >= m.alphaCut;   // kMatAlphaOn
}
// Footprint-filtered cutout, matching rt_sun_shadow.slang. The receiver's world-space pixel size selects the mip on the hit triangle;
// partial occlusion preserves sub-pixel wires while the bake and receivers without a footprint retain the binary mip-0 test.
const float kSunCutoutGrazing = 0.125;         // a ray nearly in the hit plane stretches the pixel at most 1 / 0.125 = 8 times (the anisotropy limit)
const float kSunCutoutCoverageScale = 1.0;     // mip alpha (an average of alpha) to the share of texels that pass the cut; 1.0 until measured offline on every cutout material
float sunCutoutOcclusion(uint row, uint prim, vec2 bary, mat4x3 o2w, vec3 dir) {
#ifdef TERRAIN_OVERLAY_RECEIVER
    uint rows, stride;
    sunRows.GetDimensions(rows, stride);
    if (row >= rows) return 1.0;
#else
    if (row >= uint(sunRows.length())) return 1.0;
#endif
    SunMaterialRow m = sunRows[row];
    if ((m.flags & 2u) == 0u || m.albedoLayer < 0) return 1.0;   // kMatCutout
    uint i = m.firstIndex + 3u * prim;
    uint v0 = sunUvIndex[i], v1 = sunUvIndex[i + 1u], v2 = sunUvIndex[i + 2u];
    vec2 uv0 = sunVertexUv(v0), uv1 = sunVertexUv(v1), uv2 = sunVertexUv(v2);
    vec2 uv = uv0 * (1.0 - bary.x - bary.y) + uv1 * bary.x + uv2 * bary.y;
    vec2 st = fract(uv) * vec2(m.uvScaleX, m.uvScaleY);
    bool alphaOn = (m.flags & 1u) != 0u;   // kMatAlphaOn
#ifdef MC2_RT_SUN_BAKE
    return sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut ? 1.0 : 0.0;   // the terrain-sun cache bake keeps the binary test
#else
    float footprint = rtSunPixelWorld;
    if (footprint <= 0.0) return sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut ? 1.0 : 0.0;   // receiver gave no footprint: the old test
    uint a0 = v0 * sunVboStride / 4u, a1 = v1 * sunVboStride / 4u, a2 = v2 * sunVboStride / 4u;
    vec3 p0 = o2w * vec4(SUN_VBO_F(a0), SUN_VBO_F(a0 + 1u), SUN_VBO_F(a0 + 2u), 1.0);
    vec3 p1 = o2w * vec4(SUN_VBO_F(a1), SUN_VBO_F(a1 + 1u), SUN_VBO_F(a1 + 2u), 1.0);
    vec3 p2 = o2w * vec4(SUN_VBO_F(a2), SUN_VBO_F(a2 + 1u), SUN_VBO_F(a2 + 2u), 1.0);
    vec2 e1 = (uv1 - uv0) * vec2(m.uvScaleX, m.uvScaleY), e2 = (uv2 - uv0) * vec2(m.uvScaleX, m.uvScaleY);
    float uvArea = abs(e1.x * e2.y - e1.y * e2.x);
    vec3 n = cross(p1 - p0, p2 - p0);
    float worldArea = length(n);
    float g = footprint * sqrt(uvArea / max(worldArea, 1e-6));
    vec2 gx = vec2(g, 0.0), gy = vec2(0.0, g);
    bool ellipse = worldArea > 1e-6 && dot(rtSunPixelDx, rtSunPixelDx) + dot(rtSunPixelDy, rtSunPixelDy) > 0.0;
    if (ellipse) {
        // Both pixel vectors slide along the ray onto the hit plane, then the triangle's dual edges turn them into texture gradients.
        float dn = dot(dir, n);
        dn = (dn < 0.0 ? -1.0 : 1.0) * max(abs(dn), kSunCutoutGrazing * worldArea);
        vec3 qx = rtSunPixelDx - dir * (dot(rtSunPixelDx, n) / dn);
        vec3 qy = rtSunPixelDy - dir * (dot(rtSunPixelDy, n) / dn);
        vec3 b1 = cross(p2 - p0, n) / (worldArea * worldArea), b2 = cross(n, p1 - p0) / (worldArea * worldArea);
        gx = dot(qx, b1) * e1 + dot(qx, b2) * e2;
        gy = dot(qy, b1) * e1 + dot(qy, b2) * e2;
        // Limit each axis to half the crop (st spans uvScale, the rest of the layer is zero padding) and keep the footprint inside it;
        // a footprint that covers the crop reads the crop's centre, the mip chain there is its mean.
        vec2 lim = 0.5 * vec2(m.uvScaleX, m.uvScaleY);
        gx = clamp(gx, -lim, lim);
        gy = clamp(gy, -lim, lim);
        vec2 half_ = 0.5 * (abs(gx) + abs(gy));
        st = clamp(st, half_, 2.0 * lim - half_);
    }
    float a;
    vec3 tc = vec3(st, float(m.albedoLayer & 0xFFFF));
    int b = m.albedoLayer >> 16;
    if (alphaOn) a = b == 1 ? textureGrad(sunAlphaOn1, tc, gx, gy).a : b == 2 ? textureGrad(sunAlphaOn2, tc, gx, gy).a : b == 3 ? textureGrad(sunAlphaOn3, tc, gx, gy).a : textureGrad(sunAlphaOn0, tc, gx, gy).a;
    else a = b == 1 ? textureGrad(sunAlphaOff1, tc, gx, gy).a : b == 2 ? textureGrad(sunAlphaOff2, tc, gx, gy).a : b == 3 ? textureGrad(sunAlphaOff3, tc, gx, gy).a : textureGrad(sunAlphaOff0, tc, gx, gy).a;
    float w = mix(0.02, 0.2, clamp(g * 64.0, 0.0, 1.0));
    float crisp = smoothstep(m.alphaCut - w, m.alphaCut + w, a);
    if (!ellipse) return crisp;
    // Under one texel the crisp cut of 992; from two texels on the plain coverage (the share of texels that pass the cut), no second threshold.
    vec2 size = sunAlphaSize(b, alphaOn);
    float texels = max(length(gx * size), length(gy * size));
    float coverage = clamp(a * kSunCutoutCoverageScale, 0.0, 1.0);
    return mix(crisp, coverage, clamp(texels - 1.0, 0.0, 1.0));
#endif
}
// A ray query cannot be a function parameter: the cutout-aware proceed loop is a macro.
#define SUN_QUERY_OCCLUDED(q)     while (rayQueryProceedEXT(q))         if (sunCutoutKeeps(rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, false) + uint(rayQueryGetIntersectionGeometryIndexEXT(q, false)),                            uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, false)), rayQueryGetIntersectionBarycentricsEXT(q, false)))             rayQueryConfirmIntersectionEXT(q);
// Static props (mask 0x0C = opaque set | alpha-cut set) trace the static snapshot TLAS (built on a membership change, fast trace, never rebuilt per frame); movers (mask 0x02) a small
// movers-only TLAS rebuilt when a pose changed. Penumbra rays are static props only; a mech or live prop casts one hard ray (rtSunMoverVisibility).
// Both ray-mask bits describe props: opaque (0x04) and alpha-cut (0x08), not scene categories.
// Hiding props excludes both ray-traced material sets.
#ifdef DEBUG_VIEW_VK_GLSL
#define RT_SUN_PROP_MASK (dvHidden(DV_PROPS) ? 0 : 0x0C)
#else
#define RT_SUN_PROP_MASK 0x0C
#endif
// Static props accumulate the light transmitted through successive cutouts, as in the Slang copy. The binary prop ray
// (rtSunRayBlocked) lives in the Slang copy alone: its one user, the terrain-sun cache bake, includes rt_sun_shadow.slang.
float rtSunRayOcclusion(vec3 origin, vec3 dir) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, RT_SUN_PROP_MASK, origin, 0.5, dir, 512.0);
    float transmittance = 1.0;
    while (rayQueryProceedEXT(query)) {
        uint row = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, false) + uint(rayQueryGetIntersectionGeometryIndexEXT(query, false));
        transmittance *= 1.0 - sunCutoutOcclusion(row, uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, false)),
            rayQueryGetIntersectionBarycentricsEXT(query, false), rayQueryGetIntersectionObjectToWorldEXT(query, false), dir);
        if (transmittance < 0.02) rayQueryConfirmIntersectionEXT(query);
    }
    return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 1.0 - transmittance;
}
#ifdef MC2_RT_POINT_SHADOWS
// LOCAL-LIGHTS-RT: hard shadow of a lamp without a shadow-atlas tile: one ray from the receiver to the lamp through the
// static props and the movers. The last 30 wu before the lamp are skipped (its own pole, wall or mech hull), and the ray starts at the atlas'
// receiver bias. lpa_evaluate fades the occlusion out with the lamp's own falloff.
float lpa_rtLampVisibility(vec3 wp, vec3 lightPos, float len, uint packed) {
    if (sunLampShadows == 0u) return 1.0;
    // Own-structure skip: a pole, wall or hull around the lamp never shadows it (30 wu: a wall-top lamp sits inside its wall).
    float tMax = len - 30.0;
    const float tMin = 3.0 + 0.06 * len;   // the atlas path's receiver bias (lpa_localShadow): ground-hugging kerbs and pads never shadow the ground under them
    RT_CENSUS_IF(tMax <= tMin + 1.0, RT_CENSUS_LAMP_SHORT_SKIP);
    if (tMax <= tMin + 1.0) return 1.0;
    RT_CENSUS(RT_CENSUS_LAMP_CALL);
    vec3 dir = (lightPos - wp) / max(len, 1e-3);
    // The lamp is a lit housing, not a point: four rays to its rim give a soft penumbra on a fixed world-stable pattern (no noise, no history).
    const float kLampRadius = 8.0;
    vec3 t1 = normalize(cross(dir, abs(dir.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
    vec3 t2 = cross(dir, t1);
    float blocked = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec3 rim = ((i < 2) ? t1 : t2) * ((i & 1) == 0 ? kLampRadius : -kLampRadius);
        vec3 d = normalize(lightPos + rim - wp);
        rayQueryEXT props;
        RT_CENSUS(RT_CENSUS_LAMP_PROP_RAYS);
        rayQueryInitializeEXT(props, sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, RT_SUN_PROP_MASK, wp, tMin, d, tMax);
        SUN_QUERY_OCCLUDED(props)
        if (rayQueryGetIntersectionTypeEXT(props, true) != gl_RayQueryCommittedIntersectionNoneEXT) { blocked += 1.0; continue; }
        if (sunLampMoverMask == 0u) continue;
        rayQueryEXT movers;
        RT_CENSUS(RT_CENSUS_LAMP_MOVER_RAYS);
        rayQueryInitializeEXT(movers, sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, sunLampMoverMask, wp, tMin, d, tMax);
        SUN_QUERY_OCCLUDED(movers)
        if (rayQueryGetIntersectionTypeEXT(movers, true) != gl_RayQueryCommittedIntersectionNoneEXT) blocked += 1.0;
    }
    RT_CENSUS_IF(blocked == 0.0, RT_CENSUS_LAMP_UNBLOCKED);
    return 1.0 - 0.25 * blocked;
}
#endif
// sunMoversPresent bits (vk_rt_scene.h sunMoversPresentBits): 1 = a mech / vehicle (mask 0x02), 2 = a live rigid prop (mask 0x20, kMaskLiveProp),
// Night traces the same casters as day: the moon shadow is the sun shadow with the night fade on its floor (owner 12-08).
// The movers TLAS holds a few dozen instances, so its rays reach 2048 wu (a 60 wu caster down to a 1.7 degree sun) for the cost of a 512 wu
// one: a long low-sun shadow of a mech or turret never ends at the ray's reach, and no raster fallback is needed for far receivers.
const float kSunMoverRayReach = 2048.0;
bool rtSunMoverRayBlockedMask(vec3 origin, vec3 dir, uint mask) {
    rayQueryEXT movers;
    rayQueryInitializeEXT(movers, sunMoverTlas, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin, 0.5, dir, kSunMoverRayReach);
    SUN_QUERY_OCCLUDED(movers)
    return rayQueryGetIntersectionTypeEXT(movers, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}
// One hard ray against everything in the movers TLAS (mechs and live props): the valley fog's beam samples.
bool rtSunMoverRayBlocked(vec3 origin, vec3 dir) {
    if ((sunMoversPresent & 3u) == 0u) return false;   // no mover in the movers TLAS: no traversal
    return rtSunMoverRayBlockedMask(origin, dir, 0x22u);
}
// Soft sun shadow: rays spread over the sun disk (half-angle tan = moverFrame.sun.w, the raster mover penumbra's own value) on one
// fixed 16-ray Vogel spiral. A surface receiver takes no rotation: a rotation that changed per 2 world-unit cell drew the penumbra as
// 2 wu blocks (fog-shadow-fix-3, owner: blotchy stair-stepped shadow edges), and a per-pixel one would grain. With a fixed pattern a
// penumbra is a smooth 16-level ramp, exact per pixel and world-stable. The valley fog marches far-apart samples through the beam and
// keeps a per-cell rotation (rtSunCellRotation) so its samples decorrelate.
// Four rays decide fully lit or fully shadowed pixels; only penumbra pixels pay for the other twelve. They span the disk in angle (no gap
// over 105 degrees) and in radius: one near the centre (a thin caster's sliver of umbra crosses the middle of the disk) and three toward the rim.
struct SunRing { vec3 L; vec3 T; vec3 B; vec3 origin; float rot; float tanT; };
const int kSunRays = 16;
const int kSunRayOrder[16] = int[16](0, 6, 9, 15, 1, 2, 3, 4, 5, 7, 8, 10, 11, 12, 13, 14);
// The four rays that decide a mover's edge: outer rays of the disk about 90 degrees apart (angles 158, 263, 348, 73), then the rest.
const int kMoverRayOrder[16] = int[16](9, 15, 13, 11, 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14);
float rtSunCellRotation(vec3 worldPos) {
    ivec3 c = ivec3(floor(worldPos * 0.5));
    vec2 q = vec2(float(c.x + 37 * c.z), float(c.y + 17 * c.z));
    return fract(52.9829189 * fract(dot(q, vec2(0.06711056, 0.00583715)))) * 6.2831853;
}
SunRing rtSunRing(vec3 worldPos, vec3 N, vec3 sun, float rot, float tanT) {
    SunRing g;
    g.L = normalize(sun);
    g.T = normalize(cross(g.L, abs(g.L.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
    g.B = cross(g.L, g.T);
    g.rot = rot;
    g.origin = worldPos + N * 0.5;
    g.tanT = tanT;
    return g;
}
vec3 rtSunRayDir(SunRing g, int i) {
    float a = g.rot + 2.39996323 * float(i);
    float r = sqrt((float(i) + 0.5) / float(kSunRays));
    return normalize(g.L + g.tanT * r * (cos(a) * g.T + sin(a) * g.B));
}
// After the first four rays gave a mixed answer, four more chosen from that answer and the covered share per outcome (rt_sun_edge_tables.glsl).
#include "rt_sun_edge_tables.glsl"
const float kMoverEdgeDir[128] = float[128](MC2_MOVER_EDGE_DIR);
const uint kMoverEdgeShare[64] = uint[64](MC2_MOVER_EDGE_SHARE);
const float kPropEdgeDir[128] = float[128](MC2_PROP_EDGE_DIR);
const uint kPropEdgeShare[64] = uint[64](MC2_PROP_EDGE_SHARE);
vec2 rtSunMoverEdgeDir(uint i) { return vec2(kMoverEdgeDir[2u * i], kMoverEdgeDir[2u * i + 1u]); }
vec2 rtSunPropEdgeDir(uint i) { return vec2(kPropEdgeDir[2u * i], kPropEdgeDir[2u * i + 1u]); }
vec3 rtSunDiskDir(SunRing g, vec2 d) {
    float c = cos(g.rot), n = sin(g.rot);
    return normalize(g.L + g.tanT * ((c * d.x - n * d.y) * g.T + (n * d.x + c * d.y) * g.B));
}
float rtSunVisibilityRing(SunRing g, float floorFactor, float ceiling) {
#ifndef MC2_RT_SUN_BAKE   // a sun disk under .057 degrees half-angle (moverShadowSharpness 3, the default, has .05): its penumbra is under one
    // world unit wide at 512, so one ray along the sun answers for the whole ring. The baked sun map keeps all sixteen.
    if (g.tanT < 0.001) {
        RT_CENSUS(RT_CENSUS_SUN_SINGLE_RAY);
        return 1.0 - rtSunRayOcclusion(g.origin, g.L);
    }
#endif
    float blocked = 0.0;
    uint pattern = 0u;
    bool whole = true;   // no see-through (fence) ray so far
    RT_CENSUS(RT_CENSUS_SUN_RING);
    for (int k = 0; k < kSunRays; ++k) {
        RT_CENSUS(RT_CENSUS_SUN_RING_RAYS);
        float hit = rtSunRayOcclusion(g.origin, rtSunRayDir(g, kSunRayOrder[k]));
        blocked += hit;
        whole = whole && (hit == 0.0 || hit == 1.0);
        if (k < 4 && hit > 0.5) pattern |= 1u << k;
        if (k == 3 && (blocked == 0.0 || blocked == 4.0)) return blocked == 0.0 ? 1.0 : 0.0;
#ifndef MC2_RT_SUN_BAKE   // the baked sun map keeps all sixteen
        if (k == 3 && whole && (sunEdgeFlags & 1u) != 0u) {
            uint o = 0u;
            for (int y = 0; y < 4 && whole; ++y) {
                hit = rtSunRayOcclusion(g.origin, rtSunDiskDir(g, rtSunPropEdgeDir(pattern * 4u + uint(y))));
                whole = hit == 0.0 || hit == 1.0;
                if (hit > 0.5) o |= 1u << y;
            }
            if (whole) return 1.0 - float((kPropEdgeShare[pattern * 4u + (o >> 2)] >> (8u * (o & 3u))) & 255u) / 255.0;
        }
#endif
        // From the fourth ray on, after every ray: even if every remaining ray hits, the result cannot beat the ceiling.
        // k + 1 - blocked rays are unblocked so far and stay so; at k == 3 this is the old (4 - blocked) test.
        RT_CENSUS_IF(k >= 3 && mix(floorFactor, 1.0, (float(k + 1) - blocked) / float(kSunRays)) >= ceiling, RT_CENSUS_SUN_RING_CEIL_OUT);
        if (k >= 3 && mix(floorFactor, 1.0, (float(k + 1) - blocked) / float(kSunRays)) >= ceiling) return 1.0;
    }
    return 1.0 - blocked / float(kSunRays);
}
// Movers (mechs, vehicles) cast a SHARP shadow: one hard ray along the true sun direction, no jitter, no penumbra (owner 11-28). Static props keep the
// soft penumbra above. Visibility of the receiver for the masks asked: the penumbra rays of the static props, the single ray of the movers.
#ifndef MC2_RT_SUN_BAKE
#include "tree_sway.glsl"

vec3 sunTreeVertex(uint i, mat4x3 objectToWorld, vec3 canopy) {
    uint at = sunUvIndex[i] * sunVboStride / 4u;
    vec3 p = vec3(SUN_VBO_F(at), SUN_VBO_F(at + 1u), SUN_VBO_F(at + 2u));
    return swayTreeVertex(objectToWorld * vec4(p, 1.0), p.y, canopy, sunTreeSwayTime);
}

// A procedural leaf candidate has a conservative rest-pose bound. Intersect the exact displaced triangle.
bool sunTreeIntersection(uint row, uint prim, mat4x3 objectToWorld, vec3 origin, vec3 dir, float rayEnd, out float t) {
    uint i = sunRows[row].firstIndex + prim * 3u;
    vec3 canopy = sunRows[row].canopy.xyz;
    vec3 a = sunTreeVertex(i, objectToWorld, canopy);
    vec3 ab = sunTreeVertex(i + 1u, objectToWorld, canopy) - a;
    vec3 ac = sunTreeVertex(i + 2u, objectToWorld, canopy) - a;
    vec3 p = cross(dir, ac);
    float det = dot(ab, p);
    if (abs(det) < 1e-8) return false;
    vec3 oa = origin - a;
    vec3 q = cross(oa, ab);
    vec2 bary = vec2(dot(oa, p), dot(dir, q)) / det;
    t = dot(ac, q) / det;
    return all(greaterThanEqual(bary, vec2(0.0))) && bary.x + bary.y <= 1.0 &&
        t >= 0.5 && t <= rayEnd && sunCutoutKeeps(row, prim, bary);
}

float rtSunTreeVisibility(vec3 origin, vec3 dir, float rayEnd) {
    if (sunTreesPresent == 0u) return 1.0;
#ifdef DEBUG_VIEW_VK_GLSL
    if (dvHidden(DV_TREES)) return 1.0;
#endif
    rayQueryEXT query;
    RT_CENSUS(RT_CENSUS_TREE_RAY);
    rayQueryInitializeEXT(query, sunPropTlas, gl_RayFlagsTerminateOnFirstHitEXT, 0x10, origin, 0.5, dir, rayEnd);
    while (rayQueryProceedEXT(query)) {
        uint row = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, false) +
                   rayQueryGetIntersectionGeometryIndexEXT(query, false);
        uint prim = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionAABBEXT) {
            float t;
            if (sunTreeIntersection(row, prim, rayQueryGetIntersectionObjectToWorldEXT(query, false), origin, dir, rayEnd, t))
                rayQueryGenerateIntersectionEXT(query, t);
        } else if (sunCutoutKeeps(row, prim, rayQueryGetIntersectionBarycentricsEXT(query, false))) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    return rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

float rtSunTreeWeight(vec2 xy, float maskTexel) {
    float footprint = max(length(dFdx(xy)), length(dFdy(xy)));
    return 1.0 - smoothstep(maskTexel, 2.0 * maskTexel, footprint);
}

float rtSunTreeShadow(vec3 worldPos, vec3 N, float rayEnd) {
    return mix(sunShadowFloor(0.4), 1.0, rtSunTreeVisibility(worldPos + N * 0.5, normalize(moverFrame.sun.xyz), rayEnd));
}

#ifdef MC2_TERRAIN_RT_TREE_RECEIVER
layout(set=0, binding=22) uniform sampler2D treeFreeGroundMask;
float rtSunTerrainTreeShadow(vec3 worldPos, vec3 N, float baked, float weight) {
    float span = 128.0 * float(max(uT.mapSide - 1, 1));
    vec2 uv = vec2(worldPos.x + uT.halfMap, uT.halfMap - worldPos.y) / span;
    vec2 uvDx = dFdx(uv), uvDy = dFdy(uv);
    if (sunTreesPresent == 0u || weight <= 0.0 || textureSize(treeFreeGroundMask, 0).x <= 1 || sunShadowFloor(0.4) >= 0.999)
        return baked;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return baked;
    float terrainAndProps = mix(sunShadowFloor(0.4), 1.0, textureGrad(treeFreeGroundMask, uv, uvDx, uvDy).r);
    // Exact floor skip: min(floor, ray) is floor for any ray result >= floor, so a texel already at the floor needs no ray.
    float nearShadow = terrainAndProps;
    RT_CENSUS_IF(!(terrainAndProps > sunShadowFloor(0.4)), RT_CENSUS_TREE_FLOOR_SKIP);
    if (terrainAndProps > sunShadowFloor(0.4)) {
        // Replacing the baked tree mask needs a ray that reaches past the far edge of the map.
        vec3 sun = normalize(moverFrame.sun.xyz);
        float rayEnd = max(512.0, 2.0 * span / max(length(sun.xy), 0.01));
        // Exact: a ray above the tallest tree top (sway included) cannot hit a tree.
        if (sun.z > 0.01) rayEnd = min(rayEnd, max(0.5, (sunMaxTreeTopZ + 1.0 - (worldPos.z + N.z * 0.5)) / sun.z));
        nearShadow = min(terrainAndProps, rtSunTreeShadow(worldPos, N, rayEnd));
    }
    float under = smoothstep(0.0, TERRAIN_WATER_SHADOW_DEPTH, uT.shorelineWaterElev - worldPos.z);
    return mix(baked, mix(nearShadow, 1.0, under), weight);
}
#endif

// Valley fog beam samples: one hard ray against mechs and live props alike.
float rtSunMoverHardVisibility(SunRing g) { return rtSunMoverRayBlocked(g.origin, g.L) ? 0.0 : 1.0; }
// The surface mover term against whatever the movers TLAS holds, mechs (0x02) and live rigid props (turrets, 0x20) alike; only the kinds present
// are asked, so an absent set costs no traversal. Keeps the mover floor (a moon shadow at night). A mover's shadow blurs with the distance from the
// caster (owner 12-23, superseding the 11-28 one-hard-ray rule): rays on the fixed 16-ray sun disk, of MC2_SHADOW_MOVER_SOFT degrees half-angle (not a factor on the
// sun cone), so the edge is as wide as caster-distance * disk and sharp at the feet. Four rays decide fully lit or fully dark; only an edge pixel pays for
// the other twelve. selfHard (a mech receiving its own shadow, owner 12-08) and a gate of 0 keep the one hard ray along the true sun direction.
// False only where no ray of the mover disk from g.origin can meet anything in the movers TLAS (mover_sun_mask.h; its cell is 16, n is 256).
// A receiver below the lowest ground, or a sun the mask is not of, traces.
bool rtSunMoverMayHit(SunRing g) {
    if (any(floatBitsToUint(moverFrame.sun) != uvec4(sunMoverMaskSun[0], sunMoverMaskSun[1], sunMoverMaskSun[2], sunMoverMaskSun[3])) || g.origin.z < sunMoverMaskMinZ) return true;
    ivec2 c = ivec2(floor(vec2(dot(g.origin, g.T), dot(g.origin, g.B)) * (1.0 / 16.0))) & 255;
    uint bit = uint(c.x) + uint(c.y) * 256u;
    return ((sunMoverMask[bit >> 5] >> (bit & 31u)) & 1u) != 0u;
}
float rtSunMoverVisibilityEx(SunRing g, bool selfHard) {
    uint mask = ((sunMoversPresent & 1u) != 0u ? 0x02u : 0u) | ((sunMoversPresent & 2u) != 0u ? 0x20u : 0u);
    RT_CENSUS_IF(mask != 0u, RT_CENSUS_MOVER_RAY);
    if (mask == 0u || !rtSunMoverMayHit(g)) return 1.0;
    if (selfHard || (sunMoversPresent >> 8) == 0u) return rtSunMoverRayBlockedMask(g.origin, g.L, mask) ? 0.0 : 1.0;
    g.tanT = tan(float(sunMoversPresent >> 8) * (0.017453293 / 128.0));   // the half-angle of the mover sun disk, 1/128 degree
    float blocked = 0.0;
    uint pattern = 0u;
    for (int k = 0; k < kSunRays; ++k) {
        bool hit = rtSunMoverRayBlockedMask(g.origin, rtSunRayDir(g, kMoverRayOrder[k]), mask);
        blocked += hit ? 1.0 : 0.0;
        if (hit && k < 4) pattern |= 1u << k;
        if (k == 3 && (blocked == 0.0 || blocked == 4.0)) return blocked == 0.0 ? 1.0 : 0.0;
        if (k == 3 && (sunEdgeFlags & 1u) != 0u) {
            uint o = 0u;
            for (int y = 0; y < 4; ++y)
                if (rtSunMoverRayBlockedMask(g.origin, rtSunDiskDir(g, rtSunMoverEdgeDir(pattern * 4u + uint(y))), mask)) o |= 1u << y;
            return 1.0 - float((kMoverEdgeShare[pattern * 4u + (o >> 2)] >> (8u * (o & 3u))) & 255u) / 255.0;
        }
    }
    return 1.0 - blocked / float(kSunRays);
}
float rtSunMoverVisibility(SunRing g) { return rtSunMoverVisibilityEx(g, false); }
float rtSunVisibilityMasked(vec3 worldPos, vec3 N, vec3 sun, uint rayMask, bool objectAnchored) {
    if (dot(N, sun) <= 0.0) return 1.0;
    SunRing g = rtSunRing(worldPos, N, sun, 0.0, moverFrame.sun.w);
    float v = 1.0;
    if ((rayMask & 0x04u) != 0u && RT_SUN_PROP_MASK != 0) {
        v = terrainSunVisibility(worldPos, moverFrame.sun);
        if (v < 0.0) v = rtSunVisibilityRing(g, 0.0, 1.0);
    }
    if ((rayMask & 0x02u) != 0u && v > 0.0) v = min(v, rtSunMoverVisibility(g));
    return v;
}
// Props and movers fade with the sun at night through their floors (sunShadowFloor, moverShadowFloor); mechs cast like by day (owner 12-08).
float rtMoverSunVisibility(vec3 worldPos, vec3 N, vec3 sun) {   // raw visibility, applied with moverShadowFloor
    if (moverShadowFloor(0.4) >= 0.999) return 1.0;
    return rtSunVisibilityMasked(worldPos, N, sun, sunShadowFloor(0.4) >= 0.999 ? 0x02u : 0x06u, false);
}
// min(ceiling, the sun shadow factor with floors applied). `ceiling` is what the receiver's raster shadow terms already cap the result at: a term whose
// floor is at or above it cannot lower the result (a term is never below its floor), so its rays are skipped. ceiling = 1.0 is the plain factor.
// A receiver whose own body is in the movers TLAS (a mech) passes Nf, its facet normal, and moverWeight, a fade over that facet's own terminator:
// the mover ray leaves along Nf and its shadow fades in with the facet. A hard ray from the smooth shading normal hit the body's own neighbouring
// facets, so low-poly facets near the terminator flipped dark/lit whole as the mech turned (self-shadow pop, owner 12-08). Nf = N, moverWeight = 1
// is the plain factor.
// selfHard: the receiver is a mech, whose own shadow on itself stays one hard ray.
// singleRay: the static-prop term is one hard ray along the sun (screen_soften's penumbra replaces the 16-ray ring; sun and moon alike).
float rtSunShadowFactorCeilMover(vec3 worldPos, vec3 N, vec3 Nf, float moverWeight, vec3 sun, bool objectAnchored, float ceiling, bool singleRay, bool selfHard) {
    float sf = sunShadowFloor(0.4), mf = moverShadowFloor(0.4);
    bool needS = sf < ceiling && sf < 0.999 && RT_SUN_PROP_MASK != 0 && dot(N, sun) > 0.0;
    bool needM = mf < ceiling && mf < 0.999 && moverWeight > 0.0 && dot(Nf, sun) > 0.0;
    RT_CENSUS_IF(sf < ceiling && sf < 0.999 && RT_SUN_PROP_MASK != 0 && !(dot(N, sun) > 0.0), RT_CENSUS_NDOTL_SKIP);
    RT_CENSUS_IF(!(sf < ceiling) && sf < 0.999 && RT_SUN_PROP_MASK != 0, RT_CENSUS_CEIL_SKIP);
    float f = ceiling;
    if (needM) f = min(f, mix(mf, 1.0, mix(1.0, rtSunMoverVisibilityEx(rtSunRing(worldPos, Nf, sun, 0.0, moverFrame.sun.w), selfHard), moverWeight)));
    RT_CENSUS_IF(needS && !(sf < f), RT_CENSUS_CEIL_SKIP);   // the mover term already pulled f down to the static floor
    if (needS && sf < f) {
        SunRing g = rtSunRing(worldPos, N, sun, 0.0, moverFrame.sun.w);
        float visibility = objectAnchored ? -1.0 : terrainSunVisibility(worldPos, moverFrame.sun);
        RT_CENSUS_IF(visibility >= 0.0, RT_CENSUS_SUN_CACHE_HIT);
        RT_CENSUS_IF(visibility < 0.0 && singleRay, RT_CENSUS_SUN_SINGLE_RAY);
        if (visibility < 0.0) visibility = singleRay ? 1.0 - rtSunRayOcclusion(g.origin, g.L) : rtSunVisibilityRing(g, sf, f);
        f = min(f, mix(sf, 1.0, visibility));
    }
    return f;
}
float rtSunShadowFactorCeilEx(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored, float ceiling, bool singleRay) { return rtSunShadowFactorCeilMover(worldPos, N, N, 1.0, sun, objectAnchored, ceiling, singleRay, false); }
float rtSunShadowFactorCeil(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored, float ceiling) { return rtSunShadowFactorCeilEx(worldPos, N, sun, objectAnchored, ceiling, false); }
float rtSunShadowFactorEx(vec3 worldPos, vec3 N, vec3 sun, bool objectAnchored) { return rtSunShadowFactorCeil(worldPos, N, sun, objectAnchored, 1.0); }
float rtSunShadowFactor(vec3 worldPos, vec3 N, vec3 sun) { return rtSunShadowFactorEx(worldPos, N, sun, false); }
#endif
