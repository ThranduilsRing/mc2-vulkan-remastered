#ifndef MC2_OBJECT_LIGHT_POOL_SLANG
#define MC2_OBJECT_LIGHT_POOL_SLANG

#include "../vulkan/terrain/light_pool_attenuation.slang"

// Slang counterpart of the object light-pool walk in object_light_pool.hglsl.
// Terrain set 1 supplies the pool, grid, indices and local shadow atlas.

// The receiver's world normal (MC2 frame), set by the object fragment shader before it walks the pool: a surface turned away from a
// lamp takes none of its light (N.L), so a wall is lit on the faces toward a lamp and dark on the others. Zero = unknown (no facing term).
static float3 g_olpNormal = float3(0.0);

// One ordered light contribution, shared by the uniform short walk and lists.
void olp_addPoolLight(int i, float3 worldPosMC2, int poolSoft, float moverDim,
                      float moverScale, int moverMax, inout float3 pool, inout float3 poolMover)
{
    if (poolLights[i].lightType == 0u) return;
    bool  mover = poolLights[i]._plPad1 > 0.5;
    float nearD = poolLights[i].closeDistance;
    float len, falloff;
    if (!lpa_evaluate(worldPosMC2, poolLights[i].position, poolLights[i].lightType, poolLights[i]._plPad1,
                      mover, moverScale, poolSoft, nearD, poolLights[i].farDistance,
                      poolLights[i].oneOverDistance, len, falloff)) return;
    if (!mover && any(g_olpNormal != float3(0.0)))
        falloff *= smoothstep(0.0, 0.3, dot(g_olpNormal, (poolLights[i].position - worldPosMC2) / max(len, 1e-3)));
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
// tone compression), then applies the object-side scale.
float3 olp_objectPoolLight(float3 worldPosMC2, int numPoolLights, int poolSoft,
                         float moverDim, float moverScale, int moverMax,
                         int poolCompress, float objScale)
{
    if (numPoolLights <= 0 || objScale <= 0.0) return float3(0.0);
    float3 pool      = float3(0.0);
    float3 poolMover = float3(0.0);
#ifdef MC2_OBJECT_SHORT_POOL
    // The stock runway scene packs fewer than 100 lights. Grid lookup and
    // dependent record loads cost more than this uniform, contiguous short walk.
    if (numPoolLights <= 128 && MC2_OBJECT_SHORT_POOL) {
        for (int i = 0; i < numPoolLights; ++i)
            olp_addPoolLight(i, worldPosMC2, poolSoft, moverDim, moverScale, moverMax, pool, poolMover);
    } else
#endif
    {
    int lo = 0, hi = numPoolLights;
    bool indexed = false;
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
#ifdef MC2_OBJECT_TERRAIN_GRID
        if (indexed) i = int(lightGridIndices[k]);
        if (i >= numPoolLights) continue;
#endif
        olp_addPoolLight(i, worldPosMC2, poolSoft, moverDim, moverScale, moverMax, pool, poolMover);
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

#endif // MC2_OBJECT_LIGHT_POOL_SLANG
