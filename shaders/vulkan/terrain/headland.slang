#include "headland_cut.slang"
#ifdef MC2_CLIFF_LIST
float4 chartSample(float3 uvl, float2 du, float2 dv) {
    [branch] if (gCliffAsset != 0) return cliffCharts.SampleGrad(uvl, du, dv);
    return headlandAtlas.SampleGrad(uvl, du, dv);
}
#else
#define chartSample headlandAtlas.SampleGrad
#endif
// Compile-time cliff variants (terrain_cliff.frag.slang; the ground shader keeps the full look):
//   HEADLAND_NO_GRAIN  no grain-tile reads: the stone takes the chart's own value
//   HEADLAND_PRELIT    one read of the finished-colour layer 2; no normal map, no grain
//   HEADLAND_FAR_M     layer 2 beyond this distance (metres), the full look nearer, switched by a dither
// Chart layers: 0 = pigment rgb + sky openness a, 1 = normal rgb + sun visibility a, 2 (optional) = finished colour.

struct HeadlandRock {
    float weight;
    float3 macro;
    float3 normal;
    float3 albedo;
    float moss;  // green chart texel: its share towards the ground's colour
    float2 open; // baked: x sky openness, y sun visibility (-1 = no bake, use the ground's shadow map)
    bool prelit; // albedo is already lit (layer 2): no sun, sky or normal light on top
    float turf;   // 0..1: this pixel is turf and follows the ground's rule (mission colour map x relief), not the rock light
    float fine;   // the turf's own fine luminance variation, mean 1
    float bridge; // 0..1: share pulled to the ground colour over the join band
    float3 map;   // the mission's ground colour here (prelit): headlandGround
};

float2 headlandMapUV(float3 wp) {
    return float2((wp.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - wp.y) * uT.atlasOneOverWorldUnits);
}

// Tunables of the colour fit (look 12-28, cliff round 3).
#define HL_CHART_GAIN 1.0        // exposure of the baked scan colour
#define HL_BAKED_GAIN 0.75       // exposure of a finished chart (param 14): rock luma as the path-traced crop (median 115)
#define HL_MOSS_PULL 0.60        // share a green chart texel goes towards the ground's colour at that place
#define HL_TURF_L  0.40          // the turf's mean pigment luminance (fine variation = luma / this)
#define HL_TOP_Z   678.0         // plateau top of this headland (world z): turf thins downwards from here
#define HL_BRIDGE  0.8           // share of the ground colour at the edge of the join band
#define HL_MAP_FLOOR 0.17        // least luma of the map colour the ground colour starts from
// Bare earth: the dirt tint at the ground's own brightness, so the map's light stays.
float3 cliffEarth(float3 c, float amount) {
    const float3 dirt = float3(uT.tintDirtR, uT.tintDirtG, uT.tintDirtB);
    const float3 lum = float3(0.299, 0.587, 0.114);
    return lerp(c, dirt * (0.92 * dot(c, lum) / max(dot(dirt, lum), 0.05)), amount);
}
// The mission's ground colour at a place, by the ground shader's own broad chain for flat natural ground: colour map,
// grass / dirt tint, break-up, sward mottle. Turf on both cliffs and their join bands take hue and brightness from this and
// nothing else, so ground and turf meet without a line. Already lit (the map is prelit).
float3 headlandGround(float3 wp, float2 uv, float2 duv, float2 dvv, float footprint) {
    float4 macro = u_colormap.SampleGrad(uv, duv, dvv);
    float3 base = macro.rgb;
    float lum = dot(base, float3(0.299, 0.587, 0.114));
    base *= max(1.0, HL_MAP_FLOOR / max(lum, 1e-3));   // under the wall the map holds the old slope's shade
    lum = max(lum, HL_MAP_FLOOR);
    const float4 m = u_materialWeights.SampleLevel(uv, 0.0);
    const float2 gd = m.x + m.y > .05 ? m.xy / (m.x + m.y) : float2(1.0, 0.0);
    const float3 tint = float3(uT.tintGrassR, uT.tintGrassG, uT.tintGrassB) * gd.x + float3(uT.tintDirtR, uT.tintDirtG, uT.tintDirtB) * gd.y;
    float3 c = lerp(base, tint, lerp(0.18, 0.50, smoothstep(0.1, 0.6, lum)) * uT.tintStrengthScale);
    if (TS_colormapReady >= 2) c *= lerp(0.78, 1.18, macro.a);
    if (uT.groundMottleOn != 0 && uT.vegetationEnabled != 0) {
        const float coastDry = 0.0;   // the neighbour above a cliff is inland sward: no coast straw on ledges
        float3 gm = worldPatchColor(worldPatchField(wp.xy, footprint), coastDry * 0.7);
        const float lb = dot(c, float3(0.299, 0.587, 0.114)), lt = dot(gm, float3(0.299, 0.587, 0.114));
        gm *= lerp(1.0, clamp(lb / max(lt, 1e-3), 0.3, 1.5), lerp(1.0, 0.25, smoothstep(0.12, 0.26, lb)));
        c = lerp(c, gm, 0.9);
    }
    return cliffEarth(c, 0.4);   // thin turf over earth, as on the slope beside the cliff (no mustard)
}

// How much turf a ledge holds: all of the rim, then only flatter and flatter ledges going down; steep and broken rock stays bare.
float headlandLedge(float3 wp, float up, float top) {
    const float down = smoothstep(8.0, 170.0, top - wp.z);
    const float lo = lerp(0.60, 0.86, down);
    const float ragged = .16 * fbm(wp.xy / 9.0 + wp.z * float2(.06, -.05), 2);
    return smoothstep(lo, lo + 0.10, up + ragged) * (1.0 - 0.25 * down);
}

// The stone's broad tone towards the game's own rock beside it (dark brown-grey), as a multiplier: light against dark stays.
float3 headlandStoneTone(float3 c) {
    const float l = dot(c, float3(.299, .587, .114));
    // Only a light pull: the scan's own warm, grey and lichen differences show, a little strengthened.
    return max(lerp(float3(l), lerp(c, l * float3(1.075, 0.985, 0.845), 0.08), 1.2), 0.0) * 0.88;
}

// The stone's own differences, all from values already read: weathered open faces warm, sheltered recesses cool, a darker
// stain on the shaded steep faces under ledges, soil and lichen on the ledges that face up, more of them near the top.
float3 headlandWeathering(float3 c, float3 n, float open, float height, float patchy, float fine) {
    const float3 lum = float3(.299, .587, .114);
    const float shelter = 1.0 - smoothstep(.35, .85, open);
    c *= lerp(float3(1.075, 1.0, .89), float3(.91, .975, 1.07), saturate(shelter + 1.2 * patchy));
    const float stain = (1.0 - smoothstep(.15, .45, abs(n.z))) * smoothstep(.30, .50, open) * (1.0 - smoothstep(.55, .80, open));
    c *= 1.0 - stain * saturate(.6 + 2.0 * patchy) * float3(.14, .17, .21);
    const float high = smoothstep(20.0, 260.0, height);
    const float ledge = smoothstep(.45, .80, n.z + .5 * patchy) * smoothstep(10.0, 24.0, height);
    const float l = dot(c, lum);
    const float3 lichen = l * float3(1.00, 1.02, .66), soil = l * float3(1.12, .92, .66) * .85;
    return lerp(c, lerp(lichen, soil, smoothstep(-.15, .15, fine)), ledge * lerp(.35, .85, high));
}

// The pixel's broad noise (44 m) and the further asset's ragged offset, found once by headlandWeight and used again below.
static float gBroad, gRag;
static float gCliffTurf;   // the vertex turf weight (material.z), set by the callers of headlandWeight
static float2 gTurfCover;  // the headland's stand-in: x = turf or soil, y = grass
#ifdef MC2_CLIFF_LIST
// The headland's stand-in: its turf weight (1 turf, .5 bare soil, 0 rock) with uneven borders.
float2 headlandTurfCover(float3 wp, float v) {
    if (v <= .02) return float2(0.0);
    const float n = .55 * fbm(wp.xy / 11.0 + wp.z * float2(.09, -.07), 3) + .5 * fbm(wp.xy / 3.1 + wp.z * float2(-.21, .17), 2);
    const float t = v + n * saturate(4.0 * v * (1.0 - v) + .12);
    const float high = smoothstep(6.0, 16.0, wp.z - uT.shorelineWaterElev);
    return float2(smoothstep(.18, .40, t), smoothstep(.62, .84, t)) * high;
}

// The old ground's height at a place.
float cliffOldGround(float2 wp) {
    const int side = (uT.mapSide - 1) * 4 + 1;   // the fine heights lead heightsFine: 32 units a cell
    const float2 q = clamp(float2(wp.x + uT.halfMap, uT.halfMap - wp.y) / 32.0, 0.0, float(side) - 1.001);
    const int i = int(q.x) + side * int(q.y);
    const float2 t = frac(q);
    return lerp(lerp(heightsFine[i], heightsFine[i + 1], t.x), lerp(heightsFine[i + side], heightsFine[i + side + 1], t.x), t.y);
}

// On a baked chart, up-facing rock at the top, over ground
// that is flat on the map too, is ground. Only within 2..5 m under the old ground, so wall ledges stay rock, and never at
// the foot. The pixel is then the ground shader's, on the mesh (the join strip draws it: scanned_cliff_stream.h).
float headlandCrest(float3 wp, float up, float parentUp) {
    const float high = smoothstep(20.0, 40.0, wp.z - uT.shorelineWaterElev);
    if (high <= 0.0 || up <= .48) return 0.0;
    const float ground = cliffOldGround(wp.xy);
    const float near = 1.0 - smoothstep(10.0, 25.0, ground - wp.z);
    const float noise = saturate(.5 + fbm(wp.xy / 44.0 + wp.z * float2(.021, -.013), 3));
    const float px = max(length(ddx(wp.xy)), length(ddy(wp.xy)));
    const float tongue = fbm(wp.xy / 13.0 + wp.z * float2(.055, .035), 2) * (1.0 - smoothstep(.3, 1.4, px));
    return high * near * smoothstep(.75, .96, parentUp + .10 * (noise - .5) + .16 * tongue) * smoothstep(.60, .90, up + .12 * tongue);
}

// The inland join's ragged offset (world units): broad and small noise, so no straight border stays.
float cliffRag(uint k, float3 wp) {
    return cliffParam(k, 9) * saturate(.5 + gBroad) + 10.0 * fbm(wp.xy / 9.0, 2);
}
#endif
float headlandWeight(float3 wp, float up, float parentUp) {
    // Keep at least two metres of untouched parent even at a noise peak.
    // World-space breakup stays put across the three meshes and both views.
#ifdef MC2_CLIFF_LIST
    [branch] if (gCliffAsset != 0) {   // further asset: only the ragged inland join fades (turf is per vertex, the foot runs into the water)
        if (cliffParam(gCliffAsset, 15) > .5) {
            // Grass on flat old ground is the ground shader's own pixel (weight 0): colour, detail and light as beside it.
            gBroad = fbm(wp.xy / 44.0 + wp.z * float2(.021, -.013), 3);
            gRag = 0.0;
            gTurfCover = headlandTurfCover(wp, gCliffTurf);
            return 1.0 - max(gTurfCover.y * smoothstep(.72, .88, parentUp), headlandCrest(wp, up, parentUp));
        }
        const float d = cliffPlane(gCliffAsset, 1, wp.xy), lo = cliffParam(gCliffAsset, 7);
        // Only gentle old ground fades in at the inland border; where the old slope is a wall, the new rock stays rock up to its edge.
        const float wall = cliffParam(gCliffAsset, 14) > .5 ? 1.0 - smoothstep(.80, .88, parentUp) : 0.0;   // .80 = 37 degrees
        if (d <= lo && wall <= 0.0) return 0.0;
        gBroad = fbm(wp.xy / 44.0 + wp.z * float2(.021, -.013), 3);
        gRag = cliffRag(gCliffAsset, wp);
        const float join = max(smoothstep(lo, cliffParam(gCliffAsset, 8), d - gRag), wall);
        return cliffParam(gCliffAsset, 14) > .5 ? min(join, 1.0 - headlandCrest(wp, up, parentUp)) : join;
    }
#endif
    float inset = headlandInset(wp.xy);
    if (inset <= 10.0) return 0.0;
    gBroad = fbm(wp.xy / 44.0 + wp.z * float2(.021, -.013), 3);
    float noise = saturate(.5 + gBroad);
    float rim = smoothstep(10.0, 85.0, inset - 65.0 * noise);
    float px = max(length(ddx(wp.xy)), length(ddy(wp.xy)));   // metres per pixel
    float tongue = fbm(wp.xy / 13.0 + wp.z * float2(.055, .035), 2) * (1.0 - smoothstep(.3, 1.4, px));   // 3-10 m tongues of turf and single rocks over the top edge; gone once a tongue is under ~4 pixels
    // Only ground that is flat on the map AND in the scan is the walkable
    // top. A ledge in the wall stays scanned rock with its own turf.
    float top = smoothstep(.75, .96, parentUp + .10 * (noise - .5) + .16 * tongue) * smoothstep(.60, .90, up + .12 * tongue);
    return rim * (1.0 - top) * smoothstep(-15.0, 0.0, wp.z - uT.shorelineWaterElev);
}

// The foot: wet rock 1 to 3 m above the water (5 world units = 1 m), only somewhat darker and richer than the dry wall. It reaches
// higher in clefts and on exposed noses, stays thin on steep faces, has a soft broken upper edge, and flat tops that stand
// out of it are dry. open = baked sky openness, up = the surface's upward share; broad and fine = the pixel's two noise values
// (-.5..+.5, 44 m and 9 m), shared with the join band and the weathering: no noise of its own.
float headlandWet(float height, float open, float up, float broad, float fine) {
    float reach = (9.0 + 11.0 * saturate(abs(open - .55) * 2.6)) * lerp(.6, 1.15, smoothstep(.15, .75, up))
                  + 18.0 * broad + 9.0 * fine;
    float wet = 1.0 - smoothstep(-5.0, 5.0, height - max(reach, 3.0));
    return wet * (1.0 - .85 * smoothstep(.66, .90, up) * smoothstep(2.0, 7.0, height) * smoothstep(.40, .70, open));
}
float3 headlandFoot(float3 c, float wet) {
    float l = dot(c, float3(.299,.587,.114));
    return lerp(c, max(lerp(float3(l), c, 1.25), 0.0) * .76, wet);
}

// Fitted against the path-traced wall in neutral light (look search 12-28): the chart keeps its own hue and depth.
float3 headlandMineral(float3 chart, float3 grain) {
    float3 c = sqrt(max(chart*chart * (1.0 + 0.555 * (2.0*grain - 1.0)), 1e-5));
    float l = dot(c, float3(.299,.587,.114));
    return pow(max(lerp(float3(l), c, 0.901), 1e-4), float3(1.0)) * 0.7236;
}

// The stone's broad colour and blocks are in the chart (about 0.16 m a texel). The grain is the real scan photograph: atlas layers
// 2..7 hold one Poly Haven scan each (CC0), layer 8 a tiling rock photo for faces the scan's projection would stretch. Each is
// high-passed at about 0.3 m, so its mips go flat by themselves and the colour from afar is the chart's alone.
// r = luminance / broad luminance / 2, g = warm-cool shift, ba = height slope along u and v (.5 + s/4).
#define HL_STONE_KNEE 0.65   // lit stone above this is compressed ...
#define HL_STONE_OVER 0.45   // ... to this share of the excess
#define HL_PHOTO 0.62            // strength of the photo's colour and slopes
struct HeadlandPhoto {
    float3 colour;    // multiplier, mean 1
    float3 gradient;  // height gradient in world space
};
HeadlandPhoto headlandScanPhoto(float code, float2 uv, float2 dx, float2 dy, float3 n, float3 dpx, float3 dpy) {
    HeadlandPhoto photo = { float3(1.0), float3(0.0) };
    if (code > 8.5) return photo;
    // The layers wrap (their borders are blended at pack time).
    float4 t = headlandAtlas.SampleGrad(float3(frac(uv), 2.0 + min(code, 6.0)), dx, dy);
    float warm = (t.g - .5) * .16;
    photo.colour = lerp(1.0, 2.0 * t.r, HL_PHOTO) * float3(1.0 + warm, 1.0, 1.0 - warm);
    // World directions of +u and +v on the surface, from the screen derivatives.
    float3 px = cross(dpy, n), py = cross(n, dpx);
    float handed = dot(dpx, px) < 0.0 ? -1.0 : 1.0;
    float3 T = px * dx.x + py * dy.x, B = px * dx.y + py * dy.y;
    float2 slope = (t.ba * 4.0 - 2.0) * (HL_PHOTO * handed);
    photo.gradient = slope.x * T / sqrt(dot(T, T) + 1e-20) + slope.y * B / sqrt(dot(B, B) + 1e-20);
    return photo;
}
// Linked blocks have no vertex photo place: the tiling photo along the dominant axis, one read.
HeadlandPhoto headlandBlockPhoto(float3 wp, float3 n, float3 dpx, float3 dpy) {
    float3 a = abs(n);
    float2 p = float2(wp.x, -wp.y), dx = float2(dpx.x, -dpx.y), dy = float2(dpy.x, -dpy.y);
    if (a.x >= a.y && a.x >= a.z) { p = float2(wp.y, -wp.z); dx = float2(dpx.y, -dpx.z); dy = float2(dpy.y, -dpy.z); }
    else if (a.y >= a.z) { p = float2(wp.x, -wp.z); dx = float2(dpx.x, -dpx.z); dy = float2(dpy.x, -dpy.z); }
    return headlandScanPhoto(6.0, p / 20.0, dx / 20.0, dy / 20.0, n, dpx, dpy);   // code 6 = atlas layer 8, made to repeat
}

#ifdef MC2_CLIFF_LIST
// Charts loaded without their finest mip (10 cm texels) lose the grain between 10 and 20 cm near by. One shared tiling rock
// photo (atlas layer 8, 4 m per repeat) gives that band back: its mip with 5 cm texels minus the next one, colour and slope,
// only where a chart texel is wider than a pixel. Charts at full size: no read, the same picture.
#define HL_GRAIN_COLOUR 2.0
#define HL_GRAIN_SLOPE  2.0
void headlandLostGrain(float3 wp, float3 n, float3 dpx, float3 dpy, float2 gu, float2 gv, inout float3 albedo, inout float3 gradient) {
    uint w, h, layers;
    cliffCharts.GetDimensions(w, h, layers);
    if (w >= 2048) return;
    const float k = 1.0 - smoothstep(0.7, 1.4, max(length(gu), length(gv)) * float(w));   // chart texels a pixel steps over
    if (k <= 0.0) return;
    const float3 a = abs(n);
    float2 p = float2(wp.x, -wp.y), dx = float2(dpx.x, -dpx.y), dy = float2(dpy.x, -dpy.y);
    if (a.x >= a.y && a.x >= a.z) { p = float2(wp.y, -wp.z); dx = float2(dpx.y, -dpx.z); dy = float2(dpy.y, -dpy.z); }
    else if (a.y >= a.z) { p = float2(wp.x, -wp.z); dx = float2(dpx.x, -dpx.z); dy = float2(dpy.x, -dpy.z); }
    const float2 uv = frac(p / 20.0);
    // Photo texels: 20 units / 2048. 5 cm (.25 units) is mip 4.7; a pixel wider than that takes its own mip.
    const float screen = log2(max(max(length(dx), length(dy)) * (2048.0 / 20.0), 1.0));
    const float lo = max(4.7, screen);
    const float4 band = headlandAtlas.SampleLevel(float3(uv, 8.0), lo) - headlandAtlas.SampleLevel(float3(uv, 8.0), max(5.7, screen));
    albedo *= 1.0 + 2.0 * HL_GRAIN_COLOUR * k * band.r;
    const float3 px = cross(dpy, n), py = cross(n, dpx);
    const float handed = dot(dpx, px) < 0.0 ? -1.0 : 1.0;
    const float3 T = px * dx.x + py * dy.x, B = px * dx.y + py * dy.y;
    const float2 slope = band.ba * (4.0 * HL_GRAIN_SLOPE * k * handed);
    gradient += slope.x * T / sqrt(dot(T, T) + 1e-20) + slope.y * B / sqrt(dot(B, B) + 1e-20);
}
#endif

#if defined(HEADLAND_FAR_M)
float headlandFarPixel(float2 fragPos, float3 wp) {   // 1 = this pixel takes the finished colour
    float n = frac(52.9829189 * frac(dot(fragPos, float2(.06711056, .00583715))));
    float d = length(mc2ToRender(uT.cameraPosMC2.xyz) - wp);
    return d > HEADLAND_FAR_M * (.88 + .24 * n) ? 1.0 : 0.0;
}
#endif

HeadlandRock headlandRock(float3 wp, float share, float3 geometric, float4 material, float parentUp
#if defined(HEADLAND_FAR_M)
                          , float2 fragPos
#endif
                          ) {
    HeadlandRock rock = {};
    const bool wall = share > -1.5;
#ifdef MC2_CLIFF_LIST
    gCliffAsset = cliffAssetAt(wp.xy);
    // The headland's chart is layers 0, 1 and its photos 2..8; further asset k's chart layers follow them (param 12).
    float layer0 = gCliffAsset == 0 ? 0.0 : cliffParam(gCliffAsset, 12);
    // Param 14: the asset's chart is its finished look (baked colour, normal, openness); nothing of the 12 cm chart look on it.
    const bool baked = gCliffAsset != 0 && cliffParam(gCliffAsset, 14) > .5;
#else
    float layer0 = 0.0;
    const bool baked = false;
#endif
    rock.macro = normalize(geometric + 1e-7);
    gCliffTurf = material.z;
    rock.weight = headlandWeight(wp, rock.macro.z, parentUp);

    // Differentiate on the whole draw, before rejecting the plateau. The
    // chart is shared across chunks and the grain wraps inside a sub-rect.
    float3 dpx = ddx(wp), dpy = ddy(wp);
    float2 du = ddx(material.xy), dv = ddy(material.xy);
    float2 pdu = ddx(material.zw), pdv = ddy(material.zw);
    const float code = floor(material.x * .5);   // wall only: the photo code rides above the chart's u
    const float2 chartUV = float2(material.x - 2.0 * code, material.y);
    float2 muv = headlandMapUV(wp);
    float2 mdu = ddx(muv), mdv = ddy(muv);
    const float footprint = wpnFootprint(wp.xy);
#ifdef MC2_CLIFF_SHADER
    if (rock.weight < .999) return rock;   // the cliff shader discards these (the join strip draws them): no material work
#endif
    if (rock.weight == 0.0) return rock;
    rock.turf = 0.0; rock.fine = 1.0; rock.bridge = 0.0; rock.moss = 0.0;
    rock.map = float3(0.0);
    float broad = 0.0, endTone = 0.0;
    {   // join band: over 24-48 m (uneven; the west flank is seen edge-on, so a shorter band would be a pixel or two there) past the weight's full-rock line the stone is pulled towards the ground colour, so no border shows
        broad = gBroad;
        float n = saturate(.5 + broad);
        float s = headlandInset(wp.xy) - 65.0 * n;
        float len = 24.0 + 24.0 * saturate(.5 + fbm(wp.xy / 13.0 + wp.z * float2(.05, -.04), 2));
        rock.bridge = HL_BRIDGE * (1.0 - smoothstep(85.0, 85.0 + len, s)) * smoothstep(30.0, 120.0, wp.z - uT.shorelineWaterElev);   // the join is with the plateau and flanks, not the foot in the sea
#ifdef MC2_CLIFF_LIST
        if (gCliffAsset != 0) {
            const float from = cliffParam(gCliffAsset, 8);
            rock.bridge = cliffParam(gCliffAsset, 11) * (1.0 - smoothstep(from, from + len * (cliffParam(gCliffAsset, 10) / 36.0), cliffPlane(gCliffAsset, 1, wp.xy) - gRag));
            // Where a finished piece ends beside the old slope, its stone takes the old rock's darker, warmer tone over 6 to 18 m and
            // keeps its own structure; not at its sea front.
            const float edge = cliffPlane(gCliffAsset, 0, wp.xy) - 30.0 * n;
            [branch] if (cliffParam(gCliffAsset, 14) > .5 && edge < 60.0)
                endTone = (1.0 - smoothstep(0.0, 60.0, edge)) * smoothstep(0.0, 25.0, cliffOldGround(wp.xy) - uT.shorelineWaterElev);
        }
#endif
    }

    rock.open = float2(1.0, -1.0);
    rock.prelit = false;
    float height = wp.z - uT.shorelineWaterElev;
#if defined(HEADLAND_PRELIT) || defined(HEADLAND_FAR_M)
#if defined(HEADLAND_FAR_M)
    const bool far = wall && headlandFarPixel(fragPos, wp) > 0.5;
#else
    const bool far = wall;
#endif
    if (far) {   // one read: the lit colour; the geometric normal goes to the G-buffer
        rock.normal = rock.macro;
        rock.albedo = headlandAtlas.SampleGrad(float3(chartUV,2),du,dv).rgb;
        rock.prelit = true;
        return rock;
    }
#endif
    HeadlandPhoto photo = { float3(1.0), float3(0.0) };
#if !defined(HEADLAND_NO_GRAIN) && !defined(HEADLAND_PRELIT)
    bool scanned = wall;
#ifdef MC2_CLIFF_LIST
    scanned = wall && gCliffAsset == 0;   // further assets have no photo place per vertex yet: the tiling photo
#endif
    if (scanned) photo = headlandScanPhoto(code, material.zw, pdu, pdv, rock.macro, dpx, dpy);
    else if (!(baked && wall)) photo = headlandBlockPhoto(wp, rock.macro, dpx, dpy);
#endif
    float3 coarse = rock.macro;
    float wet = 0.0;
    const float fine = fbm(wp.xy / 9.0 + wp.z * float2(.03, -.02), 3);
    const float footOpen = .55 * (1.0 - smoothstep(8.0, 30.0, height));   // boulders at the water are not pits: openness floor there
#ifdef MC2_CLIFF_LIST
    float2 pageUV = chartUV, gu = du, gv = dv;
    if (gCliffAsset != 0 && cliffParam(gCliffAsset, 13) > 1.5) {   // a chart in 2048 pages: 2 x 2, or 4 x 2 (8192 x 4096)
        const float2 grid = float2(cliffParam(gCliffAsset, 13), 2.0);
        const float2 page = clamp(floor(chartUV * grid), 0.0, grid - 1.0);
        gu = du * grid; gv = dv * grid;
        const float keep = min(1.0, .25 / max(max(length(gu), length(gv)), 1e-6));   // past mip 9 a page's blocks are the whole chart's
        gu *= keep; gv *= keep;
        pageUV = chartUV * grid - page;
        layer0 += 2.0 * (page.x + grid.x * page.y);
    }
#else
    const float2 pageUV = chartUV, gu = du, gv = dv;
#endif
    if (wall && baked) {
#ifdef MC2_CLIFF_LIST
        const float4 nr = chartSample(float3(pageUV, layer0 + 1.0), gu, gv);
        const float4 pigment = chartSample(float3(pageUV, layer0), gu, gv);
        coarse = normalize(2.0 * nr.rgb - 1.0 + 1e-5);
        rock.open = float2(pigment.a, nr.a);
        const float upness = .5 * (rock.macro.z + coarse.z);
        wet = headlandWet(height, pigment.a, upness, broad, fine);
        [branch] if (material.z > .02) {
            const float near = 1.0 - smoothstep(.6, 2.5, length(dpx.xy) + length(dpy.xy));
            const float ragged = material.z + .55 * fbm(wp.xy / 11.0 + wp.z * float2(.09, -.07), 3) + .45 * fbm(wp.xy / 3.1 + wp.z * float2(-.21, .17), 2) * near;
            rock.turf = smoothstep(.34, .66, ragged) * smoothstep(12.0, 20.0, height) * headlandLedge(wp, upness, cliffParam(gCliffAsset, 6));
        }
        const float exposure = cliffParam(gCliffAsset, 15);
        if (exposure > .5) rock.turf = gTurfCover.x;
        rock.albedo = headlandFoot(pigment.rgb * (exposure > .5 ? exposure : HL_BAKED_GAIN), wet);
        rock.albedo *= lerp(1.0, .3, saturate(-height / 12.0));   // under the sea: a dark bed
        // Turf keeps the chart's relief and light-dark: the ground colour alone is a flat olive sheet on the ledges.
        rock.fine = clamp(dot(pigment.rgb, float3(.299, .587, .114)) / .34, .65, 1.35);
        rock.open.x = lerp(rock.open.x, 1.0, .5 * rock.turf);
        // Moss painted green into the chart is a yellower, brighter green than the ground beside it: green texels only, stone and lichen stay.
        rock.moss = HL_MOSS_PULL * smoothstep(.07, .18, (pigment.g - .5 * (pigment.r + pigment.b)) / (dot(pigment.rgb, float3(.299, .587, .114)) + .04));
#if !defined(HEADLAND_NO_GRAIN) && !defined(HEADLAND_PRELIT)
        if (gCliffAsset != 0) headlandLostGrain(wp, rock.macro, dpx, dpy, gu, gv, rock.albedo, photo.gradient);
#endif
#endif
    } else if (wall) {
        float4 nr = chartSample(float3(pageUV,layer0 + 1.0),gu,gv);
        float4 pigment = chartSample(float3(pageUV,layer0),gu,gv);
        float footprint = max(length(du), length(dv)) * 2048.0;   // chart texels per pixel
        coarse = lerp(rock.macro, 2*nr.rgb-1, .9 * lerp(1.0, .7, smoothstep(1.5, 6.0, footprint)));
        pigment.a = max(pigment.a, footOpen);
        rock.open = float2(pigment.a, nr.a);
        float pl = dot(pigment.rgb, float3(.299,.587,.114));
        // Turf is painted green into the chart by the bake (up-facing ledges over about 1 m, more towards the top); stone is never that green.
        float green = (pigment.g - .5*(pigment.r + pigment.b)) / (pl + .04);
        const float upness = .5 * (rock.macro.z + coarse.z);
        wet = headlandWet(height, pigment.a, upness, broad, fine);
        bool headland = true;   // further assets replace turf, sand and albedo below: do not compute them twice
#ifdef MC2_CLIFF_LIST
        headland = gCliffAsset == 0;
#endif
        rock.turf = headland ? smoothstep(.13, .26, green) * smoothstep(10.0, 18.0, height) : 0.0;
        if (rock.turf > 0.0) rock.turf *= headlandLedge(wp, upness, HL_TOP_Z);
        rock.fine = clamp(1.0 + .8 * (photo.colour.g - 1.0), .7, 1.3) * clamp(lerp(1.0, pl / HL_TURF_L, .4), .85, 1.15);
        // Where the chart is painted green but no turf stays, the stone under it is stone, not green paint.
        const float3 stoneHue = lerp(pigment.rgb, pl * float3(1.03, 1.0, 0.90), smoothstep(.01, .12, green));
        if (headland) {
        rock.albedo = headlandMineral(stoneHue, float3(.5)) * HL_CHART_GAIN * lerp(.66, 1.08, smoothstep(.2, .85, pigment.a));   // cracks and clefts dark, open faces light
        }
        if (headland) {   // the small beach at the foot: pale scanned sand takes the wet, dark tone of the foot rocks (no bright sand)
            float sand = smoothstep(.50, .62, pl) * (1.0 - smoothstep(10.0, 30.0, height));
            float l = dot(rock.albedo, float3(.299,.587,.114));
            rock.albedo = lerp(float3(l), rock.albedo, lerp(1.0, .6, sand)) * lerp(1.0, .7, sand);
        }
#ifdef MC2_CLIFF_LIST
        if (gCliffAsset != 0) {   // further asset: its scans' colour at full size; turf from the vertex weight, ragged, on the ground's own prelit colour
            rock.turf = 0.0;
            [branch] if (material.z > .02) {   // most vertices hold no turf: no noise there
                const float near = 1.0 - smoothstep(.6, 2.5, length(dpx.xy) + length(dpy.xy));
                const float ragged = material.z + .55 * fbm(wp.xy / 11.0 + wp.z * float2(.09, -.07), 3) + .45 * fbm(wp.xy / 3.1 + wp.z * float2(-.21, .17), 2) * near;
                rock.turf = smoothstep(.34, .66, ragged) * smoothstep(12.0, 20.0, height) * headlandLedge(wp, upness, cliffParam(gCliffAsset, 6));
            }
            rock.albedo = headlandMineral(stoneHue, float3(.5)) * lerp(.42, 1.14, smoothstep(.2, .9, pigment.a)) * photo.colour;
            rock.albedo = headlandFoot(rock.albedo, wet);
            rock.albedo *= lerp(1.0, .5, saturate((-height - 3.0) / 14.0));   // well under the sea: darker, so the shallows show no bed pattern
        } else
#endif
        rock.albedo = headlandFoot(rock.albedo * photo.colour, wet);
        rock.albedo = headlandStoneTone(headlandWeathering(rock.albedo, coarse, pigment.a, height, broad, fine));
        // Turf is ground: it takes the surface's own normal, not the chart's baked one (which holds the scan's plateau lines).
        coarse = normalize(lerp(coarse, rock.macro, rock.turf) + 1e-7);
        rock.open.x = lerp(rock.open.x, 1.0, rock.turf);
    } else {
        // Linked blocks have no chart place: the wall's grey-brown, with the tiling photograph on them.
        rock.open = float2(max(lerp(.45, 1.0, smoothstep(-.3, .7, rock.macro.z)), footOpen), -1.0);
        wet = headlandWet(height, rock.open.x, rock.macro.z, broad, fine);
        float3 stone = float3(.42, .40, .34) * clamp(photo.colour.g, .6, 1.5);
        rock.albedo = headlandFoot(headlandMineral(stone, float3(.5)) * HL_CHART_GAIN * lerp(.55, 1.05, smoothstep(-.3, .7, rock.macro.z)) * photo.colour, wet);
#ifdef MC2_CLIFF_LIST
        if (gCliffAsset != 0) {   // split bedrock blocks: the wall's grey, dark and wet towards the water
            rock.albedo = headlandMineral(sqrt(max(float3(0), material.rgb)), float3(.5)) * photo.colour;
            rock.albedo = headlandFoot(rock.albedo, wet);
        }
#endif
        rock.albedo = headlandStoneTone(headlandWeathering(rock.albedo, rock.macro, rock.open.x, height, broad, fine));
    }
#ifdef MC2_CLIFF_LIST
    if (gCliffAsset != 0) photo.gradient *= 1.35 * (1.0 - rock.turf); else
#endif
    photo.gradient *= 1.0 - .7 * rock.turf;
    photo.gradient *= 1.0 - .4 * wet;   // wet stone is smoother
    coarse = lerp(coarse, rock.macro, .2 * wet);
    rock.normal = normalize(coarse - (photo.gradient - rock.macro * dot(photo.gradient, rock.macro)) + 1e-7);
    rock.albedo *= lerp(float3(1.0), float3(.70, .655, .605), endTone);
    if (rock.turf > 0.0 || rock.bridge > 0.0 || rock.moss > 0.0) rock.map = headlandGround(wp, muv, mdu, mdv, footprint);
#ifdef MC2_CLIFF_LIST
    if (gCliffAsset != 0 && cliffParam(gCliffAsset, 15) > .5 && rock.turf > 0.0)   // bare soil between grass and rock
        rock.map = lerp(rock.map, cliffEarth(rock.map, .9) * .72, saturate(1.0 - gTurfCover.y / max(gTurfCover.x, 1e-3)));
#endif
    return rock;
}

// The scan has no burn-in, so it takes real light: a sun with its baked self-shadow and an open sky with
// baked occlusion. The ground beside it keeps its own prelit rules and joins by weight after both are lit.
void applyHeadland(HeadlandRock rock, inout float3 N, inout float3 macroN, inout float3 baseNormal, inout bool resolveLampNormal) {
    float w = rock.weight;
    if (w == 0.0) return;
    N = normalize(lerp(N, rock.normal, w) + 1e-7);
    macroN = normalize(lerp(macroN, rock.macro, w) + 1e-7);
    baseNormal = normalize(lerp(baseNormal, rock.macro, w) + 1e-7);
    resolveLampNormal = false;
}

// The light the stone takes; the finished-colour layer already holds it. Display-referred, as the prelit ground.
// A clear day: the sun far above the sky (sunlit against shaded rock about 3 : 1 on the further walls in the game), and a sky that is a light with a direction, so faces the sun cannot reach still show their form.
#define HL_SUN 1.80            // direct sun on a face turned full to it
#define HL_SKY 0.80            // sky on an open wall face
#define HL_HEAD_FILL 1.40      // more sky on the headland: its wall looks away from the sun and keeps its brightness
#define HL_NIGHT 0.45          // the stone's light at full night against day
#define HL_SKY_DOWN 0.30       // bounce from water and rock on a downward face (share of HL_SKY)
#define HL_SKY_SIDE 0.52       // how much darker the upper sky is away from the sun
#define HL_SKY_GAIN 0.06       // and how much brighter towards it (the sun side has the sun itself)
#define HL_SKY_RELIEF 0.50     // share of the chart and photo relief in the normal the sky sees
#define HL_BAKE_SUN float3(0.444, 0.658, 0.608)   // the sun the chart's visibility channel was traced for (mission 1)
float3 headlandLight(HeadlandRock rock, float3 lightDir, float ground, float movers) {
    if (rock.prelit) return float3(1.0);   // the colour is baked, the movers' shadow too
    // The shadow terms arrive with their day floor (ground_shadow.slang); decode to 0..1 visibility.
    const float mapped = 1.0 - saturate((1.0 - ground) / max(1.0 - sunShadowFloor(0.4), 1e-3));
    const float moved = 1.0 - saturate((1.0 - movers) / max(1.0 - moverShadowFloor(0.4), 1e-3));
    // Another sun direction (other missions, hours) leaves the traced shadow for the ground's own mask.
    const float traced = saturate((dot(lightDir, HL_BAKE_SUN) - .90) / .08);
    float sun = rock.open.y < 0.0 ? mapped : lerp(mapped, rock.open.y, traced);
    sun *= moved * saturate(dot(rock.normal, lightDir));
    // The rock is a scan's plain colour, not the mission's night art: at night the moon is soft and the whole stone dims.
    const float night = saturate(max(uEnv.nightState.y, uEnv.nightState.z));
    sun *= lerp(1.0, 0.45, night);
    // Sky in two lobes (upper sky, lower bounce) that follow the large planes: mostly the mesh normal, a quarter of the
    // chart and photo relief. Planes turned from the sun take clearly less sky, so ribs read from top to bottom.
    const float3 n = normalize(lerp(rock.macro, rock.normal, HL_SKY_RELIEF) + 1e-7);
    const float2 toSun = lightDir.xy / max(length(lightDir.xy), 1e-3);
    float hemi = .5 + .5 * n.z;
    const float side = dot(n.xy, toSun);
    float fill = HL_HEAD_FILL;
#ifdef MC2_CLIFF_LIST
    if (gCliffAsset != 0) fill = 1.0;
#endif
    float sky = lerp(HL_SKY_DOWN * (1.0 + .5 * HL_SKY_SIDE * side), (2.0 - HL_SKY_DOWN) * (1.0 + min(HL_SKY_SIDE * side, HL_SKY_GAIN * side)), hemi)
              * HL_SKY * fill * pow(max(rock.open.x, 0.06), 0.72);
    const float3 warm = float3(1.06, 1.0, 0.91), cool = float3(0.948, 0.993, 1.068);
    float3 skyLight = sky * lerp(float3(1.0), cool, saturate(hemi * 1.4 - .2));
    return (HL_SUN * sun * warm + skyLight) * lerp(1.0, HL_NIGHT, night);
}

// The whole lit colour of a rock pixel, shared by the cliff shader and the ground shader's join strip (one function: no seam).
// Stone takes the fitted rock light. Turf follows the ground's rule: the mission's ground colour at that place x relief against the macro normal
// x the photo's fine variation x the same shadow. The join band pulls both towards the ground colour.
float3 headlandLit(HeadlandRock rock, float3 lightDir, float ground, float movers) {
    float3 rockLit = dvAlbedo(rock.albedo) * headlandLight(rock, lightDir, ground, movers);
    if (rock.prelit) return rockLit;
    // The brightest faces come down to about the brightest natural ground beside them (display values, hue kept).
    const float bright = dot(rockLit, float3(.299, .587, .114));
    if (bright > HL_STONE_KNEE) rockLit *= (HL_STONE_KNEE + (bright - HL_STONE_KNEE) * HL_STONE_OVER) / bright;
    float relief = clamp(max(dot(rock.normal, lightDir), .25) / max(dot(rock.macro, lightDir), .25), .5, 1.15);   // turf no brighter than the ground beside it
    // As the ground beside it: the prelit colour times the same shadow term, nothing lit a second time.
    float3 mapC = dvAlbedo(rock.map) * relief * min(ground, movers);
    // Turf and moss over a green texel take no extra brightness from it, and moss goes most of the way to the ground's colour.
    const float fine = lerp(rock.fine, min(rock.fine, 1.0), saturate(rock.moss / HL_MOSS_PULL));
    float3 lit = lerp(rockLit, mapC * fine * lerp(.92, 1.0, rock.open.x), rock.turf + (1.0 - rock.turf) * rock.moss);
    return lerp(lit, mapC, rock.bridge);
}

void lightHeadland(HeadlandRock rock, float3 lightDir, float ground, float movers, inout float3 albedo,
                   inout float normalLight, inout float cliffSun, inout float shadow) {
    float w = rock.weight;
    if (w == 0.0) return;
    albedo = lerp(albedo * normalLight * shadow, headlandLit(rock, lightDir, ground, movers), w);
    normalLight = lerp(normalLight, 1.0, w);
    albedo /= max(normalLight * lerp(shadow, 1.0, w), 1e-3);
    shadow = lerp(shadow, 1.0, w);
    cliffSun = lerp(cliffSun, 1.0, w);
}
