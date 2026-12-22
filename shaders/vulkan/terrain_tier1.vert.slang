#include "include/terrain_patch.slang"

static const float TERRAIN_DEPTH_FUDGE = 0.0;  // LOCKSTEP-MIRROR: terrain_depth_bias.hglsl
#include "include/terrain_hires_near_vs.slang"

[shader("vertex")]
TerrainVertex main([[vk::location(0)]] int2 localOffset) {
    TerrainVertex result;
    TerrainPatchRec uP = currentPatch();
    // TERRAIN-HIRES-NEAR-1: LOD0 chunk at the 4x bake density (fine-unit local offsets).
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
