#include "glsl_compat.slang"
#ifndef TS_useCement
#define TS_useCement uT.useCement
#endif
#ifndef TS_enableShadows
#define TS_enableShadows uT.enableShadows
#endif
#ifndef TS_concreteDetail
#define TS_concreteDetail uT.concreteDetail
#endif
#include "fog_policy.slang"

// CEMENT-MIP-EDGE-1: antialiased "x < 0.5" for the cement transition cut; fw = the cut form's
// per-pixel footprint, so the edge is one pixel of coverage at any distance instead of a hard stair.
float cCutLt(float x, float fw) {
    float w = max(fw, 1e-4);
    return 1.0 - smoothstep(0.5 - w, 0.5 + w, x);
}

// Border taps belong to the neighbouring map tile, never the opposite edge of
// this array layer. Both sides of a join therefore interpolate the same RGBA.
float4 concreteTap(int2 tile, int2 texel, int plane, int lod, int side) {
    int2 offset = int2(floor(float2(texel) / float(side)));
    tile += offset;
    if (any(((tile) < (int2(0)))) || any(((tile) >= (int2(uT.mapSide))))) return float4(0);
    uint word = uC_cementWordsF[plane + tile.x + tile.y * uT.mapSide];
    if ((word & 0x80000000u) == 0u) return float4(0);
    return u_cementArt.Load(int4(texel - offset * side, int(word & 0xffffu), lod));
}

// Keep the accepted 16px contour filter; its explicit spatial gradient gives
// pixel coverage even in divergent tile branches.
float4 concreteSample(float2 uv, int2 tile, int plane, float2 dx, float2 dy) {
    int lod = max(int(log2(float(texSize2D(u_cementArt).x) / 16.0)), 0);
    int side = max(texSize2D(u_cementArt).x >> lod, 1);   // GLSL textureSize(tex, lod): the LOD size, not level 0
    float2 p = uv * float(side) - 0.5;
    int2 t = int2(floor(p));
    float2 f = frac(p);
    float4 a = concreteTap(tile, t, plane, lod, side);
    float4 b = concreteTap(tile, t + int2(1, 0), plane, lod, side);
    float4 c = concreteTap(tile, t + int2(0, 1), plane, lod, side);
    float4 d = concreteTap(tile, t + int2(1, 1), plane, lod, side);
    float4 mask = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
    float2 gradient = float2(lerp(b.a - a.a, d.a - c.a, f.y),
                         lerp(c.a - a.a, d.a - b.a, f.x)) * float(side);
    float width = max(abs(dot(gradient, dx)) + abs(dot(gradient, dy)), 1.0 / 255.0);
    // Clean structural edge (owner 11-28): coverage follows the authored contour, no noise erosion or grime band.
    const float cut = 0.5;
    // The atlas has black transparent texels: recover edge colour before coverage.
    return float4(mask.rgb / max(mask.a, 1e-4), smoothstep(cut - 0.5 * width, cut + 0.5 * width, mask.a));
}

// Road/pad albedo only (no lighting): the caller feeds it to the terrain base material so terrain
// normal, sun, static/RT/dynamic shadows, pool lights, wet sheen and fog apply once, as for a cement slab.
float3 roadArtAlbedo(float4 art, uint road, uint cw, float2 dx, float2 dy, out bool padLayer) {
    bool adopt = (road & 0x00010000u) != 0u;
    bool cementTile = (cw & 0x80000000u) != 0u;
    bool adoptAlbedo = adopt && cementTile && (cw & 0x40000000u) == 0u;
    padLayer = adoptAlbedo;
    float3 color = art.rgb;
    if (adoptAlbedo) {
        uint layer = cw & 0xffffu;
        float2 uv = frac(float2(v_worldPos.x, -v_worldPos.y) / uT.cementWUPT);
        color = u_cementArt.SampleGrad(float3(uv, float(layer)), dx * float2(1, -1) / uT.cementWUPT, dy * float2(1, -1) / uT.cementWUPT).rgb;
    } else if (!adopt) {
        color *= float3(0.82, 0.80, 0.76);
    }
    return color * cementReceiverLight();
}

// Tile-level road art albedo and coverage, smoothly preserving the stock alpha shoulder.
float shadeRoadArtTile(out float3 outColor, out bool outPad) {
    outColor = float3(0.0);
    outPad = false;
    float2 roadDx = ddx(v_worldPos.xy), roadDy = ddy(v_worldPos.xy);
    int plane = uT.mapSide * uT.mapSide;
    if (TS_useCement != 0 && bufLength(uC_cementWordsF) >= 2 * plane) {
        int2 tile = clamp(int2(floor(float2(v_worldPos.x + uT.halfMap, uT.halfMap - v_worldPos.y) / 128.0)),
                           int2(0), int2(uT.mapSide - 1));
        int index = tile.x + tile.y * uT.mapSide;
        uint road = uC_cementWordsF[plane + index];
        if ((road & 0x80000000u) != 0u) {
            int layer = int(road & 0xffffu);
            float2 uv = frac(float2(v_worldPos.x + uT.halfMap, uT.halfMap - v_worldPos.y) / 128.0);
            float4 art = u_cementArt.SampleGrad(float3(uv, float(layer)), roadDx * float2(1, -1) / 128.0, roadDy * float2(1, -1) / 128.0);
            uint cw = uC_cementWordsF[index];
            // Road over terrain takes the edge road over concrete already has (owner 11-28): the black transparent texels
            // are divided out of the edge colour, so no dark outline, and joined neighbour taps keep the contour continuous.
            float4 edge = concreteSample(uv, tile, plane, roadDx * float2(1, -1) / 128.0, roadDy * float2(1, -1) / 128.0);
            float coverage = edge.a;
            art.rgb = lerp(edge.rgb, art.rgb, step(0.999, art.a));
            if (coverage > 0.0) {
                if (raEligible(road, RA_OVERLAY, v_worldPos.xy))
                    art.rgb = raArt(art.rgb, road, v_worldPos.xy, roadDx, roadDy);
                outColor = roadArtAlbedo(art, road, cw, roadDx, roadDy, outPad);
                return coverage;
            }
        }
    }
    return 0.0;
}
