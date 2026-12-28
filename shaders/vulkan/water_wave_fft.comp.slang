// The three finest levels of the wind-wave tiles (512, 256, 128 texels) as an inverse discrete Fourier transform, the same sum as the direct one of
// water_wave_field.comp.slang (include/water_wave_tile.slang says how a wave becomes a cell). Two dispatches, rows then columns:
//   pass 0: a workgroup takes ROWS rows of one level. It works out the cells of all waves once, then for each row gathers the cells that lie in it,
//           transforms them over x and stores the complex result at rg of the level's texels (px, r); it also stores the slope variances (z = what the
//           level no longer shows, w = what it had), the same for every texel of a level and layer;
//   pass 1: one workgroup per column px reads its texels, transforms over y and stores slope x, slope y at rg (b, a stay).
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

groupshared float2 gSpec[WT_SIZE];                    // one row or column
groupshared int    gTermRow[2 * WT_WAVES];            // the cells of all waves: row, column and amplitude, two per wave
groupshared int    gTermCol[2 * WT_WAVES];
groupshared float2 gTermCoef[2 * WT_WAVES];
groupshared int    gList[2 * WT_WAVES];               // the cells of the row at hand
groupshared int    gCount;
groupshared float2 gSum[256];                         // (all, seen) per thread, then added up

float4 loadLevel(int mip, int3 q) {
    switch (mip) { case 0: return uLevel[0][q]; case 1: return uLevel[1][q]; default: return uLevel[2][q]; }
}
void storeLevel(int mip, int3 q, float4 o) {
    switch (mip) { case 0: uLevel[0][q] = o; break; case 1: uLevel[1][q] = o; break; default: uLevel[2][q] = o; break; }
}
// size / 2 butterflies per stage for 256 threads.
void transform(int size, int index) {
    for (int hf = 1; hf < size; hf *= 2) {
        float2 lo = float2(0.0), hi = float2(0.0);
        int a = 0;
        if (index < size / 2) {
            a = wtLo(index, hf);
            const float2 u = gSpec[a], v = wtMul(wtTwiddle(index, hf), gSpec[a + hf]);
            lo = u + v; hi = u - v;
        }
        GroupMemoryBarrierWithGroupSync();
        if (index < size / 2) { gSpec[a] = lo; gSpec[a + hf] = hi; }
        GroupMemoryBarrierWithGroupSync();
    }
}

[numthreads(256, 1, 1)]
void main(uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    const int i = int(index);
    if (PC.column != 0) {
        // group.x counts through the levels: 512 columns for 512 texels, then 256, then 128.
        int g = int(group.x), mip = 0;
        while (g >= (WT_SIZE >> mip)) { g -= WT_SIZE >> mip; ++mip; }
        const int size = WT_SIZE >> mip, layer = int(group.y), bits = 9 - mip;
        for (int c = i; c < size; c += 256) gSpec[wtRev(c, bits)] = loadLevel(mip, int3(g, c, layer)).xy;
        GroupMemoryBarrierWithGroupSync();
        transform(size, i);
        for (int c = i; c < size; c += 256) {
            const int3 q = int3(g, c, layer);
            storeLevel(mip, q, float4(gSpec[c], loadLevel(mip, q).zw));
        }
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
            gTermRow[2 * n + m] = t.row; gTermCol[2 * n + m] = t.col; gTermCoef[2 * n + m] = t.coef;
        }
    }
    gSum[i] = mine;
    GroupMemoryBarrierWithGroupSync();
    for (int s = 128; s > 0; s >>= 1) {
        if (i < s) gSum[i] += gSum[i + s];
        GroupMemoryBarrierWithGroupSync();
    }
    const float2 zw = float2(gSum[0].x - gSum[0].y, gSum[0].x);
    const int terms = 2 * WT_COUNT[layer];
    for (int r = 0; r < ROWS; ++r) {
        const int line = g * ROWS + r;
        if (i == 0) gCount = 0;
        GroupMemoryBarrierWithGroupSync();
        for (int t = i; t < terms; t += 256)
            if (gTermRow[t] == line) {
                int slot;
                InterlockedAdd(gCount, 1, slot);
                gList[slot] = t;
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
            for (int e = 0; e < count; ++e) if (gTermCol[gList[e]] == c) sum += gTermCoef[gList[e]];
            gSpec[wtRev(c, bits)] = sum;
        }
        GroupMemoryBarrierWithGroupSync();
        transform(size, i);
        for (int c = i; c < size; c += 256) storeLevel(mip, int3(c, line, layer), float4(gSpec[c], zw));
        GroupMemoryBarrierWithGroupSync();   // gSpec is loaded again for the next row
    }
}
