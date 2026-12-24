#include "terrain_frame_ubo_vk_set0.slang"

[[vk::binding(1, 0)]] StructuredBuffer<float> heights;
[[vk::binding(10, 0)]] StructuredBuffer<float> heightsFine;

// One 32-byte TerrainPatchConstants per indirect draw, relative to this run.
struct TerrainPatchRec {
    int blockOriginX;
    int blockOriginY;
    int quadCountX;
    int quadCountY;
    int edgeStitch;
    int visualMode;
    float skirtDepth;
    int morph;        // geomorph word: 4x6-bit corner weights (NW,NE,SW,SE) + target coarse stride << 24 (terrain-sse-lod-2)
};
struct TerrainPatchBasePC {
    TerrainPatchRec* recs;
};
[[vk::push_constant]] TerrainPatchBasePC uPatchBase;

TerrainPatchRec currentPatch() {
    int drawID = spirv_asm {
        OpCapability DrawParameters;
        result : $$int = OpLoad builtin(DrawIndex:int)
    };
    // Two aligned reads of the same 32-byte record. Keep the depth bits intact.
    int4* lo = (int4*)(uPatchBase.recs + drawID);
    int4* hi = lo + 1;
    int4 a = spirv_asm { result : $$int4 = OpLoad $lo Aligned 16 };
    int4 b = spirv_asm { result : $$int4 = OpLoad $hi Aligned 16 };
    return {a.x, a.y, a.z, a.w, b.x, b.y, asfloat(b.z), b.w};
}

struct TerrainVertex {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 v_worldPos;
    [[vk::location(1)]] float v_cliffShare;   // the share of the cliff parallax depth the vertex relief carries (0 off the dense cliff meshes)
};

float sampleH(int mx, int my) {
    mx = clamp(mx, 0, uT.mapSide - 1);
    my = clamp(my, 0, uT.mapSide - 1);
    return heights[mx + my * uT.mapSide];
}
