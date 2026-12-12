// Static shadow bake, resolve. Two steps over one tile, picked by uP.mode.x:
//   0: blur the blocker distance horizontally (Gaussian, weighted by where blockers were found), one 40x8 LDS strip per 8x8 block;
//   1: per 8x8 block of the mask (the region minus its apron): blur it vertically from an LDS strip, fade the prop shadow by it
//      (opacity = 1 - strength * ramp: a long shadow fades as a whole, its interior never goes hollow), take the min with the terrain
//      self-shadow, hold that in LDS with a one-texel halo, and write its 3x3 tent as R8 into the staging words the tile copy reads.
//      (This one pass replaces the old combine and tent passes and the u_combined round trip.)
// Native Slang port of shadow_bake_resolve.comp -- interface preserved exactly (8x8 workgroup,
// set 0 bindings 0..9 via shadow_bake_common.slang, same LDS strips) -- see SLANG-CONVERT batch 05.

#include "include/shadow_bake_common.slang"

static const int kBlurRadius = 16;
// exp(-k^2 / (2 * 7^2)) for k = 0..16
static const float kGauss[17] = { 1.0, 0.989847803, 0.960005441, 0.912254077, 0.849365817, 0.774837429, 0.692569324, 0.60653066, 0.520450121,
                                  0.437564738, 0.360447789, 0.290923807, 0.230066299, 0.17826398, 0.135335283, 0.1006689, 0.0733696514 };

groupshared float2 sStrip[8 * 40];    // mode 0: 8 rows x (8 + 2 * 16) columns of (distance x weight, weight)
groupshared float2 sBlur[42 * 10];    // mode 1: (8 + 2 halo + 32 blur) rows x 10 columns of the horizontally blurred pair
groupshared float sComb[100];         // mode 1: the combined visibility over the 8x8 block plus a one-texel halo
groupshared uint sByte[64];

// Retention: this pass never reads u_windowDepth (1), u_windowCompare (2), uH (3) or u_combined (7),
// but glslang keeps all ten common bindings in the module and the C++ layout binds all ten for every
// pass. Name them through an exact identity -- (x < x) is false for every float including NaN, so
// keep is always 1.0 and multiplying an output by it cannot change a texel (the legacy_shape
// batch-04 convention; docs/shaders-slang.md). Loads sit at texel (0,0) / element 0, in bounds.
float bakeResolveKeepUnused()
{
    float a = u_windowDepth.Load(int3(0, 0, 0)).x;
    float b = u_windowCompare.SampleCmpLevelZero(float2(0.0, 0.0), 0.0);
    float c = uH[0];
    float d = u_combined[int2(0, 0)];
    return (a < a || b < b || c < c || d < d) ? 0.0 : 1.0;
}

void blurH(int n, uint3 groupID, uint3 threadID, uint lane)
{
    const int2 g0 = int2(groupID.xy) * 8;
    const uint id = lane;
    for (uint i = id; i < 320u; i += 64u) {
        const int row = int(i) / 40, col = int(i) % 40;
        const float4 p = u_props[int2(clamp(g0.x + col - kBlurRadius, 0, n - 1), min(g0.y + row, n - 1))];
        sStrip[i] = float2(p.y * p.z, p.z);
    }
    GroupMemoryBarrierWithGroupSync();
    const int2 t = g0 + int2(threadID.xy);
    if (t.x >= n || t.y >= n) return;
    const int base = int(threadID.y) * 40 + int(threadID.x) + kBlurRadius;
    float2 acc = float2(0.0, 0.0);
    for (int k = -kBlurRadius; k <= kBlurRadius; ++k)
        acc += kGauss[abs(k)] * sStrip[base + k];
    u_blur[t] = float4(acc * bakeResolveKeepUnused(), 0.0, 0.0);
}

void fused(int n, uint3 groupID, uint3 threadID, uint lane)
{
    const int apron = uB.regionInfo.w;
    const int tile = n - 2 * apron;
    const int2 o = int2(apron, apron) + int2(groupID.xy) * 8;   // this group's first texel, in region coordinates
    const uint id = lane;
    for (uint i = id; i < 420u; i += 64u) {
        const int row = int(i) / 10, col = int(i) % 10;
        sBlur[i] = u_blur[int2(clamp(o.x - 1 + col, 0, n - 1), clamp(o.y - 1 - kBlurRadius + row, 0, n - 1))].xy;
    }
    GroupMemoryBarrierWithGroupSync();
    float keep = bakeResolveKeepUnused();
    for (uint i = id; i < 100u; i += 64u) {
        const int dy = int(i) / 10, dx = int(i) % 10;
        float2 acc = float2(0.0, 0.0);
        for (int k = -kBlurRadius; k <= kBlurRadius; ++k)
            acc += kGauss[abs(k)] * sBlur[(dy + kBlurRadius + k) * 10 + dx];
        const int2 t = clamp(o + int2(dx - 1, dy - 1), int2(0, 0), int2(n - 1, n - 1));
        float dist = acc.y > 1e-4 ? acc.x / acc.y : 0.0;
        // Linear in blocker distance, continuous from contact: a building's short shadow fades toward its tip like a tree's long one (squared left it at ~3%).
        float ramp = clamp((dist - uB.fade.x) / max(uB.fade.y - uB.fade.x, 1.0), 0.0, 1.0);
        float opacity = 1.0 - uB.fade.z * ramp;
        float props = lerp(1.0, u_props[t].x, opacity);
        sComb[i] = min(props, u_terrain[t]) * keep;
    }
    GroupMemoryBarrierWithGroupSync();
    const int lx = int(threadID.x), ly = int(threadID.y);
    float acc = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            acc += float((2 - abs(x)) * (2 - abs(y))) * sComb[(ly + 1 + y) * 10 + (lx + 1 + x)];
    sByte[id] = uint(clamp(acc / 16.0, 0.0, 1.0) * 255.0 + 0.5);
    GroupMemoryBarrierWithGroupSync();
    if (lx < 2) {
        // Four horizontally adjacent texels of the tile pack into one word.
        uint word = 0u;
        for (int i = 0; i < 4; ++i) word |= sByte[ly * 8 + lx * 4 + i] << (8u * uint(i));
        const int2 q = int2(groupID.xy) * 8 + int2(lx * 4, ly);
        uM[(q.y * tile + q.x) / 4] = word;
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 groupID : SV_GroupID, uint3 threadID : SV_GroupThreadID, uint lane : SV_GroupIndex)
{
    const int n = uB.regionInfo.x;
    if (uP.mode.x == 0) blurH(n, groupID, threadID, lane);
    else fused(n, groupID, threadID, lane);
}
