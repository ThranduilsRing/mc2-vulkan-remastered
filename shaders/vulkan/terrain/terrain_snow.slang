// MC2_SNOW_LOOK (uT.groundRockLook bit 256, set only on a map with painted snow). Where the snow lies comes from the
// material weight map (laid out at load by sun, wind and ground shape); here its look:
//   colour   one even snow white (shade and light come from the game's sun), a faint region tone
//   drifts   value noise drawn out along the one wind, two sizes, computed here: nothing repeats
//   border   layer 1: snow_03's patch cover in A, read at two turned scales of 23 m and 61 m, breaks up the snow edge
//   middle   layer 1 RGB: snow_field_aerial at its real 80 m (normal; dark tussocks in thin snow, quiet where closed)
//   near     layers 2 and 3: snow_02 (crust) and snow_03 (lumps) at their real 2 m; RG normal, B colour and occlusion,
//            A height. All CC0 Poly Haven, hex tiled around the wind; mips and anisotropy do the fading.
// Array reads the look adds on a snow pixel (before it: 1): closed snow near 4 to 8 (middle 1-3, ridges 1, patches 1,
// grain 1-3; up to 3 more where crust and lumps meet), far none; broken edge 2 cover + 3 field, plus 2 near. Missing layers: the look is off.
#include "include/snow_cover.slang"
#define MV_SNOW_LOOK 1
// The three layers start at uT.snowLayer (set at load; -1 = not loaded): patch cover, crust, lumps.
#define MAT_LAYER_SNOW_POWDER uT.snowLayer
#define MAT_LAYER_SNOW_CRUST (uT.snowLayer + 1)
#define MAT_LAYER_SNOW_LUMPS (uT.snowLayer + 2)

static float2 mv_snowDx = float2(0.0), mv_snowDy = float2(0.0);   // world xy derivatives, set in uniform flow
static float2 mv_snowEdge = float2(0.0);                          // world gradient of the cover: the snow's thickness at its edge
static float mv_snowCoverValue = 1.0;
static float4 mv_snowField = float4(0.5);
static bool mv_snowFieldRead = false;
static float2 mv_snowRidge = float2(0.0);                          // slope of the wind ridges: lit apart as well
static float2 mv_snowGrain = float2(0.0);                          // slope of the near scans: lit apart, not flattened
static bool mv_snowNearDone = false;
static float2 mv_snowNearSlope = float2(0.0);
static float3 mv_snowNearTint = float3(1.0);

static const float2 kSnowFineRot = float2(0.799, -0.602);    // cos, sin of -37 degrees
static const float2 kSnowCoarseRot = float2(0.921, 0.390);   // 23 degrees
static const float kSnowFineScale = 1.0 / 113.0, kSnowCoarseScale = 1.0 / 307.0;

bool mv_snowOn() { return (TS_groundLook & 256) != 0; }

float2 mv_snowRot(float2 v, float2 r) { return float2(r.x * v.x - r.y * v.y, r.y * v.x + r.x * v.y); }

// Value noise with its slope: x = value 0..1, yz = d/dp.
float mv_snowLattice(int2 v) {
    uint h = uint(v.x) * 73856093u ^ uint(v.y) * 19349663u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float(h >> 24) / 255.0;
}
float3 mv_snowNoise(float2 p) {
    const int2 i = int2(floor(p));
    const float2 f = p - floor(p), u = f * f * (3.0 - 2.0 * f), du = 6.0 * f * (1.0 - f);
    const float a = mv_snowLattice(i), b = mv_snowLattice(i + int2(1, 0)), c = mv_snowLattice(i + int2(0, 1)), d = mv_snowLattice(i + int2(1, 1));
    const float k = a - b - c + d;
    return float3(a + (b - a) * u.x + (c - a) * u.y + k * u.x * u.y, du * float2(b - a + k * u.y, c - a + k * u.x));
}

// The middle scan in wind coordinates (80 m a tile), once per pixel.
// hexTileGrad's normal-map blend (terrain_hex_tiling.slang), but a cell that adds under about a tenth is faded out and not
// read: one to three taps instead of always three.
float4 mv_snowTap(float layer, float2 v, float w, float2 uv, float2 dx, float2 dy) {
    if (w <= 0.0) return float4(0.0);
    const float2 cen = hexCen(v);
    const float2x2 R = hexRot(v, 0.11);
    float4 c = u_matNormalArray.SampleGrad(float3(mul(R, uv - cen) + cen + hexHash(v), layer), mul(R, dx), mul(R, dy));
    c.rg = (float2(1.0, -1.0) * mul(transpose(R), (c.rg * 2.0 - 1.0) * float2(1.0, -1.0))) * 0.5 + 0.5;
    return w * c;
}
float4 mv_snowScan(float layer, float2 uv, float2 dx, float2 dy) {
    float2 sk = uv * HEX_K; sk.y = -0.57735027 * sk.x + 1.15470054 * sk.y;
    const float2 base = floor(sk);
    float3 t = float3(frac(sk), 0.0); t.z = 1.0 - t.x - t.y;
    const float s = step(0.0, -t.z), s2 = 2.0 * s - 1.0;
    float3 w = float3(-t.z * s2, s - t.y * s2, s - t.x * s2);
    w = w * w * w; w /= (w.x + w.y + w.z);
    w = max(w - 0.08, float3(0.0)); w /= (w.x + w.y + w.z);
    const float4 acc = mv_snowTap(layer, base + float2(s, s), w.x, uv, dx, dy) + mv_snowTap(layer, base + float2(s, 1.0 - s), w.y, uv, dx, dy) +
                       mv_snowTap(layer, base + float2(1.0 - s, s), w.z, uv, dx, dy);
    return clamp(0.5 + (acc - 0.5) / sqrt(dot(w, w)), 0.0, 1.0);
}
float4 mv_snowMiddle() {
    if (!mv_snowFieldRead && uT.snowLayer >= 0) {
        mv_snowFieldRead = true;
        const float2 wind = snowWindTo(uEnv.sunDirLive.xy), across = float2(-wind.y, wind.x);
        const float2x2 toWind = float2x2(wind, across);
        mv_snowField = mv_snowScan(float(MAT_LAYER_SNOW_POWDER), mul(toWind, v_worldPos.xy) / 400.0, mul(toWind, mv_snowDx) / 400.0,
                                   mul(toWind, mv_snowDy) / 400.0);
    }
    return mv_snowField;
}

// The cover at p: the painted weight, broken by patches of 2 to 10 m and by the field's tussocks.
float mv_snowCoverAt(float2 p, float weight, float tussock, float width) {
    const float fine = u_matNormalArray.SampleGrad(float3(mv_snowRot(p, kSnowFineRot) * kSnowFineScale, float(MAT_LAYER_SNOW_POWDER)),
        mv_snowRot(mv_snowDx, kSnowFineRot) * kSnowFineScale, mv_snowRot(mv_snowDy, kSnowFineRot) * kSnowFineScale).a;
    const float coarse = u_matNormalArray.SampleGrad(float3(mv_snowRot(p, kSnowCoarseRot) * kSnowCoarseScale, float(MAT_LAYER_SNOW_POWDER)),
        mv_snowRot(mv_snowDx, kSnowCoarseRot) * kSnowCoarseScale, mv_snowRot(mv_snowDy, kSnowCoarseRot) * kSnowCoarseScale).a;
    const float height = 0.8 * (fine - 0.5) + 0.6 * (coarse - 0.5) + 0.8 * (mv_snowNoise(mv_snowRot(p, kSnowFineRot) / 41.0).x - 0.5) +
                         0.12 * (mv_snowNoise(p / 13.0).x - 0.5) + 1.1 * tussock;
    return smoothstep(0.33 - width, 0.67 + width, weight + height * 2.4 * weight * (1.0 - weight));
}

// 0 and 1 stay. The snow's thickness at its edge is taken in world space, toward the sun (no screen derivatives:
// they stepped in blocks of 2 x 2 pixels).
float mv_snowCover(float weight) {
    mv_snowCoverValue = weight;
    if (weight <= 0.004 || weight >= 0.996 || uT.snowLayer < 0) return weight;
    const float footprint = min(length(mv_snowDx), length(mv_snowDy));
    // Where no patch can change the answer, nothing is read: the height below stays within 1.71 of zero, so the argument of
    // the step stays within weight +- 4.105 weight (1 - weight), outside 0.33 - width .. 0.67 + width.
    const float tail = min(weight, 1.0 - weight);
    if (tail + 4.105 * tail * (1.0 - tail) < 0.329 - min(0.04 * footprint, 0.2))
        return mv_snowCoverValue = step(0.5, weight);
    const float tussock = footprint < 2.2 ? (mv_snowMiddle().b - 0.5) * (1.0 - smoothstep(1.4, 2.2, footprint)) : 0.0, width = min(0.04 * footprint, 0.2);
    const float cover = mv_snowCoverAt(v_worldPos.xy, weight, tussock, width);
    mv_snowCoverValue = cover;
    if (footprint < 2.2) {
        const float2 sun = uEnv.sunDirLive.xy / max(length(uEnv.sunDirLive.xy), 1e-4);
        const float h = max(1.5, 1.5 * footprint);
        mv_snowEdge = sun * (mv_snowCoverAt(v_worldPos.xy + sun * h, weight, tussock, width) - cover) / h *
                      (1.0 - smoothstep(1.2, 2.2, footprint));
    }
    return cover;
}

// The wind drifts' slope (world xy, rise per unit): two sizes of value noise, long across the wind, short along it.
static bool mv_snowDriftDone = false;
static float2 mv_snowDriftValue = float2(0.0);
float2 mv_snowDrift() {
    if (mv_snowDriftDone) return mv_snowDriftValue;
    mv_snowDriftDone = true;
    const float2 wind = snowWindTo(uEnv.sunDirLive.xy), across = float2(-wind.y, wind.x);
    const float2 q = float2(dot(v_worldPos.xy, wind), dot(v_worldPos.xy, across));
    const float bend = 1.6 * mv_snowNoise(q / 523.0).x;
    const float3 big = mv_snowNoise(q / float2(190.0, 520.0) + float2(0.0, bend));
    const float3 small = mv_snowNoise(q / float2(83.0, 197.0) + float2(bend, 7.3));
    const float strength = 0.35 + 0.65 * mv_snowNoise(q / 877.0 + 3.1).x;   // open stretches stay nearly flat
    const float2 d = strength * (big.yz * float2(0.11, 0.04) + small.yz * float2(0.055, 0.022));
    mv_snowDriftValue = wind * d.x + across * d.y;
    return mv_snowDriftValue;
}

// The painting's own snow (white, milky grey, blue shade) where no snow lies now: the colour of the map's bare ground,
// with a little of the paint's light and dark. `paintedWeight` near a snow edge keeps a thin frost.
float3 mv_snowBare(float3 painted, float paintedWeight, float dayness) {
    const float high = max(max(painted.r, max(painted.g, painted.b)), 0.004), low = min(painted.r, min(painted.g, painted.b));
    const float luma = dot(painted, float3(0.299, 0.587, 0.114));
    const float bright = smoothstep(0.26, 0.46, luma + 0.8 * (painted.b - painted.r)) * (1.0 - smoothstep(0.18, 0.34, (high - low) / high)) *
                         (1.0 - smoothstep(0.08, 0.14, (painted.r - painted.b) / high));
    const float shade = smoothstep(0.02, 0.10, (painted.b - painted.r) / high) * smoothstep(-0.01, 0.05, (painted.b - painted.g) / high);
    const float3 ground = float3(uT.snowGround & 1023, (uT.snowGround >> 10) & 1023, (uT.snowGround >> 20) & 1023) / 1023.0;
    const float amount = max(bright, shade) * (1.0 - 0.7 * smoothstep(0.02, 0.35, paintedWeight)) * dayness;
    return lerp(painted, ground * lerp(0.85, 1.2, smoothstep(0.1, 0.6, luma)), amount);
}

// The field's forms are gone where a pixel covers more than about 2 wu: the far look keeps its even snow.
float mv_snowMiddleAmount() { return 1.0 - smoothstep(1.4, 2.2, min(length(mv_snowDx), length(mv_snowDy))); }
float mv_snowNearAmount() { return 1.0 - smoothstep(0.9, 1.6, min(length(mv_snowDx), length(mv_snowDy))); }

// The forms of the scans: the 80 m field (tussocks, drifts of some metres) and the 2 m grain and lumps.
void mv_snowNear() {
    if (mv_snowNearDone) return;
    mv_snowNearDone = true;
    const float footprint = min(length(mv_snowDx), length(mv_snowDy));
    const float near = mv_snowNearAmount();
    const float middle = mv_snowMiddleAmount();
    if (mv_snowCoverValue <= 0.004 || middle <= 0.0 || uT.snowLayer < 0) return;   // no snow here: nothing is read
    const float2 wind = snowWindTo(uEnv.sunDirLive.xy), across = float2(-wind.y, wind.x);
    const float2x2 toWind = float2x2(wind, across);
    const float2 q = mul(toWind, v_worldPos.xy), qx = mul(toWind, mv_snowDx), qy = mul(toWind, mv_snowDy);
    // Closed snow keeps the field's smooth patches and quiets its tussocks; thin snow shows them.
    const float4 field = mv_snowMiddle();
    const float thin = 1.0 - smoothstep(0.75, 1.0, mv_snowCoverValue), dark = field.b - 0.5;
    const float quiet = max(thin, 0.5 + 0.5 * smoothstep(-0.3, 0.0, dark));
    float2 slope = 0.75 * quiet * (field.rg * float2(2.0, -2.0) + float2(-1.0, 1.0));   // wind coordinates
    float shade = lerp(0.35 * clamp(dark, -0.16, 0.2), 0.6 * dark, thin);
    // Wind ridges and shallow drifts of 1 to 6 m: the field's smoothed forms, drawn out across the wind.
    const float2 form = float2(230.0, 520.0);
    float4 ridge = float4(0.5);   // weighted by `closed`: not read on thin snow
    if (thin < 1.0) ridge = u_matNormalArray.SampleGrad(float3(q / form + 0.31, float(MAT_LAYER_SNOW_POWDER)), 5.0 * qx / form, 5.0 * qy / form);
    const float closed = 1.0 - thin, top = clamp(ridge.b - 0.5, -0.12, 0.12);
    const float2 r = closed * (ridge.rg * float2(2.0, -2.0) + float2(-1.0, 1.0));
    slope += 0.65 * r;
    shade += 0.32 * closed * top;
    mv_snowRidge = middle * (wind * r.x + across * r.y);
    mv_snowNearSlope = middle * (wind * slope.x + across * slope.y);
    if (near > 0.0) {
        // Two kinds by a large mask (20 to 60 m): 0 = hard crust, 1 = soft powder with lumps.
        const float powder = smoothstep(0.49, 0.53, mv_snowNoise(q / float2(170.0, 290.0) + 11.7).x);
        const float2 uv = q / 11.0, ux = qx / 11.0, uy = qy / 11.0;
        float4 s = float4(0.0);
        if (powder < 0.99) s += (1.0 - powder) * mv_snowScan(float(MAT_LAYER_SNOW_CRUST), uv, ux, uy);
        if (powder > 0.01) s += powder * mv_snowScan(float(MAT_LAYER_SNOW_LUMPS), uv * 0.9, ux * 0.9, uy * 0.9);
        const float2 g = s.rg * float2(2.0, -2.0) + float2(-1.0, 1.0);
        // Smooth packed beside rough crusted, patches of 5 to 25 m long along the wind, from the field's own colour.
        float packed = 0.5;   // weighted by 1 - thin: not read on thin snow
        if (thin < 1.0) packed = u_matNormalArray.SampleLevel(float3(q / float2(1100.0, 480.0) + 0.67, float(MAT_LAYER_SNOW_POWDER)), 5.0).b;
        const float grain = near * lerp(1.0, lerp(1.1, 0.3, smoothstep(0.45, 0.57, packed)), 1.0 - thin);
        mv_snowGrain = 1.25 * grain * (wind * g.x + across * g.y);
        shade += grain * (0.36 * (s.b - 0.5) + 0.09 * (s.a - 0.5));
    }
    // Hollows a little darker and bluer, tops lighter.
    mv_snowNearTint = lerp(float3(1.0), float3(0.94, 0.98, 1.07), middle * saturate(-shade * 7.0)) * (1.0 + middle * shade);
}

// Snow white by day, the painted colour by night (night maps stay as dark as they are).
float3 mv_snowColour(float3 painted, float dayness) {
    mv_snowNear();
    const float tone = mv_snowNoise(v_worldPos.xy / 1100.0).x - 0.5;
    float3 day = float3(0.71, 0.735, 0.785) * (1.0 + 0.07 * tone) * mv_snowNearTint;
    // the light side of a drift warm, the far side cool
    day *= lerp(float3(0.965, 0.985, 1.04), float3(1.025, 1.005, 0.975),
                saturate(0.5 - 5.0 * dot(mv_snowDrift(), normalize(uEnv.sunDirLive.xy + float2(1e-4, 0.0)))));
    return lerp(painted * 0.8, day, dayness);   // by night the paint, dimmed as the old snow dampening did: no lit spots
}

// Slope of drifts and grain, in the detail-normal sum's convention (only xy is used).
float2 mv_snowSlope() {
    mv_snowNear();
    // The edge stands about 15 cm over the ground: lit on the sunny side, shaded on the other.
    float2 rim = -0.8 * mv_snowEdge;
    rim *= min(1.0, 0.7 / max(length(rim), 1e-4));
    return -mv_snowDrift() + mv_snowNearSlope + rim;
}

// Ground beside the snow: the edge's small shadow, and specks of earth, grass and leaf bits through thin snow.
float3 mv_snowGround(float3 painted, float cover) {
    const float near = mv_snowNearAmount();
    if (near <= 0.0) return painted;
    const float2 sun = uEnv.sunDirLive.xy / max(length(uEnv.sunDirLive.xy), 1e-4);
    return painted * (1.0 - 0.4 * near * saturate(2.5 * dot(mv_snowEdge, sun)) * (1.0 - cover));
}
float mv_snowSpeck(float cover) {
    if (cover <= 0.35 || cover >= 1.0) return 0.0;
    const float footprint = min(length(mv_snowDx), length(mv_snowDy));
    const float2 p = v_worldPos.xy;
    const float edge = smoothstep(0.35, 0.7, cover) * (1.0 - smoothstep(0.96, 1.0, cover));
    return edge * (1.0 - smoothstep(1.0, 2.5, footprint)) * smoothstep(0.72, 0.84, mv_snowNoise(p / 2.6).x) *
           smoothstep(0.3, 0.6, mv_snowNoise(p / 29.0).x);
}
