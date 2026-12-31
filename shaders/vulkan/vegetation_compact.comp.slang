// slang-profile: spirv_1_3
// Read the cull pass's cached survivor bits after the prefix sum. Population
// order and the dense output's fixed cap are unchanged.
// The region writes only its own slot range [offsets[r], next start): under the visible
// cap the scan scaled those ranges, so the region keeps the survivors with the lowest fixed
// per-instance hash priority (stable under small camera moves), and a cull/compact disagreement can never
// spill into the next region's slots.
// Native Slang port of vegetation_compact.comp -- interface preserved exactly (64 threads,
// set 0 bindings 0..3/5..10 via vegetation_cull_common.slang, subgroup ballot) -- see
// SLANG-CONVERT batch 07. GLSL inversesqrt is rsqrt (same OpFrsqrt); barrier() is
// GroupMemoryBarrierWithGroupSync().
#include "include/vegetation_cull_common.slang"
groupshared uint s_sub[64];   // per-subgroup kept totals (hash-thinned survivors) for the current 64-instance chunk
// Fixed per-instance priority: independent of the camera, so a tiny move only changes survivors whose priority sits at the
// moving threshold instead of reshuffling the whole region. murmur3 fmix32 avalanche so adjacent ids are uncorrelated.
float keepPriority(uint id) {
    uint h = id;
    h ^= h >> 16u; h *= 0x85ebca6bu; h ^= h >> 13u; h *= 0xc2b2ae35u; h ^= h >> 16u;
    return float(h >> 8u) * (1.0 / 16777216.0);
}
// Conservative root test; the vertex shader retains the exact deformation test.
bool nearFoot(VegInstance i) {
    uint frame = i.atlasFrame;
    uint atlasIdx = (frame & 8u) != 0u ? (frame & 3u) : min(frame & 15u, 7u);
    if (atlasIdx >= 4u || ((frame >> 4u) & 3u) == 3u) return false;
    for (uint k = 0u; k < uint(P.grid.w); ++k) {
        uint base = uint(P.grid.z) + k * 4u;
        float3 foot = asfloat(uint3(blockVis[base], blockVis[base + 1u], blockVis[base + 2u]));
        float reach = vegIsTuft(i, P) ? foot.z * 1.3 + 1.0 : foot.z + max(1.0, foot.z * 0.25);   // as far as each draw bends its plants
        if (length(i.pos.xy - foot.xy) < reach * 1.01 + 0.05) return true;
    }
    return false;
}
[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint lid : SV_GroupIndex)
{
    // Indirect dispatch over the visible regions: w is the position in visList, which also indexes counts[] and offsets[].
    uint w = gid.x;
    if (counts[w] == 0u) return;
    uint start = offsets[w];
    uint end = w + 1u < args[12] ? offsets[w + 1u] : args[8];
    if (end <= start) return;
    uint quota = end - start, n = counts[w];
    VegRegion R = region[visList[w]];
    uint kept = 0u;
    // Under the cap keep the survivors whose fixed priority is below a threshold set ~3 sigma under quota/n, so the kept count
    // almost never exceeds the quota (no sequential cut-off of the tail); unfilled slots take the no-geometry marker below.
    // Uncapped (quota == n) every survivor is kept in order, as before.
    float thr = quota >= n ? 2.0 : float(quota) / float(n) * max(0.5, 1.0 - 3.0 * rsqrt(float(quota)));
    uint subgroupId = vegSubgroupId();
    uint numSubgroups = vegNumSubgroups();
    uint lane = WaveGetLaneIndex();
    for (uint c = R.first; c < R.last; c += 64u) {
        uint id = c + lid;
        bool keep = id < R.last && (surviveBits[id >> 5u] & (1u << (id & 31u))) != 0u && keepPriority(id) < thr;
        uint4 ballot = WaveActiveBallot(keep);
        if (WaveIsFirstLane()) s_sub[subgroupId] = vegBallotCount(ballot);
        GroupMemoryBarrierWithGroupSync();
        uint before = 0u, chunk = 0u;
        for (uint s = 0u; s < numSubgroups; ++s) { uint t = s_sub[s]; if (s < subgroupId) before += t; chunk += t; }
        uint r = kept + before + vegBallotExclusive(ballot, lane);   // this survivor's rank among the kept
        if (keep && r < quota)   // rare overshoot only: the highest-index kept drop
            dense[start + r] = id | (nearFoot(unpackVegetation(inst[id])) ? 0x80000000u : 0u);
        kept += chunk;
        GroupMemoryBarrierWithGroupSync();
    }
    // Unfilled slots (kept < quota) get the no-geometry marker the vertex stage skips.
    for (uint r = kept + lid; r < quota; r += 64u) dense[start + r] = 0x7fffffffu;
}
