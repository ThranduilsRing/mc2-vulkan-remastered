// terrain_forest_floor.slang -- needle and leaf litter under the trees. Roads, slabs and the airfield are left alone.
// GroundRockLook bit 32768 (cleared by the renderer without the litter textures, on desert/moon ground sets). Drawing only.
//
// WHERE: the tree-canopy mask (u_forestMask: r = any tree, g = leaf trees, b = needle trees; palms only in r) with ragged islands cut by world noise and the
// litter's own height. Needle litter under pines and firs (by crown cover, no scatter beyond it), leaf litter under other trees.
// DATA: data/terrain_layers/litter_*.ktx2 (tools/mc2texcook/cook_forest_floor.py --litter), one 4-layer array:
// needles colour+height, leaves colour+height, needles slope, leaves slope. Low frequencies are cooked out of the colour, so
// the patches come only from the world noise here; a second turned and rescaled reading, chosen by noise, breaks the repeat.
#include "glsl_compat.slang"
#include "world_patch_noise.slang"

[[vk::binding(9, 0)]] Sampler2DArray<float4> u_litter;

bool ffOn() { return TS_forestFloor; }

static float ffWeight = 0.0;              // forest-floor share of this pixel (humus and litter), soft at the crown edge
static float2 ffSlope = float2(0.0);      // the forest floor's own normal slope
static float3 ffColor = float3(0.0);      // its colour
static float ffOutW = 0.0;                // leaves blown beyond the crown: share of the pixel,
static float ffSnowGate = 0.0;            // needle share on a map with painted snow
static float3 ffOutTint = float3(1.0);    // and their colour relative to the ground under them

// World units (5 wu = 1 m). Each layer is composed at cook time from its scan by hex tiling: the scan repeats every 10 wu (needles) and
// 15 wu (leaves) inside a tile that only comes round after this much.
static const float FF_TILE_NEEDLES = 83.0;
static const float FF_TILE_LEAVES = 107.0;
static const float FF_SLOPE_RANGE = 2.0;

struct FfSample { float4 color; float2 slope; };

// One species at world position p: two readings (one turned and 1.31 times larger), picked by noise, blended only between them.
FfSample ffRead(int species, float2 p, float2 dx, float2 dy) {
    const float tile = species == 0 ? FF_TILE_NEEDLES : FF_TILE_LEAVES;
    const float pick = smoothstep(0.44, 0.56, wpn_value(p / (tile * 1.9) + float2(3.3 + 17.0 * species, 8.1)));
    const float2x2 turn = float2x2(0.799, -0.602, 0.602, 0.799);
    FfSample s;
    s.color = float4(0.0);
    s.slope = float2(0.0);
    if (pick < 1.0) {
        const float3 uv = float3(p / tile, float(species));
        s.color += (1.0 - pick) * u_litter.SampleGrad(uv, dx / tile, dy / tile);
        const float2 n = u_litter.SampleGrad(uv + float3(0.0, 0.0, 2.0), dx / tile, dy / tile).rg;
        s.slope += (1.0 - pick) * float2(n.r - 0.5, 0.5 - n.g) * (2.0 * FF_SLOPE_RANGE);
    }
    if (pick > 0.0) {
        const float t = tile * 1.31;
        const float3 uv = float3(mul(turn, p) / t + float2(0.37, 0.71), float(species));
        const float2 gx = mul(turn, dx) / t, gy = mul(turn, dy) / t;
        s.color += pick * u_litter.SampleGrad(uv, gx, gy);
        const float2 n = u_litter.SampleGrad(uv + float3(0.0, 0.0, 2.0), gx, gy).rg;
        const float2 g = float2(n.r - 0.5, 0.5 - n.g) * (2.0 * FF_SLOPE_RANGE);
        s.slope += pick * mul(transpose(turn), g);
    }
    return s;
}

// Work out the forest floor of this pixel: dark humus with litter on it. `color` is the ground before it (painted map), read for
// lightness only. ffGround() lays the result over the ground after the rock layers, so they cannot draw over it.
void ffApply(float3 worldPos, float nz, float sand, float sea, float snow, float concrete, float3 color) {
    const float2 p = worldPos.xy;
    const float2 dx = ffDx, dy = ffDy;
    // The mask lookup is bent by two noises, so a lone tree never draws a round disc.
    const float2 bend = (float2(wpn_value(p / 23.0 + float2(7.0, 41.0)), wpn_value(p / 23.0 + float2(53.0, 19.0))) - 0.5) * 30.0;
    const float2 q = p + bend;
    const float2 uv = float2(q.x - uT.atlasTopLeftX, uT.atlasTopLeftY - q.y) * uT.atlasOneOverWorldUnits;
    const float4 mask = u_forestMask.SampleLevel(uv, 0.0);
    const float2 shed = mask.gb;
    const float wide = 1.0 - mask.a;   // a second, wider splat: how far leaves are blown (stored inverted)
    // Pines have their own, tighter splat (mask.b): a single one reads about 0.6, a closed stand near 1.
    const float canopy = saturate((1.0 - (1.0 - shed.x) * (1.0 - shed.y)) * 1.12);
    const float open = (1.0 - concrete) * (1.0 - sand) * (1.0 - sea) * smoothstep(0.70, 0.86, abs(nz)) *
                       smoothstep(1.0, 6.0, worldPos.z - uT.shorelineWaterElev) * (1.0 - saturate(snow * 2.0));
    if (open <= 0.001 || (canopy <= 0.02 && wide <= 0.02)) return;

    const float2x2 turn = float2x2(0.80, -0.60, 0.60, 0.80);
    const float n1 = wpn_value(mul(turn, p) / 90.0 + float2(5.1, 1.7));
    const float n2 = wpn_value(p / 27.0 + float2(11.3, 47.9));
    const float n3 = wpn_value(mul(turn, p) / 8.0 + float2(29.0, 13.0));
    // Needles where the trees over this spot are needle trees; the two meet in ragged patches, not in a fade.
    const float needleShare = shed.y / max(shed.x + shed.y, 0.02);
    const float needles = smoothstep(0.42, 0.58, needleShare + (n2 - 0.5) * 0.7 + (n3 - 0.5) * 0.3);
    // Leaves lie in drifts of about 1 to 3 m, drawn out along one direction.
    const float2 w = mul(turn, p);
    const float drift = 0.6 * wpn_value(w / float2(15.0, 8.0) + float2(63.0, 27.0)) + 0.4 * wpn_value(p / 4.5 + float2(91.0, 37.0));
    // Beyond the crown a loose scatter on top of whatever ground is there: about a third at the edge, none at 2.5 crown radii.
    const float loose = 0.35 * smoothstep(0.05, 0.95, wide) * open;
    const float driftCut = smoothstep(-0.06, 0.06, drift - lerp(0.82, 0.36, loose / 0.35));
    // Litter texels only where they show: under or near a crown, or inside a drift out there.
    FfSample s;
    s.color = float4(0.0);
    s.slope = float2(0.0);
    const bool readLitter = canopy > 0.02 || driftCut > 0.0;
    if (readLitter && needles > 0.0) { const FfSample a = ffRead(0, p, dx, dy); s.color += needles * a.color; s.slope += needles * a.slope; }
    if (readLitter && needles < 1.0) { const FfSample b = ffRead(1, p, dx, dy); s.color += (1.0 - needles) * b.color; s.slope += (1.0 - needles) * b.slope; }

    // The floor itself (dark humus, no dirt flakes, no painted grey) under the crowns; the drifts break up its edge.
    const float leafFloor = smoothstep(0.05, 0.56, canopy + (drift - 0.5) * 0.45 + (n2 - 0.5) * 0.20 + (n3 - 0.5) * 0.35 + (s.color.a - 0.5) * 0.30) *
                            smoothstep(0.02, 0.12, canopy);
    const bool snowMap = (uT.groundRockLook & 256) != 0;   // there only snow-free ground takes needles (ffGround looks at what is drawn)
    // Under pines: a thin broken ring at a single tree, a closed floor only in closed stands; half as strong on a map with painted snow.
    const float needleFloor = smoothstep(0.30, 0.85, canopy + (n3 - 0.5) * 0.55 + (n2 - 0.5) * 0.20 + (s.color.a - 0.5) * 0.30) *
                              smoothstep(0.10, 0.25, canopy) * (snowMap ? 0.5 * (1.0 - smoothstep(0.02, 0.20, snow)) : 1.0);
    const float floorW = lerp(leafFloor, needleFloor, needles) * open;
    // Litter on it: pale clumps with humus between, nearly closed at the trunks.
    const float height = s.color.a;
    // From high up a drift is a few pixels: its edge goes soft there, or the floor reads as pale camouflage.
    const float far = smoothstep(0.20, 0.80, sqrt(length(dx) * length(dy)));   // wu under one pixel
    const float lie = drift + (canopy - 0.60) * 0.45 + (height - 0.5) * 0.35;
    const float cover = lerp(smoothstep(0.43, 0.55, lie), smoothstep(0.15, 0.85, lie), far) *
                        smoothstep(0.20, 0.45, canopy + (drift - 0.5) * 0.5) * open;
    const float clump = driftCut * smoothstep(0.34, 0.56, height);
    if (floorW <= 0.0 && loose <= 0.0) return;

    s.color.rgb = lerp(s.color.rgb, lerp(float3(0.285, 0.232, 0.145), float3(0.315, 0.215, 0.140), needles), far);
    const float3 LUM = float3(0.299, 0.587, 0.114);
    const float light = lerp(1.0, clamp(dot(color, LUM) / 0.18, 0.5, 1.6), 0.25);   // the painted map: lightness within about 15 %
    const float scan = clamp(dot(s.color.rgb, LUM) / 0.235, 0.35, 2.0);
    const float3 grain = s.color.rgb / max(dot(s.color.rgb, LUM), 0.03);
    // Dark earth, only slightly warm; its grain is the scan's, quietly.
    const float3 humus = lerp(float3(1.18, 0.97, 0.74), grain, 0.15) * (0.095 * light * lerp(1.0, scan, 0.35) * (0.85 + 0.30 * n3));
    // Dry leaf litter is about twice as bright: straw to grey-brown.
    const float grey = smoothstep(0.35, 0.65, wpn_value(p / 19.0 + float2(5.0, 71.0)));
    const float3 leafHue = lerp(float3(1.17, 1.0, 0.64), float3(1.12, 1.0, 0.75), grey);
    const float relief = lerp(0.76, 1.16, smoothstep(0.28, 0.72, lerp(height, 0.5, far)));
    float3 litter = lerp(leafHue, grain, 0.15) * (0.27 * light * lerp(1.0, scan, 0.7) * relief * lerp(0.66, 1.28, smoothstep(0.38, 0.70, drift)) * (0.90 + 0.20 * n1));
    // Patches of older, darker litter.
    litter *= 1.0 - 0.18 * smoothstep(0.55, 0.75, wpn_value(p / 41.0 + float2(71.0, 3.0)));
    // Old needles: dull grey-brown, a few warmer patches, as bright as the ground beside them (+-10 %), the earth between only a little darker.
    const float beside = clamp(dot(color, LUM), 0.06, 0.32);
    const float warm = smoothstep(0.62, 0.76, wpn_value(p / 13.0 + float2(43.0, 7.0)));
    const float3 needleHue = lerp(float3(1.06, 1.0, 0.88), float3(1.12, 1.0, 0.83), snowMap ? 0.0 : warm);
    const float3 needleLitter = lerp(needleHue, grain, 0.04) * (beside * lerp(0.90, 1.10, smoothstep(0.30, 0.70, lerp(height, 0.5, far))));
    const float3 needleEarth = lerp(float3(1.07, 0.99, 0.86), grain, 0.04) * (beside * 0.80);
    // Seen from high up: leaves at most a third brighter than the ground beside them, the earth not much darker, part of the ground's own hue.
    const float litterFar = min(1.0, 1.30 * beside / max(dot(litter, LUM), 0.01)), humusFar = max(1.0, 0.72 * beside / max(dot(humus, LUM), 0.01));
    float3 leafMix = lerp(humus * lerp(1.0, humusFar, far), litter * lerp(1.0, litterFar, far), cover);
    leafMix = lerp(leafMix, color * (dot(leafMix, LUM) / max(dot(color, LUM), 0.03)), 0.4 * far);
    ffColor = lerp(leafMix, lerp(needleEarth, needleLitter, cover), needles);
    const float inside = smoothstep(0.25, 0.75, floorW);
    ffSnowGate = snowMap ? needles : 0.0;
    ffWeight = floorW;
    ffSlope = s.slope * (0.35 + 0.45 * cover);
    // Out there: no new earth colour and no new relief, only leaves, lit and coloured against the ground so its mean stays.
    ffOutW = clump * (1.0 - inside);
    ffOutTint = lerp(float3(1.0), leafHue, 0.7) * lerp(0.72, 1.75, smoothstep(0.40, 0.70, lerp(height, 0.5, far)));
}

// Lay the forest floor over the drawn ground: its colour, and its own soft undirected relief instead of the dirt and rock normals.
void ffGround(float3 macroPert, inout float3 N, inout float3 color) {
    // The thin snow lies on the ground colour by now: needles stay off whatever is drawn white.
    ffWeight *= 1.0 - ffSnowGate * smoothstep(0.09, 0.20, dot(color, float3(0.299, 0.587, 0.114)));
    color = lerp(color, ffColor, ffWeight);
    color = lerp(color, dot(color, float3(0.299, 0.587, 0.114)) * ffOutTint, ffOutW);
    N = normalize(lerp(N, normalize(macroPert + float3(ffSlope, 0.0)), ffWeight));
}
