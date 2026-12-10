#include "noise2d_vk.glsl"

const float cloudCenter = 1000.0;
const float cloudHalfHeight = 170.0;

float cloudCoverage(vec2 uv, vec2 threshold, int octaves)
{
    float n = fbm(uv, clamp(octaves, 1, 6)) * 0.5 + 0.5;
    return 1.0 - smoothstep(threshold.x, threshold.y, n);
}
