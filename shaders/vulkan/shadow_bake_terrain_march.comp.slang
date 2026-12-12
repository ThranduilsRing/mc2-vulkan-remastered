// Static shadow bake, terrain self-shadow: a cone march over the visible, crest-filtered surface from P = (x, y, max(terrain, water)). The visibility is the
// tightest clearance of the ray over the cone's half-height at each step, so a ridge's shadow has a penumbra that grows with the distance to the ridge.
// Native Slang port of shadow_bake_terrain_march.comp -- interface preserved exactly (8x8 workgroup,
// set 0 bindings 0..9 via shadow_bake_common.slang) -- see SLANG-CONVERT batch 05.

#include "include/shadow_bake_common.slang"

static const float kTerrainConeScale = 2.5;   // LOCKSTEP with mc2shadow::kTerrainConeScale

// Retention: this pass never reads uP (9), u_windowDepth (1), u_windowCompare (2), u_props (4),
// u_blur (6), u_combined (7) or uM (8), but glslang keeps all ten common bindings in the module
// and the C++ layout binds all ten for every pass. Name them through an exact identity --
// (x < x) is false for every float including NaN, so keep is always 1.0 and vis *= keep cannot
// change a texel (the legacy_shape batch-04 convention; docs/shaders-slang.md). Loads sit at
// texel (0,0) / element 0, in bounds for every resource.
float bakeMarchKeepUnused()
{
    float a = float(uP.mode.x);
    float b = u_windowDepth.Load(int3(0, 0, 0)).x;
    float c = u_windowCompare.SampleCmpLevelZero(float2(0.0, 0.0), 0.0);
    float4 d = u_props[int2(0, 0)];
    float4 e = u_blur[int2(0, 0)];
    float f = u_combined[int2(0, 0)];
    float g = float(uM[0]);
    return (a < a || b < b || c < c || d.x < d.x || e.x < e.x || f < f || g < g) ? 0.0 : 1.0;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    int2 t = int2(tid.xy);
    int n = uB.regionInfo.x;
    if (t.x >= n || t.y >= n) return;
    float2 xy = bakeTexelWorld(t);
    float z = max(bakeTerrainHeight(xy), uB.region.w);
    float horiz = length(uB.sun.xy);
    float vis = 1.0;
    if (horiz > 1e-4 && z < uB.march.x) {
        float2 dir = uB.sun.xy / horiz;
        float tanAlt = uB.sun.z / horiz;
        float cosAlt2 = horiz * horiz;                  // |L| = 1, so cos^2(alt) = |L.xy|^2
        // Vertical half-height of the (widened, kTerrainConeScale in shadow_bake_math.h) sun disk per unit of horizontal distance.
        float cone = kTerrainConeScale * uB.sun.w / max(cosAlt2, 0.05);
        // A face that rises toward the sun at a good part of the sun ray's slope (a cliff at grazing light) is shaded by its smooth N.L; the 32 wu facets of
        // the displaced mesh alternately face and miss the sun there and self-shadow it as diamond blotches. On such a face only (its rise over 128 wu,
        // relative to the ray's), a near blocker that pokes above the ray by no more than one facet's relief (32 wu x the slope) is ignored; a real ridge
        // or cliff above the receiver (the foot of a sun-away cliff) rises far more and keeps its shadow, as do flat and sun-facing ground.
        float rise = (bakeTerrainHeight(xy + dir * 64.0) - bakeTerrainHeight(xy - dir * 64.0)) / 128.0;
        float graze = smoothstep(0.25, 0.6, rise / max(tanAlt, 1e-3));
        float facetRelief = 32.0 * max(rise, 0.0);
        float stepLen = uB.march.y;
        float dist = stepLen * (0.5 + bakeHash(t));
        for (int i = 0; i < 96; ++i) {
            float rayZ = bakeTerrainRayHeight(z, dist, tanAlt);
            if (rayZ > uB.march.x || dist > uB.march.w) break;
            float h = bakeTerrainHeight(xy + dir * dist);
            float slack = facetRelief * graze * (1.0 - smoothstep(128.0, 256.0, dist));
            vis = min(vis, bakeTerrainMarchVisibility(rayZ + slack, h, dist, cone));
            if (vis <= 0.0) break;
            stepLen *= uB.march.z;
            dist += stepLen;
        }
    }
    u_terrain[t] = vis * bakeMarchKeepUnused();
}
