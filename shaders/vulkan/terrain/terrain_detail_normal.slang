#include "glsl_compat.slang"
// Detail taps fade by TEXEL footprint, not by the old fwidth thresholds (those only engaged at 0.5-1 tile per pixel, never
// at a reachable view). mv_detailTexelGM = geometric-mean (minor and major axis) texels per pixel of the normal array at
// tiling 1, set in main() from the continuous detail-UV derivatives. weight = 1 - smoothstep(L0, L1, log2(texels/pixel));
// at 0 the tap is skipped. The anti-tile taps are NOT thinned with distance: they follow the unchanged fw rules.
// POM is gone: its offset was already clamped to 1/4 pixel, so it moved nothing visible for 8-16 marched layers.
#define DF_L0 2.0
#define DF_L1 4.0
static float mv_detailTexelGM = 0.0;
// GROUND-AO-1: cooked source AO of the grass turf (its normal-texel B channel), weighted by the tap weights; _W = 0 where no layer carries one.
static float3 mv_cavityNormal = float3(0.0); // Unfaded slopes, used only by the material AO proxy.
static float mv_srcAoSum = 0.0, mv_srcAoW = 0.0;
// SHORELINE-SAND-1: share of the natural ground that is beach sand here, 0 when the sand layer is absent (set in main()).
// mv_detailNormal swaps that share of the ground taps for the sand layer and reports its grain luma in mv_sandGrain.
static float mv_sandW = 0.0;
static float mv_sandGrain = 0.0;
static float mv_forestMix = 0.0;   // 0..1 tree-canopy density at this pixel (forest-floor share of grass+dirt; set in main())
float mv_detailFade(float texelsPerPixel) {
    return 1.0 - smoothstep(DF_L0, DF_L1, log2(max(texelsPerPixel, 1e-6)));
}
float3 mv_detailDecode(float3 texel) {
    // Top-row-first NormalGL: green points UP the image, while uv.y/world Y
    // increases DOWN its rows. Convert before undoing any UV rotation.
    return texel * float3(2.0, -2.0, 2.0) + float3(-1.0, 1.0, -1.0);
}
// The moon keeps its authored albedo. A broad crater/regolith tap survives RTS zoom;
// the same texel-footprint fade and hex tiling as earth keep it filtered and untiled.
float3 mv_authoredDetailNormal(float2 worldXY, float2 uvDx, float2 uvDy) {
    float scale = MATV_WU_PER_TILE / (uT.normalFlatPeriod * 4.0);
    float fade = mv_detailFade(mv_detailTexelGM * scale);
    if (fade <= 0.0) return float3(0.0);
    float2 uv = worldXY * (uT.detailTiling / MATV_WU_PER_TILE) * scale;
    float3 n = mv_detailDecode(hexTileGrad(u_matNormalArray,
        float(MAT_LAYER_ROCK), uv, uvDx * scale, uvDy * scale, 1.0, true, float4(0.5)).rgb);
    // TERRAIN-04.3 (MC2_TERRAIN_MOON_LOOK bit 2 -> reserved220 3): a second, 4x finer octave of the same authored normal, offset so its
    // hex cells never line up with the broad tap's; it fades by its own texel footprint, so mid and far ground keep today's look.
    // Callers read only .xy (the tilt), so the two octaves' tilts add. reserved220 <= 2 returns today's expression unchanged.
    if (uT.reserved220 > 2.5) {
        const float fineK = 4.0;
        float fadeF = mv_detailFade(mv_detailTexelGM * scale * fineK);
        float3 fine = float3(0.0);
        if (fadeF > 0.0)
            fine = 0.6 * fadeF * mv_detailDecode(hexTileGrad(u_matNormalArray, float(MAT_LAYER_ROCK), uv * fineK + float2(0.37, 0.61),
                uvDx * (scale * fineK), uvDy * (scale * fineK), 1.0, true, float4(0.5)).rgb);
        return 0.7 * uT.normalFlatStrength * (fade * n + fine);
    }
    return 0.7 * uT.normalFlatStrength * fade * n;
}
// Desaturated soil falls into the colour classifier's rock remainder. Give its
// flat areas turf relief/AO without changing the authored colour or steep rock.
float4 mv_groundDetailWeights(float4 w, float macroNz) {
    float soil = w.x * smoothstep(0.75, 0.95, macroNz);
    return w + float4(-soil, soil, 0.0, 0.0);
}
float3 mv_detailNormal(float4 w, float snowWeight, float2 worldXY, float macroNz, float2 uvDx, float2 uvDy) {
    // Flat rock ground (colour classes that fail the grass/dirt thresholds) also reads as forest floor under trees; slopes stay rock.
    float forestRock = smoothstep(0.75, 0.95, macroNz);
    float wForest = mv_forestMix * (w.y + w.z + w.x * forestRock);
    w.x *= 1.0 - mv_forestMix * forestRock; w.y *= 1.0 - mv_forestMix; w.z *= 1.0 - mv_forestMix;
    // The beach takes its share of the natural ground from every class (the weights are renormalised by sharing, not summing).
    const float wSand = mv_sandW;
    w.xyz *= 1.0 - wSand; wForest *= 1.0 - wSand;
    float2 uv = worldXY * (uT.detailTiling / MATV_WU_PER_TILE);
    float2 uvRock     = uv * (MATV_TILING.x / 3.0);
    float2 uvGrass    = uv * MATV_TILING.y;
    float2 uvDirt     = uv * MATV_TILING.z;
    float2 uvConcrete = uv * MATV_TILING.w;
    float2 uvSnow     = uv * MATV_TILING_SNOW;
    // Screen-space derivative AA (GL fwRock/fwGrass/...): fade a layer to 0 as its
    // tiling goes sub-pixel. main() supplies the continuous UV footprint.
    float2 uvWidth = abs(uvDx) + abs(uvDy);
    float fwRock     = clamp(1.0 - (length(uvWidth * (MATV_TILING.x / 3.0)) - 0.5) * 2.0, 0.0, 1.0);
    float fwGrass    = clamp(1.0 - (length(uvWidth * MATV_TILING.y) - 0.5) * 2.0, 0.0, 1.0);
    float fwDirt     = clamp(1.0 - (length(uvWidth * MATV_TILING.z) - 0.5) * 2.0, 0.0, 1.0);
    float fwConcrete = clamp(1.0 - (length(uvWidth * MATV_TILING.w) - 0.5) * 2.0, 0.0, 1.0);
    float fwSnow     = clamp(1.0 - (length(uvWidth * MATV_TILING_SNOW) - 0.5) * 2.0, 0.0, 1.0);
    float dfRock     = mv_detailFade(mv_detailTexelGM * (MATV_TILING.x / 3.0));
    float dfGrass    = mv_detailFade(mv_detailTexelGM * MATV_TILING.y);
    float dfGrassMac = mv_detailFade(mv_detailTexelGM * MATV_TILING.y * 0.29);
    float dfDirt     = mv_detailFade(mv_detailTexelGM * MATV_TILING.z);
    float dfConcrete = mv_detailFade(mv_detailTexelGM * MATV_TILING.w);
    float dfSnow     = mv_detailFade(mv_detailTexelGM * MATV_TILING_SNOW);

    // Anti-tile scale per material (GL :382-385: tiling>=4 full, <=1 off). Near only.
    float atsRock  = lerp(0.0, 3.0, clamp((MATV_TILING.x - 1.0) / 3.0, 0.0, 1.0));
    float atsGrass = lerp(0.0, 3.0, clamp((MATV_TILING.y - 1.0) / 3.0, 0.0, 1.0));
    float atsDirt  = lerp(0.0, 3.0, clamp((MATV_TILING.z - 1.0) / 3.0, 0.0, 1.0));
    float atsConc  = lerp(0.0, 3.0, clamp((MATV_TILING.w - 1.0) / 3.0, 0.0, 1.0));

    #ifdef TERRAIN_COMPATIBILITY
    bool needAo = TS_aoMatOn;   // unchanged compatibility GLSL path has no terrain cache
    #else
    // Material AO proxy reads these taps only while aoFade (terrain_tier1) is above zero (turf under 4 texels per pixel); past it the result is constant (exact).
    bool needAo = kTerrainCache == 2 || (TS_aoMatOn && log2(max(mv_detailTexelGM * MATV_TILING.y, 1e-6)) < 2.0);
    #endif
    float3 dN = float3(0.0);
    // rock: boost/3 (GL parity — rock detail was too dense/strong). GL :392-397.
    if (w.x > 0.01 && (fwRock != 0.0 || needAo) && (dfRock > 0.0 || needAo)) {
        float4 s = (atsRock > 0.01 && fwRock > 0.4)
               ? mv_sampleAntiTileArr(MAT_LAYER_ROCK, uvRock, atsRock, uvDx * (MATV_TILING.x / 3.0), uvDy * (MATV_TILING.x / 3.0), fwRock)
               : u_matNormalArray.SampleGrad(float3(uvRock, float(MAT_LAYER_ROCK)), uvDx * (MATV_TILING.x / 3.0), uvDy * (MATV_TILING.x / 3.0));
        dN += w.x * (MATV_NORMAL_BOOST.x / 3.0) * fwRock * dfRock * mv_detailDecode(s.rgb);
        mv_cavityNormal += w.x * (MATV_NORMAL_BOOST.x / 3.0) * mv_detailDecode(s.rgb);
    }
    // Forest floor (under trees): mv_forestMix is the tree-canopy density mask; it takes that share of the grass, dirt and flat-rock weights
    // (same tiling and boost bound as the turf it replaces).
    if (wForest > 0.01 && (fwGrass != 0.0 || needAo) && (dfGrass > 0.0 || needAo)) {
        float4 sf = (atsGrass > 0.01 && fwGrass > 0.4)
                ? mv_sampleAntiTileArr(MAT_LAYER_FOREST, uvGrass * 0.8, atsGrass, uvDx * MATV_TILING.y * 0.8, uvDy * MATV_TILING.y * 0.8, fwGrass)
                : u_matNormalArray.SampleGrad(float3(uvGrass * 0.8, float(MAT_LAYER_FOREST)), uvDx * MATV_TILING.y * 0.8, uvDy * MATV_TILING.y * 0.8);
        dN += wForest * MATV_NORMAL_BOOST.y * 1.2 * fwGrass * dfGrass * mv_detailDecode(sf.rgb);
        mv_cavityNormal += wForest * MATV_NORMAL_BOOST.y * 1.2 * mv_detailDecode(sf.rgb);
    }
    if (w.y > 0.01 && (fwGrass != 0.0 || needAo)) {
        if (dfGrass > 0.0 || needAo) {
            float4 s = (atsGrass > 0.01 && fwGrass > 0.4)
                   ? mv_sampleAntiTileArr(MAT_LAYER_GRASS, uvGrass, atsGrass, uvDx * MATV_TILING.y, uvDy * MATV_TILING.y, fwGrass)
                   : u_matNormalArray.SampleGrad(float3(uvGrass, float(MAT_LAYER_GRASS)), uvDx * MATV_TILING.y, uvDy * MATV_TILING.y);
            dN += w.y * MATV_NORMAL_BOOST.y * fwGrass * dfGrass * mv_detailDecode(s.rgb);
            mv_cavityNormal += w.y * MATV_NORMAL_BOOST.y * mv_detailDecode(s.rgb);
            mv_srcAoSum += w.y * s.b; mv_srcAoW += w.y;
        }
        // GRASS-GROUND-NORMAL: a second, larger-scale tap of the turf (0.29x, rotated ~37 deg) so the
        // tuft/dirt-gap clumps vary over ~1300 wu and the 384 wu tile does not repeat. Its own fade.
        if (dfGrassMac > 0.0 || needAo) {
            const float2x2 kGrassMacroRot = glsl_mat2(0.8, 0.6, -0.6, 0.8) * 0.29;
            float2 gmDx = mul(kGrassMacroRot, uvDx * MATV_TILING.y), gmDy = mul(kGrassMacroRot, uvDy * MATV_TILING.y);
            float fwGrassMacro = clamp(1.0 - (length(uvWidth * MATV_TILING.y * 0.29) - 0.5) * 2.0, 0.0, 1.0);
            // The restored flat-soil relief must untile its macro and fine taps too.
            float2 gm = mv_detailDecode(hexTileGrad(u_matNormalArray, float(MAT_LAYER_GRASS), mul(kGrassMacroRot, uvGrass), gmDx, gmDy, 1.0, true, float4(0.5)).rgb).xy;
            // Rotate the sampled slope back into terrain space.
            dN.xy += w.y * MATV_NORMAL_BOOST.y * 0.6 * fwGrassMacro * dfGrassMac * mul(transpose(glsl_mat2(0.8, 0.6, -0.6, 0.8)), gm);
            mv_cavityNormal.xy += w.y * MATV_NORMAL_BOOST.y * 0.6 * mul(transpose(glsl_mat2(0.8, 0.6, -0.6, 0.8)), gm);
        }
    }
    // GROUND-DETAIL-FINE-1 (owner 11-23, base terrain too coarse): one 4.3x finer, rotated tap of the turf and of the dirt, so
    // the mid-zoom ground carries ~90-180 wu detail on top of the 384/768 wu tiles. Each has its own texel-footprint fade
    // (dfFine) and fwidth fade (fwFine), so it vanishes as it goes sub-pixel instead of speckling at distance.
    {
        const float kFine = 4.3;
        const float2x2 kFineUnit = glsl_mat2(0.6, 0.8, -0.8, 0.6);
#ifdef TERRAIN_COMPATIBILITY
        const float2x2 kFineRot = glsl_mat2(2.58, 3.44, -3.44, 2.58); // glslang-folded rotation
#else
        const float2x2 kFineRot = kFineUnit * kFine;
#endif
        const float2x2 kFineBack = transpose(kFineUnit);
        float dfGrassFine = mv_detailFade(mv_detailTexelGM * MATV_TILING.y * kFine);
        float dfDirtFine  = mv_detailFade(mv_detailTexelGM * MATV_TILING.z * kFine);
        if (w.y > 0.01 && (dfGrassFine > 0.0 || needAo)) {
            float fwFine = clamp(1.0 - (length(uvWidth * MATV_TILING.y * kFine) - 0.5) * 2.0, 0.0, 1.0);
            float2 g = mv_detailDecode(hexTileGrad(u_matNormalArray, float(MAT_LAYER_GRASS), mul(kFineRot, uvGrass),
                                 mul(kFineRot, uvDx * MATV_TILING.y), mul(kFineRot, uvDy * MATV_TILING.y), 1.0, true, float4(0.5)).rgb).xy;
            dN.xy += w.y * MATV_NORMAL_BOOST.y * 0.8 * fwFine * dfGrassFine * mul(kFineBack, g);
            mv_cavityNormal.xy += w.y * MATV_NORMAL_BOOST.y * 0.8 * mul(kFineBack, g);
        }
        if (w.z > 0.01 && (dfDirtFine > 0.0 || needAo)) {
            float fwFine = clamp(1.0 - (length(uvWidth * MATV_TILING.z * kFine) - 0.5) * 2.0, 0.0, 1.0);
            float2 g = mv_detailDecode(hexTileGrad(u_matNormalArray, float(MAT_LAYER_DIRT), mul(kFineRot, uvDirt),
                                 mul(kFineRot, uvDx * MATV_TILING.z), mul(kFineRot, uvDy * MATV_TILING.z), 1.0, true, float4(0.5)).rgb).xy;
            dN.xy += w.z * MATV_NORMAL_BOOST.z * 0.8 * fwFine * dfDirtFine * mul(kFineBack, g);
            mv_cavityNormal.xy += w.z * MATV_NORMAL_BOOST.z * 0.8 * mul(kFineBack, g);
        }
    }
    // TERRAIN-NORMAL-UNIFORM: a large-scale rotated tap of the sand (0.31x, ~53 deg) so its own lattice never repeats at mid zoom,
    // the way the turf has its macro tap. Own texel-footprint and fwidth fades.
    float dfDirtMac = mv_detailFade(mv_detailTexelGM * MATV_TILING.z * 0.31);
    if (w.z > 0.01 && (dfDirtMac > 0.0 || needAo)) {
        const float2x2 kDirtMacroUnit = glsl_mat2(0.6, 0.8, -0.8, 0.6);
#ifdef TERRAIN_COMPATIBILITY
        const float2x2 kDirtMacroRot = glsl_mat2(0.186, 0.248, -0.248, 0.186); // glslang-folded rotation
#else
        const float2x2 kDirtMacroRot = kDirtMacroUnit * 0.31;
#endif
        float fwDirtMacro = clamp(1.0 - (length(uvWidth * MATV_TILING.z * 0.31) - 0.5) * 2.0, 0.0, 1.0);
        float2 dm = mv_detailDecode(hexTileGrad(u_matNormalArray, float(MAT_LAYER_DIRT), mul(kDirtMacroRot, uvDirt),
                                  mul(kDirtMacroRot, uvDx * MATV_TILING.z), mul(kDirtMacroRot, uvDy * MATV_TILING.z), 1.0, true, float4(0.5)).rgb).xy;
        dN.xy += w.z * MATV_NORMAL_BOOST.z * 0.6 * fwDirtMacro * dfDirtMac * mul(transpose(kDirtMacroUnit), dm);
        mv_cavityNormal.xy += w.z * MATV_NORMAL_BOOST.z * 0.6 * mul(transpose(kDirtMacroUnit), dm);
    }
    if (w.z > 0.01 && (fwDirt != 0.0 || needAo) && (dfDirt > 0.0 || needAo)) {
        float4 s = (atsDirt > 0.01 && fwDirt > 0.4)
               ? mv_sampleAntiTileArr(MAT_LAYER_DIRT, uvDirt, atsDirt, uvDx * MATV_TILING.z, uvDy * MATV_TILING.z, fwDirt)
               : u_matNormalArray.SampleGrad(float3(uvDirt, float(MAT_LAYER_DIRT)), uvDx * MATV_TILING.z, uvDy * MATV_TILING.z);
        dN += w.z * MATV_NORMAL_BOOST.z * fwDirt * dfDirt * mv_detailDecode(s.rgb);
        mv_cavityNormal += w.z * MATV_NORMAL_BOOST.z * mv_detailDecode(s.rgb);
    }
    // Beach sand: its own fine grain tap (hex-untiled) plus one large rotated tap so the lattice never repeats along a long shore.
    if (wSand > 0.01 && (fwDirt != 0.0 || needAo) && (dfDirt > 0.0 || needAo)) {
        float4 s = (atsDirt > 0.01 && fwDirt > 0.4)
               ? mv_sampleAntiTileArr(MAT_LAYER_SAND, uvDirt, atsDirt, uvDx * MATV_TILING.z, uvDy * MATV_TILING.z, fwDirt)
               : u_matNormalArray.SampleGrad(float3(uvDirt, float(MAT_LAYER_SAND)), uvDx * MATV_TILING.z, uvDy * MATV_TILING.z);
        dN += wSand * MATV_NORMAL_BOOST.z * fwDirt * dfDirt * mv_detailDecode(s.rgb);
        mv_cavityNormal += wSand * MATV_NORMAL_BOOST.z * mv_detailDecode(s.rgb);
        mv_sandGrain = (s.a - 0.5) * fwDirt * dfDirt;
        if (dfDirtMac > 0.0) {
            const float2x2 kSandMacroUnit = glsl_mat2(0.8, -0.6, 0.6, 0.8);
#ifdef TERRAIN_COMPATIBILITY
            const float2x2 kSandMacroRot = glsl_mat2(0.296, -0.222, 0.222, 0.296); // glslang-folded rotation
#else
            const float2x2 kSandMacroRot = kSandMacroUnit * 0.37;
#endif
            float2 sm = mv_detailDecode(hexTileGrad(u_matNormalArray, float(MAT_LAYER_SAND), mul(kSandMacroRot, uvDirt),
                                      mul(kSandMacroRot, uvDx * MATV_TILING.z), mul(kSandMacroRot, uvDy * MATV_TILING.z), 1.0, true, float4(0.5)).rgb).xy;
            dN.xy += wSand * MATV_NORMAL_BOOST.z * 0.5 * dfDirtMac * mul(transpose(kSandMacroUnit), sm);
        }
    }
    if (w.w > 0.01 && (fwConcrete != 0.0 || needAo) && (dfConcrete > 0.0 || needAo)) {
        float4 s = (atsConc > 0.01 && fwConcrete > 0.4)
               ? mv_sampleAntiTileArr(MAT_LAYER_CONCRETE, uvConcrete, atsConc, uvDx * MATV_TILING.w, uvDy * MATV_TILING.w, fwConcrete)
               : u_matNormalArray.SampleGrad(float3(uvConcrete, float(MAT_LAYER_CONCRETE)), uvDx * MATV_TILING.w, uvDy * MATV_TILING.w);
        dN += w.w * MATV_NORMAL_BOOST.w * fwConcrete * dfConcrete * mv_detailDecode(s.rgb);
        mv_cavityNormal += w.w * MATV_NORMAL_BOOST.w * mv_detailDecode(s.rgb);
    }
    if (snowWeight > 0.01 && (fwSnow != 0.0 || needAo) && (dfSnow > 0.0 || needAo)) {
        float3 snowDec = mv_detailDecode(u_matNormalArray.SampleGrad(float3(uvSnow, float(MAT_LAYER_SNOW)), uvDx * MATV_TILING_SNOW, uvDy * MATV_TILING_SNOW).rgb);
        dN += snowWeight * 0.9 * uT.normalFlatStrength * fwSnow * dfSnow * snowDec;
        mv_cavityNormal += snowWeight * 0.9 * uT.normalFlatStrength * snowDec;
    }
    return dN;
}
