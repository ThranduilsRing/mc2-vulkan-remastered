// Shared declarations for the vegetation GPU cull (vegetation_cull / vegetation_compact .comp).
// Native Slang twin of vegetation_cull_common.glsl -- see SLANG-CONVERT batch 07. Set 0 bindings
// 0..3, 5..10 exactly as GLSL. Counts are shared across workgroups.
#ifndef MC2_VEGETATION_CULL_COMMON_SLANG
#define MC2_VEGETATION_CULL_COMMON_SLANG
#include "vegetation_structs.slang"
struct VegParams { VegParamsData P; };
[[vk::binding(0, 0)]] ConstantBuffer<VegParams> vegParams;
#define P vegParams.P
[[vk::binding(1, 0)]] StructuredBuffer<uint> blockVis;
[[vk::binding(2, 0)]] StructuredBuffer<PackedVegInstance> inst;
[[vk::binding(3, 0)]] StructuredBuffer<VegRegion> region;
[[vk::binding(5, 0)]] globallycoherent RWStructuredBuffer<uint> counts; // survivors per region
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> offsets;   // exclusive prefix of counts
[[vk::binding(7, 0)]] RWStructuredBuffer<uint> dense;       // the compact survivor id list, population order
[[vk::binding(8, 0)]] RWStructuredBuffer<uint> args;         // 2 x VkDrawIndirectCommand, drawn, survivor total, cull done counter, pad, VkDispatchIndirectCommand (x = visible region count)
[[vk::binding(9, 0)]] RWStructuredBuffer<uint> visList;   // visible region ids (vegetation_region); counts[]/offsets[] are indexed by position in this list
[[vk::binding(10, 0)]] RWStructuredBuffer<uint> surviveBits; // one population bit per instance, cleared each frame slot
float vegSmooth(float a, float b, float x) {
    float t = clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
bool survives(VegInstance i, bool force) {
    uint role = (i.atlasFrame & 8u) != 0u ? 0u : (i.atlasFrame >> 4u) & 3u;
    float scale = i.scale * (role == 3u ? 0.25 : role == 2u ? 0.6 : 1.0);
    if (force) return true;
    for (int k = 0; k < 4; ++k)
        if (P.plane[k].x * i.pos.x + P.plane[k].y * i.pos.y + P.plane[k].z * i.pos.z + P.plane[k].w < -1.5 * scale * P.planeLen[k]) return false;
    uint block = vegBlockIndex(i, P);
    uint visibility = block < P.counts.z ? blockVis[block] : 2u;
    return visibility != 0u && vegLodScale(i, P) > 0.0;
}
// Subgroup ballot spellings (batch 07): GLSL subgroupBallot* over the wave's lanes.
// WaveActiveBallot returns the 128-bit mask; count/exclusive read the same bits the
// GLSL ballot spelled (docs/shaders-slang.md wave-op conventions).
uint vegBallotCount(uint4 ballot) {
    return countbits(ballot.x) + countbits(ballot.y) + countbits(ballot.z) + countbits(ballot.w);
}
uint vegBallotExclusive(uint4 ballot, uint lane) {
    uint word = lane >> 5u;
    uint bit = lane & 31u;
    uint n = 0u;
    for (uint w = 0u; w < word; ++w) n += countbits(ballot[w]);
    uint below = bit == 0u ? 0u : ((1u << bit) - 1u);
    n += countbits(ballot[word] & below);
    return n;
}
// Do not infer subgroup membership from the local invocation index.
uint vegSubgroupId() { return spirv_asm { result : $$uint = OpLoad builtin(SubgroupId:uint) }; }
uint vegNumSubgroups() { return spirv_asm { result : $$uint = OpLoad builtin(NumSubgroups:uint) }; }
#endif
