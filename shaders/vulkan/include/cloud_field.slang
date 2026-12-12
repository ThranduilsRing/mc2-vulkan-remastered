// Slang port of cloud_field.glsl -- see SLANG-CONVERT batch 04.
#include "noise2d_vk.slang"

static const float cloudCenter = 1000.0;
static const float cloudHalfHeight = 170.0;

float cloudCoverage(float2 uv, float2 threshold, int octaves)
{
    float n = fbm(uv, clamp(octaves, 1, 6)) * 0.5 + 0.5;
    return 1.0 - smoothstep(threshold.x, threshold.y, n);
}
