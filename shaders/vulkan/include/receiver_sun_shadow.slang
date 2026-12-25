// Non-swaying props, two instance-mask sets (scene::kMaskSunProp 0x04 = every geometry OPAQUE, scene::kMaskCutout 0x08 = has a NON-OPAQUE geometry). Raster retains trees and the other casters.
// The ray traces both sets; only the cutout set returns candidates, so the cut below runs for alpha-cutout geometry alone. Cutout candidates run the raster's own cut (color_prop_tier1.frag; rt_scene_probe.comp.slang is the reference): fract(uv) * uvScale on the packet's
// alpha layer at mip 0, kept when alpha >= the threshold. Host bindings: vk_rt_descriptors.h kSunShadowBindings.
struct SunMaterialRow { int albedoLayer; uint flags; float alphaCut; int materialId; float uvScaleX; float uvScaleY; uint firstIndex; uint packet; float4 canopy; };
struct SunVboParams {
    uint2 sunVbo;
    uint sunVboStride;
    uint sunMoversPresent;   // bits 0-1: the kinds present; bits 8-15: the mover sun-disk half-angle in 1/128 degree (MC2_SHADOW_MOVER_SOFT)
    float sunTreeSwayTime;
    uint sunTreesPresent;
    uint sunLampShadows;     // night and the player's ray-traced lamp shadow option (lpa_rtLampVisibility)
    uint sunLampMoverMask;   // movers a lamp ray traces (mechs included at night), 0 without a mover TLAS
    float sunMaxTreeTopZ;    // world z above which no tree geometry exists (static tree AABB tops incl. sway padding); 1e9 = unbounded
    uint sunWaterOcc[];      // water-only runtime occupancy tail, empty for other receivers
};
#ifdef MC2_TERRAIN_RT_TREE_RECEIVER
[[vk::binding(0, 1)]] RaytracingAccelerationStructure sunPropTlas;
[[vk::binding(1, 1)]] StructuredBuffer<SunMaterialRow> sunRows;
[[vk::binding(2, 1)]] StructuredBuffer<uint> sunUvIndex;
readonly [[vk::binding(3, 1)]] GLSLShaderStorageBuffer<SunVboParams> sunParams;
[[vk::binding(4, 1)]] Sampler2DArray<float4> sunAlphaOff0;
[[vk::binding(5, 1)]] Sampler2DArray<float4> sunAlphaOff1;
[[vk::binding(6, 1)]] Sampler2DArray<float4> sunAlphaOff2;
[[vk::binding(7, 1)]] Sampler2DArray<float4> sunAlphaOff3;
[[vk::binding(8, 1)]] Sampler2DArray<float4> sunAlphaOn0;
[[vk::binding(9, 1)]] Sampler2DArray<float4> sunAlphaOn1;
[[vk::binding(10, 1)]] Sampler2DArray<float4> sunAlphaOn2;
[[vk::binding(11, 1)]] Sampler2DArray<float4> sunAlphaOn3;
[[vk::binding(12, 1)]] RaytracingAccelerationStructure sunMoverTlas;
[[vk::binding(13, 1)]] StructuredBuffer<uint> terrainSun;
[[vk::binding(17, 1)]] StructuredBuffer<uint> sunTetData;
#elif MC2_SUN_TLAS_SET == 2
[[vk::binding(0, 2)]] RaytracingAccelerationStructure sunPropTlas;
[[vk::binding(1, 2)]] StructuredBuffer<SunMaterialRow> sunRows;
[[vk::binding(2, 2)]] StructuredBuffer<uint> sunUvIndex;
readonly [[vk::binding(3, 2)]] GLSLShaderStorageBuffer<SunVboParams> sunParams;
[[vk::binding(4, 2)]] Sampler2DArray<float4> sunAlphaOff0;
[[vk::binding(5, 2)]] Sampler2DArray<float4> sunAlphaOff1;
[[vk::binding(6, 2)]] Sampler2DArray<float4> sunAlphaOff2;
[[vk::binding(7, 2)]] Sampler2DArray<float4> sunAlphaOff3;
[[vk::binding(8, 2)]] Sampler2DArray<float4> sunAlphaOn0;
[[vk::binding(9, 2)]] Sampler2DArray<float4> sunAlphaOn1;
[[vk::binding(10, 2)]] Sampler2DArray<float4> sunAlphaOn2;
[[vk::binding(11, 2)]] Sampler2DArray<float4> sunAlphaOn3;
[[vk::binding(12, 2)]] RaytracingAccelerationStructure sunMoverTlas;
[[vk::binding(13, 2)]] StructuredBuffer<uint> terrainSun;
[[vk::binding(17, 2)]] StructuredBuffer<uint> sunTetData;
#endif

// One texture grid per 20-cell terrain LOD chunk. Shared boundary samples
// let each chunk filter independently as its neighbours become available.
static const uint kTerrainSunIntervals = 1024u;
static const float kTerrainSunChunkWorld = 20.0 * 128.0;
static const float kTerrainSunTexelWorld = kTerrainSunChunkWorld / float(kTerrainSunIntervals);   // 2.5 wu
static const uint kTerrainSunHeader = 7u; // half-map, chunk side, sun.xyzw, max texel pixels (the footprint rule's tunable)

// Layout after the header: one ready flag per chunk, then one 32-bit CELL WORD per cell of every chunk, then one chunk of raw samples
// (the bake's scratch: only the chunk being baked uses it, the cell pass reduces it to words).
static const uint kTerrainSunCells = kTerrainSunIntervals * kTerrainSunIntervals;
uint terrainSunCellBase(uint chunks, uint chunk) {
    return kTerrainSunHeader + chunks + chunk * kTerrainSunCells;
}
// FOLIAGE-LAB S (stored tree shadow), same layout as rt_terrain_sun_cache.slang: flags, then packed bytes per chunk after the scratch chunk.
uint terrainSunShareFlagBase(uint chunks) {
    return terrainSunCellBase(chunks, chunks) + (kTerrainSunIntervals + 1u) * (kTerrainSunIntervals + 1u);
}
uint terrainSunShareBase(uint chunks, uint chunk) {
    return terrainSunShareFlagBase(chunks) + chunks + chunk * (kTerrainSunIntervals * kTerrainSunIntervals / 4u);
}
uint terrainSunAccBase(uint chunks) {   // FOLIAGE-LAB S: one chunk of ray sums (u32 per cell), right after the coarse share
    return terrainSunShareBase(chunks, chunks - 1u) + kTerrainSunIntervals * kTerrainSunIntervals / 4u;
}
// The sparse fine store (1.25 wu cells in the 16x16-cell blocks around partly shaded coarse cells): [counter][table: u32 per 8x8-coarse-cell block
// per chunk = slot + 1, 0 = none][pool: 64 words per slot, one byte per cell of the 16x16 block][ray sums: 256 words per slot].
static const uint kTerrainSunBlocks = 128u * 128u;
uint terrainSunSparseBase(uint chunks) { return terrainSunAccBase(chunks) + kTerrainSunIntervals * kTerrainSunIntervals; }
uint terrainSunSparseSlots(uint chunks) { return chunks * 983u; }
uint terrainSunSparseTable(uint chunks) { return terrainSunSparseBase(chunks) + 1u; }
uint terrainSunSparsePool(uint chunks) { return terrainSunSparseTable(chunks) + chunks * kTerrainSunBlocks; }
uint terrainSunSparseSums(uint chunks) { return terrainSunSparsePool(chunks) + terrainSunSparseSlots(chunks) * 64u; }
// FOLIAGE-LAB S: the bake's work lists after the sums: [0] coarse group count, [1..4096] coarse group ids (gy*32+gx), [4097] sparse block count, [4098..] sparse block ids (bx+by*128)
uint terrainSunListBase(uint chunks) { return terrainSunSparseSums(chunks) + terrainSunSparseSlots(chunks) * 256u; }
uint terrainSunFineBase(uint chunks) {   // FOLIAGE-LAB S: the dense fine share patch (lab reference): flag, origin x/y (wu), cell wu, N, then N*N/4 packed words, then N*N sums
    return terrainSunListBase(chunks) + 20482u;
}

// Cell word (one load answers the cache): bit 0 the cell may be answered from the cache (its dilated 4x4 samples all lit or all shadowed and
// its heights are representable), bit 1 lit, bits 2..16 the floor and bits 17..31 the ceiling of the cell's corner heights in 1/8 wu above
// kTerrainSunCellHeightBase. Word 0 (a chunk-border cell, a mixed 4x4, a height out of range) traces.
static const float kTerrainSunCellHeightBase = -1024.0;
static const float kTerrainSunCellHeightStep = 0.125;
// Screen footprint switch (owner spec 12-04, relaxed to a tunable 12-09): the cache is read only where one 2.5 wu texel spans at most
// terrainSun[6] screen pixels (the bake's header word, default and MC2_VK_SUN_CACHE_PX in vk_rt_scene.cpp) in the direction that magnifies
// the ground most. Nearer (zoomed in, low-angle close-ups) the receiver traces per pixel.
// World units per screen pixel in the receiver's most magnified direction (rtSunFinestPixelWorld), set by the receiver in uniform control
// flow before it asks for the sun factor. 0 (a receiver that does not set it, or a degenerate footprint) traces per pixel.
static float rtSunPixelWorld = 0.0;
// The receiver's two pixel vectors on the ground (ddx and ddy of its world position), set beside rtSunPixelWorld; the cache switch keeps the
// one number. Zero (water, a receiver that does not set them) keeps the single-size cutout filter.
static float3 rtSunPixelDx = float3(0.0);
static float3 rtSunPixelDy = float3(0.0);

// The smallest singular value of the 2x2 Jacobian [dx dy] of continuous world.xy per screen pixel: a texel spans 2.5 / sigma_min pixels
// along its most magnified screen direction. Rotation-invariant over the 360 degree azimuth; at a 10 degree elevation the per-axis
// min(|dx|, |dy|) overstates it (one axis is stretched toward the horizon, the other is not the finest direction once the view turns).
// A singular or non-finite Jacobian (edge-on ground, helper-lane garbage) returns 0: traced.
float rtSunFinestPixelWorld(float2 dx, float2 dy) {
    float t = dot(dx, dx) + dot(dy, dy);
    float d = abs(dx.x * dy.y - dx.y * dy.x);
    float sMax = sqrt(0.5 * (t + sqrt(max(t * t - 4.0 * d * d, 0.0))));
    float sMin = sMax > 0.0 ? d / sMax : 0.0;
    return (isnan(sMin) || isinf(sMin)) ? 0.0 : sMin;
}
// Which path answered the last terrainSunVisibility call (MC2_SHADOW_DEBUG_MODE 23 path view): 1 cache, 2 traced (footprint), 3 traced
// (edge test or height check), 4 traced (cache not ready).
static int rtSunPath = 0;

float terrainSunVisibility(float3 world, float4 sun) {
    rtSunPath = 4;
    if (bufLength(terrainSun) <= int(kTerrainSunHeader)) return -1.0;
    rtSunPath = 2;
    if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > asfloat(terrainSun[6]) * rtSunPixelWorld) return -1.0;
    rtSunPath = 4;
    if (any(asuint(sun) != uint4(terrainSun[2], terrainSun[3], terrainSun[4], terrainSun[5]))) return -1.0;
    uint side = terrainSun[1];
    float halfMap = asfloat(terrainSun[0]);
    float2 p = (float2(world.x, -world.y) + halfMap) / kTerrainSunChunkWorld;
    if (any(p < float2(0.0)) || any(p >= float2(float(side)))) return -1.0;
    uint2 chunkXY = uint2(p);
    uint chunk = chunkXY.x + side * chunkXY.y;
    if (terrainSun[kTerrainSunHeader + chunk] == 0u) return -1.0;
    uint2 ij = min(uint2(frac(p) * float(kTerrainSunIntervals)), uint2(kTerrainSunIntervals - 1u));
    rtSunPath = 3;
    // One load: the bake reduced the cell's dilated 4x4 samples (the corners and every sample of the eight neighbours must agree, all lit or
    // all shadowed; a thin caster whose shadow touches any of them forces the trace) and its corner heights to a cell word. Chunk-border
    // cells have no neighbours: word 0, traced.
    uint cell = terrainSun[terrainSunCellBase(side * side, chunk) + ij.x + ij.y * kTerrainSunIntervals];
    if ((cell & 1u) == 0u) return -1.0;
    // At grazing sun angles a small height error moves the shadow across many texels.
    float heightTolerance = min(4.0, 0.5 * kTerrainSunTexelWorld * sun.z / max(length(sun.xy), 0.001));
    float heightMin = float((cell >> 2) & 0x7FFFu) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;
    float heightMax = float(cell >> 17) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;
    if (world.z < heightMin - heightTolerance || world.z > heightMax + heightTolerance) return -1.0;
    rtSunPath = 1;
    return (cell & 2u) != 0u ? 1.0 : 0.0;
}
// Bitcast the two address words directly, preserving the GLSL feature floor.
float sunVboLoad(uint index) {
    uint2 address = sunParams.sunVbo;
    float* f = spirv_asm { result : $$float* = OpBitcast $address };
    return f[index];
}
RayDesc sunRay(float3 origin, float3 dir, float end, float start = 0.5) {
    RayDesc ray;
    ray.Origin = origin;
    ray.TMin = start;
    ray.Direction = dir;
    ray.TMax = end;
    return ray;
}
float2 sunVertexUv(uint v) {
    return float2(sunVboLoad((v * sunParams.sunVboStride + 24u) / 4u), sunVboLoad((v * sunParams.sunVboStride + 24u) / 4u + 1u));
}
float sunAlphaAt(int layer, float2 st, bool alphaOn) {   // PROP-ARRAY-BUCKETS: a layer is (bucket << 16) | layer-in-bucket
    float3 tc = float3(st, float(layer & 0xFFFF));
    int b = layer >> 16;
    if (alphaOn) return b == 1 ? sunAlphaOn1.SampleLevel(tc, 0.0).a : b == 2 ? sunAlphaOn2.SampleLevel(tc, 0.0).a : b == 3 ? sunAlphaOn3.SampleLevel(tc, 0.0).a : sunAlphaOn0.SampleLevel(tc, 0.0).a;
    return b == 1 ? sunAlphaOff1.SampleLevel(tc, 0.0).a : b == 2 ? sunAlphaOff2.SampleLevel(tc, 0.0).a : b == 3 ? sunAlphaOff3.SampleLevel(tc, 0.0).a : sunAlphaOff0.SampleLevel(tc, 0.0).a;
}
float2 sunAlphaSize(int b, bool alphaOn) {   // base mip of bucket b in texels
    uint w, h, n;
    if (alphaOn) { if (b == 1) sunAlphaOn1.GetDimensions(w, h, n); else if (b == 2) sunAlphaOn2.GetDimensions(w, h, n); else if (b == 3) sunAlphaOn3.GetDimensions(w, h, n); else sunAlphaOn0.GetDimensions(w, h, n); }
    else { if (b == 1) sunAlphaOff1.GetDimensions(w, h, n); else if (b == 2) sunAlphaOff2.GetDimensions(w, h, n); else if (b == 3) sunAlphaOff3.GetDimensions(w, h, n); else sunAlphaOff0.GetDimensions(w, h, n); }
    return float2(float(w), float(h));
}
bool sunCutoutKeeps(uint row, uint prim, float2 bary) {
    uint rows, stride;
    sunRows.GetDimensions(rows, stride);
    if (row >= rows) return true;
    SunMaterialRow m = sunRows[row];
    if ((m.flags & 2u) == 0u || m.albedoLayer < 0) return true;   // kMatCutout
    uint i = m.firstIndex + 3u * prim;
    float2 uv = sunVertexUv(sunUvIndex[i]) * (1.0 - bary.x - bary.y) + sunVertexUv(sunUvIndex[i + 1u]) * bary.x + sunVertexUv(sunUvIndex[i + 2u]) * bary.y;
    return sunAlphaAt(m.albedoLayer, frac(uv) * float2(m.uvScaleX, m.uvScaleY), (m.flags & 1u) != 0u) >= m.alphaCut;   // kMatAlphaOn
}
// Footprint-filtered cutout (fence shimmer on camera turn): the binary mip-0 point test above, taken once per pixel on a wire mesh far finer than
// the pixel grid, is moire that crawls as the view turns. This returns a PARTIAL occlusion: alpha is read at the mip the pixel footprint
// (rtSunPixelWorld) selects on the hit triangle (SampleGrad, gradients from the triangle's uv-per-world-unit density) and passed through a
// smoothstep around the cut whose width grows with the footprint in texels. 1.0 for anything that is not a cutout material.
// Far away at an angle (1119) the pixel is a long ellipse: with the receiver's two pixel vectors (rtSunPixelDx/Dy) both slide along the ray
// onto the hit triangle and read alpha anisotropically, and past one texel the cut gives way to plain coverage (the smoothstep turned the
// mip average back into yes or no, so the stripes came back at the size of the mip).
static const float kSunCutoutGrazing = 0.125;         // a ray nearly in the hit plane stretches the pixel at most 1 / 0.125 = 8 times (the anisotropy limit)
static const float kSunCutoutCoverageScale = 1.0;     // mip alpha (an average of alpha) to the share of texels that pass the cut; 1.0 until measured offline on every cutout material
float sunCutoutOcclusion(uint row, uint prim, float2 bary, float3x4 o2w, float3 dir) {
    uint rows, stride;
    sunRows.GetDimensions(rows, stride);
    if (row >= rows) return 1.0;
    SunMaterialRow m = sunRows[row];
    if ((m.flags & 2u) == 0u || m.albedoLayer < 0) return 1.0;   // kMatCutout
    uint i = m.firstIndex + 3u * prim;
    uint v0 = sunUvIndex[i], v1 = sunUvIndex[i + 1u], v2 = sunUvIndex[i + 2u];
    float2 uv0 = sunVertexUv(v0), uv1 = sunVertexUv(v1), uv2 = sunVertexUv(v2);
    float2 uv = uv0 * (1.0 - bary.x - bary.y) + uv1 * bary.x + uv2 * bary.y;
    float2 st = frac(uv) * float2(m.uvScaleX, m.uvScaleY);
    bool alphaOn = (m.flags & 1u) != 0u;   // kMatAlphaOn
#ifdef MC2_RT_SUN_BAKE
    return sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut ? 1.0 : 0.0;   // the terrain-sun cache bake keeps the binary test
#else
    float footprint = rtSunPixelWorld;
    if (footprint <= 0.0) return sunAlphaAt(m.albedoLayer, st, alphaOn) >= m.alphaCut ? 1.0 : 0.0;   // receiver gave no footprint: the old test
    uint a0 = v0 * sunParams.sunVboStride / 4u, a1 = v1 * sunParams.sunVboStride / 4u, a2 = v2 * sunParams.sunVboStride / 4u;
    float3 p0 = mul(o2w, float4(sunVboLoad(a0), sunVboLoad(a0 + 1u), sunVboLoad(a0 + 2u), 1.0));
    float3 p1 = mul(o2w, float4(sunVboLoad(a1), sunVboLoad(a1 + 1u), sunVboLoad(a1 + 2u), 1.0));
    float3 p2 = mul(o2w, float4(sunVboLoad(a2), sunVboLoad(a2 + 1u), sunVboLoad(a2 + 2u), 1.0));
    float2 e1 = (uv1 - uv0) * float2(m.uvScaleX, m.uvScaleY), e2 = (uv2 - uv0) * float2(m.uvScaleX, m.uvScaleY);
    float uvArea = abs(e1.x * e2.y - e1.y * e2.x);
    float3 n = cross(p1 - p0, p2 - p0);
    float worldArea = length(n);
    float g = footprint * sqrt(uvArea / max(worldArea, 1e-6));   // uv change across one pixel
    float2 gx = float2(g, 0.0), gy = float2(0.0, g);
    // Without pixel vectors (water) or on a degenerate triangle the single-size filter of 992 stays, as with the arm off.
    bool ellipse = worldArea > 1e-6 && dot(rtSunPixelDx, rtSunPixelDx) + dot(rtSunPixelDy, rtSunPixelDy) > 0.0;
    if (ellipse) {
        // Both pixel vectors slide along the ray onto the hit plane, then the triangle's dual edges turn them into texture gradients.
        float dn = dot(dir, n);
        dn = (dn < 0.0 ? -1.0 : 1.0) * max(abs(dn), kSunCutoutGrazing * worldArea);
        float3 qx = rtSunPixelDx - dir * (dot(rtSunPixelDx, n) / dn);
        float3 qy = rtSunPixelDy - dir * (dot(rtSunPixelDy, n) / dn);
        float3 b1 = cross(p2 - p0, n) / (worldArea * worldArea), b2 = cross(n, p1 - p0) / (worldArea * worldArea);
        gx = dot(qx, b1) * e1 + dot(qx, b2) * e2;
        gy = dot(qy, b1) * e1 + dot(qy, b2) * e2;
        // Limit each axis to half the crop (st spans uvScale, the rest of the layer is zero padding) and keep the footprint inside it;
        // a footprint that covers the crop reads the crop's centre, the mip chain there is its mean.
        float2 lim = 0.5 * float2(m.uvScaleX, m.uvScaleY);
        gx = clamp(gx, -lim, lim);
        gy = clamp(gy, -lim, lim);
        float2 half_ = 0.5 * (abs(gx) + abs(gy));
        st = clamp(st, half_, 2.0 * lim - half_);
    }
    float a;
    float3 tc = float3(st, float(m.albedoLayer & 0xFFFF));
    int b = m.albedoLayer >> 16;
    if (alphaOn) a = b == 1 ? sunAlphaOn1.SampleGrad(tc, gx, gy).a : b == 2 ? sunAlphaOn2.SampleGrad(tc, gx, gy).a : b == 3 ? sunAlphaOn3.SampleGrad(tc, gx, gy).a : sunAlphaOn0.SampleGrad(tc, gx, gy).a;
    else a = b == 1 ? sunAlphaOff1.SampleGrad(tc, gx, gy).a : b == 2 ? sunAlphaOff2.SampleGrad(tc, gx, gy).a : b == 3 ? sunAlphaOff3.SampleGrad(tc, gx, gy).a : sunAlphaOff0.SampleGrad(tc, gx, gy).a;
    float w = lerp(0.02, 0.2, saturate(g * 64.0));               // stock cutout textures are 64 texels: texels per pixel
    float crisp = smoothstep(m.alphaCut - w, m.alphaCut + w, a);
    if (!ellipse) return crisp;
    // Under one texel the crisp cut of 992; from two texels on the plain coverage (the share of texels that pass the cut), no second threshold.
    // Texels of the bound bucket's base mip (buckets differ in size; Potato rebases the base one mip down), along the long side of the ellipse.
    float2 size = sunAlphaSize(b, alphaOn);
    float texels = max(length(gx * size), length(gy * size));
    float coverage = clamp(a * kSunCutoutCoverageScale, 0.0, 1.0);
    return lerp(crisp, coverage, clamp(texels - 1.0, 0.0, 1.0));
#endif
}
// A ray query cannot be a function parameter: the cutout-aware proceed loop is a macro.
#define SUN_QUERY_OCCLUDED(q) \
    while (q.Proceed()) \
        if (sunCutoutKeeps(q.CandidateInstanceContributionToHitGroupIndex() + q.CandidateGeometryIndex(), \
                           q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics())) \
            q.CommitNonOpaqueTriangleHit();
// Static props (mask 0x0C = opaque set | alpha-cut set) trace the static snapshot TLAS (built on a membership change, fast trace, never rebuilt per frame); movers (mask 0x02) a small
// movers-only TLAS rebuilt when a pose changed. Penumbra rays are static props only; a mech or live prop casts one hard ray (rtSunMoverVisibility).
// Both ray-mask bits describe props: opaque (0x04) and alpha-cut (0x08), not scene categories.
// Hiding props excludes both ray-traced material sets.
#ifdef DEBUG_VIEW_VK_GLSL
#define RT_SUN_PROP_MASK (dvHidden(DV_PROPS) ? 0 : 0x0C)
#else
#define RT_SUN_PROP_MASK 0x0C
#endif
// Static props: the partial-occlusion ray. Cutout candidates multiply a transmittance and commit only once it is below 0.02; opaque geometry
// commits at once. Returns 0 (open) .. 1 (blocked).
float rtSunRayOcclusion(float3 origin, float3 dir) {
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(sunPropTlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, RT_SUN_PROP_MASK, sunRay(origin, dir, 512.0));
    float transmittance = 1.0;
    while (query.Proceed()) {
        transmittance *= 1.0 - sunCutoutOcclusion(query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex(),
                                                  query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(), query.CandidateObjectToWorld3x4(), dir);
        if (transmittance < 0.02) query.CommitNonOpaqueTriangleHit();
    }
    return query.CommittedStatus() != COMMITTED_NOTHING ? 1.0 : 1.0 - transmittance;
}
#ifdef MC2_RT_POINT_SHADOWS
// LOCAL-LIGHTS-RT: hard shadow of a lamp without a shadow-atlas tile: one ray from the receiver to the lamp through the
// static props and the movers. The last 30 wu before the lamp are skipped (its own pole, wall or mech hull), and the ray starts at the atlas'
// receiver bias. lpa_evaluate fades the occlusion out with the lamp's own falloff.
float lpa_rtLampVisibility(float3 wp, float3 lightPos, float len, uint packed) {
    if (sunParams.sunLampShadows == 0u) return 1.0;
    // Own-structure skip: a pole, wall or hull around the lamp never shadows it (30 wu: a wall-top lamp sits inside its wall).
    float tMax = len - 30.0;
    const float tMin = 3.0 + 0.06 * len;   // the atlas path's receiver bias (lpa_localShadow): ground-hugging kerbs and pads never shadow the ground under them
    if (tMax <= tMin + 1.0) return 1.0;
    float3 dir = (lightPos - wp) / max(len, 1e-3);
    // The lamp is a lit housing, not a point: four rays to its rim give a soft penumbra on a fixed world-stable pattern (no noise, no history).
    const float kLampRadius = 8.0;
    float3 t1 = normalize(cross(dir, abs(dir.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
    float3 t2 = cross(dir, t1);
    float blocked = 0.0;
    for (int i = 0; i < 4; ++i) {
        float3 rim = ((i < 2) ? t1 : t2) * ((i & 1) == 0 ? kLampRadius : -kLampRadius);
        float3 d = normalize(lightPos + rim - wp);
        RayQuery<RAY_FLAG_NONE> props;
        props.TraceRayInline(sunPropTlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, RT_SUN_PROP_MASK, sunRay(wp, d, tMax, tMin));
        SUN_QUERY_OCCLUDED(props)
        if (props.CommittedStatus() != COMMITTED_NOTHING) { blocked += 1.0; continue; }
        if (sunParams.sunLampMoverMask == 0u) continue;
        RayQuery<RAY_FLAG_NONE> movers;
        movers.TraceRayInline(sunMoverTlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, sunParams.sunLampMoverMask, sunRay(wp, d, tMax, tMin));
        SUN_QUERY_OCCLUDED(movers)
        if (movers.CommittedStatus() != COMMITTED_NOTHING) blocked += 1.0;
    }
    return 1.0 - 0.25 * blocked;
}
#endif
// sunMoversPresent bits (vk_rt_scene.h sunMoversPresentBits): 1 = a mech / vehicle (mask 0x02), 2 = a live rigid prop (mask 0x20, kMaskLiveProp),
// Night traces the same casters as day: the moon shadow is the sun shadow with the night fade on its floor (owner 12-08).
// The movers TLAS holds a few dozen instances, so its rays reach 2048 wu (a 60 wu caster down to a 1.7 degree sun) for the cost of a 512 wu
// one: a long low-sun shadow of a mech or turret never ends at the ray's reach, and no raster fallback is needed for far receivers.
static const float kSunMoverRayReach = 2048.0;
bool rtSunMoverRayBlockedMask(float3 origin, float3 dir, uint mask) {
    RayQuery<RAY_FLAG_NONE> movers;
    movers.TraceRayInline(sunMoverTlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, mask, sunRay(origin, dir, kSunMoverRayReach));
    SUN_QUERY_OCCLUDED(movers)
    return movers.CommittedStatus() != COMMITTED_NOTHING;
}
// One hard ray against everything in the movers TLAS (mechs and live props): the valley fog's beam samples.
bool rtSunMoverRayBlocked(float3 origin, float3 dir) {
    if ((sunParams.sunMoversPresent & 3u) == 0u) return false;   // no mover in the movers TLAS: no traversal
    return rtSunMoverRayBlockedMask(origin, dir, 0x22u);
}
// Soft sun shadow: rays spread over the sun disk (half-angle tan = moverFrame.sun.w, the raster mover penumbra's own value) on one
// fixed 16-ray Vogel spiral. A surface receiver takes no rotation: a rotation that changed per 2 world-unit cell drew the penumbra as
// 2 wu blocks (fog-shadow-fix-3, owner: blotchy stair-stepped shadow edges), and a per-pixel one would grain. With a fixed pattern a
// penumbra is a smooth 16-level ramp, exact per pixel and world-stable. The valley fog marches far-apart samples through the beam and
// keeps a per-cell rotation (rtSunCellRotation) so its samples decorrelate.
// Four rays decide fully lit or fully shadowed pixels; only penumbra pixels pay for the other twelve. They span the disk in angle (no gap
// over 105 degrees) and in radius: one near the centre (a thin caster's sliver of umbra crosses the middle of the disk) and three toward the rim.
struct SunRing { float3 L; float3 T; float3 B; float3 origin; float rot; float tanT; };
static const int kSunRays = 16;
static const int kSunRayOrder[16] = {0, 6, 9, 15, 1, 2, 3, 4, 5, 7, 8, 10, 11, 12, 13, 14};
// The four rays that decide a mover's edge: outer rays of the disk about 90 degrees apart (angles 158, 263, 348, 73), then the rest.
static const int kMoverRayOrder[16] = {9, 15, 13, 11, 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14};
float rtSunCellRotation(float3 worldPos) {
    int3 c = int3(floor(worldPos * 0.5));
    float2 q = float2(float(c.x + 37 * c.z), float(c.y + 17 * c.z));
    return frac(52.9829189 * frac(dot(q, float2(0.06711056, 0.00583715)))) * 6.2831853;
}
SunRing rtSunRing(float3 worldPos, float3 N, float3 sun, float rot, float tanT) {
    SunRing g;
    g.L = normalize(sun);
    g.T = normalize(cross(g.L, abs(g.L.z) < 0.99 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
    g.B = cross(g.L, g.T);
    g.rot = rot;
    g.origin = worldPos + N * 0.5;
    g.tanT = tanT;
    return g;
}
float3 rtSunRayDir(SunRing g, int i) {
    float a = g.rot + 2.39996323 * float(i);
    float r = sqrt((float(i) + 0.5) / float(kSunRays));
    return normalize(g.L + g.tanT * r * (cos(a) * g.T + sin(a) * g.B));
}
float rtSunVisibilityRing(SunRing g, float floorFactor, float ceiling) {
    float blocked = 0.0;
    for (int k = 0; k < kSunRays; ++k) {
        blocked += rtSunRayOcclusion(g.origin, rtSunRayDir(g, kSunRayOrder[k]));
        if (k == 3 && (blocked == 0.0 || blocked == 4.0)) return blocked == 0.0 ? 1.0 : 0.0;
        // From the fourth ray on, after every ray: even if every remaining ray hits, the result cannot beat the ceiling.
        // k + 1 - blocked rays are unblocked so far and stay so; at k == 3 this is the old (4 - blocked) test.
        if (k >= 3 && lerp(floorFactor, 1.0, (float(k + 1) - blocked) / float(kSunRays)) >= ceiling) return 1.0;
    }
    return 1.0 - blocked / float(kSunRays);
}
// Movers (mechs, vehicles) cast a SHARP shadow: one hard ray along the true sun direction, no jitter, no penumbra (owner 11-28). Static props keep the
// soft penumbra above. Visibility of the receiver for the masks asked: the penumbra rays of the static props, the single ray of the movers.
// The canopy parameters are in model space. Sway is applied in render world space.
float3 swayTreeVertex(float3 worldPos, float localY, float3 canopy, float seconds) {
    float height = clamp(0.5 + sign(canopy.z) * (localY - canopy.x) / (2.0 * abs(canopy.z)), 0.0, 1.0);
    float phase = seconds * 1.3 + dot(worldPos.xy, float2(0.017,0.023));
    worldPos.xy += float2(1.0,0.6) * sin(phase) * height * height * min(canopy.y * 0.025,1.5);
    return worldPos;
}

float3 sunTreeVertex(uint i, float3x4 objectToWorld, float3 canopy) {
    uint at = sunUvIndex[i] * sunParams.sunVboStride / 4u;
    float3 p = float3(sunVboLoad(at), sunVboLoad(at + 1u), sunVboLoad(at + 2u));
    return swayTreeVertex(mul(objectToWorld, float4(p, 1.0)), p.y, canopy, sunParams.sunTreeSwayTime);
}

// A procedural leaf candidate has a conservative rest-pose bound. Intersect the exact displaced triangle.
bool sunTreeIntersection(uint row, uint prim, float3x4 objectToWorld, float3 origin, float3 dir, float rayEnd, out float t) {
    uint i = sunRows[row].firstIndex + prim * 3u;
    float3 canopy = sunRows[row].canopy.xyz;
    float3 a = sunTreeVertex(i, objectToWorld, canopy);
    float3 ab = sunTreeVertex(i + 1u, objectToWorld, canopy) - a;
    float3 ac = sunTreeVertex(i + 2u, objectToWorld, canopy) - a;
    float3 p = cross(dir, ac);
    float det = dot(ab, p);
    if (abs(det) < 1e-8) { t = 0.0; return false; }
    float3 oa = origin - a;
    float3 q = cross(oa, ab);
    float2 bary = float2(dot(oa, p), dot(dir, q)) / det;
    t = dot(ac, q) / det;
    return all(bary >= float2(0.0)) && bary.x + bary.y <= 1.0 &&
        t >= 0.5 && t <= rayEnd && sunCutoutKeeps(row, prim, bary);
}

#include "rt_tree_tet.slang"
// Tree casters: the per-leaf procedural rays (trees without remastered LODs) and the tet canopy proxies (bit 1; TREE-TT-3) multiply.
float rtSunTreeVisibilityLeaves(float3 origin, float3 dir, float rayEnd);
float rtSunTreeVisibility(float3 origin, float3 dir, float rayEnd) {
    if ((sunParams.sunTreesPresent & 3u) == 0u) return 1.0;
#ifdef DEBUG_VIEW_VK_GLSL
    if (dvHidden(DV_TREES)) return 1.0;
#endif
    float v = (sunParams.sunTreesPresent & 1u) != 0u ? rtSunTreeVisibilityLeaves(origin, dir, rayEnd) : 1.0;
    return v > 0.0 ? v * rtTreeTetTransmittance(origin, dir, rayEnd) : 0.0;
}
// FOLIAGE-LAB S: k-th of K directions over the sun disc (golden angle, equal area); tanR = tan of the disc's half angle (sunParams.sunTreesPresent bits 8..23, 0.01 deg).
float3 rtSunDiscDir(float3 sun, float tanR, int k, int K) {
    float3 t = normalize(cross(sun, abs(sun.z) < 0.99 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
    float3 b = cross(sun, t);
    float r = sqrt((float(k) + 0.5) / float(K)) * tanR;
    float a = float(k) * 2.39996323;
    return normalize(sun + (t * cos(a) + b * sin(a)) * r);
}
float rtSunRadiusTan() {
    uint r = (sunParams.sunTreesPresent >> 8u) & 0xFFFFu;
    return r == 0u ? 0.0 : tan(radians(float(r) * 0.01));
}
float rtSunTreeVisibilityLeaves(float3 origin, float3 dir, float rayEnd) {
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(sunPropTlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0x10, sunRay(origin, dir, rayEnd));
    while (query.Proceed()) {
        uint row = query.CandidateInstanceContributionToHitGroupIndex() +
                   query.CandidateGeometryIndex();
        uint prim = query.CandidatePrimitiveIndex();
        if (query.CandidateType() == CANDIDATE_PROCEDURAL_PRIMITIVE) {
            float t;
            if (sunTreeIntersection(row, prim, query.CandidateObjectToWorld3x4(), origin, dir, rayEnd, t))
                query.CommitProceduralPrimitiveHit(t);
        } else if (sunCutoutKeeps(row, prim, query.CandidateTriangleBarycentrics())) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    return query.CommittedStatus() == COMMITTED_NOTHING ? 1.0 : 0.0;
}

float rtSunTreeWeight(float2 xy, float maskTexel) {
    float footprint = max(length(ddx(xy)), length(ddy(xy)));
    return 1.0 - smoothstep(maskTexel, 2.0 * maskTexel, footprint);
}

float rtSunTreeShadow(float3 worldPos, float3 N, float rayEnd) {
    return lerp(sunShadowFloor(0.4), 1.0, rtSunTreeVisibility(worldPos + N * 0.5, normalize(moverFrame.sun.xyz), rayEnd));
}

#ifdef MC2_TERRAIN_RT_TREE_RECEIVER
[[vk::binding(22, 0)]] Sampler2D<float4> treeFreeGroundMask;
// FOLIAGE-LAB S: the stored tree share (rt_terrain_sun_bake.comp pass 2), bilinear over the 2.5 wu cells; -1 = not stored here (trace live).
float terrainShareAt(uint chunks, uint chunk, int2 ij) {
    ij = clamp(ij, int2(0), int2(int(kTerrainSunIntervals) - 1));
    uint w = terrainSun[terrainSunShareBase(chunks, chunk) + uint(ij.x) / 4u + uint(ij.y) * (kTerrainSunIntervals / 4u)];
    return float((w >> (8u * (uint(ij.x) & 3u))) & 255u) * (1.0 / 255.0);
}
float terrainTreeShare(float3 world) {
    if (bufLength(terrainSun) <= int(kTerrainSunHeader)) return -1.0;
    float3 sun = normalize(moverFrame.sun.xyz);
    if (any(asuint(moverFrame.sun) != uint4(terrainSun[2], terrainSun[3], terrainSun[4], terrainSun[5]))) return -1.0;
    uint side = terrainSun[1], chunks = side * side;
    if (bufLength(terrainSun) <= int(terrainSunShareBase(chunks, chunks - 1u))) return -1.0;
    float2 p = (float2(world.x, -world.y) + asfloat(terrainSun[0])) / kTerrainSunChunkWorld;
    if (any(p < float2(0.0)) || any(p >= float2(float(side)))) return -1.0;
    uint2 cxy = uint2(p);
    uint chunk = cxy.x + side * cxy.y;
    uint fb = terrainSunFineBase(chunks);
    if (bufLength(terrainSun) > int(fb + 5u) && terrainSun[fb] != 0u) {   // the dense fine patch (lab): bilinear over its own cells
        float cw = asfloat(terrainSun[fb + 3u]);
        uint fn = terrainSun[fb + 4u];
        float2 fq = (float2(world.x, -world.y) + asfloat(terrainSun[0]) - float2(asfloat(terrainSun[fb + 1u]), asfloat(terrainSun[fb + 2u]))) / cw - 0.5;
        if (all(fq >= float2(0.0)) && all(fq < float2(float(fn) - 1.0))) {
            int2 f0 = int2(floor(fq));
            float2 ff = fq - float2(f0);
            float g[4];
            for (int k = 0; k < 4; ++k) {
                uint2 c = uint2(f0) + uint2(uint(k & 1), uint(k >> 1));
                uint w = terrainSun[fb + 5u + c.x / 4u + c.y * (fn / 4u)];
                g[k] = float((w >> (8u * (c.x & 3u))) & 255u) * (1.0 / 255.0);
            }
            return lerp(lerp(g[0], g[1], ff.x), lerp(g[2], g[3], ff.x), ff.y);
        }
    }
    if (terrainSun[terrainSunShareFlagBase(chunks) + chunk] == 0u) return -1.0;
    if (bufLength(terrainSun) > int(terrainSunFineBase(chunks))) {   // the sparse 1.25 wu cells: per tap, a fine cell where its block has one, else the coarse value there
        float2 qf = frac(p) * 2048.0 - 0.5;
        int2 j0 = int2(floor(qf));
        float2 ff = qf - float2(j0);
        float g[4];
        bool any = false;
        for (int k = 0; k < 4; ++k) {
            int2 jc = clamp(j0 + int2(k & 1, k >> 1), int2(0), int2(2047));
            uint slot1 = terrainSun[terrainSunSparseTable(chunks) + chunk * kTerrainSunBlocks + uint(jc.x >> 4) + uint(jc.y >> 4) * 128u];
            if (slot1 != 0u) {
                uint li = uint((jc.y & 15) * 4 + ((jc.x & 15) >> 2));
                uint w = terrainSun[terrainSunSparsePool(chunks) + (slot1 - 1u) * 64u + li];
                g[k] = float((w >> (8u * (uint(jc.x) & 3u))) & 255u) * (1.0 / 255.0);
                any = true;
            } else {
                g[k] = terrainShareAt(chunks, chunk, jc >> 1);
            }
        }
        if (any) return lerp(lerp(g[0], g[1], ff.x), lerp(g[2], g[3], ff.x), ff.y);
    }
    float2 q = frac(p) * float(kTerrainSunIntervals) - 0.5;
    int2 i0 = int2(floor(q));
    float2 f = q - float2(i0);
    float a = terrainShareAt(chunks, chunk, i0), b = terrainShareAt(chunks, chunk, i0 + int2(1, 0));
    float c = terrainShareAt(chunks, chunk, i0 + int2(0, 1)), d = terrainShareAt(chunks, chunk, i0 + int2(1, 1));
    float v = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
    return v;
}
float rtSunTerrainTreeShadow(float3 worldPos, float3 N, float baked, float weight) {
    float span = 128.0 * float(max(uT.mapSide - 1, 1));
    float2 uv = float2(worldPos.x + uT.halfMap, uT.halfMap - worldPos.y) / span;
    float2 uvDx = ddx(uv), uvDy = ddy(uv);
    if ((sunParams.sunTreesPresent & 3u) == 0u || weight <= 0.0 || texSize2D(treeFreeGroundMask).x <= 1 || sunShadowFloor(0.4) >= 0.999)
        return baked;
    if (any(uv < float2(0.0)) || any(uv > float2(1.0))) return baked;
    float terrainAndProps = lerp(sunShadowFloor(0.4), 1.0, treeFreeGroundMask.SampleGrad(uv, uvDx, uvDy).r);
    float nearShadow = terrainAndProps;
    float stored = terrainTreeShare(worldPos);   // FOLIAGE-LAB S: the share of sun through the real leaves, traced once per map
    if (stored >= 0.0) {
        nearShadow = min(terrainAndProps, lerp(sunShadowFloor(0.4), 1.0, stored));
    } else if (terrainAndProps > sunShadowFloor(0.4) && (sunParams.sunTreesPresent & 8u) == 0u) {   // bit 3: stored mode, an untraced chunk shows no tree shadow instead of tracing
        float3 sun = normalize(moverFrame.sun.xyz);
        float rayEnd = max(512.0, 2.0 * span / max(length(sun.xy), 0.01));
        // Exact: a ray above the tallest tree top (sway included) cannot hit a tree.
        if (sun.z > 0.01) rayEnd = min(rayEnd, max(0.5, (sunParams.sunMaxTreeTopZ + 1.0 - (worldPos.z + N.z * 0.5)) / sun.z));
        nearShadow = min(terrainAndProps, rtSunTreeShadow(worldPos, N, rayEnd));
    }
    float under = smoothstep(0.0, TERRAIN_WATER_SHADOW_DEPTH, uT.shorelineWaterElev - worldPos.z);
    return lerp(baked, lerp(nearShadow, 1.0, under), weight);
}
#endif

// Valley fog beam samples: one hard ray against mechs and live props alike.
float rtSunMoverHardVisibility(SunRing g) { return rtSunMoverRayBlocked(g.origin, g.L) ? 0.0 : 1.0; }
// The surface mover term against whatever the movers TLAS holds, mechs (0x02) and live rigid props (turrets, 0x20) alike; only the kinds present
// are asked, so an absent set costs no traversal. Keeps the mover floor (a moon shadow at night). A mover's shadow blurs with the distance from the
// caster (owner 12-23, superseding the 11-28 one-hard-ray rule): rays on the fixed 16-ray sun disk, of MC2_SHADOW_MOVER_SOFT degrees half-angle (not a factor on the
// sun cone), so the edge is as wide as caster-distance * disk and sharp at the feet. Four rays decide fully lit or fully dark; only an edge pixel pays for
// the other twelve. selfHard (a mech receiving its own shadow, owner 12-08) and a gate of 0 keep the one hard ray along the true sun direction.
float rtSunMoverVisibilityEx(SunRing g, bool selfHard) {
    uint mask = ((sunParams.sunMoversPresent & 1u) != 0u ? 0x02u : 0u) | ((sunParams.sunMoversPresent & 2u) != 0u ? 0x20u : 0u);
    if (mask == 0u) return 1.0;
    if (selfHard || (sunParams.sunMoversPresent >> 8) == 0u) return rtSunMoverRayBlockedMask(g.origin, g.L, mask) ? 0.0 : 1.0;
    g.tanT = tan(float(sunParams.sunMoversPresent >> 8) * (0.017453293 / 128.0));   // the half-angle of the mover sun disk, 1/128 degree
    float blocked = 0.0;
    for (int k = 0; k < kSunRays; ++k) {
        blocked += rtSunMoverRayBlockedMask(g.origin, rtSunRayDir(g, kMoverRayOrder[k]), mask) ? 1.0 : 0.0;
        if (k == 3 && (blocked == 0.0 || blocked == 4.0)) return blocked == 0.0 ? 1.0 : 0.0;
    }
    return 1.0 - blocked / float(kSunRays);
}
float rtSunMoverVisibility(SunRing g) { return rtSunMoverVisibilityEx(g, false); }
float rtSunVisibilityMasked(float3 worldPos, float3 N, float3 sun, uint rayMask, bool objectAnchored) {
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
float rtMoverSunVisibility(float3 worldPos, float3 N, float3 sun) {   // raw visibility, applied with moverShadowFloor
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
float rtSunShadowFactorCeilMover(float3 worldPos, float3 N, float3 Nf, float moverWeight, float3 sun, bool objectAnchored, float ceiling, bool singleRay, bool selfHard) {
    float sf = sunShadowFloor(0.4), mf = moverShadowFloor(0.4);
    bool needS = sf < ceiling && sf < 0.999 && RT_SUN_PROP_MASK != 0 && dot(N, sun) > 0.0;
    bool needM = mf < ceiling && mf < 0.999 && moverWeight > 0.0 && dot(Nf, sun) > 0.0;
    float f = ceiling;
    if (needM) f = min(f, lerp(mf, 1.0, lerp(1.0, rtSunMoverVisibilityEx(rtSunRing(worldPos, Nf, sun, 0.0, moverFrame.sun.w), selfHard), moverWeight)));
    if (needS && sf < f) {
        SunRing g = rtSunRing(worldPos, N, sun, 0.0, moverFrame.sun.w);
        float visibility = objectAnchored ? -1.0 : terrainSunVisibility(worldPos, moverFrame.sun);
        if (visibility < 0.0) visibility = singleRay ? 1.0 - rtSunRayOcclusion(g.origin, g.L) : rtSunVisibilityRing(g, sf, f);
        f = min(f, lerp(sf, 1.0, visibility));
    }
    return f;
}
float rtSunShadowFactorCeilEx(float3 worldPos, float3 N, float3 sun, bool objectAnchored, float ceiling, bool singleRay) { return rtSunShadowFactorCeilMover(worldPos, N, N, 1.0, sun, objectAnchored, ceiling, singleRay, false); }
float rtSunShadowFactorCeil(float3 worldPos, float3 N, float3 sun, bool objectAnchored, float ceiling) { return rtSunShadowFactorCeilEx(worldPos, N, sun, objectAnchored, ceiling, false); }
float rtSunShadowFactorEx(float3 worldPos, float3 N, float3 sun, bool objectAnchored) { return rtSunShadowFactorCeil(worldPos, N, sun, objectAnchored, 1.0); }
float rtSunShadowFactor(float3 worldPos, float3 N, float3 sun) { return rtSunShadowFactorEx(worldPos, N, sun, false); }
