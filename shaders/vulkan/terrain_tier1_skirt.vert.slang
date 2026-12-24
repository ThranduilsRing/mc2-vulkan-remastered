#include "include/terrain_patch.slang"

static const float TERRAIN_DEPTH_FUDGE = 0.0;  // LOCKSTEP-MIRROR: terrain_depth_bias.hglsl
#include "include/terrain_hires_near_vs.slang"

[shader("vertex")]
TerrainVertex main([[vk::location(0)]] int2 localOffset,
                   [[vk::location(1)]] int isSkirtFlag) {
    TerrainVertex result;
    result.v_cliffShare = 0.0;
    TerrainPatchRec uP = currentPatch();
    // TERRAIN-HIRES-NEAR-1: LOD0 skirt strip on the 4x bake mesh (see terrain_tier1.vert).
    if (uP.visualMode == 1) {
        float3 wp;
        // Mode-1 edges are stitched to the shared corner heights, so the skirt only backstops
        // sub-texel cracks; the full coarse-range drop showed as a striped wall under the
        // near cull edge at cross_map_view (fine-height normals light the vertical face).
        result.position = hiresNearClip(uP, localOffset, isSkirtFlag == 0, float(isSkirtFlag) * min(uP.skirtDepth, 32.0), wp);
        result.v_worldPos = wp;
        return result;
    }
    int mapX, mapY;
    float h = coarseHeight(uP, localOffset, isSkirtFlag == 0, mapX, mapY);
    // Phase 6 parity: skirt bottom verts pulled below the surface.
    //PORT-BEGIN:skirtVertMath
    h -= float(isSkirtFlag) * uP.skirtDepth;
    //PORT-END:skirtVertMath

    float worldX = float(mapX) * 128.0 - uT.halfMap;
    float worldY = uT.halfMap - float(mapY) * 128.0;
    result.v_worldPos = float3(worldX, worldY, h);

    float4 clip = mul(transpose(uT.worldToClipGL), float4(worldX, worldY, h, 1.0));
    clip.z += 2.0 * TERRAIN_DEPTH_FUDGE * clip.w;
    result.position = clip;
    return result;
}
