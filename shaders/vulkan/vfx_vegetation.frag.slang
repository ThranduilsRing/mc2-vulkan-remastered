// Opaque cutouts sharing the terrain's current lighting and shadow inputs.
// Native Slang port of vfx_vegetation.frag -- interface preserved exactly (locations
// 0/2..9 in, MRT locations 0/1 out, set 1 binding 0 atlas, set 3 terrain resources
// via include/terrain_frame_vk_set3.slang, spec constants 0/1) -- see SLANG-CONVERT
// batch 07. The MC2_RT_SUN_SHADOWS variant keeps the existing -allow-glsl bridge to
// include/rt_sun_shadow.glsl (wrapper vfx_vegetation_shade_rt.frag.slang carries the
// slang-allow-glsl marker), exactly as the terrain baked RT fragment does; every other
// include is native. kDepthOnly returns a zeroed output struct (GLSL returns with the
// outputs unwritten; the depth-only pipeline has no color attachments to read them).
#include "include/terrain_frame_vk_set3.slang"
[[vk::constant_id(2)]] const bool kDebugViewSpec = true;
#define DV_ENABLED kDebugViewSpec
#include "terrain/debug_view.slang"
#ifdef MC2_RT_SUN_SHADOWS
#include "include/rt_sun_shadow.glsl"
#endif
#include "terrain/ground_lighting.slang"
#include "terrain/world_patch_noise.slang"
#include "../include/axis.slang"   // mc2ToRender: cameraPosMC2 is in Stuff space
#include "include/rock_ellipsoid.slang"   // the ground's patch field and palette (terrain_tier1.frag uses the same)

// Native twin of the one render_contract.hglsl helper this pass calls (shaders/include/
// render_contract.hglsl stays for its many GLSL consumers): the shadow-handled GBuffer1
// encoding, identical math.
float4 rc_gbuffer1_shadowHandled(float3 normal) {
    return float4(normal * 0.5 + 0.5, 1.0);
}

[[vk::binding(0, 1)]] Sampler2DArray<float4> uAtlas;
[[vk::binding(16, 3)]] Sampler2D<float4> u_macroGradient;
[[vk::constant_id(0)]] const bool kDepthOnly = false;   // the depth pre-pass pipeline: same alpha tests, no shading
[[vk::constant_id(1)]] const bool kFringe = false;

struct FOut {
    float4 color : SV_Target0;
    float4 normal : SV_Target1;
};

float3 rootNormal(float3 v_rootPos) {
    float2 cell = float2(v_rootPos.x + uT.halfMap, uT.halfMap - v_rootPos.y) / 128.0;
    return normalize(float3(u_macroGradient.SampleLevel((cell + 1.5) / float(uT.mapSide + 2), 0.0).rg, 1.0));
}
float3 rootMacro(float3 v_rootPos, uint v_flags) {
    float2 uv = float2((v_rootPos.x-uT.atlasTopLeftX)*uT.atlasOneOverWorldUnits,
                  (uT.atlasTopLeftY-v_rootPos.y)*uT.atlasOneOverWorldUnits);
    float3 macro = uT.colormapReady != 0 ? u_colormap.SampleLevel(uv, 0.0).rgb : float3(0.4, 0.45, 0.25);
    // P1 weeds are rooted in the pad/road. Sample its atlas material where a
    // cement word exists; baked-overlay-only cells keep their local macro tint.
    if ((v_flags & 64u) != 0u && uT.useCement != 0 && uT.mapSide > 0) {
        int2 cell = clamp(int2(floor(float2(v_rootPos.x+uT.halfMap, uT.halfMap-v_rootPos.y)/128.0)), int2(0), int2(uT.mapSide-1));
        uint word = uC_cementWordsF[cell.x+cell.y*uT.mapSide];
        if ((word & 0x80000000u) != 0u) {
            uint layer = word & 0xffffu;
            float2 local = frac(float2(v_rootPos.x, -v_rootPos.y)/max(uT.cementWUPT, 1.0));
            macro = u_cementArt.SampleLevel(float3(local, float(layer)), 0.0).rgb * float3(uT.missionFlatR, uT.missionFlatG, uT.missionFlatB);
        }
    }
    return macro;
}
static const float kVegShoreDryWU = 70.0;   // the sward is driest at the beach and greens over this height above water
static const float kBladeLift = 1.05;       // blades read a little lighter than the ground patch under them (1.15 bleached the field)
// Per-blade scale (wu) for the footprint fade. Measured: field blades are 4.5 wu tall x 0.7-1.3 (recipe height), 6 wu apart,
// cards ~7 wu wide. Footprint (wu/px; fov 40, 1080p): 205644 / owner_lowwide ~1.75 across at the look-at and 4-20 along depth
// (camera pitch 12.5 / 5 deg), near field under 1. 4.5 = full detail below ~1 wu/px, the card mean past ~3.2 wu/px.
static const float kBladePickWU = 4.5;
#ifdef VEGETATION_SHADE_EARLY_TESTS
[earlydepthstencil]
#endif
[shader("fragment")]
FOut main(
    [[vk::location(0)]] float2 v_uv,
    [[vk::location(2)]] nointerpolation uint v_flags,
    [[vk::location(3)]] float4 v_vegData,
    [[vk::location(4)]] float2 v_vegAux,   // y = travelling gust strength (grass only, vegetation_vk.glsl)
    [[vk::location(5)]] float3 v_cardNormal,
    [[vk::location(6)]] float3 v_worldPos,
    [[vk::location(7)]] nointerpolation float3 v_rootPos,
    [[vk::location(8)]] nointerpolation uint v_atlasLayer,
    [[vk::location(9)]] float3 v_shadowWorld)
{
    FOut o;
    o.color = float4(0.0);
    o.normal = float4(0.0);
    float footprintWU = wpnFootprint(v_worldPos.xy);   // world units per pixel, before the discard (derivatives)
#ifdef MC2_RT_SUN_SHADOWS
    rtSunPixelWorld = rtSunFinestPixelWorld(ddx(v_worldPos.xy), ddy(v_worldPos.xy));   // sun cache screen-footprint switch
    rtSunPixelDx = ddx(v_worldPos); rtSunPixelDy = ddy(v_worldPos);   // the pixel's footprint for the cutout filter
#endif
    bool rock = (v_flags & 192u) == 192u;
    // A rock is an ellipsoid ray-traced inside its billboard: outside it the quad is discarded; inside, hit point and smooth normal replace the quad's.
    float3 rockP = v_worldPos;
    float3 rockNrm = float3(0.0, 0.0, 1.0);
    float rockUp = 0.0;
    if (rock) {
        float3 radii = rockRadii(v_vegData.x, v_flags & 3u, v_vegAux.x);
        float3 centre = rockCentre(v_rootPos, radii, v_vegData.x);
        float cy = cos(v_vegAux.y), sy = sin(v_vegAux.y);
        float3 ro = mc2ToRender(uT.cameraPosMC2.xyz);
        float3 rd = normalize(v_worldPos - ro);
        float3 o_ = ro - centre;
        float3 oL = float3(o_.x * cy + o_.y * sy, -o_.x * sy + o_.y * cy, o_.z) / radii;
        float3 dL = float3(rd.x * cy + rd.y * sy, -rd.x * sy + rd.y * cy, rd.z) / radii;
        float qa = dot(dL, dL), qb = dot(oL, dL), qc = dot(oL, oL) - 1.0;
        float disc = qb * qb - qa * qc;
        if (disc < 0.0) discard;
        float t = (-qb - sqrt(disc)) / qa;
        float3 hL = oL + dL * t;                                    // on the unit sphere in the stone's scaled frame
        float3 nL = normalize(hL / radii);
        if (hL.z * radii.z + centre.z < v_rootPos.z - 0.02 * v_vegAux.x) discard;   // the part under the ground
        rockNrm = normalize(float3(nL.x * cy - nL.y * sy, nL.x * sy + nL.y * cy, nL.z));
        rockP = ro + rd * t;
        rockUp = hL.z;
    }
    // The ground-cover preset's colour bytes (vegetation_preset.h packLook); all zero (no preset) reads as neutral.
    uint lookBits = v_flags >> 8u;
    float lookDry = float(lookBits & 255u) * (1.0 / 255.0);
    float lookVar = lookBits == 0u ? 1.0 : float((lookBits >> 8u) & 255u) * (1.0 / 128.0);
    float lookLift = lookBits == 0u ? 1.0 : float((lookBits >> 16u) & 255u) * (1.0 / 128.0);
    float4 texel = uAtlas.Sample(float3(v_uv, float(v_atlasLayer)));
    if (rock) texel = float4(0.5, 0.5, 0.5, 1.0);   // rocks are opaque: no card cutout
    // Coarse mips average thin blades toward zero alpha, so a fixed 0.5 cut erases distant grass
    // into speckles; lift alpha with the sampled mip level (spatial, per pixel) to keep its cover.
    float alphaLift = 1.0 + 0.30 * max(uAtlas.CalculateLevelOfDetail(v_uv), 0.0);
    float alpha = texel.a * alphaLift;
    // Integrate the existing cutout edge over a pixel footprint, without history.
    float edge = max(fwidth(alpha), 1.0 / 255.0);
    float coverage = clamp((alpha - 0.5) / edge + 0.5, 0.0, 1.0);
    // Only opaque cores occlude other cards. Fractional edges blend after every core.
    if (kFringe ? (coverage <= 0.02 || coverage >= 1.0) : coverage < 1.0) discard;
    // Spatial coverage fade: no history or frame-dependent noise, and no shrinking bushes.
    float2 coverageKey = floor(v_rootPos.xy * 4.0) + floor(v_uv * 256.0);
    float coverageRank = frac(52.9829189 * frac(dot(coverageKey, float2(0.06711056, 0.00583715))));
    if (v_atlasLayer >= 4u && v_vegAux.x <= coverageRank) discard;
    if (kDepthOnly) return o;
    float3 macro = rootMacro(v_rootPos, v_flags);
    // Cards are painted in the mission palette (data/vegetation/palettes/mc2_01.json):
    // their own hue and value separate species and contrast with the ground. The
    // ground sets exposure (sand stays bright, night stays dark) and keeps a share
    // of its hue so other biomes still read; kPaletteGround is the ground luma the
    // cards were painted against.
    const float kPaletteGround = 0.34;
    float cardValue = dot(texel.rgb, float3(0.299, 0.587, 0.114));
    float groundValue = dot(macro, float3(0.299, 0.587, 0.114));
    float3 groundTone = macro * lerp(0.75, 1.15, clamp(cardValue*2.0, 0.0, 1.0));
    // Owner 2026-11-10: "grass should only take about 15% of its color from the ground - we
    // need contrast" (shrubs read as ground-coloured blobs on sand). Every card keeps 85% of
    // its own palette hue (was grass/tufts 0.75, woody 0.75); the ground's 15% plus its value
    // (night stays dark) are all it inherits, and a bright ground lifts it at most 1.2x.
    const float kVegOwnHue = 0.85;
    bool woody = v_atlasLayer >= 4u;
    float3 painted = texel.rgb * clamp(groundValue / kPaletteGround, 0.45, 1.2);
    float3 albedo = lerp(groundTone, painted, kVegOwnHue);
    // Stable per-instance value and warm/cool jitter, so a patch is not one flat tone.
    float jitter = frac(v_vegData.x * 7.31);
    albedo *= lerp(1.0, lerp(0.80, 1.16, jitter), lookVar) * lerp(woody ? float3(1.08,1.04,0.78) : float3(1.05,0.98,0.88), float3(0.93,1.03,1.01), v_vegData.x);
    // Snow-biome cards keep their own colour with a light dusting; 0.65 of the white ground turned trees into white ghosts (owner 11-27).
    if ((v_flags & 128u) != 0u) albedo = lerp(albedo,macro*float3(1.03,1.03,1.08),0.15);
    // Grass blades: olive-dark roots under the canopy, light straw tips, and the
    // gust band brightens bent blades (their sheen faces up) so waves read from above.
    float tip = 1.0 - v_vegData.y;
    bool grass = v_atlasLayer < 4u && (v_flags & 192u) == 0u;
    float bladeFade = 1.0;   // 1 = blades resolved, 0 = sub-pixel: every per-blade term averages to its mean
    if (grass) {
        // Owner ref 3 (2026-11-10, gameplay camera): the sward is one mottled carpet. Blades take
        // the SAME world patch field and palette as the ground (world_patch_noise.slang), so a dry
        // patch on the ground is a dry patch in the grass above it; drier toward the shore.
        // Per-blade picks only add close-up grain (refs 1/2).
        float value = dot(albedo, float3(0.299, 0.587, 0.114));
        float pick = frac(v_vegData.x * 13.71);
        // Same footprint fade as the ground (speckle) and, for the per-blade picks, a blade-spacing fade: far away
        // the field shows the patch colour, not salt-and-pepper.
        float2 field = worldPatchField(v_rootPos.xy, footprintWU);
        bladeFade = wpnFade(footprintWU, kBladePickWU);
        field.x = clamp(0.5 + (field.x - 0.5) * lookVar + (pick - 0.5) * 0.20 * bladeFade * lookVar, 0.0, 1.0);
        float shore = 1.0 - smoothstep(6.0, kVegShoreDryWU, v_rootPos.z - uT.shorelineWaterElev);
        // The card keeps blade-to-blade value; straw reads lighter than olive as in the reference.
        // Far away the per-blade brightness (card texel + per-instance jitter) averages toward 1 instead of aliasing.
        float bladeValue = kBladeLift * lerp(1.0, value / 0.46, bladeFade);
        float3 sward = worldPatchColor(field, 0.50 * shore) * bladeValue;
        sward = lerp(sward, float3(0.80, 0.70, 0.44) * bladeValue, lookDry);   // sun-bleached straw
        // A few dry blades and tips up close; kept light so the shared patch field, not per-blade straw, sets the look.
        float dryTip = smoothstep(0.85, 1.0, tip) * 0.15;
        float dry = lerp(dryTip + 0.03, pick < 0.05 ? 0.6 : dryTip, bladeFade);   // 0.03 = the dry-pick mean
        albedo = lerp(groundTone, lerp(sward, WPN_STRAW * bladeValue, dry), kVegOwnHue);   // 15% ground, as for every card
        albedo *= lerp(float3(0.85, 0.88, 0.82), lerp(float3(0.62, 0.68, 0.52), float3(1.0), smoothstep(0.0, 0.55, tip)), bladeFade);   // root-to-tip gradient is sub-pixel far away: its mean
        albedo *= 1.0 + v_vegAux.y * (0.05 + 0.10 * tip);
        albedo *= lerp(float3(1.0), float3(1.10, 1.06, 0.92), lookDry) * lookLift;
        // Field wildflowers: white heads (a few yellow) on the tops of short stalks.
        if ((v_flags & 12u) == 12u) {
            float exposure = clamp(groundValue / kPaletteGround, 0.45, 1.6);
            float3 flower = (pick < 0.15 ? float3(0.78, 0.62, 0.16) : float3(0.86, 0.86, 0.80)) * exposure;
            // Sub-pixel heads settle to their population mean in the meadow tint.
            float3 flowerMean = lerp(float3(0.78, 0.62, 0.16), float3(0.86, 0.86, 0.80), 0.85) * exposure;
            albedo = lerp(lerp(albedo, flowerMean, 0.30), tip > 0.70 ? flower : albedo, bladeFade);
        }
    }
    float3 rockN = float3(0.0, 0.0, 1.0);
    if (rock) {
        rockN = rockNrm;
        // The stone is the terrain's own colour, desaturated a little and varied per stone, so it sits in the ground instead of popping bright.
        float pickTone = frac(v_vegData.x * 9.17);
        float lum = dot(macro, float3(0.299, 0.587, 0.114));
        float3 stone = lerp(macro, float3(lum), 0.35) * lerp(1.00, 1.45, pickTone);
        stone *= lerp(float3(1.04, 1.0, 0.94), float3(0.95, 0.98, 1.04), step(0.62, frac(v_vegData.x * 5.31)));   // warm or cool
        float grain = frac(sin(dot(floor(rockP * 2.2), float3(12.9898, 78.233, 37.719))) * 43758.5453);
        stone *= 1.0 + (grain - 0.5) * 0.24 * wpnFade(footprintWU, 0.6);                                       // fine grain, gone where sub-pixel
        stone *= lerp(0.85, 1.0, smoothstep(-0.6, 0.3, rockUp));                                                  // darker where it meets the ground
        albedo = stone * lookLift;
    }
    float3 rootN = rootNormal(v_rootPos);
    float3 cardN = normalize(dot(v_cardNormal, uEnv.sunDirLive.xyz) >= 0.0 ? v_cardNormal : -v_cardNormal);
    // Card facing (yaw/tilt) shades each blade differently; sub-pixel it aliases, so grass settles on the ground normal.
    float3 N = rock ? rockN : normalize(lerp(rootN, cardN, 0.30*(1.0-v_vegData.y)*bladeFade));
    float staticS = uT.enableShadows != 0 ? terrainStaticShadow(v_shadowWorld) : 1.0;
    float dynS = terrainDynamicShadow(v_shadowWorld, rootN);
#ifdef MC2_RT_SUN_SHADOWS
    if (uT.enableShadows != 0 && v_shadowWorld.z >= uT.shorelineWaterElev)
        staticS = min(staticS, rtSunShadowFactorCeil(v_shadowWorld, rootN, moverFrame.sun.xyz, false, min(staticS, dynS)));
#endif
    float shadow = min(staticS, dynS);
    float normalLight = computeNdotLBand(N, uEnv.sunDirLive.xyz);
    // Thin-leaf transmission, bounded and shadowed with direct light once.
    if (!rock) normalLight += 0.08 * max(dot(-cardN, uEnv.sunDirLive.xyz), 0.0) * (1.0-v_vegData.y);
    // Grass tips are thin enough to glow when backlit (either card face).
    if (grass) normalLight += 0.10 * bladeFade * tip * tip * abs(dot(cardN, uEnv.sunDirLive.xyz));
    const float3 dvSrcAlbedo = albedo;
    albedo = dvAlbedo(albedo);   // scene debug views: clay / lighting only
    float3 lit = uT.lightingEnabled != 0 ? shadeGround(albedo, rock ? N : rootN, normalLight, shadow, 0.0, rock ? rockP : v_worldPos, rootN, false, 0.0) : albedo;
    float3 dvRgb;
    if (dvUnlit(dvSrcAlbedo, N, dvRgb)) lit = dvRgb;
    o.color = float4(lit, kFringe ? coverage : 1.0);
    o.normal = rc_gbuffer1_shadowHandled(N);
    o.normal.a = 0.9375; // Grass remains shadow-handled (>0.5), distinct from solid trees for ground UI.
    return o;
}
