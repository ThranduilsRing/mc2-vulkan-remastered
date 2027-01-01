#include "glsl_compat.slang"
// concrete_detail.slang -- CONCRETE-ROAD-PBR-DETAIL.
// Material DETAIL (normal, roughness, AO) for MC2's concrete pads, roads and runways. It never carries colour: the caller keeps
// MC2's own albedo and only applies the occlusion and a sun shading term on top of it. Shared by terrain_tier1.frag (cement pads)
// and terrain_overlay_tier1.frag (road / runway / cement overlay tiles).
//
// Material inputs, as the lighting library (packets L4/L5) will want them: cdEval() returns a MaterialDetail (tangent-space normal in
// the world frame x east / y north / z up, roughness, ambient occlusion). cdShade() is the only part that touches lighting and is the
// piece L5 replaces; the evaluation above it moves over unchanged.
// AIRFIELD-WORN (uT.concreteDetail bit 64, mc2_01): layers 0/1 are the worn pair with the scan's own brightness (times 0.5, occlusion
// folded in) in alpha, and the airfield mask (include/airfield_wear.slang) adds soil, dry grass and cracks. The mask's edge distance
// is one extra buffer read on concrete pixels (table behind the two cement-word planes); nothing is read elsewhere.
// Includer must already have included terrain_frame_vk_set3.slang (uT) and enabled GL_GOOGLE_include_directive.
#ifndef CONCRETE_DETAIL_VK_GLSL
#define CONCRETE_DETAIL_VK_GLSL

// RGBA = (normal.x, normal.y, roughness, ao); layer 0 = poured concrete (pads), layer 1 = asphalt (roads, runway).
[[vk::binding(18, 0)]] Sampler2DArray<float4> u_concreteDetail;
[[vk::binding(15, 0)]] Sampler2D<float4> u_materialWeights;   // grass, dirt, snow, hard surface
// AIRFIELD-WORN: cooked joints and cracks, layer 0 pad, 1 asphalt: R open gap, G chipped shoulder, B straw in the gap,
// A signed distance to the line (never darkness). 512 wu a tile; u = world +x, v = world +y.
[[vk::binding(30, 0)]] Sampler2DArray<float4> u_airfieldCracks;
#include "world_patch_noise.slang"

#define CD_LAYER_PAD  0
#define CD_LAYER_ROAD 1

#include "../include/airfield_sites.slang"
static const int4 CD_SITES[] = {AW_SITES};
#define CD_SITE CD_SITES[(uT.concreteDetail >> 7) & 7]   // the mission's own place
#define AW_HOME ((uT.concreteDetail & (7 << 7)) == 0)     // mc2_01
static float cd_amount = 1.0;   // set with the table's word (cdAirfieldWord)
#define AW_AMOUNT cd_amount
#define AW_X0 float(CD_SITE.x)
#define AW_Y0 float(CD_SITE.y)
#define AW_NX CD_SITE.z
#define AW_NY CD_SITE.w
#include "../include/airfield_wear.slang"

// One relief target for material-weight concrete, pads and adopted road art.
// Between the former flat slab (0.15) and exaggerated concrete layer (2.5).
static const float CD_CONCRETE_RELIEF_STRENGTH = 0.65;

struct MaterialDetail {
    float3  n;          // unit normal, world frame (x east, y north, z up)
    float roughness;  // 0..1
    float ao;         // 0..1, 1 = unoccluded
    float lum;        // macro tonal variation, mean 1 (stains, wear zones, slab-to-slab)
    float height;     // AIRFIELD-WORN: the scan's own height 0..1, decides how borders run
};

// Continuous fine tiling (48 wu, so a pebble or crack is pebble-sized next to a mech).
// Cell-wise UV, luminance and roughness jumps made flat pads read as large polygons.
// `dx`/`dy` are the screen derivatives of the world XY, taken in uniform control flow by the caller (this runs in divergent branches).
MaterialDetail cdEval(int layer, float2 wp, float2 dx, float2 dy) {
    float kScale = 1.0 / uT.normalCementPeriod;
    bool worn = TS_worn;
    float4 a;
    if (worn) {
        // AIRFIELD-WORN: never one plain tile. Two turned readings at an uneven size ratio (1 : .618, 37 and 101 degrees); which
        // one shows changes in patches, the border running along the scan's own height.
        float2 q;
        if (layer == CD_LAYER_PAD) {   // the base concrete: one reading, shifted per slab (the step lies in the joint)
            int2 slab = int2(floor(wp / 32.0));
            q = wp + float2(awHash(slab.x, slab.y, 150), awHash(slab.x, slab.y, 151)) * 48.0;
        } else
            q = wp + (float2(awNoise(wp.x, wp.y, 260.0, 13), awNoise(wp.x, wp.y, 260.0, 14)) - 0.5) * 16.0;
        const float2x2 turnA = float2x2(0.7986, -0.6018, 0.6018, 0.7986), turnB = float2x2(-0.1908, -0.9816, 0.9816, -0.1908);
        a = u_concreteDetail.SampleGrad(float3(mul(turnA, q) * kScale, float(layer)), mul(turnA, dx) * kScale, mul(turnA, dy) * kScale);
        a.xy = 0.5 + mul(turnA, a.xy - 0.5);   // the normal back into the world frame (green is negated, so the same turn)
        // Only the pixel's main layer, only where the choice can fall on the second (the scans' heights move it by 1.5 at most),
        // and not from far away, where both average to the same tone.
        float patches = 0.0, near2 = layer != 6 && layer != 7 && layer != CD_LAYER_PAD ?saturate((2.0 - min(length(dx), length(dy))) * 2.0) : 0.0;
        if (near2 > 0.0) patches = (awNoise(wp.x, wp.y, 29.0, 85) - 0.5) * 5.0 + 0.5;   // the grass and silt patches are small already
        // the second reading only where it can get a share: its height is at most 1, so this is the most the share below can be
        if (near2 > 0.0 && patches + (1.0 - a.z) * 1.5 > 0.0) {
            float kb = kScale * 1.382;   // the second reading smaller, so neither lies over 1.3 times the scan's true size
            float4 b = u_concreteDetail.SampleGrad(float3(mul(turnB, q) * kb + float2(0.37, 0.61), float(layer)), mul(turnB, dx) * kb, mul(turnB, dy) * kb);
            b.xy = 0.5 + mul(turnB, b.xy - 0.5);
            a = lerp(a, b, saturate(patches + (b.z - a.z) * 1.5) * near2);
        }
    } else {
        float lod = log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)) * 0.5 + log2(kScale * 0.5 * float(texSize2D(u_concreteDetail).x));
        a = u_concreteDetail.SampleLevel(float3(wp * kScale, float(layer)), max(lod, 0.0));
    }
    // Image rows run top-down while world v runs north, so the GL-convention green channel is negated.
    float strength = layer != CD_LAYER_ROAD ? CD_CONCRETE_RELIEF_STRENGTH : uT.concreteDetailStrength;
    float2 nxy = float2(a.x * 2.0 - 1.0, -(a.y * 2.0 - 1.0)) * strength * uT.normalCementStrength;
    MaterialDetail d;
    d.n = normalize(float3(nxy, 1.0));
    d.roughness = worn ? 0.85 : clamp(a.z, 0.05, 1.0);
    d.ao = worn ? 1.0 : a.w;
    d.lum = worn ? a.w * 2.0 : 1.0;
    d.height = a.z;
    return d;
}

// The pad's wear slab under `wp` (layer 2 of the crack array, airfield_wear.ktx2: R flake threshold, G plate height,
// B tone, A soil level; 4 x 4 slabs of 32 wu): one of 16 slabs in one of 8 turns or mirrors. The heavy cells 3, 8 and 13
// only near trees. One reading.
float4 cdWear(float2 wp, float2 dx, float2 dy, float tree) {
    int2 slab = int2(floor(wp / 32.0));
    int k = int(awHash(slab.x, slab.y, 152) * 127.99);
    float2 q = frac(wp / 32.0) - 0.5, gx = dx / 128.0, gy = dy / 128.0;
    if ((k & 1) != 0) { q.x = -q.x; gx.x = -gx.x; gy.x = -gy.x; }
    if ((k & 2) != 0) { q.y = -q.y; gx.y = -gx.y; gy.y = -gy.y; }
    if ((k & 4) != 0) { q = q.yx; gx = gx.yx; gy = gy.yx; }
    int cell = (k >> 3) & 15;
    // by the trunks two slabs in three are broken ones (3, 8, 13), fewer farther off, medium ones between them: a tree
    // line does not show the same three slabs in a row, and the open apron keeps them out
    // cell 8 (the small Y-shaped hole, the one the eye knows again) takes one broken slab in five
    if (awHash(slab.x, slab.y, 176) < saturate(tree * 1.6 - 0.25) * 0.68) {
        float h = awHash(slab.x, slab.y, 177);
        cell = h < 0.2 ? 8 : h < 0.6 ? 3 : 13;
        // 1 to 1.4 of its size, slab by slab (smaller would leave the cell and smear its edge)
        float s = lerp(0.72, 1.0, awHash(slab.x, slab.y, 178));
        q *= s; gx *= s; gy *= s;
    } else if (cell == 3 || cell == 8 || cell == 13) cell += 1;
    float2 pick = float2(float(cell & 3), float(cell >> 2));
    return u_airfieldCracks.SampleGrad(float3((pick + q + 0.5) / 4.0, 2.0), gx, gy);
}

// Relative sun shading of the detail normal against the flat slab MC2 already lights (mean ~1, so the base colour keeps its
// brightness) plus a small roughness-driven sheen. `L` = unit direction to the sun, `dayGate` 0..1 keeps the sheen off at night.
void cdShade(MaterialDetail d, float3 L, float dayGate, out float diff, out float3 spec) {
    float lz = max(L.z, 0.35);
    float rel = 1.0 + (dot(d.n, L) - L.z) / lz;
    diff = clamp(lerp(1.0, rel, 0.8), 0.85, 1.2);
    spec = float3(0.0);
    // At midnight L can be exactly -up: its half-vector is undefined.
    if (dayGate <= 0.0) return;
    // top-down view: half vector between the sun and straight up; GGX lobe, dielectric F0 0.04
    float3 H = normalize(L + float3(0.0, 0.0, 1.0));
    float nh = max(dot(d.n, H), 0.0);
    float a2 = pow(clamp(d.roughness, 0.08, 1.0), 4.0);
    float den = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / (3.14159265 * den * den);
    // signed against the flat slab's lobe so the mean colour does not shift: glints brighten, facing-away texels darken
    float den0 = H.z * H.z * (a2 - 1.0) + 1.0;
    float D0 = a2 / (3.14159265 * den0 * den0);
    spec = float3((D - D0) * 0.25 * clamp(dayGate, 0.0, 1.0));
}

// AIRFIELD-WORN light: the sun on dry concrete or asphalt seen from where the camera really is: a rough GGX lobe with
// Fresnel (F0 .04), so a low view towards the sun gets a soft broad brightening and a view away from it stays matte. The
// flat slab seen from above is taken off, so the mean from the game camera stays. The caller multiplies by the sun shadow.
void cdShadeWorn(MaterialDetail d, float3 L, float3 V, float dayGate, out float diff, out float3 spec) {
    cdShade(d, L, 0.0, diff, spec);   // the relief light
    if (dayGate <= 0.0) return;
    float a2 = pow(clamp(d.roughness, 0.3, 1.0), 4.0);
    float3 H = normalize(L + V), H0 = normalize(L + float3(0.0, 0.0, 1.0));
    float nh = max(dot(d.n, H), 0.0), den = nh * nh * (a2 - 1.0) + 1.0, den0 = H0.z * H0.z * (a2 - 1.0) + 1.0;
    float F = 0.04 + 0.96 * pow(1.0 - saturate(dot(V, H)), 5.0);
    float lobe = a2 / (3.14159265 * den * den) * F / (4.0 * max(dot(d.n, V), 0.3));
    float flatSlab = a2 / (3.14159265 * den0 * den0) * 0.04 / 4.0;
    spec = float3((lobe - flatSlab) * saturate(dot(d.n, L) * 2.0) * 1.6 * saturate(dayGate));
}

// The airfield table's word under `wp`; false off the table.
bool cdAirfieldWord(float2 wp, out uint word, out float2 f) {
    float px = (wp.x - AW_X0) / AW_CELL, py = (wp.y - AW_Y0) / AW_CELL;
    int plane = uT.mapSide * uT.mapSide;
    word = 0u; f = frac(float2(px, py));
    cd_amount = AW_LIVED_IN;   // off the table
    if (!(px >= 0.0 && py >= 0.0 && px < float(AW_NX) && py < float(AW_NY) && bufLength(uC_cementWordsF) >= 2 * plane + AW_NX * AW_NY)) return false;
    word = uC_cementWordsF[2 * plane + int(px) + int(py) * AW_NX];
    if (AW_HOME || word != 0u) cd_amount = ((uT.concreteDetail >> 7) & 7) == AW_HALF_SITE ? 0.5 : 1.0;
    return AW_HOME || word != 0u;   // not mc2_01: 0 = no worn pad here (country roads keep their asphalt)
}

// How much tree roots are at work at `wp` (the plane behind the airfield table); 0 off the table.
float cdTree(float2 wp) {
    float px = (wp.x - AW_X0) / AW_CELL, py = (wp.y - AW_Y0) / AW_CELL;
    int plane = uT.mapSide * uT.mapSide;
    if (!(px >= 0.0 && py >= 0.0 && px < float(AW_NX) && py < float(AW_NY) && bufLength(uC_cementWordsF) >= 2 * plane + 2 * AW_NX * AW_NY)) return 0.0;
    return awCornerTree(uC_cementWordsF[2 * plane + AW_NX * AW_NY + int(px) + int(py) * AW_NX], frac(px), frac(py));
}

// Unit direction out over the nearest slab edge, from the table word's four distances.
float2 cdOutward(uint word) {
    float2 g = float2(float((word >> 8u) & 15u) + float((word >> 24u) & 15u) - float(word & 15u) - float((word >> 16u) & 15u),
                      float((word >> 16u) & 15u) + float((word >> 24u) & 15u) - float(word & 15u) - float((word >> 8u) & 15u));
    return dot(g, g) > 0.0 ? -normalize(g) : float2(0.7071, 0.7071);
}

// AIRFIELD-WORN: where the slab is broken away the pixel IS natural ground: its painted colour and material weights are
// taken from the ground mirrored across the edge and its concrete share goes to 0, so every ground term after this call
// treats both sides of the old tile edge alike. Next to the slab: a dirt and grit zone and the slab's contact shadow.
void cdAirfieldGround(float2 wp, float2 sunXY, inout float3 base, inout float pureConcrete, inout float4 materials) {
    uint word; float2 f;
    if (!cdAirfieldWord(wp, word, f)) return;
    float dist = awCornerDist(word, f.x, f.y);
    float tree = cdTree(wp);
    if (dist >= 29.9 && tree <= 0.0) return;   // far inside the slab field nothing is broken away (see awEval): no noise
    float fray;   // the border alone: the whole wear is worked out once, by cdApply
    float s = awBorder(wp.x, wp.y, dist, awNoise(wp.x, wp.y, 9.0, 4), awNoise(wp.x, wp.y, 3.5, 30), tree, fray);
    float gone = awSat(0.5 - s * 1.2);
    if (gone <= 0.0) return;
    float2 away = cdOutward(word);
    float2 p = wp + away * (2.0 * dist + 10.0);
    float2 uv = float2((p.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - p.y) * uT.atlasOneOverWorldUnits);
    float3 ground = u_colormap.SampleLevel(uv, 1.5).rgb;
    float grit = u_concreteDetail.SampleLevel(float3(wp / 22.0, 5.0), 3.0).a * 2.0;
    float zone = saturate(1.0 + s / (6.0 + 14.0 * awNoise(wp.x, wp.y, 23.0, 103))) * (0.35 + 0.65 * awNoise(wp.x, wp.y, 6.0, 104));
    float lum = dot(ground, float3(0.299, 0.587, 0.114));
    ground = lerp(ground, lum * float3(1.12, 0.96, 0.72) * clamp(grit, 0.6, 1.5), zone * 0.75);
    float shade = dot(away, sunXY) < 0.0 ? 0.45 : 0.2;   // the edge stands over the earth: darker away from the sun
    ground *= 1.0 - shade * saturate(1.0 + s / 2.0) * saturate(awNoise(wp.x, wp.y, 55.0, 105) * 2.5 - 0.5);
    base = lerp(base, ground, gone);
    materials = lerp(materials, u_materialWeights.SampleLevel(uv, 0.0), gone);
    pureConcrete *= 1.0 - gone;
}

#include "terrain_road_asphalt.slang"

// One call for a surface: evaluates the detail and applies it to the caller's colour (AO), sun-shading term and sheen, weighted by w.
// The airfield's roads that lie over the ground as decals: the runway's wear (joints, cracks, flaked paint, dulled tone).
void cdRoadWear(float2 wp, float2 dx, float2 dy, float scanLum, inout float3 color) {
    uint word; float2 f;
    if (!TS_worn || !cdAirfieldWord(wp, word, f)) return;
    float foot = min(length(dx), length(dy)), near2 = saturate((3.0 - foot) * 0.5);
    float lum = dot(color, float3(0.299, 0.587, 0.114));
    float paint = saturate((lum - 0.55) * 8.0);
    // the runway's pale neutral asphalt; the stock strip's line marks faded and crackled
    float grey = lum / max(scanLum, 0.3);
    color = lerp(float3(grey * 0.78) * float3(1.02, 1.0, 0.96), color * 0.8, 0.25 + 0.55 * paint);
    color *= max(1.0 + (scanLum - 1.0) * 0.6, 0.5) * (1.0 + 0.2 * (awNoise(wp.x, wp.y, 60.0, 124) - 0.5));
    if (paint > 0.0) color *= lerp(1.0, awNoise(wp.x, wp.y, 9.0, 73) > 0.55 ? 0.66 : 0.95, paint);
    if (near2 > 0.0) {
        float2 q = wp + (float2(awNoise(wp.x, wp.y, 11.0, 125), awNoise(wp.x, wp.y, 11.0, 126)) - 0.5) * 7.0;
        float c = saturate((0.030 - abs(awNoise(q.x, q.y, 19.0, 127) - 0.5)) * 40.0);
        c = max(c, saturate((0.6 - abs(q.y - floor(q.y / 32.0 + 0.5) * 32.0)) * 1.6) * saturate((awNoise(wp.x, wp.y, 37.0, 6) - 0.26) * 8.0));
        color *= 1.0 - 0.5 * c * near2;
    }
}

// One read of the crack texture (LAYOUT.md of the cook). dx, dy are the pixel's footprint from before any branch.
float4 cdCracks(float2 wp, float2 dx, float2 dy, bool asphalt) {
    const float k = 1.0 / 512.0;
    if (asphalt) {
        // long joints along the run: the east-west runway takes the axes swapped; other roads another strip of the tile
        if (awRunwayEast(wp.x, wp.y) && !awAlongNorth(wp.x, wp.y))
            return u_airfieldCracks.SampleGrad(float3((wp.y + 577.0) * k, wp.x * k, 1.0), dx.yx * k, dy.yx * k);
        float u = awRunwayNorth(wp.x, wp.y) ? wp.x - 3518.0 : wp.x + 128.0;
        return u_airfieldCracks.SampleGrad(float3(u * k, wp.y * k, 1.0), dx * k, dy * k);
    }
    // pad: every 256 wu block shifted by whole slabs, so the 102 m tile is not seen to repeat
    int2 block = int2(floor(wp / 256.0));
    float2 shift = floor(float2(awHash(block.x, block.y, 130), awHash(block.x, block.y, 131)) * 16.0) * 32.0;
    return u_airfieldCracks.SampleGrad(float3((wp + shift) * k, 0.0), dx * k, dy * k);
}

// The pad's crumbled spots: on some slab joints near a corner (often along the ground edge and the runway, seldom in the
// open), 1 to 4 m, uneven in shape and in groups. Returns the weight (0 outside), `at` = where the asphalt layer's dense
// net is read for this pixel (texels of 1 wu).
float cdSpot(float2 wp, out float2 at, out float hole) {
    at = float2(0.0); hole = 0.0;
    int2 k = int2(floor(wp / 32.0 + 0.5));
    float pick = awHash(k.x, k.y, 140);
    if (pick >= 0.55) return 0.0;
    float slide = (awHash(k.x, k.y, 141) - 0.5) * 20.0;   // along one of the two joints, not dead on the corner
    float2 c = float2(k) * 32.0 + (awHash(k.x, k.y, 142) < 0.5 ? float2(slide, 0.0) : float2(0.0, slide));
    float size = awHash(k.x, k.y, 143);
    float r = 2.5 + 11.0 * size * size;   // 1 to 5 m across, mostly small
    // drawn out along its joint
    float stretch = 1.5 + awHash(k.x, k.y, 146);
    float2 d = (wp - c) * (awHash(k.x, k.y, 142) < 0.5 ? float2(1.0, stretch) : float2(stretch, 1.0));
    if (length(d) >= r + 0.5 * min(r, 9.0)) return 0.0;   // no ragged edge reaches this far: its noise is not needed
    float q = (length(d) + (awNoise(wp.x, wp.y, 6.0, 147) - 0.5) * min(r, 9.0)) / r;
    if (q >= 1.0) return 0.0;
    float tree = cdTree(c);
    if (AW_AMOUNT < 1.0 || pick >= 0.04 + 0.5 * tree) return 0.0;   // in the open about one slab in 25
    // four places of the asphalt layer where the net is dense
    int which = int(awHash(k.x, k.y, 144) * 3.999);
    at = (which == 0 ? float2(358.0, 40.0) : which == 1 ? float2(154.0, 85.0) : which == 2 ? float2(229.0, 213.0) : float2(354.0, 156.0)) + wp - c;
    if (awHash(k.x, k.y, 145) < 0.25 + 0.4 * tree) hole = saturate((0.4 - q) * 4.0);   // shattered: one slab in 100 in the open
    return saturate((1.0 - q) * 2.0);
}

// The concrete of places people still use, on every map (owner 12-31: a quarter of the airfield's wear): slab joints, fine cracks, a dusty
// lane here and there. Its own short path: the full wear below cost 1.7 ms at 4K over a town. Two readings near, one far off.
void cdLivedIn(float2 wp, float2 dx, float2 dy, float3 L, float w, inout float3 color, inout float nl, inout float3 spec, inout float3 N) {
    cd_amount = AW_LIVED_IN;
    const float3 luma = float3(0.299, 0.587, 0.114);
    // some road cells (junctions) carry the pad flag: no joints, cracks or dust on what is painted as dark as asphalt
    float slab = smoothstep(0.22, 0.32, dot(color, luma) / max(dot(cementReceiverLight(), luma), 1e-4));
    MaterialDetail d = cdEval(CD_LAYER_PAD, wp, dx, dy);
    float seeC = slab * saturate((2.4 - min(length(dx), length(dy))) / 0.8);
    float3 tinted = color * (0.93 + 0.14 * awNoise(wp.x, wp.y, 170.0, 43));   // soft clouds over the slabs
    float core = 0.0, soft = 0.0, side = 1.0, padJoint = 0.0;
    if (seeC > 0.0) {
        float4 m = cdCracks(wp, dx, dy, false);
        if (m.r + m.g > 0.0) {
            float2 j = abs(wp - floor(wp / 32.0 + 0.5) * 32.0);
            padJoint = saturate((2.5 - min(j.x, j.y)) / 0.8);
            float grain = saturate(1.0 + (0.5 - d.height) * 1.2) * seeC;
            core = saturate(m.r * 1.35) * grain;
            soft = m.g * (1.0 - core) * grain * 0.47 * AW_LIVED_IN;
            float joint = padJoint > 0.0 ? 0.42 * awPadVis(wp.x, wp.y) : 0.0;
            soft *= lerp(1.0, 0.6 * joint, padJoint);
            core *= lerp(0.47 * AW_LIVED_IN, joint, padJoint);
            side = m.a >= 0.5 ? 1.0 : -1.0;
        }
    }
    float diff; float3 sp;
    cdShade(d, normalize(L), 0.0, diff, sp);   // dry and matt: no sheen
    if (soft > 0.0) {
        float2 wall = side * float2(0.5592, 0.829) * soft * 1.1;
        diff *= clamp(1.0 - dot(wall, normalize(L).xy) / max(normalize(L).z, 0.35), 0.6, 1.4);
        tinted *= 1.0 - soft * float3(0.20, 0.23, 0.27);
    }
    if (core > 0.0) tinted = lerp(tinted, tinted * lerp(float3(0.27, 0.245, 0.215), float3(0.55, 0.52, 0.47), padJoint), core);
    float lane = floor(wp.x / 32.0);
    if (awHash(int(lane), 7, 170) < 0.07) {
        float mid = 1.0 - abs(frac(wp.x / 32.0) * 2.0 - 1.0);
        float dust = 0.25 * slab * saturate(awNoise(wp.y, lane * 97.0, 190.0, 171) * 3.0 - 1.4) * saturate(mid * 2.0) * saturate(0.4 + (d.lum - 0.8) * 2.0);
        tinted = lerp(tinted, float3(0.58, 0.51, 0.37) * cementReceiverLight(), dust);
    }
    color = lerp(color, tinted, w) * lerp(1.0, d.lum, 0.7 * w) * lerp(1.0, 1.0 - 0.4 * core, 0.5 * w);
    nl *= lerp(1.0, diff, w);
    N = normalize(lerp(N, d.n, w));
}

void cdApply(int layer, float2 wp, float2 dx, float2 dy, float3 L, float w, inout float3 color, inout float nl, inout float3 spec, inout float3 N, float3 V = float3(0.0, 0.0, 1.0)) {
    bool wornStreet = layer == CD_LAYER_ROAD && raEligible(raTileWord(wp), RA_OVERLAY | RA_STREET, wp);
    if (!TS_worn || wornStreet) {
        MaterialDetail d;
        if (wornStreet) d = raGrain(wp, dx, dy);
        else d = cdEval(layer, wp, dx, dy);
        float diff; float3 sp;
        cdShade(d, normalize(L), uT.ambientDayGate, diff, sp);
        color *= lerp(1.0, d.ao, 0.5 * w) * lerp(1.0, d.lum, w);
        nl *= lerp(1.0, diff, w);
        spec += sp * w;
        N = normalize(lerp(N, d.n, w));
        return;
    }
    uint word; float2 f;
    if (!TS_wornTable || !cdAirfieldWord(wp, word, f)) {   // off the table. Transition cells carry the road flag too: what is pale there is slab
        const float3 luma = float3(0.299, 0.587, 0.114);
        if (layer == CD_LAYER_PAD || dot(color, luma) > 0.30 * dot(cementReceiverLight(), luma)) {
            cdLivedIn(wp, dx, dy, L, w, color, nl, spec, N);
            return;
        }
        MaterialDetail d = cdEval(layer, wp, dx, dy);   // roads
        float diff; float3 sp;
        cdShade(d, normalize(L), uT.ambientDayGate, diff, sp);
        nl *= lerp(1.0, diff, w);
        spec += sp * w;
        N = normalize(lerp(N, d.n, w));
        return;
    }
    float lumW = w;
    int art = layer;
    float edgeA = -99.0;          // signed distance to the asphalt's edge
    float2 away = float2(0.0);    // out over the nearest slab edge
    AirfieldWear aw = {};
    bool worn = false;
    bool asphalt = false;   // dark surface: the runways and the asphalt roads
    float spot = 0.0, spotHole = 0.0, flake = 0.0, tree = 0.0;
    float2 spotAt = float2(0.0);
    // the pad's slab joints: how much this pixel belongs to one, and how strongly that stretch of it shows (0 = gone)
    float padJoint = 0.0, padVis = 0.45;   // .45 = the joints' mean, what the slab beside one goes by
    if (TS_worn) {
        lumW = 0.0;   // worn art only on the airfield's own table
        worn = true;
        if (worn) {
            // on the runways the asphalt is a measured strip; what lies beside it in the runway tile is pad concrete
            bool rect = awRunway(wp.x, wp.y);
            if (rect) edgeA = awAsphalt(wp.x, wp.y);
            // every road on the table is old asphalt. The road flag alone is not enough: transition cells carry it too (their
            // cut-away texels are dark), which turned square blocks of pad into blotched asphalt.
            asphalt = rect ? edgeA > 0.0 : awStrip(wp.x, wp.y) || (layer == CD_LAYER_ROAD && dot(color, float3(0.299, 0.587, 0.114)) < 0.30);
            if (rect && !asphalt) {   // the same painted pad as beyond the tile edge, at this pixel's own place in the tile
                // (in the crossing's corners both ways, or the sample lands on the other runway)
                float2 out_ = float2(awRunwayNorth(wp.x, wp.y) ? (wp.x > 3518.0 ? 96.0 : -96.0) : 0.0,
                                     awRunwayEast(wp.x, wp.y) ? (wp.y > -577.0 ? 96.0 : -96.0) : 0.0);
                int cx = clamp(int(floor((wp.x + out_.x + uT.halfMap) / 128.0)), 0, uT.mapSide - 1);
                int cy = clamp(int(floor((uT.halfMap - wp.y - out_.y) / 128.0)), 0, uT.mapSide - 1);
                uint cw = uC_cementWordsF[cx + cy * uT.mapSide];
                if ((cw & 0xC0000000u) != 0x80000000u) {   // a transition tile lies beside this stretch: one cell further out
                    out_ *= 2.3333;
                    cx = clamp(int(floor((wp.x + out_.x + uT.halfMap) / 128.0)), 0, uT.mapSide - 1);
                    cy = clamp(int(floor((uT.halfMap - wp.y - out_.y) / 128.0)), 0, uT.mapSide - 1);
                    cw = uC_cementWordsF[cx + cy * uT.mapSide];
                }
                if ((cw & 0xC0000000u) != 0x80000000u)   // no whole pad tile on this side: the stock pad's flat grey
                    color = max(color, float3(0.59, 0.577, 0.54) * cementReceiverLight());   // the stock bevel only
                else
                    color = u_cementArt.SampleGrad(float3(frac(float2(wp.x, -wp.y) / uT.cementWUPT), float(cw & 0xFFFFu)),
                                                   dx * float2(1, -1) / uT.cementWUPT, dy * float2(1, -1) / uT.cementWUPT).rgb * cementReceiverLight();
            }
            float dist = awCornerDist(word, f.x, f.y);
            tree = cdTree(wp);
            aw = awWall(awEval(wp.x, wp.y, dist, asphalt ? 1.0 : 0.0, tree), wp.x, wp.y, awCornerWall(word, f.x, f.y));
            away = cdOutward(word);
            // one base per pixel: the crumbling slab edge, asphalt, or the pad (crumbled spots: the crack texture, below)
            art = aw.edge < 3.0 ? 5 : (asphalt ? CD_LAYER_ROAD : CD_LAYER_PAD);
            // the skin flaked off (layer "old"): by strength in the crumbled spots, along the broken ground edge (tree roots
            // too: they pull the edge in) and here and there along a joint; the scan's height says which pixels
            // wear strength, smooth over the ground (never per slab): .05 to .2 from wide noise with much of it near 0, up
            // to .3 at joints and the broken edge, up to .7 among trees
            if (!asphalt) {
                float2 k = floor(wp / 32.0 + 0.5), j = abs(wp - k * 32.0);
                padJoint = saturate((2.5 - min(j.x, j.y)) / 0.8);
                if (padJoint > 0.0) padVis = awPadVis(wp.x, wp.y);   // read in the joint's own band only (under 30 % of the slab)
            }
            if (art == CD_LAYER_PAD) {
                spot = cdSpot(wp, spotAt, spotHole);
                float2 j = abs(wp - floor(wp / 32.0 + 0.5) * 32.0);
                float near_ = max(saturate(1.0 - min(j.x, j.y) / 6.0) * lerp(0.45, padVis, padJoint), saturate(1.0 - (aw.edge - 2.0) / 12.0));
                flake = 0.2 * saturate(awNoise(wp.x, wp.y, 150.0, 149) * 2.5 - 1.1) + 0.1 * near_;
                flake = max(flake, saturate(tree * 1.5) * (0.6 + 0.1 * saturate(1.0 - aw.edge / 30.0)));
                if (tree > 0.85 && awHash(int(floor(wp.x / 32.0)), int(floor(wp.y / 32.0)), 179) < 0.25)
                    flake = max(flake, 0.7);   // here and there a slab right at the trunks is far gone
                flake *= (1.0 - saturate(spot * 3.0 - 0.5)) * AW_AMOUNT;  // inside a spot the net is what shows (and no third picture)
            }
        }
    }
    MaterialDetail d = cdEval(art, wp, dx, dy);
    float flaked = 0.0;
    float wearSoil = 0.0, plateGap = 0.0;
    float footW = min(length(dx), length(dy));   // world units under a pixel
    float seeC = saturate((2.4 - footW) / 0.8), seeW = saturate((3.6 - footW) / 1.2);
    if (flake > 0.0) d.lum *= 1.0 - 0.09 * flake * (1.0 - seeW);   // far off the flaked share is only a tone
    if (flake > 0.07 && seeW > 0.0) {   // wear lowers the base: where its strength passes the flake threshold, the skin is gone
        float4 m = cdWear(wp, dx, dy, tree);
        flaked = smoothstep(-0.04, 0.04, flake - m.r);
        float shatter = saturate((flake - 0.2) / 0.5);
        // the flaked stone: rougher and clearly darker than the skin, a soft edge
        float rim = flaked * saturate(1.0 - (flake - m.r - 0.06) * 8.0);
        d.lum = lerp(d.lum, 0.86 + (d.lum - 1.0) * 1.8, flaked) * (1.0 - 0.07 * rim);
        // shattered: plates of their own tone, the high ones lighter, the sunk ones and the gaps dark
        d.lum *= (1.0 + (m.b - 0.5) * 1.8 * shatter) * (1.0 + clamp(m.g - 0.5, -0.3, 0.14) * 1.5 * shatter) * (1.0 - 0.06 * flake);
        plateGap = saturate((0.47 - m.b) * 12.0) * shatter * seeW;
        d.n = normalize(lerp(d.n, float3(d.n.xy * 1.5, d.n.z), flaked));
        if (flake > 0.45) {   // soil fills the low places first: the wear texture's level, and the joints among trees
            float2 j = abs(wp - floor(wp / 32.0 + 0.5) * 32.0);
            float ragged = (d.height - 0.5) * 0.12;
            wearSoil = smoothstep(-0.04, 0.04, (flake - 0.45) * 0.9 - m.a + ragged);
            // roots and moss along some stretches of the joints only, of uneven width
            float stretch = saturate(awNoise(wp.x, wp.y, 41.0, 180) * 4.0 - 2.0);
            if (stretch > 0.0)
                wearSoil = max(wearSoil, saturate((0.4 + 2.6 * stretch + 5.0 * (d.height - 0.5) - min(j.x, j.y)) * 1.5) * stretch * saturate(tree * 2.0 - 0.7));
            wearSoil *= seeW;
        }
    }
    float core = 0.0, soft = 0.0, sprout = 0.0, hole = 0.0;   // open gap, chipped shoulder, straw in it, a plate gone
    float side = 1.0;                                         // which wall of the crack this pixel is on
    if (worn) {
        // under about one pixel per crack the read brings nothing (true size, at most 1.3 times): skipped, soft crossover
        float4 m = seeC > 0.0 ? cdCracks(wp, dx, dy, asphalt) * float4(seeC, seeC, seeC, 1.0) : float4(0.0, 0.0, 0.0, 0.5);
        // the pad's joints weaker than cooked and uneven, both crumbling where the scan's stones stand high
        float strength = 1.0;
        // the pad's cracks (off the joints) as before
        // (read only where the texture has a line here: strength scales nothing else)
        if (!asphalt && padJoint < 1.0 && m.r + m.g > 0.0) strength = 0.62 * (0.5 + 0.5 * saturate(awNoise(wp.x, wp.y, 190.0, 132) * 2.0 - 0.5));
        strength *= saturate(1.0 + (0.5 - d.height) * 1.2);
        // where the two runways' joint mappings meet, their lines would draw corners: faded out in the crossing
        strength *= lerp(0.15, 1.0, saturate((max(abs(wp.x - 3518.0), abs(wp.y + 577.0)) - 30.0) / 16.0));
        strength *= AW_AMOUNT;
        core = saturate(m.r * 1.35) * strength;
        soft = m.g * (1.0 - core) * strength;
        sprout = m.b * (-0.6 + 2.6 * d.height) * AW_AMOUNT;
        // a slab joint is a thin faint line: a quarter of the relief, no pale rim, gone where its stretch does not show
        if (padJoint > 0.0) {
            core = lerp(core, saturate(m.r * 1.35) * saturate(1.0 + (0.5 - d.height) * 1.2) * 0.42 * padVis, padJoint);
            soft *= lerp(1.0, 0.25 * padVis, padJoint);
            sprout *= lerp(1.0, padVis, padJoint);
        }
        side = m.a >= 0.5 ? 1.0 : -1.0;
        if (spot > 0.0 && seeC > 0.0) {   // the dense dark net on top; only these few pixels read the texture a second time
            float4 net = u_airfieldCracks.SampleGrad(float3(spotAt / 512.0, 1.0), dx / 512.0, dy / 512.0);
            float gap = saturate(net.r * 2.2) * spot * seeC, rim = net.g * spot * seeC * (1.0 - gap);
            if (rim > soft) side = net.a >= 0.5 ? 1.0 : -1.0;
            core = max(core, gap);
            soft = max(soft, rim);
            hole = spotHole * saturate((0.46 - d.height) * 6.0);
        }
        core = max(core, plateGap);   // the open gaps between shattered plates
        // occlusion of gaps, chips and deep places; dry surfaces, smooth where trodden, rough where broken
        d.ao = 1.0 - 0.4 * core - 0.12 * soft - 0.3 * saturate(0.3 - d.height);
        d.roughness = lerp(0.75, 0.95, saturate((1.0 - d.height) * 0.6 + flaked + core));
    }
    float diff; float3 sp;
    if (worn) {
        cdShadeWorn(d, normalize(L), V, uT.ambientDayGate, diff, sp);
        if (soft > 0.0) {   // the crack's two walls: lit towards the sun, shaded away from it (mean 1: both sides)
            float2 wall = side * float2(0.5592, 0.829) * soft * 1.1;
            diff *= clamp(1.0 - dot(wall, normalize(L).xy) / max(normalize(L).z, 0.35), 0.6, lerp(1.4, 1.0, padJoint));
            d.n = normalize(float3(d.n.xy - wall, d.n.z));
        }
    } else
        cdShade(d, normalize(L), uT.ambientDayGate, diff, sp);
    if (worn) {
            float foot = max(length(dx), length(dy));   // world units under a pixel
            // joints are chipped by the surface's own height, and faded once a pixel is much wider, so they do not sparkle
            float crack = 0.0;   // the crack texture's gap is applied after the tint
            // fades go by the SHORTER derivative: the longer one takes the detail from every slanted view
            float fine_ = clamp(1.0 / max(min(length(dx), length(dy)), 1e-3), 0.0, 1.0);
            if (asphalt) d.lum = max(1.0 + (d.lum - 1.0) * 1.6, 0.3);   // the pale stones in the old binder carry
            float lum = dot(color, float3(0.299, 0.587, 0.114));
            float ref = asphalt ? min(lum, 0.30) * 2.3 : lum;   // the brightness of lit concrete here
            float3 face = color;
            if (asphalt && lum > 0.30 && color.r - color.b < 0.07 && !awStrip(wp.x, wp.y)) {   // white paint, crackled, flaked in places
                float flaked = d.height + 1.4 * (awNoise(wp.x, wp.y, 9.0, 73) - 0.5) < 0.30 ? 0.62 : 0.97;
                // never darker than the bleached asphalt round it (the stock picture's dim dashes drew hard dark pieces)
                face = max(face * lerp(0.93, flaked, fine_), 0.40 * cementReceiverLight() * float3(1.02, 1.0, 0.96));
            } else if (asphalt && AW_HOME) {   // elsewhere the road keeps its own paint, or single road pieces turn pale
                // old asphalt is bleached: pale neutral grey; a tenth is left of the stock picture's marks (its wide cracks go)
                face = lerp(0.40 * cementReceiverLight() * float3(1.02, 1.0, 0.96), color * 1.5, 0.1);
            }
            if (asphalt && awRunway(wp.x, wp.y)) {       // the closed-runway crosses: old off-white paint, the grain through it
                float cover = awCross(wp.x, wp.y, max(length(dx) + length(dy), 0.3));
                // worn through where the grain stands low and towards a few patches; the joints run through
                cover *= (d.height + 1.6 * (awNoise(wp.x, wp.y, 7.0, 81) - 0.5) < 0.28 ? 0.4 : 0.93) * (1.0 - 0.85 * max(aw.straw, core));
                face = lerp(face, ref * float3(1.34, 1.27, 0.95) * (0.7 + 0.3 * d.lum), cover * 0.82);   // faded dirty yellow
            }
            float faceLum = dot(face, float3(0.299, 0.587, 0.114));
            // a pad is never asphalt, also at night: scaled up so the asphalt rule of awTint stays off it
            float k = !asphalt ? max(1.0, 0.45 / max(faceLum, 1e-3)) : 1.0;            // dry grass or silt on top, one of them per pixel: its scan says where the edge runs, its grain and normal
            float soil = aw.soil, straw = aw.straw, grain = d.lum;
            float want = max(soil, straw);
            if (want > 0.05) {
                bool isGrass = straw >= soil;
                float cover = want;
                if (foot < 2.5) {
                    MaterialDetail o = cdEval(isGrass ? 6 : 7, wp, dx, dy);
                    float sharp = saturate((want + (o.height - 0.5) * 1.7 - 0.45) * 4.0 + 0.5) * saturate(want * 5.0);
                    cover = lerp(want, sharp, saturate(2.5 - foot));
                    grain = lerp(grain, max(1.0 + (o.lum - 1.0) * 1.8, 0.35), cover);   // blades and leaves, not a flat patch
                    d.n = normalize(lerp(d.n, o.n, cover));
                }
                if (isGrass) { straw = cover; soil = 0.0; }
                else { soil = cover; straw = 0.0; }
                crack *= 1.0 - cover;
            }
            d.lum = grain;
            float3 tinted = float3(awTint(face.x * k, faceLum * k, 0, soil, straw, crack, aw.wear),
                                   awTint(face.y * k, faceLum * k, 1, soil, straw, crack, aw.wear),
                                   awTint(face.z * k, faceLum * k, 2, soil, straw, crack, aw.wear)) / k * aw.tone;
            tinted = lerp(tinted, tinted * float3(1.08, 0.82, 0.60), aw.rust * 0.75);            // straw runs to olive here and there
            if (straw > 0.0) tinted = lerp(tinted, tinted * float3(0.84, 0.93, 0.74), straw * saturate((awNoise(wp.x, wp.y, 21.0, 90) - 0.45) * 4.0));
            // the border asphalt to concrete: on half its length they just meet; elsewhere 0 to .4 m of dirt, crumbled, here
            // and there a little grass
            float wide = 0.0, joint = 0.0;
            if (edgeA > -4.0 && edgeA < 1.0 && foot < 2.5)
                wide = 2.0 * saturate((awNoise(wp.x, wp.y, 45.0, 107) - 0.5) * 4.0) * (0.3 + 1.4 * awNoise(wp.x, wp.y, 4.5, 108));
            if (wide > 0.0)
                joint = saturate((wide * 0.5 - abs(edgeA + wide * 0.35)) * 2.0) * saturate((awNoise(wp.x, wp.y, 1.6, 109) - 0.3) * 4.0)
                        * saturate(2.5 - foot);
            if (joint > 0.0) {
                float3 fill = ref * (awNoise(wp.x, wp.y, 3.0, 106) > 0.64 ? float3(0.74, 0.66, 0.47) : float3(0.62, 0.56, 0.48));
                tinted = lerp(tinted, fill, joint);
            }
            // thickness: the slab's edge stands over the earth or sinks under it, by stretches: a light rim where it faces
            // the sun, else a dark line
            if (aw.edge >= 0.0 && aw.edge < 2.2) {
                float raised = saturate(awNoise(wp.x, wp.y, 55.0, 105) * 2.5 - 0.5);
                tinted *= dot(away, L.xy) > 0.0 ? 1.0 + 0.25 * raised * saturate(1.0 - aw.edge / 2.2)
                                                : 1.0 - 0.38 * saturate(1.0 - aw.edge / 1.6);
            }
            // joints and cracks: chipped shoulder a little darker and browner, the gap dark, dry straw and soil where it lies
            tinted *= 1.0 - soft * float3(0.20, 0.23, 0.27);
            // the long joints are filled with dry grass and dust and stay pale; cross cracks stay dark
            float longJoint = 0.0;
            if (core > 0.0) {
                float off_ = asphalt && awRunway(wp.x, wp.y)
                             ? abs(frac((awAlongNorth(wp.x, wp.y) ? wp.x - 3518.0 : wp.y + 577.0) / 32.0 + 0.5) - 0.5) * 32.0
                             : abs(wp.x - floor(wp.x / 32.0 + 0.5) * 32.0);
                longJoint = saturate((3.0 - off_) * 0.6);
            }
            float3 gapFill = lerp(tinted * float3(0.27, 0.245, 0.215), float3(0.60, 0.55, 0.42) * cementReceiverLight(), longJoint * 0.75);
            // the pad's joints: dirty grey-brown where open, never the pale straw fill (it read as a bright line)
            tinted = lerp(tinted, lerp(gapFill, tinted * float3(0.55, 0.52, 0.47), padJoint), core);
            if (sprout > 0.0) {
                float h = min(d.height / 0.45, 1.1);   // the cook's recipe, a step darker: on the game's lit pads it sparkled
                // more grey-brown soil than straw
                float3 straw_ = lerp(float3(0.31, 0.27, 0.22) * (0.6 + 0.4 * h), float3(0.55, 0.49, 0.36) * h, 0.4 * saturate((d.height - 0.40) * 2.8));
                tinted = lerp(tinted, straw_ * cementReceiverLight() * 0.6, saturate(sprout) * 0.7);
            }
            hole = max(hole, wearSoil);
            // soil with the grain of the surface under it, half of it overgrown
            if (hole > 0.0) {
                float3 earth = lerp(float3(0.27, 0.22, 0.16), float3(0.25, 0.27, 0.13), saturate((d.height - 0.45) * 4.0));
                tinted = lerp(tinted, earth * cementReceiverLight() * (0.3 + 1.4 * d.height), hole * 0.92);
            }
            // straw-coloured dust and dead grass gathered along single paving lanes (32 wu wide, along the run)
            bool eastRun = awRunwayEast(wp.x, wp.y) && !awAlongNorth(wp.x, wp.y);
            float run_ = eastRun ? wp.x : wp.y, over_ = eastRun ? wp.y + 577.0 : wp.x - 3518.0;
            if (!(asphalt && awRunway(wp.x, wp.y))) over_ = eastRun ? over_ : wp.x;   // pads: the joints are at whole 32
            int lane = int(floor(over_ / 32.0));
            if (awHash(lane, 7, 170) < (asphalt ? 0.18 : 0.07)) {   // on the pads rare and faint: it read as odd beige slabs
                float mid = 1.0 - abs(frac(over_ / 32.0) * 2.0 - 1.0);   // toward the lane's middle
                float dust = (asphalt ? 0.45 : 0.25) * saturate(awNoise(run_, float(lane) * 97.0, 190.0, 171) * 3.0 - 1.4) * saturate(mid * 2.0)
                             * saturate(0.4 + (d.lum - 0.8) * 2.0);
                if (awRunway(wp.x, wp.y)) dust *= saturate((max(abs(wp.x - 3518.0), abs(wp.y + 577.0)) - 40.0) / 40.0);   // not across the crossing
                tinted = lerp(tinted, float3(0.58, 0.51, 0.37) * cementReceiverLight(), dust);
            }
            color = lerp(color, tinted, w);
            lumW = w * max(asphalt ? 1.0 : aw.strong, edgeA > -30.0 ? 0.6 : 0.0);    }
    color *= lerp(1.0, d.ao, 0.5 * w) * lerp(1.0, d.lum, lumW);
    nl *= lerp(1.0, diff, w);
    spec += sp * w;
    N = normalize(lerp(N, d.n, w));
}
#endif
