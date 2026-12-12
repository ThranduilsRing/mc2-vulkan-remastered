// slang-profile: spirv_1_3
// Vegetation GPU cull, level 1: region sphere vs frustum planes and MC2_VEG_MAX_DIST in ONE workgroup. Visible regions are
// ballot-compacted (region order preserved) into visList[]; args[12..14] become the indirect dispatch the per-region cull and
// compact passes run over, so the 12k mostly-culled regions never launch a workgroup. The draw arguments are reset to an empty draw
// here; the cull pass overwrites them when at least one region is visible.
// Native Slang port of vegetation_region.comp -- interface preserved exactly (128 threads,
// set 0 bindings 0..3/5..10 via vegetation_cull_common.slang, subgroup ballot) -- see
// SLANG-CONVERT batch 07. GLSL barrier() is GroupMemoryBarrierWithGroupSync(); the ballot
// spellings live in vegetation_cull_common.slang.
#include "include/vegetation_cull_common.slang"
groupshared uint s_bin[128];      // this chunk's region bins (0xffffffff = not visible)
groupshared uint s_start[128];    // first write position per distance bin
groupshared uint s_reg[128];      // this chunk's visible regions, compacted in lane order
groupshared uint s_sub[128];      // visible count per subgroup
// Retention: this pass reads only region/P/visList/args, but glslang keeps every
// vegetation_cull_common binding in the module (the C++ layout binds the full set for
// all three cull passes). Name the rest through an exact identity -- (x < x) is false
// for every float including NaN, so keep is always 1.0 and multiplying the (small,
// float-exact) args words by it cannot change a value (batch-04/05/06 convention).
// Loads are length-guarded element-0 reads, in bounds for every population state.
float vegRegionKeepUnused()
{
    uint n1, s1, n2, s2, n5, s5, n6, s6, n7, s7, n10, s10;
    blockVis.GetDimensions(n1, s1);
    inst.GetDimensions(n2, s2);
    counts.GetDimensions(n5, s5);
    offsets.GetDimensions(n6, s6);
    dense.GetDimensions(n7, s7);
    surviveBits.GetDimensions(n10, s10);
    float a = n1 > 0u ? float(blockVis[0]) : 0.0;
    float b = n2 > 0u ? inst[0].xy.x : 0.0;
    float c = n5 > 0u ? float(counts[0]) : 0.0;
    float d = n6 > 0u ? float(offsets[0]) : 0.0;
    float e = n7 > 0u ? float(dense[0]) : 0.0;
    float f = n10 > 0u ? float(surviveBits[0]) : 0.0;
    return (a < a || b < b || c < c || d < d || e < e || f < f) ? 0.0 : 1.0;
}
// Visible regions are written NEAR TO FAR (128 bins, finer near the camera, stable region order inside a bin): the depth pre-pass (GREATER)
// then rejects far overdraw at the early depth test. The result (nearest cutout wins) is order independent, counts[]/offsets[] are
// indexed by position in visList, so only the draw order changes. Deterministic: no atomics decide the order.
uint regionBin(uint r, bool force) {
    VegRegion R = region[r];
    float d = distance(R.sphere.xyz, P.cam.xyz);
    if (!force) {
        bool outside = false;
        for (int k = 0; k < 4; ++k)
            if (P.plane[k].x * R.sphere.x + P.plane[k].y * R.sphere.y + P.plane[k].z * R.sphere.z + P.plane[k].w < -R.sphere.w * P.planeLen[k]) outside = true;
        // Mixed regions must reach the grass endpoint; per-instance LOD retains the woody range.
        if (outside || d > 12.0 * P.cam.w + R.sphere.w) return 0xffffffffu;
    }
    return min(127u, uint(sqrt(clamp(d / (12.0 * P.cam.w + 1.0), 0.0, 1.0)) * 128.0));
}
[shader("compute")]
[numthreads(128, 1, 1)]
void main(uint3 gtid : SV_GroupThreadID)
{
    uint lid = gtid.x, regions = P.counts.x;
    bool force = P.flags.x != 0u;
    s_start[lid] = 0u;
    GroupMemoryBarrierWithGroupSync();
    // Pass 1: histogram of bins (shared atomics; only the counts, not the order, come from them).
    for (uint c = 0u; c < regions; c += 128u) {
        uint r = c + lid;
        if (r < regions) { uint bn = regionBin(r, force); if (bn != 0xffffffffu) { uint slot; InterlockedAdd(s_start[bn], 1u, slot); } }
    }
    GroupMemoryBarrierWithGroupSync();
    // Exclusive prefix over the 128 bins, one thread per bin via a serial scan of the shared counts by thread 0.
    if (lid == 0u) {
        uint run = 0u;
        for (uint i = 0u; i < 128u; ++i) { uint t = s_start[i]; s_start[i] = run; run += t; }
        s_bin[0] = run;
    }
    GroupMemoryBarrierWithGroupSync();
    uint base = s_bin[0];
    GroupMemoryBarrierWithGroupSync();
    // Pass 2: placement. Slots are unique (each visible region gets exactly one slot in its bin); only the ORDER within a bin is at stake:
    // it follows chunk order, and within a chunk the ballot/subgroup compaction order, which the spec does not pin, so treat in-bin order as
    // implementation-defined and never depend on it.
    // Each chunk's visible regions are ballot-compacted into s_bin/s_reg, then thread lid (the owner of bin lid) walks only
    // the visible entries and appends its bin's regions, without a 128-wide scan per chunk.
    uint pos = s_start[lid];
    uint subgroupId = vegSubgroupId(lid);
    uint numSubgroups = vegNumSubgroups(128u);
    uint lane = WaveGetLaneIndex();
    for (uint c = 0u; c < regions; c += 128u) {
        uint r = c + lid;
        uint bn = r < regions ? regionBin(r, force) : 0xffffffffu;
        bool vis = bn != 0xffffffffu;
        uint4 ballot = WaveActiveBallot(vis);
        if (WaveIsFirstLane()) s_sub[subgroupId] = vegBallotCount(ballot);
        GroupMemoryBarrierWithGroupSync();
        uint before = 0u, chunk = 0u;
        for (uint s = 0u; s < numSubgroups; ++s) { uint t = s_sub[s]; if (s < subgroupId) before += t; chunk += t; }
        if (vis) { uint k = before + vegBallotExclusive(ballot, lane); s_bin[k] = bn; s_reg[k] = r; }
        GroupMemoryBarrierWithGroupSync();
        for (uint k = 0u; k < chunk; ++k)
            if (s_bin[k] == lid) visList[pos++] = s_reg[k];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lid == 0u) {
        float keep = vegRegionKeepUnused();
        args[0] = uint(float(8u) * keep); args[1] = 0u; args[2] = 0u; args[3] = 0u;
        args[4] = 8u; args[5] = 0u; args[6] = 8u; args[7] = 0u;
        args[8] = 0u; args[9] = 0u; args[10] = 0u;
        // VkDispatchIndirectCommand at byte 48; x is also the visible region count read by cull and compact. 65535 is the guaranteed
        // maxComputeWorkGroupCount[0]; the host refuses a population with more regions than that.
        args[12] = min(base, 65535u); args[13] = 1u; args[14] = 1u;
    }
}
