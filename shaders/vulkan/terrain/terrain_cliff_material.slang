#include "glsl_compat.slang"
#ifndef TS_colormapReady
#define TS_colormapReady uT.colormapReady
#endif
#ifndef TS_detailReady
#define TS_detailReady uT.detailReady
#endif
// TERRAIN-READS-3: cliff displacement constant 1 (UBO concreteDetail bit 32; spec 37 in specialized pipelines).
[[vk::constant_id(37)]] const int kSp_cliffFlat = -1;
#define TS_cliffFlat (kSp_cliffFlat < 0 ? (uT.concreteDetail & 32) != 0 : kSp_cliffFlat != 0)
#include "terrain_cliff_displace.slang"   // CR_TS, crTerrainCliff
// Cliff material (triplanar POM + CC0 rock layer) split out of terrain_tier1.frag to keep it under the shader line ratchet.
// Included mid-file: depends on mv_sampleAntiTileArr, the set-0 resources and uT from terrain_frame_vk.glsl.
// Cliff faces: triplanar parallax-occlusion march of ONE world plane (GL terrain_lod_chunk.frag cliffParallaxPlane). viewPlane is the view
// vector projected on the plane's 2D basis; depth is a world-unit height relative to the cliff tiling. The layer-5 alpha is the cliff
// displacement (1 = peak). textureLod only: the march sits in a non-uniform branch.
#define MATV_CLIFF_TS (uT.normalCliffPeriod * 0.8) // marble's authored density relative to the cliff scan
static const float MATV_CLIFF_POM_DEPTH   = 12.0;
static const float MATV_CLIFF_POM_STEPS   = 24.0;
static const float MATV_CLIFF_HEIGHT_NORMAL_STRENGTH = 2.0;
float mv_cliffHeight(float2 uv, float lod) {
    return u_matNormalArray.SampleLevel(float3(uv, float(MAT_LAYER_MARBLE_CLIFF)), lod).a;
}
float2 mv_cliffParallaxPlane(float2 uv, float2 viewPlane, float depth, float steps, float lod) {
    if (TERRAIN_CUT_POM || depth <= 0.0) return uv;
    float nSteps = clamp(steps, 8.0, 32.0);
    float layerDepth = 1.0 / nSteps;
    float2 P = -viewPlane * depth;   // negative: the parallax shifts toward the eye
    float2 deltaUV = P * layerDepth;
    float curDepth = 0.0;
    float2  curUV    = uv;
    float curH = 1.0 - mv_cliffHeight(curUV, lod);
    float prevH = curH;
    for (int i = 0; i < 32; ++i) {
        if (float(i) >= nSteps || curDepth >= curH) break;
        prevH = curH;
        curUV   += deltaUV;
        curDepth += layerDepth;
        curH = 1.0 - mv_cliffHeight(curUV, lod);
    }
    float2  prevUV = curUV - deltaUV;
    float afterH = curH - curDepth;
    float beforeH = prevH - (curDepth - layerDepth);
    float t = afterH / (afterH - beforeH + 1e-5);
    return lerp(curUV, prevUV, clamp(t, 0.0, 1.0));
}

// Steep cells: the rock normal is projected from the WORLD axes (triplanar) instead of the top-down per-tile UV, which removes the vertical
// stretch on a cliff face. The shading normal is mixed strongly toward the height gradient of the cliff displacement (its RGB normal is too
// smooth to catch light), and the albedo is darkened by the displacement (groove relief). `N` is the detail-perturbed normal on entry and
// the cliff-blended one on return; `baseColor` takes the groove darkening. macroN is the un-perturbed macro slope normal. The cliff albedo
// re-projection of GL is NOT here: the island carries no material albedo array.
void mv_cliffMaterial(float3 macroN, float3 planeLod, float blocked, inout float3 N, inout float3 baseColor) {
    float cb = cliffRockWeight(abs(macroN.z)) * blocked;
    if (cb <= 0.01) return;
    float3 wn = abs(macroN); wn /= (wn.x + wn.y + wn.z + 1e-5);
    // Constant-one heights give zero tilt, but the normalization epsilon still affects groove darkening.
    if (TS_cliffFlat) {
        if (!TERRAIN_CUT_DETAIL) N = normalize(lerp(N, normalize(macroN), cb));
        float disp = wn.x + wn.y + wn.z;
        baseColor *= lerp(1.0, 0.62 + 0.38 * disp, cb);
        return;
    }
    float ts = MATV_CLIFF_TS;
    float3 wp = v_worldPos;
    float2 uvX = wp.yz / ts;   // YZ plane
    float2 uvY = wp.xz / ts;   // XZ plane
    float2 uvZ = wp.xy / ts;   // XY plane

    float3  camW = mc2ToRender(uT.cameraPosMC2.xyz);
    float3  Vw   = normalize(camW - wp);   // fragment -> eye, MC2 world
    float relief = 1.0 - smoothstep(0.0, 4.0, dot(planeLod, wn));
    float depth = MATV_CLIFF_POM_DEPTH / ts * relief * (1.0 - v_cliffShare);   // TERRAIN-CLIFF-DISPLACE: the vertex relief carries share v_cliffShare
    float steps = MATV_CLIFF_POM_STEPS;
    float2 vpX = Vw.yz / max(abs(Vw.x), 0.30);
    float2 vpY = Vw.xz / max(abs(Vw.y), 0.30);
    float2 vpZ = Vw.xy / max(abs(Vw.z), 0.30);
    // A plane whose weight is exactly zero keeps its UV (lerp weight 0): skip its march.
    if (wn.x > 0.0) uvX = lerp(uvX, mv_cliffParallaxPlane(uvX, vpX, depth, steps, planeLod.x), clamp(wn.x * 1.5, 0.0, 1.0));
    if (wn.y > 0.0) uvY = lerp(uvY, mv_cliffParallaxPlane(uvY, vpY, depth, steps, planeLod.y), clamp(wn.y * 1.5, 0.0, 1.0));
    if (wn.z > 0.0) uvZ = lerp(uvZ, mv_cliffParallaxPlane(uvZ, vpZ, depth, steps, planeLod.z), clamp(wn.z * 1.5, 0.0, 1.0));

    float hX0 = mv_cliffHeight(uvX, planeLod.x), hY0 = mv_cliffHeight(uvY, planeLod.y), hZ0 = mv_cliffHeight(uvZ, planeLod.z);
    if (!TERRAIN_CUT_DETAIL) {
    // Difference one texel at each plane's filtered mip, including non-2048 maps.
    float3 hEps = exp2(planeLod) / float(texSize2D(u_matNormalArray).x);
    float hXu = mv_cliffHeight(uvX + float2(hEps.x, 0.0), planeLod.x), hXv = mv_cliffHeight(uvX + float2(0.0, hEps.x), planeLod.x);
    float hYu = mv_cliffHeight(uvY + float2(hEps.y, 0.0), planeLod.y), hYv = mv_cliffHeight(uvY + float2(0.0, hEps.y), planeLod.y);
    float hZu = mv_cliffHeight(uvZ + float2(hEps.z, 0.0), planeLod.z), hZv = mv_cliffHeight(uvZ + float2(0.0, hEps.z), planeLod.z);
    float3 g = MATV_CLIFF_HEIGHT_NORMAL_STRENGTH / hEps;
    float3 hnX = normalize(float3(-(hXu - hX0) * g.x, -(hXv - hX0) * g.x, 1.0));
    float3 hnY = normalize(float3(-(hYu - hY0) * g.y, -(hYv - hY0) * g.y, 1.0));
    float3 hnZ = normalize(float3(-(hZu - hZ0) * g.z, -(hZv - hZ0) * g.z, 1.0));
    float3 htTilt = float3(0.0, hnX.x, hnX.y) * wn.x
                + float3(hnY.x, 0.0, hnY.y) * wn.y
                + float3(hnZ.x, hnZ.y, 0.0) * wn.z;
    // The normal-map tilt of the three planes mixed in at weight (1 - hMix) with hMix = clamp(STRENGTH * 0.5, 0, 1) = 1: only the height gradient remains.
    float3 triTilt = htTilt;

    float3 triN = normalize(macroN + triTilt * relief * uT.normalCliffStrength);
    N = normalize(lerp(N, triN, cb));
    }

    float disp = hX0 * wn.x + hY0 * wn.y + hZ0 * wn.z;
    baseColor *= lerp(1.0, 0.62 + 0.38 * disp, cb);
}

// TERRAIN-CLIFF-ROCK: CC0 photoscan rock (albedo ratio + height, normal + roughness + AO; u_concreteDetail layers 2/3, cooked by
// tools/mc2texcook/cook_cliff_rock.py) on steep macro faces. The colormap smears vertically there, so the face colour becomes a
// palette tone (colormap taps around the face, pulled toward the mission's rock tint) times the scan's albedo ratio: MC2's colours,
// real rock structure. Height-blended into the slope transition. `wpDx`/`wpDy` = screen derivatives of the world position (uniform flow).
// CR_TS and crTerrainCliff (the terrain-only MOVE rule): terrain_cliff_displace.slang.
#define CN_TS uT.normalSlopePeriod
#ifndef TERRAIN_COMPATIBILITY
// GroundRockLook bit 4: parallax of the ground rock from its layer height (alpha), the cliff march's loop on the flat plane. The shift
// (world XY) moves the rock detail lookups and the albedo relief; fades out with distance.
static float2 mv_groundPomShift = float2(0.0);
float2 mv_groundParallax(float2 worldXY, float lod) {
    float3 camW = mc2ToRender(uT.cameraPosMC2.xyz);
    float3 toEye = camW - v_worldPos;
    float fade = 1.0 - smoothstep(300.0, 1100.0, length(toEye));
    if (fade <= 0.0 || TERRAIN_CUT_POM) return float2(0.0);
    float2 vp = normalize(toEye).xy / max(abs(normalize(toEye).z), 0.25);
    float uvScale = (uT.detailTiling / MATV_WU_PER_TILE) * (MATV_TILING.x / 3.0);
    const float kSteps = 12.0;
    float2 stepWU = -vp * (2.5 * fade) / kSteps;   // 2.5 wu of relief depth at the rock tile's scale
    float2 cur = worldXY;
    float layerDepth = 1.0 / kSteps, curDepth = 0.0;
    float curH = 1.0 - u_matNormalArray.SampleLevel(float3(cur * uvScale, float(MAT_LAYER_ROCK)), lod).a, prevH = curH;
    for (int i = 0; i < 12; ++i) {
        if (curDepth >= curH) break;
        prevH = curH;
        cur += stepWU;
        curDepth += layerDepth;
        curH = 1.0 - u_matNormalArray.SampleLevel(float3(cur * uvScale, float(MAT_LAYER_ROCK)), lod).a;
    }
    float afterH = curH - curDepth, beforeH = prevH - (curDepth - layerDepth);
    float t = afterH / (afterH - beforeH + 1e-5);
    return lerp(cur, cur - stepWU, clamp(t, 0.0, 1.0)) - worldXY;
}
#endif
// Separate ground-rock asset (mat0).
// Low-contrast height colour preserves the authored palette rather than stamping the cliff scan.
void crNavigable(float3 macroN, float3 dx, float3 dy, float weight, inout float3 N, inout float3 color) {
    if (weight <= 0.01) return;
    // Triplanar (steep ground rock no longer smears down the slope), hex-tiled, at the cliff scan's texel density.
    float3 wp = v_worldPos;
#ifndef TERRAIN_COMPATIBILITY
    wp.xy += mv_groundPomShift;
#endif
    float3 w = abs(macroN); w *= w; w *= w; w /= (w.x + w.y + w.z + 1e-5);
    float h = 0.0, used = 0.0; float3 tilt = float3(0.0);
    for (int i = 0; i < 3; ++i) {
        if (w[i] < 0.05) continue;
        float2 uv = (i == 0 ? float2(wp.y, -wp.z) : i == 1 ? float2(wp.x, -wp.z) : wp.xy) / CN_TS;
        float2 du = (i == 0 ? float2(dx.y, -dx.z) : i == 1 ? float2(dx.x, -dx.z) : dx.xy) / CN_TS, dv = (i == 0 ? float2(dy.y, -dy.z) : i == 1 ? float2(dy.x, -dy.z) : dy.xy) / CN_TS;
        float4 a = hexTileGrad(u_matNormalArray, float(MAT_LAYER_ROCK), uv, du, dv, 1.0, true, float4(0.5, 0.5, 0.5, 0.31), 5.0);   // 0.31 = the scan's mean height; mip 5 low-pass removed so no hex cell is tonally different
        float2 t = a.rg * 2.0 - 1.0;
        tilt += (i == 0 ? float3(0.0, t.x, t.y) : i == 1 ? float3(t.x, 0.0, t.y) : float3(t.x, t.y, 0.0)) * w[i];
        h += a.a * w[i]; used += w[i];
    }
    h /= max(used, 1e-4); tilt /= max(used, 1e-4);
    // TERRAIN-NORMAL-UNIFORM: colour classes that merely failed the grass/dirt thresholds (sand hue drift) land here on FLAT ground; there the
    // cliff-like contrast halves so the rock class does not stand out against sand. Slopes keep the full contrast.
    float contrast = lerp(0.5, 1.0, smoothstep(0.95, 0.75, abs(macroN.z)));
#ifdef TERRAIN_COMPATIBILITY
    color *= lerp(1.0, lerp(1.0, (0.78 + 0.44 * h) * (0.9 + 0.2 * wpn_value(wp.xy / 900.0)), contrast), weight);
    N = normalize(lerp(N, normalize(macroN + tilt * 0.4 * uT.normalSlopeStrength), weight * 0.8));
#else
    float toneK = (uT.groundRockLook & 8) != 0 ? 0.4 : 1.0;      // GroundRockLook bit 8: flatter tone (less blotchy contrast)
    float reliefK = (uT.groundRockLook & 16) != 0 ? 0.45 : 1.0;  // GroundRockLook bit 16: flatter relief (smoother surface)
    float toneMul = lerp(1.0, (0.78 + 0.44 * h) * (0.9 + 0.2 * wpn_value(wp.xy / 900.0)), toneK);
    color *= lerp(1.0, lerp(1.0, toneMul, contrast), weight);   // macro variation + cliff-like contrast
    N = normalize(lerp(N, normalize(macroN + tilt * 0.4 * uT.normalSlopeStrength * reliefK), weight * 0.8));
#endif
}
// CLIFF SKIN fragment (GroundRockLook bit 64): the cliff_side scan projected along the face (terrain_cliff_skin.slang). Two scales: the STRATA (the scan
// blurred 4x, kept at all distances) and the GRAIN (scan minus the blur, faded out as a pixel covers more of its tile: no speckle from low down). The
// big normal is the drawn-shape one (macroN); the scan's tilt only adds on top, weak. Writes the result to globals; crSkinResolve applies it AFTER the
// amplify revert, so nothing outside the skin mask changes.
static float g_skinW = 0.0;
static float3 g_skinRock = float3(0.0);
static float3 g_skinTone = float3(0.3);
static float3 g_skinMacro = float3(0.0, 0.0, 1.0);   // the macro/drawn-shape normal of the skin face (experiment view: no scan normal)   // the colour map's tone under the skin: the bounce albedo
static float3 g_skinN = float3(0.0, 0.0, 1.0);
void crSkin(float3 macroN, float3 wpDx, float3 wpDy, float blocked, float3 baseColor) {
    g_skinW = 0.0;
    float sw = cliffSkinBlockedWeight(blocked, macroN.z);   // CALM: only where the game says unwalkable (the pale walkable slopes stay ground)
    if (sw <= 0.01) return;
    sw = smoothstep(0.0, 0.55, sw);   // same support as the mask, a faster rise: the transition ring no longer shows the biome rock's orange through the skin
    float3 wp = v_worldPos;
    float4 W = cliffSkinAxisW(macroN.xy);
    float cm = cliffSkinCopyMix(wp);
    float3 ahLo = float3(0.0), ahHi = float3(0.0); float3 tilt = float3(0.0); float aoLo = 0.0, used = 0.0, fp = 0.0;
    for (int k = 0; k < 4; ++k) {
        if (W[k] < 0.02) continue;
        float2 ax = cliffSkinAxis(k);
        for (int c = 0; c < 2; ++c) {
            float wc = c == 0 ? 1.0 - cm : cm;
            if (wc < 0.02) continue;
            float2 uv = cliffSkinUV(wp, ax, c), du = cliffSkinUVd(wpDx, ax, c), dv = cliffSkinUVd(wpDy, ax, c);
            float4 a = u_concreteDetail.SampleGrad(float3(uv, 4.0), du, dv);
            float4 aL = u_concreteDetail.SampleGrad(float3(uv, 4.0), du * 4.0, dv * 4.0);
            float4 b = u_concreteDetail.SampleGrad(float3(uv, 5.0), du * 2.0, dv * 2.0);
            float2 t = b.xy * 2.0 - 1.0;
            if (c == 1) t.x = -t.x;   // the mirrored copy runs u backwards
            float wk = W[k] * wc;
            ahHi += a.rgb * wk; ahLo += aL.rgb * wk; tilt += float3(ax * t.x, t.y) * wk; aoLo += b.w * wk; used += wk;
            fp = max(fp, max(length(du), length(dv)));
        }
    }
    float inv = 1.0 / max(used, 1e-4); ahHi *= inv; ahLo *= inv; tilt *= inv; aoLo *= inv;
    const float grainFade = 1.0 - smoothstep(0.0012, 0.0045, fp);   // fp: tile fractions per pixel (0.004 = f25 at 1080p)
    float3 tone = baseColor;
    if (TS_colormapReady != 0) {
        float2 c = float2((wp.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - wp.y) * uT.atlasOneOverWorldUnits);
        float o = 160.0 * uT.atlasOneOverWorldUnits;
        tone = 0.25 * (u_colormap.SampleLevel(c + float2(o, o), 0.0).rgb + u_colormap.SampleLevel(c + float2(-o, o), 0.0).rgb
                     + u_colormap.SampleLevel(c + float2(o, -o), 0.0).rgb + u_colormap.SampleLevel(c + float2(-o, -o), 0.0).rgb);
        tone *= cliffDelightGain(dot(tone, float3(0.299, 0.587, 0.114)), cliffToneReferenceLuma());
    }
    float tl = dot(tone, float3(0.299, 0.587, 0.114));
    float3 rockTint = float3(uT.tintRockR, uT.tintRockG, uT.tintRockB);
    tone = lerp(lerp(float3(tl), tone, 0.25), rockTint * (tl / max(dot(rockTint, float3(0.299, 0.587, 0.114)), 0.05)), 0.2) * 1.35;   // CALM: lighter and greyer than the soil
    float3 ah = 0.5 + (ahLo - 0.5) * 1.1 + (ahHi - ahLo) * 0.95 * grainFade;   // CALM: less contrast, grain -40 %   // strata strong, grain weak and gone at distance
    float3 rock = tone * (max(ah, 0.05) * 2.0) * lerp(1.0, max(aoLo, 0.6), 0.6);   // CALM: cracks never below 0.6
    g_skinW = sw; g_skinRock = rock; g_skinTone = tone; g_skinMacro = macroN;
    g_skinN = normalize(macroN + tilt * uT.normalCliffStrength * (1.2 + 1.2 * grainFade) * 0.6);   // CALM: -40 %
}
void crSkinResolve(inout float3 N, inout float3 baseColor) {
    if (g_skinW <= 0.0) return;
    const float w = smoothstep(0.0, 0.3, g_skinW);   // the base rock layers underneath (orange sandstone) are gone from the first part of the ring on
    baseColor = lerp(baseColor, g_skinRock, w);
    N = normalize(lerp(N, g_skinN, w));
}
void crApply(float3 macroN, float3 wpDx, float3 wpDy, float3 planeLod, float blocked, inout float3 N, inout float3 baseColor) {
    // A stored cliff sheet (the erosion plane) is rock by its own mask, not by slope alone: flat ledges stay rock.
#ifdef MC2_HAS_EROSION_PLANE
    const float sheet = eroPresence(v_worldPos.xy);
#else
    const float sheet = 0.0;   // this shader has no stored plane
#endif
    blocked = max(blocked, sheet);
    // rock by slope inside the sheet, with a noisy 30-45 degree ramp: grass on flat ledges and in the turf edge, soil and stones between, never one alpha line
    const float sheetRock = sheet * smoothstep(0.88, 0.72, abs(macroN.z) + 0.09 * (wpn_value(v_worldPos.xy / 28.0) - 0.5) + 0.06 * (wpn_value(v_worldPos.xy / 9.0) - 0.5));
    float cb = max(cliffRockWeight(abs(macroN.z)), sheetRock);
    if (cb * blocked <= 0.01) return;
    float3 wp = v_worldPos;
    float3 w = abs(macroN); w *= w; w *= w; w /= (w.x + w.y + w.z + 1e-5);
    float3 ah = float3(0.0); float h = 0.0; float3 tilt = float3(0.0); float ao = 0.0;
    for (int i = 0; i < 3; ++i) {
        float wi = w[i];
        if (wi < 0.05) continue;
        // X plane: (y, -z); Y plane: (x, -z); Z plane: (x, -y). Image rows run top-down, so v = -up keeps the scan upright.
        float2 uv  = (i == 0 ? float2(wp.y, -wp.z) : i == 1 ? float2(wp.x, -wp.z) : float2(wp.x, -wp.y)) / CR_TS;
        float2 du  = (i == 0 ? float2(wpDx.y, -wpDx.z) : i == 1 ? float2(wpDx.x, -wpDx.z) : float2(wpDx.x, -wpDx.y)) / CR_TS;
        float2 dv  = (i == 0 ? float2(wpDy.y, -wpDy.z) : i == 1 ? float2(wpDy.x, -wpDy.z) : float2(wpDy.x, -wpDy.y)) / CR_TS;
        float4 a = hexTileGrad(u_concreteDetail, 2.0, uv, du, dv, HEX_ROT_CLIFF, false, float4(0.5));
        float4 b = hexTileGrad(u_concreteDetail, 3.0, uv, du, dv, HEX_ROT_CLIFF, true, float4(0.5, 0.5, 0.5, 0.85));
        float2 t = float2(b.x * 2.0 - 1.0, b.y * 2.0 - 1.0);   // GL normal: +y = image up = world up (or north on the Z plane)
        tilt += (i == 0 ? float3(0.0, t.x, t.y) : i == 1 ? float3(t.x, 0.0, t.y) : float3(t.x, t.y, 0.0)) * wi;
        ah += a.rgb * wi; h += a.a * wi; ao += b.w * wi;
    }
    float wsum = w.x * step(0.05, w.x) + w.y * step(0.05, w.y) + w.z * step(0.05, w.z);
    ah /= max(wsum, 1e-4); h /= max(wsum, 1e-4); ao /= max(wsum, 1e-4); tilt /= max(wsum, 1e-4);
    float m = clamp((cb - 0.5 + (h - 0.5) * 0.6) * 3.0 + 0.5, 0.0, 1.0) * blocked;
    // Full rock coverage replaces both outputs of the older three-plane POM.
    // Its palette also replaces baseColor when a colormap is bound. Preserve
    // the older material through every transition and the missing-colormap path.
    if ((m < 1.0 || TS_colormapReady == 0) && TS_detailReady >= 2)
        mv_cliffMaterial(macroN, planeLod, blocked, N, baseColor);
    if (m <= 0.0) return;
    // Palette tone: four colormap taps ~160 wu around the face average out the vertical smear.
    float3 tone = baseColor;
    if (TS_colormapReady != 0) {
        float2 c = float2((wp.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - wp.y) * uT.atlasOneOverWorldUnits);
        float o = 160.0 * uT.atlasOneOverWorldUnits;
        tone = 0.25 * (u_colormap.SampleLevel(c + float2(o, o), 0.0).rgb + u_colormap.SampleLevel(c + float2(-o, o), 0.0).rgb
                     + u_colormap.SampleLevel(c + float2(o, -o), 0.0).rgb + u_colormap.SampleLevel(c + float2(-o, -o), 0.0).rgb);
        tone *= cliffDelightGain(dot(tone, float3(0.299, 0.587, 0.114)), cliffToneReferenceLuma());
    }
    float tl = dot(tone, float3(0.299, 0.587, 0.114));
    tone = lerp(lerp(float3(tl), tone, 0.6), float3(uT.tintRockR, uT.tintRockG, uT.tintRockB) * (tl / max(dot(float3(uT.tintRockR, uT.tintRockG, uT.tintRockB), float3(0.299, 0.587, 0.114)), 0.05)), 0.3) * 0.85;
    // inside a stored sheet the geometry already holds the large cracks and ledges: the scan keeps its fine grain and colour, not its big drawn crack pattern
    const float sk = 0.2 * sheet;
    ah = lerp(ah, float3(0.5), sk); tilt *= (1.0 - sk);
    float3 rock = tone * (ah * 2.0) * lerp(1.0, ao, 0.8 * (1.0 - sk));
    baseColor = lerp(baseColor, rock, m);
    N = normalize(lerp(N, normalize(macroN + tilt * uT.normalCliffStrength), m));
}

// TERRAIN-BIOME arid (concreteDetail bit 4): desert cliffs and ground, all world-anchored and driven by slope and height. Steep faces are an
// exposed caprock: strata bands along world height with ledges that catch light, vertical joints, per-block facets and a darker weathered
// face. The mid slope below is talus: scattered broken blocks on scree. Flats get wind ripples that fade with the pixel footprint.
// Render-only: reads the macro normal and world position, never the sim heights. `px` = world units per pixel on the ground.
float crHash(float2 p) { float3 q = frac(float3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }
void crDesert(float3 macroN, float px, float wpxy, float rippleMask, bool noBlocks, inout float3 N, inout float3 baseColor) {
    float3 wp = v_worldPos;
    float nz = abs(macroN.z);
    float face = 1.0 - smoothstep(0.30, 0.62, nz);                                // caprock / vertical face
    float talus = smoothstep(0.40, 0.60, nz) * (1.0 - smoothstep(0.78, 0.92, nz)); // broken-block slope
    float flats = smoothstep(0.90, 0.985, nz);
    float2 hn = normalize(macroN.xy + float2(1e-4));                                  // outward horizontal direction of the face
    float2 hp = float2(-hn.y, hn.x);                                                  // along the face
    if (face > 0.01) {
        float warp = wpn_value(wp.xy / 240.0) * 16.0 + wpn_value(wp.xy / 37.0) * 3.0;
        float s = wp.z + warp;
        float band = 0.5 + 0.5 * sin(s * 0.21) * (0.7 + 0.3 * sin(s * 0.047));     // thick beds, world anchored
        float fine = sin(s * 1.9 + wpn_value(wp.xy / 11.0) * 3.0);                  // cross-bedding laminae
        float u = dot(wp.xy, hp) / 15.0, v = s / 9.0;
        float2 cell = float2(floor(u + 0.35 * sin(v * 1.7)), floor(v));
        float blk = crHash(cell);
        float2 f = frac(float2(u + 0.35 * sin(v * 1.7), v));
        float joint = 1.0 - smoothstep(0.0, 0.07, min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * (1.0 + 0.4 * blk));
        float ledge = cos(s * 0.21) * 0.21 * (0.7 + 0.3 * sin(s * 0.047)) + fine * 0.10;
        float3 facet = float3(hn * (blk - 0.5) * 0.8, 0.0) + float3(hp * (crHash(cell + 7.0) - 0.5) * 0.7, 0.0);
        float cap = 1.0 - smoothstep(0.16, 0.46, nz);                               // steepest band: the vertical caprock
        float streak = wpn_value(float2(u * 0.55, s / 70.0));                         // desert-varnish streaks run down the face
        float3 tilt = float3(0.0, 0.0, ledge * (2.4 + 1.2 * cap)) + facet * (1.0 + 0.6 * cap) - float3(hn * joint * (1.1 + 0.5 * cap), 0.0);   // strong normal: lit ledge tops, facets, recessed joints
        float3 faceN = normalize(macroN + tilt * (1.0 - smoothstep(2.0, 9.0, px)));
        N = normalize(lerp(N, faceN, face));
        float tone = lerp(0.50, 1.0, band) * (0.86 + 0.28 * blk) * (1.0 - 0.55 * joint) * (0.92 + 0.08 * fine)
                   * (1.0 + 0.55 * ledge) * (1.0 - 0.30 * smoothstep(0.55, 0.9, streak));   // ledge tops catch light, undersides and streaks go dark
        baseColor *= lerp(float3(1.0), tone * lerp(0.74, 0.58, cap) * float3(1.0, 0.93, 0.86), face);  // darker, redder weathered caprock
    }
    if (talus > 0.01 && !noBlocks) {   // noBlocks: biome TalusBlocks = 0, the option without the scattered talus lumps
        // Scattered broken rock: two cell scales, each rock a jittered, rotated, elongated lump with a noise-ragged outline, in drifts.
        // Rocks show mostly as lit and shaded flanks (normal bump); albedo shifts only slightly so no dark round spots form.
        float rockTone = 0.0; float2 bump = float2(0.0);
        for (int s = 0; s < 2; ++s) {
            float cs = s == 0 ? 11.0 : 29.0;
            float2 g = wp.xy / cs + float(s) * 17.3;
            float2 gi = floor(g), gf = frac(g) - 0.5;
            float h = crHash(gi + float(s) * 5.0);
            if (h < 0.45) continue;   // step(0.45, h) = 0 makes m = 0: this scale adds no bump and no tone (exact skip)
            float2 off = (float2(crHash(gi + 3.1), crHash(gi + 9.7)) - 0.5) * 0.5;
            float a = crHash(gi + 21.0) * 6.2831853;
            float2 q = gf - off;
            float2 qr = float2(cos(a) * q.x + sin(a) * q.y, -sin(a) * q.x + cos(a) * q.y);
            qr.x *= 0.55 + 0.45 * crHash(gi + 4.4);                               // elongated along a random axis
            float rag = 1.0 + 0.9 * (wpn_value(wp.xy / (cs * 0.23) + h * 40.0) - 0.5);
            float r = length(qr) * rag;
            float size = (s == 0 ? 0.14 : 0.20) + 0.16 * h;
            float drift = smoothstep(0.50, 0.72, wpn_value(wp.xy / 110.0 + 4.0 + float(s) * 31.0));
            float m = step(0.45, h) * drift * (1.0 - smoothstep(size * 0.55, size, r));
            float2 d = q / max(length(q), 1e-3);
            bump += -d * m * (s == 0 ? 1.2 : 1.8);
            rockTone = max(rockTone, m * (0.5 + 0.5 * crHash(gi + 8.8)));
        }
        N = normalize(lerp(N, normalize(macroN + float3(bump * (1.0 - smoothstep(1.0, 5.0, px)), 0.0)), talus));
        baseColor *= lerp(1.0, 0.93 + 0.07 * (crHash(floor(wp.xy / 3.0)) - 0.5) * 2.0, talus * rockTone);
        baseColor *= 1.0 + 0.10 * talus * (crHash(floor(wp.xy / 3.0)) - 0.5);
        baseColor *= lerp(float3(1.0), float3(1.06, 1.03, 0.98), talus * (1.0 - rockTone));   // pale scree between the rocks
    }
    if (flats > 0.01 && rippleMask > 0.01) {
        // Sparse, subtle wind ripples: two layers (different wavelength, wandering direction), crests curved by a domain warp and broken
        // into patches by low-frequency noise, so the sand reads as dune-field patches and never as uniform corduroy. Faded well before the
        // crests approach the pixel footprint (wpxy = world units per pixel on the ground).
        float2 rg = float2(0.0);
        for (int l = 0; l < 2; ++l) {
            float seed = float(l) * 13.7;
            float wl = l == 0 ? 21.0 : 37.0;
            float fade = 1.0 - smoothstep(wl * 0.06, wl * 0.22, wpxy);
            if (fade <= 0.0) continue;   // fade * dune would be 0 anyway (exact skip of the dune noise)
            float dune = smoothstep(0.52, 0.74, wpn_value(wp.xy / 330.0 + seed)) * (l == 0 ? 1.0 : 0.7);
            if (fade * dune <= 0.001) continue;
            float ang = 0.9 + float(l) * 0.7 + 1.5 * (wpn_value(wp.xy / 850.0 + seed + 3.0) - 0.5);
            float2 d = float2(cos(ang), sin(ang));
            float2 q = wp.xy + (float2(wpn_value(wp.xy / 120.0 + seed), wpn_value(wp.xy / 120.0 + seed + 9.0)) - 0.5) * 80.0;
            float ph = dot(q, d) / wl * 6.2831853 + 5.0 * wpn_value(wp.xy / 260.0 + seed + 5.0);
            rg += d * (cos(ph) + 0.35 * cos(2.0 * ph)) * fade * dune;   // asymmetric crest: gentle windward, steep lee
        }
        N = normalize(float3(N.xy - rg * 0.045 * flats * rippleMask, N.z));
    }
}
