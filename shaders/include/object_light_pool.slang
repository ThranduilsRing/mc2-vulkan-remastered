#ifndef __OBJECT_LIGHT_POOL_SLANG__
#define __OBJECT_LIGHT_POOL_SLANG__
// Native Slang twin of object_light_pool.hglsl (kept for its GLSL consumers)
// -- SLANG-CONVERT batch 09. Body-for-body: vec3 -> float3, mix -> lerp, and
// the receiver normal the GLSL carries in the g_olpNormal global arrives as
// the olpNormal parameter (Slang entry globals are not assignable; the value
// and every arithmetic step are unchanged).
//
// The INCLUDER must declare, before including this file:
//   struct PoolLight { ... }   (48B std430, lockstep with gos_terrain_lighting.h
//                               GpuTerrainLight)
//   poolLights[]               VK mech set0 binding 5 in GL terms; the VK
//                               terrain set-1 binding 11 pool here
// All knobs arrive as parameters (GL passes its uniforms, VK its UBO fields), so
// this include declares no uniforms and no bindings.

#include "../vulkan/terrain/light_pool_attenuation.slang"

// One ordered light contribution, shared by the uniform short walk and lists.
void olp_addPoolLight(int i, float3 worldPosMC2, int poolSoft, float moverDim,
                      float moverScale, int moverMax, float3 olpNormal, inout float3 pool, inout float3 poolMover)
{
    if (poolLights[i].lightType == 0u) return;
    bool  mover = poolLights[i]._plPad1 > 0.5;
    float nearD = poolLights[i].closeDistance;
    float len, falloff;
    if (!lpa_evaluate(worldPosMC2, poolLights[i].position, poolLights[i].lightType, poolLights[i]._plPad1,
                      mover, moverScale, poolSoft, nearD, poolLights[i].farDistance,
                      poolLights[i].oneOverDistance, len, falloff)) return;
    if (!mover && any(olpNormal != float3(0.0)))
        falloff *= smoothstep(0.0, 0.3, dot(olpNormal, (poolLights[i].position - worldPosMC2) / max(len, 1e-3)));
    float3 plCol = poolLights[i].color * poolLights[i].intensity;
    if (mover) {
        plCol *= moverDim;
        if (moverMax != 0) {
            poolMover = max(poolMover, plCol * falloff);
            return;
        }
    }
    pool += plCol * falloff;
}

// Additive pool light reaching worldPosMC2 (MC2/Stuff frame). Mirrors the
// terrain_lod_chunk.frag loop exactly (soft tail, mover dim/scale/max-blend,
// tone compression), then applies the object-side scale. olpNormal is the
// receiver's world normal (MC2 frame; zero = unknown, no facing term).
float3 olp_objectPoolLight(float3 worldPosMC2, int numPoolLights, int poolSoft,
                         float moverDim, float moverScale, int moverMax,
                         int poolCompress, float objScale, float3 olpNormal)
{
    if (numPoolLights <= 0 || objScale <= 0.0) return float3(0.0);
    float3 pool      = float3(0.0);
    float3 poolMover = float3(0.0);
#ifdef MC2_OBJECT_SHORT_POOL
    // The stock runway scene packs fewer than 100 lights. Grid lookup and
    // dependent record loads cost more than this uniform, contiguous short walk.
    if (numPoolLights <= 128 && MC2_OBJECT_SHORT_POOL) {
        for (int i = 0; i < numPoolLights; ++i)
            olp_addPoolLight(i, worldPosMC2, poolSoft, moverDim, moverScale, moverMax, olpNormal, pool, poolMover);
    } else
#endif
    {
    int lo = 0, hi = numPoolLights;
    bool indexed = false;
#ifdef MC2_OBJECT_POOL_LIST
    lo = int(uRun.poolFirst);
    hi = lo + int(uRun.poolCount);
    if (lo == hi) return float3(0.0);
#endif
#ifdef MC2_OBJECT_POOL_GRID
    if (poolGridInfo.x > 0u) {
        int2 cell = int2(floor((worldPosMC2.xy - poolGridMinInv.xy) * poolGridMinInv.zw));
        int dim = int(poolGridInfo.x);
        if (any(cell < int2(0)) || any(cell >= int2(dim))) return float3(0.0);
        int word = 2 * (cell.y * dim + cell.x);
        lo = int(poolGridWords[word]);
        hi = lo + int(poolGridWords[word + 1]);
        if (lo == hi) return float3(0.0);
        indexed = true;
    }
#endif
#ifdef MC2_OBJECT_TERRAIN_GRID
    if (uT.lightGridDim > 0) {
        int2 cell = int2(floor((worldPosMC2.xy - float2(uT.lightGridMinX, uT.lightGridMinY)) *
                               float2(uT.lightGridInvCellX, uT.lightGridInvCellY)));
        if (any(cell < int2(0)) || any(cell >= int2(uT.lightGridDim))) return float3(0.0);
        uint2 range = lightGridCells[cell.y * uT.lightGridDim + cell.x];
        lo = int(range.x); hi = int(range.x + range.y); indexed = true;
    }
#endif
    for (int k = lo; k < hi; ++k) {
        int i = k;
#ifdef MC2_OBJECT_POOL_GRID
        if (indexed) i = int(poolGridWords[poolGridInfo.y + uint(k)]);
        // A mod can enlarge the terrain pool beyond the existing object cap.
        if (i >= numPoolLights) continue;
#endif
#ifdef MC2_OBJECT_TERRAIN_GRID
        if (indexed) i = int(lightGridIndices[k]);
        if (i >= numPoolLights) continue;
#endif
        olp_addPoolLight(i, worldPosMC2, poolSoft, moverDim, moverScale, moverMax, olpNormal, pool, poolMover);
    }
    }
    pool += poolMover;
    float3 outPool;
    if (poolCompress != 0)
        outPool = float3(1.0) - exp(-1.6 * pool);
    else
        outPool = min(pool, float3(1.0));
    return lpa_dither(outPool * objScale, worldPosMC2);
}

#endif // __OBJECT_LIGHT_POOL_SLANG__
