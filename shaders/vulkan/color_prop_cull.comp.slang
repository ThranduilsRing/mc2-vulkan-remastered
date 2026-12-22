// GPU-driven static-prop compaction. One workgroup per type run (a run of instances sharing a typeID in the
// frame's instance feed). It keeps the instances the HZB pass left visible (all of them when HZB is off),
// writes their slot numbers in order into compact[first + k] (the run's own slot range, so no cross-run
// counter exists), and writes the surviving count into instanceCount of every indirect command of the run
// (one command per packet per draw list: opaque core, alpha core, fringe, late fringe, each single- and double-sided). The vertex shader reads
// compact[gl_InstanceIndex]. Ordered: a prefix scan, not atomics, so the draw order and the depth-test
// outcome are identical to the old uncompacted draw.
// Native Slang port of color_prop_cull.comp -- interface preserved exactly (64 threads, push
// constants, set 0 bindings 9/16/17/18) -- see SLANG-CONVERT batch 06. The HZB visibility block
// (culled word 0, visible[] from word 1) is one StructuredBuffer<uint> indexed at word 1 + slot,
// the vk_actor_cull.comp.slang result[] spelling for a counter-plus-array block.

struct CullPC {
    uint hzbEnabled;
};

[[vk::push_constant]]
CullPC pc;

// The HZB pass's visibility words, indexed by instance slot; a placeholder buffer is bound when HZB is off.
[[vk::binding(9, 0)]]
StructuredBuffer<uint> uHzb;

// 8 lists, each {start, n} indexing the command array: opaque, opaque double-sided, core, core double-sided, fringe, fringe double-sided,
// late, late double-sided. a = {first, count, r0}, b = {r1, r2}, c = {r3, r4}, d = {r5, r6}, e = {r7, typeId, hasLeaves}.
struct PropRun { uint4 a; uint4 b; uint4 c; uint4 d; uint4 e; };
[[vk::binding(16, 0)]]
StructuredBuffer<PropRun> uRuns;
[[vk::binding(17, 0)]]
RWStructuredBuffer<uint> uCompact;
// Words 0..7 are the eight list draw counts (CPU-written); VkDrawIndexedIndirectCommand i is words 8+5i..12+5i
// {indexCount, instanceCount, firstIndex, baseVertex, firstInstance}.
[[vk::binding(18, 0)]]
RWStructuredBuffer<uint> uCmds;

groupshared uint sScan[64];

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID)
{
    const PropRun run = uRuns[groupId.x];
    const uint first = run.a.x;
    const uint count = run.a.y;
    const uint lid = threadId.x;
    uint base = 0u;
    for (uint off = 0u; off < count; off += 64u) {
        const uint k = off + lid;
        uint flag = 0u;
        if (k < count) flag = (pc.hzbEnabled == 0u || uHzb[1u + first + k] != 0u) ? 1u : 0u;
        sScan[lid] = flag;
        GroupMemoryBarrierWithGroupSync();
        for (uint d = 1u; d < 64u; d <<= 1u) {
            const uint v = lid >= d ? sScan[lid - d] : 0u;
            GroupMemoryBarrierWithGroupSync();
            sScan[lid] += v;
            GroupMemoryBarrierWithGroupSync();
        }
        if (flag != 0u) uCompact[first + base + sScan[lid] - 1u] = first + k;
        const uint total = sScan[63];
        GroupMemoryBarrierWithGroupSync();
        base += total;
    }
    const uint2 ranges[8] = { uint2(run.a.z, run.a.w), uint2(run.b.x, run.b.y), uint2(run.b.z, run.b.w),
                              uint2(run.c.x, run.c.y), uint2(run.c.z, run.c.w), uint2(run.d.x, run.d.y),
                              uint2(run.d.z, run.d.w), uint2(run.e.x, run.e.y) };
    for (uint list = 0u; list < 8u; ++list) {
        for (uint c = lid; c < ranges[list].y; c += 64u) uCmds[8u + (ranges[list].x + c) * 5u + 1u] = base;
    }
}
