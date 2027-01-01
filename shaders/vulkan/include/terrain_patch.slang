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
    // Read through the record's own type: a pointer cast to int4* crashes Mesa Dozen's translator.
    // The address is worked out as a number: Intel's Windows driver (HD 630) makes no pipeline, and reports no error, for recs[drawID] on a pushed pointer.
    return *(TerrainPatchRec*)((uint64_t)uPatchBase.recs + uint64_t(drawID) * sizeof(TerrainPatchRec));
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
