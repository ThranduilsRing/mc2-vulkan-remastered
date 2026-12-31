#include "glsl_compat.slang"
// concrete_detail_vk.glsl -- CONCRETE-ROAD-PBR-DETAIL.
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
// Includer must already have included terrain_frame_vk.glsl (uT) and enabled GL_GOOGLE_include_directive.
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
        float2 q = wp + (float2(awNoise(wp.x, wp.y, 260.0, 13), awNoise(wp.x, wp.y, 260.0, 14)) - 0.5) * 16.0;
        const float2x2 turnA = float2x2(0.7986, -0.6018, 0.6018, 0.7986), turnB = float2x2(-0.1908, -0.9816, 0.9816, -0.1908);
        a = u_concreteDetail.SampleGrad(float3(mul(turnA, q) * kScale, float(layer)), mul(turnA, dx) * kScale, mul(turnA, dy) * kScale);
        a.xy = 0.5 + mul(turnA, a.xy - 0.5);   // the normal back into the world frame (green is negated, so the same turn)
        // Only the pixel's main layer, only where the choice can fall on the second (the scans' heights move it by 1.5 at most),
        // and not from far away, where both average to the same tone.
        float patches = 0.0, near2 = layer != 6 && layer != 7 ? saturate((2.0 - min(length(dx), length(dy))) * 2.0) : 0.0;
        if (near2 > 0.0) patches = (awNoise(wp.x, wp.y, 29.0, 85) - 0.5) * 5.0 + 0.5;   // the grass and silt patches are small already
        if (near2 > 0.0 && patches > -1.5) {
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

// The airfield table's word under `wp`; false off the table.
bool cdAirfieldWord(float2 wp, out uint word, out float2 f) {
    float px = (wp.x - AW_X0) / AW_CELL, py = (wp.y - AW_Y0) / AW_CELL;
    int plane = uT.mapSide * uT.mapSide;
    word = 0u; f = frac(float2(px, py));
    if (!(px >= 0.0 && py >= 0.0 && px < float(AW_NX) && py < float(AW_NY) && bufLength(uC_cementWordsF) >= 2 * plane + AW_NX * AW_NY)) return false;
    word = uC_cementWordsF[2 * plane + int(px) + int(py) * AW_NX];
    return true;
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
    float fray;   // the border alone: the whole wear is worked out once, by cdApply
    float s = awBorder(wp.x, wp.y, dist, awNoise(wp.x, wp.y, 9.0, 4), awNoise(wp.x, wp.y, 3.5, 30), fray);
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
    if (near2 <= 0.0) return;
    float2 q = wp + (float2(awNoise(wp.x, wp.y, 11.0, 125), awNoise(wp.x, wp.y, 11.0, 126)) - 0.5) * 7.0;
    float c = saturate((0.030 - abs(awNoise(q.x, q.y, 19.0, 127) - 0.5)) * 40.0);
    c = max(c, saturate((0.6 - abs(q.y - floor(q.y / 32.0 + 0.5) * 32.0)) * 1.6) * saturate((awNoise(wp.x, wp.y, 37.0, 6) - 0.26) * 8.0));
    color *= 1.0 - 0.5 * c * near2;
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

void cdApply(int layer, float2 wp, float2 dx, float2 dy, float3 L, float w, inout float3 color, inout float nl, inout float3 spec, inout float3 N) {
    float lumW = w;
    int art = layer;
    float edgeA = -99.0;          // signed distance to the asphalt's edge
    float2 away = float2(0.0);    // out over the nearest slab edge
    AirfieldWear aw = {};
    bool worn = false;
    bool asphalt = false;   // dark surface: the runways and the asphalt roads
    if (TS_worn) {
        uint word; float2 f;
        lumW = 0.0;   // worn art only on the airfield's own table
        if (cdAirfieldWord(wp, word, f)) {
            worn = true;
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
            aw = awWall(awEval(wp.x, wp.y, dist, asphalt ? 1.0 : 0.0), wp.x, wp.y, awCornerWall(word, f.x, f.y));
            away = cdOutward(word);
            // one base per pixel: the crumbling slab edge, the concrete under the runway's top layer, asphalt, or the pad with
            // its worn-off zones (exposed stones, 8) and cracked zones (4)
            art = aw.edge < 3.0 ? 5 : (asphalt ? CD_LAYER_ROAD : CD_LAYER_PAD);
            if (art == CD_LAYER_PAD && aw.old < 0.5) {
                float torn = (awNoise(wp.x, wp.y, 3.0, 89) - 0.5) * 0.12;
                if (awNoise(wp.x, wp.y, 55.0, 86) + torn > 0.72) art = 8;
                else if (awNoise(wp.x, wp.y, 90.0, 87) + torn > 0.60) art = 4;
            }
        }
    }
    MaterialDetail d = cdEval(art, wp, dx, dy);
    float core = 0.0, soft = 0.0, sprout = 0.0;   // open gap, chipped shoulder, straw in it
    if (worn) {
        float4 m = cdCracks(wp, dx, dy, asphalt);
        // the pad's joints weaker than cooked and uneven, both crumbling where the scan's stones stand high
        float strength = asphalt ? 1.0 : 0.62 * (0.5 + 0.5 * saturate(awNoise(wp.x, wp.y, 190.0, 132) * 2.0 - 0.5));
        strength *= saturate(1.0 + (0.5 - d.height) * 1.2);
        core = saturate(m.r * 1.35) * strength;
        soft = m.g * (1.0 - core) * strength;
        sprout = m.b * (-0.25 + 3.0 * d.height);
        if (soft > 0.0)   // the wall that faces the sun is lit, the other one shaded
            d.n = normalize(float3(d.n.xy - (m.a >= 0.5 ? 1.0 : -1.0) * float2(0.5592, 0.829) * soft * 1.1, d.n.z));
    }
    float diff; float3 sp;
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
                face *= lerp(0.93, flaked, fine_);
            } else if (asphalt) {
                // old asphalt is bleached: pale neutral grey; a tenth is left of the stock picture's marks (its wide cracks go)
                face = lerp(0.40 * cementReceiverLight() * float3(1.02, 1.0, 0.96), color * 1.5, 0.1);
            }
            if (asphalt && awRunway(wp.x, wp.y)) {       // the closed-runway crosses: old off-white paint, the grain through it
                float cover = awCross(wp.x, wp.y, max(length(dx) + length(dy), 0.3));
                // worn through where the grain stands low and towards a few patches; the joints run through
                cover *= (d.height + 1.6 * (awNoise(wp.x, wp.y, 7.0, 81) - 0.5) < 0.28 ? 0.4 : 0.93) * (1.0 - 0.85 * max(aw.straw, core));
                face = lerp(face, ref * float3(1.34, 1.32, 1.24) * (0.7 + 0.3 * d.lum), cover);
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
            tinted = lerp(tinted, tinted * float3(0.27, 0.245, 0.215), core);
            if (sprout > 0.0) {
                float h = min(d.height / 0.45, 1.1);   // the cook's recipe, a step darker: on the game's lit pads it sparkled
                float3 straw_ = lerp(float3(0.31, 0.27, 0.22) * (0.6 + 0.4 * h), float3(0.55, 0.49, 0.36) * h, saturate((d.height - 0.40) * 2.8));
                tinted = lerp(tinted, straw_ * cementReceiverLight() * 0.75, saturate(sprout) * 0.8);
            }
            color = lerp(color, tinted, w);
            lumW = w * max(asphalt ? 1.0 : aw.strong, edgeA > -30.0 ? 0.6 : 0.0);    }
    color *= lerp(1.0, d.ao, 0.5 * w) * lerp(1.0, d.lum, lumW);
    nl *= lerp(1.0, diff, w);
    spec += sp * w;
    N = normalize(lerp(N, d.n, w));
}
#endif
