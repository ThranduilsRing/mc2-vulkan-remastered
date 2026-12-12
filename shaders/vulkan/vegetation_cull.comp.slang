// slang-profile: spirv_1_3
// Vegetation GPU cull: one workgroup per region. Region sphere vs frustum planes and MC2_VEG_MAX_DIST, then the per-instance
// planes, block visibility, distance fade and screen-size density thinning. Survivors are counted per region (subgroupAdd, one
// LDS atomic per wave). The last workgroup to finish (done counter in args[10]) runs the exclusive prefix over the counts and writes
// the indirect draw arguments, so there is no separate one-workgroup scan pass. Cutout depth makes visibility independent of
// population order.
// Native Slang port of vegetation_cull.comp -- interface preserved exactly (64 threads,
// set 0 bindings 0..3/5..10 via vegetation_cull_common.slang, subgroup reduce+elect) --
// see SLANG-CONVERT batch 07. GLSL barrier() is GroupMemoryBarrierWithGroupSync();
// memoryBarrierBuffer() is DeviceMemoryBarrier(); the device-scope acquire-release
// atomicAdd on args[10] is InterlockedAdd between the same device barriers (slangc has
// no scoped-semantics spelling; the barriers carry the ordering, batch-06 precedent).
// subgroupInclusiveAdd has no slangc name: the per-lane partials go through shared
// memory (exact integer ranks, no shuffle capability -- WaveReadLaneAt would add
// GroupNonUniformShuffle, which neither the baseline nor the warm gate carries).
#include "include/vegetation_cull_common.slang"
groupshared uint s_count;
groupshared uint s_last;
groupshared uint s_sub[64];
groupshared uint s_incl[64];   // per-lane partial sums for the inclusive subgroup scan
// Retention: this pass never touches dense (binding 7, written by vegetation_compact),
// but glslang keeps it in the module and the C++ layout binds the full set for every
// pass. Name it through an exact identity -- (x < x) is false for every float including
// NaN, so keep is always 1.0 and multiplying the args word by it cannot change a value
// (batch-04/05/06 convention). Length-guarded element-0 load, in bounds.
float vegCullKeepUnused()
{
    uint n7, s7;
    dense.GetDimensions(n7, s7);
    float e = n7 > 0u ? float(dense[0]) : 0.0;
    return (e < e) ? 0.0 : 1.0;
}
[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    // Indirect dispatch: one workgroup per VISIBLE region (vegetation_region), w indexes visList.
    uint w = gid.x, visible = args[12];
    uint lid = gtid.x;
    VegRegion R = region[visList[w]];
    bool force = P.flags.x != 0u;
    if (lid == 0u) s_count = 0u;
    GroupMemoryBarrierWithGroupSync();
    uint localCount = 0u;
    for (uint id = R.first + lid; id < R.last; id += 64u) {
        if (survives(unpackVegetation(inst[id]), force)) {
            // Adjacent regions and lanes may share words; false bits were cleared by the host.
            uint ignored;
            InterlockedOr(surviveBits[id >> 5u], 1u << (id & 31u), ignored);
            ++localCount;
        }
    }
    uint waveSum = WaveActiveSum(localCount);
    if (WaveIsFirstLane()) { uint ignored; InterlockedAdd(s_count, waveSum, ignored); }
    GroupMemoryBarrierWithGroupSync();
    if (lid == 0u) {
        counts[w] = s_count;
        DeviceMemoryBarrier();
        uint arrived;
        InterlockedAdd(args[10], 1u, arrived);
        s_last = arrived == visible - 1u ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (s_last == 0u) return;
    DeviceMemoryBarrier();
    // Last workgroup: exclusive prefix over the visible regions' survivor counts, then the indirect draw arguments.
    uint regions = visible;
    uint per = (regions + 63u) / 64u, start = min(lid * per, regions), stop = min(start + per, regions);
    uint sum = 0u;
    for (uint i = start; i < stop; ++i) sum += counts[i];
    uint lane = WaveGetLaneIndex();
    uint subgroupBase = lid - lane;
    s_incl[lid] = sum;
    GroupMemoryBarrierWithGroupSync();
    uint incl = sum;
    for (uint l = 0u; l < lane; ++l) incl += s_incl[subgroupBase + l];
    uint tot = WaveActiveSum(sum);
    uint subgroupId = vegSubgroupId(lid);
    if (WaveIsFirstLane()) s_sub[subgroupId] = tot;
    GroupMemoryBarrierWithGroupSync();
    uint base = 0u, total = 0u;
    uint numSubgroups = vegNumSubgroups(64u);
    for (uint s = 0u; s < numSubgroups; ++s) { uint t = s_sub[s]; if (s < subgroupId) base += t; total += t; }
    uint run = base + incl - sum, cap = P.flags.w, drawn = min(total, cap);
    // Over the visible cap every region keeps the same fraction of its survivors (compact keeps the lowest fixed per-instance priorities), so the cap thins
    // the whole view instead of dropping the regions that come last in population order. offsets[] become scaled starts.
    float ratio = total > cap ? float(cap) / float(total) : 1.0;
    for (uint i = start; i < stop; ++i) { offsets[i] = total > cap ? min(uint(float(run) * ratio), cap) : run; run += counts[i]; }
    if (lid == 0u) {
        float keep = vegCullKeepUnused();
        // The vegetation card is two instanced eight-vertex strips (first vertex 0 and 8).
        args[0] = uint(float(8u) * keep); args[1] = drawn; args[2] = 0u; args[3] = 0u;
        args[4] = 8u; args[5] = drawn; args[6] = 8u; args[7] = 0u;
        args[8] = drawn;
        args[9] = total;    // unclamped survivors, read back for the once-per-run cap log
        args[10] = 0u;      // re-arm the done counter for the next frame
    }
}
