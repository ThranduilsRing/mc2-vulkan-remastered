#include "include/terrain_patch.slang"

static const float TERRAIN_DEPTH_FUDGE = 0.0;  // LOCKSTEP-MIRROR: terrain_depth_bias.hglsl
#include "include/terrain_hires_near_vs.slang"
// TERRAIN-CLIFF-DISPLACE S1: visualMode 3 (dense cliff blocks) reads the cliff scan height (VERTEX_BIT on the concrete detail array).
[[vk::binding(18, 0)]] Sampler2DArray<float4> u_concreteDetail;
[[vk::binding(16, 0)]] Sampler2D<float4> u_macroGradient;   // the push follows crTerrainCliff, the fragment's rock share
#include "terrain/axis.slang"
#include "terrain/terrain_hex_tiling.slang"
#define CLIFF_DISPLACE_VS
#include "terrain/terrain_cliff_displace.slang"

[shader("vertex")]
TerrainVertex main([[vk::location(0)]] int2 localOffset) {
    TerrainVertex result;
    result.v_cliffShare = 0.0;
    TerrainPatchRec uP = currentPatch();
    // TERRAIN-HIRES-NEAR-1: LOD0 chunk at the 4x bake density (fine-unit local offsets).
    if ((uP.visualMode & 15) == 3) {   // TERRAIN-CLIFF-DISPLACE S1
        float3 wp;
        float share;
        result.position = cliffDenseClip(uP, localOffset, wp, share);
        result.v_worldPos = wp;
        result.v_cliffShare = share;
        return result;
    }
    if (uP.visualMode == 1) {
        float3 wp;
        result.position = hiresNearClip(uP, localOffset, true, 0.0, wp);
        result.v_worldPos = wp;
        return result;
    }
    int mapX, mapY;
    float h = coarseHeight(uP, localOffset, true, mapX, mapY);
    h = terrainMorphH(uP, h, localOffset * 4, uP.visualMode == 2);   // terrain-sse-lod-2 geomorph toward the next coarser level

    float worldX = float(mapX) * 128.0 - uT.halfMap;
    float worldY = uT.halfMap - float(mapY) * 128.0;
    result.v_worldPos = float3(worldX, worldY, h);

    float4 clip = mul(transpose(uT.worldToClipGL), float4(worldX, worldY, h, 1.0));
    clip.z += 2.0 * TERRAIN_DEPTH_FUDGE * clip.w;  // FUDGE=0 -> no-op
    result.position = clip;
    return result;
}
