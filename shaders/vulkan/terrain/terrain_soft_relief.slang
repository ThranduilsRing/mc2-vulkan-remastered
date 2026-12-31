// terrain_soft_relief.slang -- GroundRockLook bit 65536: the detail normal's sun relief without its two hard ends.
// The terrain shader applies it only where the forest floor lies; open sunlit ground stays as it was.
//
// The base ratio max(N.L, floor) / macro N.L, clamped to .5 .. 1.5, puts strong normals on one of the two ends: two flat
// tones with a hard edge. Here the same ratio (same slope at 1) is bent softly toward the ends and has no floor, and where
// no sun arrives (cast shadow) a weak sky relief takes its place. Drawing only.
#include "glsl_compat.slang"

bool srOn() { return TS_groundLight; }

// under: 0 = open sun, 1 = under the tree crowns (the canopy mask, soft). The open ground keeps a wider curve and most of its slope.
float srUnder(float canopy) { return smoothstep(0.08, 0.55, canopy); }

float srSunRelief(float nl, float macroNl, float macroFloored, float under) {
    const float reach = lerp(0.65, 0.5, under);
    const float d = (nl - macroNl) / macroFloored;
    return 1.0 + reach * tanh(d / reach);
}

// shadow: 1 = open sun, about .4 and under = full shade.
float srInShade(float sunRelief, float3 N, float3 macroN, float shadow) {
    const float sky = clamp(1.0 + 0.7 * (N.z - macroN.z), 0.86, 1.08);
    return lerp(sky, sunRelief, smoothstep(0.45, 0.95, shadow));
}

// The soft curve alone leaves the two tones where the detail slopes swing N.L across its whole range: less slope (picked by eye), no blur.
float srSlope(float canopy) { return srOn() ? lerp(0.85, 0.5, srUnder(canopy)) : 1.0; }
