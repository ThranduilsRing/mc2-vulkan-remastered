// The three finest levels of the wind-wave tiles (512, 256, 128 texels) as an inverse discrete Fourier transform, the same sum as the direct one of
// water_wave_field.comp.slang (include/water_wave_tile.slang says how a wave becomes a cell). Two dispatches, rows then columns:
//   pass 0: a workgroup takes ROWS rows of one level. It works out the cells of all waves once, then for each row gathers the cells that lie in it,
//           transforms them over x and stores the complex result at rg of the level's texels (px, r); it also stores the slope variances (z = what the
//           level no longer shows, w = what it had), the same for every texel of a level and layer;
//   pass 1: a workgroup takes two neighbouring columns px (one read of a cache line serves both), transforms them over y and stores slope x, slope y at rg (b, a stay).
// A row without a wave is written as zeros and not transformed. Both slopes ride in one complex signal: re = x, im = y.
#include "include/water_wave_tile.slang"
[[vk::image_format("rgba16f")]]
[[vk::binding(0, 0)]]
RWTexture2DArray<float4> uLevel[10];   // constant indices only, as in hzb_reduce.comp

struct Params { float4 v[23]; };                      // WaterFsParams (vulkan_water_island.h)
[[vk::binding(1, 0)]] ConstantBuffer<Params> P;
struct Pass { int column; };                          // 0 = rows, 1 = columns
[[vk::push_constant]] Pass PC;
#define WT_TIME (P.v[1].x)                            // f0.x, the shader clock
#define WT_ROW  (P.v[0].w > 1.5 ? 1 : 0)              // fog_color.w, the host's WaveTiles (water_atoll_bake.h): 2 = the atoll sea
#define ROWS 4                                        // rows per workgroup in pass 0 (the host dispatches 224 of them: 128 + 64 + 32)

groupshared float2 gSpec[2 * WT_SIZE];                // pass 1: two columns; pass 0: one row, and from WT_SIZE on the list of the row at hand (two ints per float2)
groupshared int    gTermRC[2 * WT_WAVES];             // the cells of all waves: row << 16 | column, and amplitude, two per wave
groupshared float2 gTermCoef[2 * WT_WAVES];
groupshared int    gCount;
groupshared float2 gTw[128];                         // e^(i pi j / 256), j < 128: the first quarter of the twiddles of the largest stage
float2 twiddle(int b, int lg) {                        // = wtTwiddle(b, lg)
    const int j = (b & ((1 << lg) - 1)) << (8 - lg);
    return j < 128 ? gTw[j] : float2(-gTw[j - 128].y, gTw[j - 128].x);
}
// 15 KiB of the 16 portable: 8 + 2 + 4 + 1

float4 loadLevel(int mip, int3 q) {
    switch (mip) { case 0: return uLevel[0][q]; case 1: return uLevel[1][q]; default: return uLevel[2][q]; }
}
void storeLevel(int mip, int3 q, float4 o) {
    switch (mip) { case 0: uLevel[0][q] = o; break; case 1: uLevel[1][q] = o; break; default: uLevel[2][q] = o; break; }
}
void listSet(int s, int t) { if ((s & 1) == 0) gSpec[WT_SIZE + (s >> 1)].x = asfloat(t); else gSpec[WT_SIZE + (s >> 1)].y = asfloat(t); }
int  listGet(int s) { return asint((s & 1) == 0 ? gSpec[WT_SIZE + (s >> 1)].x : gSpec[WT_SIZE + (s >> 1)].y); }
// size / 2 butterflies per stage for 256 threads, over `cols` signals that stand WT_SIZE apart in gSpec.
void transform(int size, int index, int cols) {
    for (int lg = 0; (1 << lg) < size; ++lg) {
        const int hf = 1 << lg;
        float2 lo0 = float2(0.0), hi0 = float2(0.0), lo1 = float2(0.0), hi1 = float2(0.0);
        int a = 0;
        if (index < size / 2) {
            a = wtLo(index, lg);
            const float2 tw = twiddle(index, lg), u0 = gSpec[a], v0 = wtMul(tw, gSpec[a + hf]);
            lo0 = u0 + v0; hi0 = u0 - v0;
            if (cols > 1) {
                const float2 u1 = gSpec[WT_SIZE + a], v1 = wtMul(tw, gSpec[WT_SIZE + a + hf]);
                lo1 = u1 + v1; hi1 = u1 - v1;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        if (index < size / 2) {
            gSpec[a] = lo0; gSpec[a + hf] = hi0;
            if (cols > 1) { gSpec[WT_SIZE + a] = lo1; gSpec[WT_SIZE + a + hf] = hi1; }
        }
        GroupMemoryBarrierWithGroupSync();
    }
}

[numthreads(256, 1, 1)]
void main(uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    const int i = int(index);
    if (i < 128) gTw[i] = wtTwiddle(i, 8);
    GroupMemoryBarrierWithGroupSync();
    if (PC.column != 0) {
        // group.x counts through the levels: 256 pairs of columns for 512 texels, then 128, then 64.
        int g = int(group.x), mip = 0;
        while (g >= (WT_SIZE >> mip) / 2) { g -= (WT_SIZE >> mip) / 2; ++mip; }
        const int size = WT_SIZE >> mip, layer = int(group.y), bits = 9 - mip;
        // All reads of a thread are asked for before the first is used; the variances are the same in every texel of the level.
        const int c1 = i + 256;
        const int k0 = i < size ? i : 0, k1 = c1 < size ? c1 : 0;
        const float4 l00 = loadLevel(mip, int3(2 * g, k0, layer)), l10 = loadLevel(mip, int3(2 * g + 1, k0, layer));
        const float4 l01 = loadLevel(mip, int3(2 * g, k1, layer)), l11 = loadLevel(mip, int3(2 * g + 1, k1, layer));
        if (i < size) { gSpec[wtRev(i, bits)] = l00.xy; gSpec[WT_SIZE + wtRev(i, bits)] = l10.xy; }
        if (c1 < size) { gSpec[wtRev(c1, bits)] = l01.xy; gSpec[WT_SIZE + wtRev(c1, bits)] = l11.xy; }
        GroupMemoryBarrierWithGroupSync();
        transform(size, i, 2);
        if (i < size) { storeLevel(mip, int3(2 * g, i, layer), float4(gSpec[i], l00.zw)); storeLevel(mip, int3(2 * g + 1, i, layer), float4(gSpec[WT_SIZE + i], l10.zw)); }
        if (c1 < size) { storeLevel(mip, int3(2 * g, c1, layer), float4(gSpec[c1], l01.zw)); storeLevel(mip, int3(2 * g + 1, c1, layer), float4(gSpec[WT_SIZE + c1], l11.zw)); }
        return;
    }

    // Rows: ROWS lines per group, 512 / ROWS groups for the first level, then half as many, then half again.
    int g = int(group.x), mip = 0;
    while (g >= (WT_SIZE >> mip) / ROWS) { g -= (WT_SIZE >> mip) / ROWS; ++mip; }
    const int size = WT_SIZE >> mip, layer = int(group.y), bits = 9 - mip;
    float2 mine = float2(0.0);
    for (int n = i; n < WT_COUNT[layer]; n += 256) {
        const TileWave w = wtWave(layer, n, WT_ROW);
        const float keep = wtKeep(w.turns, size), v = 0.25 * dot(w.slope, w.slope);
        mine += float2(v, v * keep * keep);
        for (int m = 0; m < 2; ++m) {
            const WtTerm t = wtTerm(w, WT_TIME, size, m);
            gTermRC[2 * n + m] = (t.row << 16) | t.col; gTermCoef[2 * n + m] = t.coef;
        }
    }
    gSpec[i] = mine;   // added up in the place of the row
    GroupMemoryBarrierWithGroupSync();
    for (int s = 128; s > 0; s >>= 1) {
        if (i < s) gSpec[i] += gSpec[i + s];
        GroupMemoryBarrierWithGroupSync();
    }
    const float2 zw = float2(gSpec[0].x - gSpec[0].y, gSpec[0].x);
    const int terms = 2 * WT_COUNT[layer];
    for (int r = 0; r < ROWS; ++r) {
        const int line = g * ROWS + r;
        if (i == 0) gCount = 0;
        GroupMemoryBarrierWithGroupSync();
        for (int t = i; t < terms; t += 256)
            if ((gTermRC[t] >> 16) == line) {
                int slot;
                InterlockedAdd(gCount, 1, slot);
                listSet(slot, t);
            }
        GroupMemoryBarrierWithGroupSync();
        const int count = gCount;
        if (count == 0) {
            for (int c = i; c < size; c += 256) storeLevel(mip, int3(c, line, layer), float4(0.0, 0.0, zw));
            GroupMemoryBarrierWithGroupSync();   // gCount is reset after this
            continue;
        }
        for (int c = i; c < size; c += 256) {
            float2 sum = float2(0.0);
            for (int e = 0; e < count; ++e) { const int t = listGet(e); if ((gTermRC[t] & 0xffff) == c) sum += gTermCoef[t]; }
            gSpec[wtRev(c, bits)] = sum;
        }
        GroupMemoryBarrierWithGroupSync();
        transform(size, i, 1);
        for (int c = i; c < size; c += 256) storeLevel(mip, int3(c, line, layer), float4(gSpec[c], zw));
        GroupMemoryBarrierWithGroupSync();   // gSpec is loaded again for the next row
    }
}
