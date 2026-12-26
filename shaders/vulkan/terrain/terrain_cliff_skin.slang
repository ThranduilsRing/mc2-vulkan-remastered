// CLIFF SKIN (GroundRockLook bit 64, off by default): the cliff_side scan (concrete detail array layers 2 = albedo ratio + height, 3 = normal/rough/ao)
// projected on steep faces with u = distance ALONG the face and v = world height, so beds stay level and nothing stretches down the fall line.
// The face direction is the horizontal part of the macro normal; four fixed axes (0/45/90/135 deg) are blended softly, at most two sampled.
// A second copy (mirrored, 1.6x size, offset) breaks the repetition; a slow world-anchored mix picks between the copies.
// Shared by the fragment shaders (terrain_cliff_material.slang) and the dense-mesh vertex shader (relief). Needs uT and u_concreteDetail.
#ifndef MC2_TERRAIN_CLIFF_SKIN_SLANG
#define MC2_TERRAIN_CLIFF_SKIN_SLANG
static const float SKIN_TS = 470.0;       // wu per scan tile (cooked cliff_side, 1024 px); was 170: the calmer look uses 2.8x larger blocks
static const float SKIN_PI = 3.14159265;
bool cliffSkinOn() { return (uT.groundRockLook & 64) != 0; }
float cliffSkinBlockedWeight(float blocked, float nz) { return saturate(blocked) * smoothstep(0.97, 0.88, abs(nz)); }   // walkability-steered: unwalkable cell + not quite flat
float cliffSkinWeight(float nz) { return smoothstep(0.84, 0.70, abs(nz)); }   // soft ~38 to 45 deg
// Weights of the four axes for the outward horizontal face direction hn: at most two non-zero, summing to 1.
float4 cliffSkinAxisW(float2 hn) {
    float phi = atan2(hn.x, -hn.y);   // tangent t = (-hn.y, hn.x)
    phi = phi < 0.0 ? phi + SKIN_PI : phi;
    float4 w = float4(0.0);
    for (int k = 0; k < 4; ++k) {
        float d = abs(glsl_mod(phi - float(k) * 0.25 * SKIN_PI + 0.5 * SKIN_PI + 2.0 * SKIN_PI, SKIN_PI) - 0.5 * SKIN_PI);
        float t = clamp(1.0 - d / (0.25 * SKIN_PI), 0.0, 1.0);
        w[k] = t * t * (3.0 - 2.0 * t);
    }
    return w / (w.x + w.y + w.z + w.w + 1e-5);
}
float2 cliffSkinAxis(int k) { float a = float(k) * 0.25 * SKIN_PI; return float2(cos(a), sin(a)); }
// uv of copy 0 (plain) or 1 (mirrored, 1.6x, offset); image rows run top-down so v = -height.
float2 cliffSkinUV(float3 wp, float2 ax, int copy) {
    float u = dot(wp.xy, ax);
    return copy == 0 ? float2(u, -wp.z) / SKIN_TS : float2(-u / (1.6 * SKIN_TS) + 0.37, -wp.z / (1.6 * SKIN_TS) + 0.21);
}
float2 cliffSkinUVd(float3 d, float2 ax, int copy) {
    float u = dot(d.xy, ax);
    return copy == 0 ? float2(u, -d.z) / SKIN_TS : float2(-u / (1.6 * SKIN_TS), -d.z / (1.6 * SKIN_TS));
}
float cliffSkinCopyMix(float3 wp) {   // slow world-anchored mix of the two copies (~300 wu cells)
    return smoothstep(0.3, 0.7, 0.5 + 0.25 * sin(wp.x / 190.0 + 1.3) + 0.25 * sin(wp.y / 230.0 + wp.x / 410.0));
}
// Scan height (layer 2 alpha) at a vertex, filtered to the vertex spacing.
float cliffSkinHeight(float3 wp, float2 hn, float spacing) {
    float4 W = cliffSkinAxisW(hn);
    float lod = max(0.0, log2(spacing / (SKIN_TS / 1024.0)));
    float cm = cliffSkinCopyMix(wp), h = 0.0, used = 0.0;
    for (int k = 0; k < 4; ++k) {
        if (W[k] < 0.02) continue;
        float2 ax = cliffSkinAxis(k);
        float h0 = u_concreteDetail.SampleLevel(float3(cliffSkinUV(wp, ax, 0), 4.0), lod).a;
        float h1 = u_concreteDetail.SampleLevel(float3(cliffSkinUV(wp, ax, 1), 4.0), lod).a;
        h += lerp(h0, h1, cm) * W[k]; used += W[k];
    }
    return h / max(used, 1e-4);
}
#endif
