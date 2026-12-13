// Static shadow bake, prop visibility: deterministic PCSS against the tile's caster window at the visible surface P = (x, y, max(terrain, water)).
// A blocker search over a square of half-width reach * tan(theta) keeps only blockers whose own penumbra reaches P, the mean of their distances sets the
// filter width w = d * tan(theta) (contact hardening: sharp at a trunk, wide at a canopy's tail), and a Vogel disk of bilinear compares sized to w filters.
// Writes (visibility, mean blocker distance along the ray, blocker weight) for the fade.
// Two steps (uP.mode.x): 0 searches every texel and writes the fully lit / fully shadowed ones directly; the penumbra texels (the only ones that need the
// Vogel filter) are appended to a list in the staging buffer, and step 1 is dispatched indirectly over that list to filter just those.
// Native Slang port of shadow_bake_pcss.comp -- interface preserved exactly (8x8 workgroup, set 0
// bindings 0..9 via shadow_bake_common.slang) -- see SLANG-CONVERT batch 05.

#include "include/shadow_bake_common.slang"

// Retention: this pass never reads u_terrain (5), u_blur (6) or u_combined (7), but glslang keeps
// all ten common bindings in the module and the C++ layout binds all ten for every pass. Name the
// three through an exact identity -- (x < x) is false for every float including NaN, so keep is
// always 1.0 and multiplying a stored visibility by it cannot change a texel (the legacy_shape
// batch-04 convention; docs/shaders-slang.md). Loads sit at texel (0,0), in bounds for every image.
float bakePcssKeepUnused()
{
    float a = u_terrain[int2(0, 0)];
    float4 b = u_blur[int2(0, 0)];
    float c = u_combined[int2(0, 0)];
    return (a < a || b.x < b.x || c < c) ? 0.0 : 1.0;
}

// Step 1: one invocation per listed penumbra texel (64 per group, any slot count).
void filterPenumbra(uint3 groupID, uint lane)
{
    const uint slot = groupID.x * 64u + lane;
    if (slot >= uM[kPenumbraBase + 3u]) return;
    const uint packedTexel = uM[kPenumbraBase + 4u + 2u * slot];
    const float meanD = asfloat(uM[kPenumbraBase + 5u + 2u * slot]);
    const int2 t = int2(int(packedTexel & 0xFFFFu), int(packedTexel >> 16));
    const float2 xy = bakeTexelWorld(t);
    const float z = max(bakeTerrainHeight(xy), uB.region.w);
    const float4 c = mul(transpose(uB.window), float4(xy, z, 1.0));
    const float2 uv = c.xy * 0.5 + 0.5;
    const float zr = c.z;
    const float extent = uB.windowInfo.z * uB.windowInfo.w;
    const float tanT = uB.sun.w;
    const float bias = 0.25 / (uB.windowInfo.y - uB.windowInfo.x);
    const float jitter = bakeHash(t);

    // At least 0.75 mask texel wide, so the mask never holds an edge sharper than it can sample without stair-steps.
    // A short blocker (a building's roof, ~100 wu up its ray) widens up to 3x so its shadow edge softens like a tree's long one; blockers past 200 wu are unchanged.
    float shortLift = 1.0 + 2.0 * (1.0 - clamp(meanD / 200.0, 0.0, 1.0));
    float w = max(meanD * tanT * shortLift, 0.75 * uB.region.z);
    float wt = w / uB.windowInfo.z;
    int taps = clamp(int(ceil(wt * wt * 0.6)), uP.mode.y == 0 ? 6 : 12, uP.mode.y == 0 ? 32 : 64);
    float rot = jitter * 6.2831853;
    float vis = 0.0;
    for (int i = 0; i < 64; ++i) {
        if (i >= taps) break;
        float r = sqrt((float(i) + 0.5) / float(taps)) * w;
        float a = float(i) * 2.39996323 + rot;
        vis += u_windowCompare.SampleCmpLevelZero(uv + r * float2(cos(a), sin(a)) / extent, zr - bias);
    }
    u_props[t] = float4((vis / float(taps)) * bakePcssKeepUnused(), meanD, 1.0, 0.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint3 groupID : SV_GroupID, uint lane : SV_GroupIndex)
{
    if (uP.mode.x == 1) { filterPenumbra(groupID, lane); return; }
    int2 t = int2(tid.xy);
    int n = uB.regionInfo.x;
    if (t.x >= n || t.y >= n) return;
    float keep = bakePcssKeepUnused();
    float2 xy = bakeTexelWorld(t);
    float z = max(bakeTerrainHeight(xy), uB.region.w);
    float4 c = mul(transpose(uB.window), float4(xy, z, 1.0));
    float2 uv = c.xy * 0.5 + 0.5;
    float zr = c.z;
    float range = uB.windowInfo.y - uB.windowInfo.x;
    float extent = uB.windowInfo.z * uB.windowInfo.w;   // the window's side in world units
    float tanT = uB.sun.w;
    float bias = 0.25 / range;
    float sinAlt = max(uB.sun.z, 0.05);

    // The longest ray a caster can stand on above P: up to the highest caster top in the window.
    float maxRay = clamp((uB.fade.w - z) / sinAlt, 0.0, zr * range);
    float search = max(maxRay * tanT, 1.5 * uB.windowInfo.z);
    float jitter = bakeHash(t);

    float found = 0.0, total = 0.0, sumD = 0.0;
    int searchRows = uP.mode.y == 0 ? 4 : 8;
    for (int j = 0; j < searchRows; ++j) {
        for (int i = 0; i < 8; ++i) {
            float2 o = ((float2(i, j) + 0.5 + 0.5 * (jitter - 0.5)) / float2(8.0, float(searchRows)) * 2.0 - 1.0) * search;
            // GLSL textureGather and Slang Gather both lower to OpImageGather on the same
            // component; every use below sums all four texels, so component order cannot matter.
            float4 g = u_windowDepth.GatherRed(uv + o / extent);
            float reach = length(o) - uB.windowInfo.z;
            for (int k = 0; k < 4; ++k) {
                total += 1.0;
                float d = (zr - g[k]) * range;   // distance from P back along its ray to the blocker
                if (g[k] < zr - bias && d * tanT >= reach) { found += 1.0; sumD += d; }
            }
        }
    }
    {   // the texel under P itself, so a thin caster between search taps is never missed
        float4 g = u_windowDepth.GatherRed(uv);
        for (int k = 0; k < 4; ++k) {
            total += 1.0;
            if (g[k] < zr - bias) { found += 1.0; sumD += (zr - g[k]) * range; }
        }
    }
    if (found == 0.0) { u_props[t] = float4(1.0 * keep, 0.0, 0.0, 0.0); return; }
    float meanD = sumD / found;
    if (found == total) { u_props[t] = float4(0.0 * keep, meanD, 1.0, 0.0); return; }

    // Penumbra: list it for the indirect filter (step 1); the mean distance goes through as exact bits.
    u_props[t] = float4(0.0 * keep, meanD, 1.0, 0.0);
    uint slot = 0;
    InterlockedAdd(uM[kPenumbraBase + 3u], 1u, slot);
    if ((slot & 63u) == 0u) { uint ignored = 0; InterlockedAdd(uM[kPenumbraBase], 1u, ignored); }   // indirect group count = ceil(count / 64)
    uM[kPenumbraBase + 4u + 2u * slot] = uint(t.x) | (uint(t.y) << 16);
    uM[kPenumbraBase + 5u + 2u * slot] = asuint(meanD);
}
