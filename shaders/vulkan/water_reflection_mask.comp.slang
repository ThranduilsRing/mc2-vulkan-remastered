// Keep the shared CPU/shader divisor a compile-time constant in Slang.
#define const static const
#include "../include/water_planar.hglsl"
#undef const
readonly [[vk::image_format("rgba16f")]]
[[vk::binding(0, 0)]] RWTexture2D<float4> coverage;
[[vk::binding(1, 0)]] RWStructuredBuffer<float> horizontal;
writeonly [[vk::binding(2, 0)]] RWStructuredBuffer<float> depth;
struct Params { int mode, x0, y0, x1, y1, inBase, outBase, rimMode; };
[[vk::push_constant]] Params P;

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    coverage.GetDimensions(width, height);
    int2 lo = int2(P.x0, P.y0), hi = int2(P.x1, P.y1);
    int2 p = lo + int2(id.xy), size = int2(width, height);
    int2 blocks = (size + 7) / 8;
    int count = blocks.x * blocks.y;
    if (any(p >= hi)) return;
    if (P.mode == 3) {
        int2 rim = int2(wp_rim_pixels(size.x, 0, P.rimMode), wp_rim_pixels(size.y, 1, P.rimMode));
        int2 block = clamp(p * WP_LIVE_DIVISOR - rim, int2(0), size - 1) / WP_MASK_BLOCK;
        int planarWidth = wp_live_size(size.x, 0, P.rimMode) / WP_LIVE_DIVISOR;
        bool wet = horizontal[block.y * blocks.x + block.x] != 0.0;
        depth[p.y * planarWidth + p.x] = wet ? 0.0 : 1.0;
        return;
    }
    bool wet = false;
    if (P.mode == 0) {
        for (int y = 0; y < 8 && !wet; ++y)
            for (int x = 0; x < 8 && !wet; ++x) {
                int2 q = p*8 + int2(x,y);
                if (all(q < size)) wet = coverage[q].a != 0.0;
            }
        horizontal[P.outBase+p.y*blocks.x+p.x] = wet ? 1.0 : 0.0;
        return;
    }
    bool vertical = P.mode == 2;
    // Round the original pixel radius up to blocks: the mask stays a superset.
    int radius = wp_mask_radius(vertical ? size.y : size.x, vertical ? 1 : 0);
    for (int i = -radius; i <= radius && !wet; ++i) {
        int2 q = clamp(p + (vertical ? int2(0,i) : int2(i,0)), lo, hi-1);
        wet = horizontal[(vertical ? count : 0)+q.y*blocks.x+q.x] != 0.0;
    }
    horizontal[(vertical ? 0 : count)+p.y*blocks.x+p.x] = wet ? 1.0 : 0.0;
}
