// A ground stone is an analytic half-sunk ellipsoid ray-traced inside a camera-facing quad (vertex stage sizes the quad, fragment stage
// finds the surface), so its silhouette and shading are smooth and rounded at any triangle budget. Shared by both stages.
// Native Slang twin of rock_ellipsoid.glsl -- see SLANG-CONVERT batch 07.
#ifndef MC2_ROCK_ELLIPSOID_SLANG
#define MC2_ROCK_ELLIPSOID_SLANG
float rockHash(float s, float k) { return frac(sin(s * 91.7 + k * 37.13) * 43758.5453); }
// Radii along the stone's own x (long), y (short) and z (up) axes. Frame bits 0-1 pick the variant: 0 round, 1 long, 2 flat slab, 3 tall.
float3 rockRadii(float seed, uint type, float scale) {
    float sx = 0.85 + 0.45 * rockHash(seed, 1.0);
    float sy = 0.60 + 0.40 * rockHash(seed, 2.0);
    float sz = 0.40 + 0.25 * rockHash(seed, 3.0);
    if (type == 1u) { sx *= 1.45; sy *= 0.85; }
    else if (type == 2u) { sx *= 1.15; sz *= 0.60; }
    else if (type == 3u) { sz *= 1.35; sx *= 0.85; }
    return float3(sx, sy, sz) * scale;
}
// Centre sits below the ground by a seed-varied share of the height, so every stone is partly sunk in.
float3 rockCentre(float3 root, float3 radii, float seed) { return root + float3(0.0, 0.0, -radii.z * (0.15 + 0.25 * rockHash(seed, 4.0))); }
#endif
