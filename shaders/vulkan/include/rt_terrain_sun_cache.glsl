// One texture grid per 20-cell terrain LOD chunk. Shared boundary samples
// let each chunk filter independently as its neighbours become available.
const uint kTerrainSunIntervals = 1024u;
const uint kTerrainSunSide = kTerrainSunIntervals + 1u;
const float kTerrainSunChunkWorld = 20.0 * 128.0;
const float kTerrainSunTexelWorld = kTerrainSunChunkWorld / float(kTerrainSunIntervals);   // 2.5 wu
const uint kTerrainSunHeader = 6u; // half-map, chunk side, sun.xyzw
#ifdef MC2_RT_SUN_BAKE
#define TERRAIN_SUN_ACCESS
#else
#define TERRAIN_SUN_ACCESS readonly
#endif
layout(std430, set=MC2_SUN_TLAS_SET, binding=13) TERRAIN_SUN_ACCESS buffer TerrainSunCache {
    uint terrainSun[];
};

uint terrainSunBase(uint chunks, uint chunk) {
    return kTerrainSunHeader + chunks + chunk * kTerrainSunSide * kTerrainSunSide;
}

#ifndef MC2_RT_SUN_BAKE
// Screen footprint switch (owner spec 12-04): the cache is read only where one 2.5 wu texel spans at most this many screen pixels along the
// receiver's finest screen axis, so its steps are below a pixel. Nearer (zoomed in, low-angle close-ups) the receiver traces per pixel.
// A tuning constant, chosen on the montage views.
const float kTerrainSunCacheMaxTexelPx = 1.0;
// World units per screen pixel along the receiver's finest screen axis, set by the receiver in uniform control flow before it asks for the
// sun factor. 0 (a receiver that does not set it) traces per pixel.
float rtSunPixelWorld = 0.0;
// Which path answered the last terrainSunVisibility call (MC2_SHADOW_DEBUG_MODE 23 path view): 1 cache, 2 traced (footprint), 3 traced
// (edge test or height check), 4 traced (cache not ready).
int rtSunPath = 0;

float terrainSunVisibility(vec3 world, vec4 sun) {
    rtSunPath = 2;
    if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > kTerrainSunCacheMaxTexelPx * rtSunPixelWorld) return -1.0;
    rtSunPath = 4;
    if (terrainSun.length() <= int(kTerrainSunHeader)) return -1.0;
    if (floatBitsToUint(sun) != uvec4(terrainSun[2], terrainSun[3], terrainSun[4], terrainSun[5])) return -1.0;
    uint side = terrainSun[1];
    float halfMap = uintBitsToFloat(terrainSun[0]);
    vec2 p = (vec2(world.x, -world.y) + halfMap) / kTerrainSunChunkWorld;
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, vec2(float(side))))) return -1.0;
    uvec2 chunkXY = uvec2(p);
    uint chunk = chunkXY.x + side * chunkXY.y;
    if (terrainSun[kTerrainSunHeader + chunk] == 0u) return -1.0;
    vec2 samplePos = fract(p) * float(kTerrainSunIntervals);
    uvec2 ij = min(uvec2(samplePos), uvec2(kTerrainSunIntervals - 1u));
    rtSunPath = 3;
    // The edge test is dilated by one texel: the cell's corners and every sample of its eight neighbours (4x4) must agree (all lit or all
    // shadowed). A thin caster whose shadow touches any of them forces the trace; one that slips between all sixteen is narrower than a
    // texel, which this branch only serves at <= kTerrainSunCacheMaxTexelPx pixels. Cells on a chunk border have no neighbours here: traced.
    if (any(equal(ij, uvec2(0u))) || any(equal(ij, uvec2(kTerrainSunIntervals - 1u)))) return -1.0;
    uint base = terrainSunBase(side * side, chunk);
    bool lit = true, dark = true;
    for (uint y = ij.y - 1u; y <= ij.y + 2u; ++y)
        for (uint x = ij.x - 1u; x <= ij.x + 2u; ++x) {
            float v = unpackHalf2x16(terrainSun[base + x + y * kTerrainSunSide]).x;
            lit = lit && v > 0.999;
            dark = dark && v < 0.001;
        }
    if (!(lit || dark)) return -1.0;
    uint i = base + ij.x + ij.y * kTerrainSunSide;
    vec2 f = samplePos - vec2(ij);
    vec2 a = mix(unpackHalf2x16(terrainSun[i]), unpackHalf2x16(terrainSun[i + 1u]), f.x);
    vec2 b = mix(unpackHalf2x16(terrainSun[i + kTerrainSunSide]), unpackHalf2x16(terrainSun[i + kTerrainSunSide + 1u]), f.x);
    vec2 sampleValue = mix(a, b, f.y);
    // At grazing sun angles a small height error moves the shadow across many texels.
    float heightTolerance = min(4.0, 0.5 * kTerrainSunTexelWorld * sun.z / max(length(sun.xy), 0.001));
    if (abs(world.z - sampleValue.y) > heightTolerance) return -1.0;
    rtSunPath = 1;
    return sampleValue.x;
}
#endif
