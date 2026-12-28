// The wind-wave tiles of shore variety 5 for this frame (include/water_wave_tile.slang): all three layers with all mip levels in one dispatch.
// xy = slope in the tile's own axes, z = slope variance per axis that this level no longer shows, w = the variance it had.
// With water_wave_fft.comp.slang the three finest levels come from there and this adds up the rest (first = 3); without it, all (first = 0).
#include "include/water_wave_tile.slang"
[[vk::image_format("rgba16f")]]
[[vk::binding(0, 0)]]
RWTexture2DArray<float4> uLevel[10];   // constant indices only, as in hzb_reduce.comp

struct Params { float4 v[23]; };                      // WaterFsParams (vulkan_water_island.h)
[[vk::binding(1, 0)]] ConstantBuffer<Params> P;
struct Pass { int first; };                       // the first level this dispatch adds up
[[vk::push_constant]] ConstantBuffer<Pass> PC;
#define WT_TIME (P.v[1].x)                            // f0.x, the shader clock
#define WT_ROW  (P.v[0].w > 1.5 ? 1 : 0)              // fog_color.w, the host's WaveTiles (water_atoll_bake.h): 2 = the atoll sea

struct LevelWave { float2 turns; float2 slope; float phase; float all; float seen; };   // slope: what this level keeps of it
groupshared LevelWave gWave[WT_WAVES];
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 id : SV_GroupThreadID, uint index : SV_GroupIndex) {
    // group.x counts through the levels from PC.first: 64 x 64 groups for 512 texels, then 32 x 32 ... and one group for each of the four smallest.
    int g = int(group.x), mip = PC.first, side = max((WT_SIZE >> mip) / 8, 1);
    while (g >= side * side) { g -= side * side; ++mip; side = max(side / 2, 1); }
    const int size = WT_SIZE >> mip, layer = int(group.y);
    for (int n = int(index); n < WT_COUNT[layer]; n += 64) {
        const TileWave w = wtWave(layer, n, WT_ROW);
        const float keep = wtKeep(w.turns, size), v = 0.25 * dot(w.slope, w.slope);
        gWave[n].turns = w.turns; gWave[n].slope = keep * w.slope; gWave[n].phase = wtPhase(w, WT_TIME);
        gWave[n].all = v; gWave[n].seen = v * keep * keep;
    }
    GroupMemoryBarrierWithGroupSync();
    const int2 p = int2(g % side, g / side) * 8 + int2(id.xy);
    if (any(p >= int2(size))) return;
    const float2 at = (float2(p) + 0.5) / float(size);
    float2 slope = float2(0.0);
    float all = 0.0, seen = 0.0;
    for (int i = 0; i < WT_COUNT[layer]; ++i) {
        const LevelWave w = gWave[i];
        all += w.all; seen += w.seen; slope += wtAt(w.turns, w.slope, w.phase, at);
    }
    const float4 o = float4(slope, all - seen, all);
    const int3 q = int3(p, layer);
    switch (mip) {
        case 0: uLevel[0][q] = o; break; case 1: uLevel[1][q] = o; break; case 2: uLevel[2][q] = o; break; case 3: uLevel[3][q] = o; break; case 4: uLevel[4][q] = o; break;
        case 5: uLevel[5][q] = o; break; case 6: uLevel[6][q] = o; break; case 7: uLevel[7][q] = o; break; case 8: uLevel[8][q] = o; break; default: uLevel[9][q] = o; break;
    }
}
