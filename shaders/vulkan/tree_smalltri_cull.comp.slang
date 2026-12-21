// PERF-TREES S5 small-triangle filter (gate MC2_TREE_SMALLTRI_CULL, default off). One workgroup per type run. For a run whose packets carry a
// triangle table (tree LOD0/LOD1, built at geometry upload), it finds the run's nearest instance, turns the size key of each triangle (sqrt of twice
// its area) into pixels there, and shortens every indirect command of the run to the triangles that can still cover a pixel's worth of area. The table is sorted by
// that bound, descending, within each packet (the island reorders its own copy of the index buffer the same way), so the surviving triangles are
// a prefix: the pass only rewrites indexCount, with a binary search per command. No per-triangle work, no scratch index buffer.
// A triangle is dropped when its bound is under kMinPx at the NEAREST instance, so it is under kMinPx at every instance of the run; the result
// depends only on the camera, the instance transforms and the mesh, so it cannot flicker frame to frame.
// Table layout (uint2 per triangle, indexed by firstIndex / 3 + t): x = float bits of the size key sqrt(2 * model-space area), rounded up to a quarter octave, y = 0 except in a packet's first slot: bits 0..23 packet triangle count, bits 24..31 packet radius coded q = ceil(255 * sqrt(r / 1024)) (255 = does not fit).

#include "include/color_frame_ubo_vk.slang"
#include "../include/gpu_abi_static_prop_instance.gen.slang"
#include "../include/axis.slang"

struct FilterPC {
    float viewW;
    float viewH;
    float minPx;
    uint hzbEnabled;
};

[[vk::push_constant]]
FilterPC pc;

[[vk::binding(1, 0)]]
StructuredBuffer<GpuStaticPropInstance> uInstances;
[[vk::binding(9, 0)]]
StructuredBuffer<uint> uHzb;

struct PropRun { uint4 a; uint4 b; uint4 c; uint4 d; uint4 e; };
[[vk::binding(16, 0)]]
StructuredBuffer<PropRun> uRuns;
// Words 0..7 are the list draw counts; VkDrawIndexedIndirectCommand i is words 8+5i..12+5i {indexCount, instanceCount, firstIndex, baseVertex, firstInstance}.
[[vk::binding(18, 0)]]
RWStructuredBuffer<uint> uCmds;
[[vk::binding(19, 0)]]
StructuredBuffer<uint2> uTable;

groupshared float sW[64];
groupshared float sS[64];

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID)
{
    const PropRun run = uRuns[groupId.x];
    const uint first = run.a.x;
    const uint count = run.a.y;
    const uint lid = threadId.x;
    const uint2 ranges[8] = { uint2(run.a.z, run.a.w), uint2(run.b.x, run.b.y), uint2(run.b.z, run.b.w),
                              uint2(run.c.x, run.c.y), uint2(run.c.z, run.c.w), uint2(run.d.x, run.d.y),
                              uint2(run.d.z, run.d.w), uint2(run.e.x, run.e.y) };

    // The run's visible instances (the HZB pass's words; a frustum test with margin when HZB is off) bound the pixel size of every triangle:
    // a model-space edge e spans at most e * scale * k / (w - R * scale) pixels, with w the smallest origin depth, scale the largest instance
    // scale and R the packet radius (read per command below), so reduce the two terms separately and combine them per packet.
    const float4x4 wc = transpose(uFrame.worldToClipGL);
    const float k = max(0.5 * pc.viewW * length(wc[0].xyz), 0.5 * pc.viewH * length(wc[1].xyz));
    float minW = 3.4e38, maxScale = 0.0;
    for (uint i = lid; i < count; i += 64u) {
        const GpuStaticPropInstance inst = uInstances[uFrame.instBase + first + i];
        const float3 world = mc2ToRender(float3(inst.modelMatrix[0][3], inst.modelMatrix[1][3], inst.modelMatrix[2][3]));
        const float4 clip = float4(dot(wc[0], float4(world, 1.0)), dot(wc[1], float4(world, 1.0)), 0.0, dot(wc[3], float4(world, 1.0)));
        const bool visible = pc.hzbEnabled != 0u ? uHzb[1u + first + i] != 0u
                                                 : (clip.w > 0.0 && abs(clip.x) <= 1.3 * clip.w && abs(clip.y) <= 1.3 * clip.w);
        if (!visible) continue;
        const float scale = max(length(float3(inst.modelMatrix[0][0], inst.modelMatrix[1][0], inst.modelMatrix[2][0])),
                                max(length(float3(inst.modelMatrix[0][1], inst.modelMatrix[1][1], inst.modelMatrix[2][1])),
                                    length(float3(inst.modelMatrix[0][2], inst.modelMatrix[1][2], inst.modelMatrix[2][2]))));
        minW = min(minW, clip.w);
        maxScale = max(maxScale, scale);
    }
    sW[lid] = minW;
    sS[lid] = maxScale;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 32u; s > 0u; s >>= 1u) {
        if (lid < s) { sW[lid] = min(sW[lid], sW[lid + s]); sS[lid] = max(sS[lid], sS[lid + s]); }
        GroupMemoryBarrierWithGroupSync();
    }
    const float runW = sW[0];
    const float runScale = sS[0];
    const bool anyVisible = runScale > 0.0;

    for (uint list = 0u; list < 8u; ++list) {
        for (uint c = lid; c < ranges[list].y; c += 64u) {
            const uint word = 8u + (ranges[list].x + c) * 5u;
            const uint2 head = uTable[uCmds[word + 2u] / 3u];
            const uint tris = head.y & 0xffffffu;
            if (tris == 0u) continue;
            uint kept = tris;
            if (anyVisible) {
                const float qr = float(head.y >> 24u) * (1.0 / 255.0);
                const float radius = 1024.0 * qr * qr;
                // A packet whose radius does not fit the 8 bits, or that reaches the near plane, keeps every triangle.
                const float depth = runW - radius * runScale;
                if (head.y >> 24u != 255u && depth > 1e-3) {
                    const float thr = pc.minPx * depth / (runScale * k);   // model-space edge under which a triangle is under minPx pixels everywhere
                    const uint baseSlot = uCmds[word + 2u] / 3u;
                    uint lo = 0u, hi = tris;
                    while (lo < hi) {   // descending edges: the first slot under thr ends the kept prefix
                        const uint mid = (lo + hi) >> 1u;
                        if (asfloat(uTable[baseSlot + mid].x) >= thr) lo = mid + 1u; else hi = mid;
                    }
                    kept = lo;
                }
            }
            uCmds[word] = kept * 3u;
        }
    }
}
