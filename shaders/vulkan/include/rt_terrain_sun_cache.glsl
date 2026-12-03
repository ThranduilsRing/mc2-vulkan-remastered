// One texture grid per 20-cell terrain LOD chunk. Shared boundary samples
// let each chunk filter independently as its neighbours become available.
const uint kTerrainSunIntervals = 256u;
const uint kTerrainSunSide = kTerrainSunIntervals + 1u;
const float kTerrainSunChunkWorld = 20.0 * 128.0;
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
float terrainSunVisibility(vec3 world, vec4 sun) {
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
    uint i = terrainSunBase(side * side, chunk) + ij.x + ij.y * kTerrainSunSide;
    vec2 f = samplePos - vec2(ij);
    vec2 a = mix(unpackHalf2x16(terrainSun[i]), unpackHalf2x16(terrainSun[i + 1u]), f.x);
    vec2 b = mix(unpackHalf2x16(terrainSun[i + kTerrainSunSide]), unpackHalf2x16(terrainSun[i + kTerrainSunSide + 1u]), f.x);
    vec2 sampleValue = mix(a, b, f.y);
    // Elevated objects, skirts and displaced surfaces outside the cache's
    // receiver height need a ray from their own position.
    return abs(world.z - sampleValue.y) <= 4.0 ? sampleValue.x : -1.0;
}
#endif
