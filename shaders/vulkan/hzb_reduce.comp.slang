// Reverse-Z HZB pyramid build in ONE compute dispatch (replaces one render pass per level).
// Level L (L >= 1) texel (x,y) holds the farthest (min) depth of its exact ceil-ladder tile of scene depth: the 2^L x 2^L block
// at (x,y)<<L, clamped to the depth extent. min is exact and associative, so any reduction order yields the same bits as the
// per-level 2x2 chain it replaces. Level 0 has no image (the cull floors its lod at 1).
//
// Phase 1: every 64x64 depth tile is reduced by one 256-thread group into levels 1..6 (level 6 = one texel per group).
// Phase 2: the LAST group to finish (global atomic counter) reduces level 6 down to the 1x1 level.
// Native Slang port of hzb_reduce.comp -- interface preserved exactly (16x16 workgroup, set 0
// bindings 0/1/2, push constants) -- see SLANG-CONVERT batch 06. GLSL memoryBarrier() (device
// scope) keeps the full GLSL storage mask; barrier() is GroupMemoryBarrierWithGroupSync().

[[vk::binding(0, 0)]]
Sampler2D<float4> uDepth;
// Slot i is level i (slot 0 unused). Constant indices only: dynamic image-array indexing is not an enabled device feature.
[[vk::image_format("r32f")]]
[[vk::binding(1, 0)]]
globallycoherent RWTexture2D<float> uLevel[16];
[[vk::binding(2, 0)]]
globallycoherent RWStructuredBuffer<uint> uCounter;   // Counter.doneGroups at word 0 (GLSL std430 block, 4 bytes)

struct Params {
    int2  depthSize;   // level-0 extent
    uint  levels;      // mip count: levels 1..levels-1 exist
    uint  groupCount;
};

[[vk::push_constant]]
Params params;

groupshared float tile[16][16];   // level 2 of this group's 64x64 tile
groupshared float tile3[8][8];
groupshared float tile4[4][4];
groupshared float tile5[2][2];
groupshared uint lastGroup;

int2 levelSize(uint lvl) {
    int2 s = (params.depthSize + ((1 << int(lvl)) - 1)) >> int(lvl);
    return max(s, int2(1, 1));
}

void storeLevel(uint lvl, int2 p, float v) {
    switch (lvl) {
        case 1u:  uLevel[1][uint2(p)] = v; break;
        case 2u:  uLevel[2][uint2(p)] = v; break;
        case 3u:  uLevel[3][uint2(p)] = v; break;
        case 4u:  uLevel[4][uint2(p)] = v; break;
        case 5u:  uLevel[5][uint2(p)] = v; break;
        case 6u:  uLevel[6][uint2(p)] = v; break;
        case 7u:  uLevel[7][uint2(p)] = v; break;
        case 8u:  uLevel[8][uint2(p)] = v; break;
        case 9u:  uLevel[9][uint2(p)] = v; break;
        case 10u: uLevel[10][uint2(p)] = v; break;
        case 11u: uLevel[11][uint2(p)] = v; break;
        case 12u: uLevel[12][uint2(p)] = v; break;
        case 13u: uLevel[13][uint2(p)] = v; break;
        case 14u: uLevel[14][uint2(p)] = v; break;
        default:  uLevel[15][uint2(p)] = v; break;
    }
}

float loadLevel(uint lvl, int2 p) {
    switch (lvl) {
        case 1u:  return uLevel[1][uint2(p)];
        case 2u:  return uLevel[2][uint2(p)];
        case 3u:  return uLevel[3][uint2(p)];
        case 4u:  return uLevel[4][uint2(p)];
        case 5u:  return uLevel[5][uint2(p)];
        case 6u:  return uLevel[6][uint2(p)];
        case 7u:  return uLevel[7][uint2(p)];
        case 8u:  return uLevel[8][uint2(p)];
        case 9u:  return uLevel[9][uint2(p)];
        case 10u: return uLevel[10][uint2(p)];
        case 11u: return uLevel[11][uint2(p)];
        case 12u: return uLevel[12][uint2(p)];
        case 13u: return uLevel[13][uint2(p)];
        case 14u: return uLevel[14][uint2(p)];
        default:  return uLevel[15][uint2(p)];
    }
}

// Store only texels that exist at this level.
void storeIfInside(uint lvl, int2 p, float v) {
    int2 sz = levelSize(lvl);
    if (lvl < params.levels && p.x < sz.x && p.y < sz.y) storeLevel(lvl, p, v);
}

float depthAt(int2 p) {
    return uDepth.Load(int3(min(p, params.depthSize - 1), 0)).r;
}

void deviceBarrier() {
    uint device = 1u, allMemory = 0xd48u; // AcquireRelease | Uniform | Workgroup | AtomicCounter | Image
    spirv_asm { OpMemoryBarrier $device $allMemory };
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 groupThreadId : SV_GroupThreadID, uint3 groupId : SV_GroupID, uint tid : SV_GroupIndex)
{
    const uint2 t = groupThreadId.xy;
    const int2 group = int2(groupId.xy);

    // Phase 1. Each thread owns a 4x4 depth block: four level-1 texels and one level-2 texel.
    {
        const int2 d0 = group * 64 + int2(t) * 4;
        float l1[2][2];
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const int2 b = d0 + int2(i, j) * 2;
                float v = depthAt(b);
                v = min(v, depthAt(b + int2(1, 0)));
                v = min(v, depthAt(b + int2(0, 1)));
                v = min(v, depthAt(b + int2(1, 1)));
                l1[j][i] = v;
                storeIfInside(1u, (b >> 1), v);
            }
        const float l2 = min(min(l1[0][0], l1[0][1]), min(l1[1][0], l1[1][1]));
        storeIfInside(2u, group * 16 + int2(t), l2);
        tile[t.y][t.x] = l2;
    }
    GroupMemoryBarrierWithGroupSync();

    if (t.x < 8u && t.y < 8u) {   // level 3
        const float v = min(min(tile[t.y * 2][t.x * 2], tile[t.y * 2][t.x * 2 + 1]),
                            min(tile[t.y * 2 + 1][t.x * 2], tile[t.y * 2 + 1][t.x * 2 + 1]));
        tile3[t.y][t.x] = v;
        storeIfInside(3u, group * 8 + int2(t), v);
    }
    GroupMemoryBarrierWithGroupSync();
    if (t.x < 4u && t.y < 4u) {   // level 4
        const float v = min(min(tile3[t.y * 2][t.x * 2], tile3[t.y * 2][t.x * 2 + 1]),
                            min(tile3[t.y * 2 + 1][t.x * 2], tile3[t.y * 2 + 1][t.x * 2 + 1]));
        tile4[t.y][t.x] = v;
        storeIfInside(4u, group * 4 + int2(t), v);
    }
    GroupMemoryBarrierWithGroupSync();
    if (t.x < 2u && t.y < 2u) {   // level 5
        const float v = min(min(tile4[t.y * 2][t.x * 2], tile4[t.y * 2][t.x * 2 + 1]),
                            min(tile4[t.y * 2 + 1][t.x * 2], tile4[t.y * 2 + 1][t.x * 2 + 1]));
        tile5[t.y][t.x] = v;
        storeIfInside(5u, group * 2 + int2(t), v);
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid == 0u) {   // level 6: one texel per group
        const float v = min(min(tile5[0][0], tile5[0][1]), min(tile5[1][0], tile5[1][1]));
        storeIfInside(6u, group, v);
    }

    // Phase 2 hand-off: the last group to arrive owns the levels above 6. Every group's level-6 texel is published first.
    if (params.levels <= 7u) return;
    deviceBarrier();
    GroupMemoryBarrierWithGroupSync();
    if (tid == 0u) {
        uint arrived;
        InterlockedAdd(uCounter[0], 1u, arrived);
        lastGroup = (arrived == params.groupCount - 1u) ? 1u : 0u;
        if (lastGroup == 1u) uCounter[0] = 0u;   // ready for the next frame
    }
    GroupMemoryBarrierWithGroupSync();
    if (lastGroup == 0u) return;
    deviceBarrier();

    for (uint lvl = 7u; lvl < params.levels; ++lvl) {
        const int2 dst = levelSize(lvl);
        const int2 srcHi = levelSize(lvl - 1u) - 1;
        const int n = dst.x * dst.y;
        for (int i = int(tid); i < n; i += 256) {
            const int2 p = int2(i % dst.x, i / dst.x);
            const int2 s = p * 2;
            float v = loadLevel(lvl - 1u, min(s, srcHi));
            v = min(v, loadLevel(lvl - 1u, min(s + int2(1, 0), srcHi)));
            v = min(v, loadLevel(lvl - 1u, min(s + int2(0, 1), srcHi)));
            v = min(v, loadLevel(lvl - 1u, min(s + int2(1, 1), srcHi)));
            storeLevel(lvl, p, v);
        }
        deviceBarrier();
        GroupMemoryBarrierWithGroupSync();
    }
}
