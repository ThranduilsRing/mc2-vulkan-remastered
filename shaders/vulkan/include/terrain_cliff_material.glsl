#ifndef TS_colormapReady
#define TS_colormapReady uT.colormapReady
#endif
#ifndef TS_detailReady
#define TS_detailReady uT.detailReady
#endif
// Cliff material (triplanar POM + CC0 rock layer) split out of terrain_tier1.frag to keep it under the shader line ratchet.
// Included mid-file: depends on mv_sampleAntiTileArr, the set-0 resources and uT from terrain_frame_vk.glsl.
// Cliff faces: triplanar parallax-occlusion march of ONE world plane (GL terrain_lod_chunk.frag cliffParallaxPlane). viewPlane is the view
// vector projected on the plane's 2D basis; depth is a world-unit height relative to the cliff tiling. The layer-5 alpha is the cliff
// displacement (1 = peak). textureLod only: the march sits in a non-uniform branch.
#define MATV_CLIFF_TS (uT.normalCliffPeriod * 0.8) // marble's authored density relative to the cliff scan
const float MATV_CLIFF_POM_DEPTH   = 12.0;
const float MATV_CLIFF_POM_STEPS   = 24.0;
const float MATV_CLIFF_HEIGHT_NORMAL_STRENGTH = 2.0;
float mv_cliffHeight(vec2 uv, float lod) {
    return textureLod(u_matNormalArray, vec3(uv, float(MAT_LAYER_MARBLE_CLIFF)), lod).a;
}
layout(constant_id = 19) const int kPomShort = 0;
vec3 pomDx, pomDy;
int pomSteps = 0;
vec2 mv_cliffParallaxPlane(vec2 uv, vec2 viewPlane, float depth, float steps, float lod, vec2 dx, vec2 dy) {
    if (TERRAIN_CUT_POM || depth <= 0.0) return uv;
    // PERF-59: invert the projected UV Jacobian using derivatives taken before divergence.
    // Compare squared lengths without dividing. Degenerate planes keep the full march.
    float marchLod = lod;
    float nSteps = clamp(steps, 8.0, 32.0);
    if (kPomShort != 0 && kCsmDebugMode != 24) {
        vec2 offset = -viewPlane * depth;
        float det = dx.x * dy.y - dx.y * dy.x;
        vec2 pixels = vec2(offset.x * dy.y - offset.y * dy.x, dx.x * offset.y - dx.y * offset.x);
        float dist2 = dot(pixels, pixels);
        if (dist2 < det * det) return uv;
        // Only approximate short rays. Filter alpha one mip coarser and keep first-hit exit.
        // TODO(PERF-59): validate motion before keeping the bypass. Test conservative bounds for longer rays.
        if (dist2 < 4.0 * det * det) {
            marchLod += 1.0;
            nSteps = max(8.0, nSteps * 0.5);
        }
    }
    float layerDepth = 1.0 / nSteps;
    vec2 P = -viewPlane * depth;   // negative: the parallax shifts toward the eye
    vec2 deltaUV = P * layerDepth;
    float curDepth = 0.0;
    vec2  curUV    = uv;
    float curH = 1.0 - mv_cliffHeight(curUV, marchLod);
    float prevH = curH;
    for (int i = 0; i < 32; ++i) {
        if (float(i) >= nSteps || curDepth >= curH) break;
        prevH = curH;
        curUV   += deltaUV;
        curDepth += layerDepth;
        curH = 1.0 - mv_cliffHeight(curUV, marchLod);
        if (kPomShort != 0 && (kCsmDebugMode == 24 || kCsmDebugMode == 25)) ++pomSteps;
    }
    vec2  prevUV = curUV - deltaUV;
    float afterH = curH - curDepth;
    float beforeH = prevH - (curDepth - layerDepth);
    float t = afterH / (afterH - beforeH + 1e-5);
    return mix(curUV, prevUV, clamp(t, 0.0, 1.0));
}

// Steep cells: the rock normal is projected from the WORLD axes (triplanar) instead of the top-down per-tile UV, which removes the vertical
// stretch on a cliff face. The shading normal is mixed strongly toward the height gradient of the cliff displacement (its RGB normal is too
// smooth to catch light), and the albedo is darkened by the displacement (groove relief). `N` is the detail-perturbed normal on entry and
// the cliff-blended one on return; `baseColor` takes the groove darkening. macroN is the un-perturbed macro slope normal. The cliff albedo
// re-projection of GL is NOT here: the island carries no material albedo array.
void mv_cliffMaterial(vec3 macroN, vec3 planeLod, float blocked, inout vec3 N, inout vec3 baseColor) {
    float cb = cliffRockWeight(abs(macroN.z)) * blocked;
    if (cb <= 0.01) return;
    float ts = MATV_CLIFF_TS;
    vec3 wp = v_worldPos;
    vec3 wn = abs(macroN); wn /= (wn.x + wn.y + wn.z + 1e-5);
    vec2 uvX = wp.yz / ts;   // YZ plane
    vec2 uvY = wp.xz / ts;   // XZ plane
    vec2 uvZ = wp.xy / ts;   // XY plane

    vec3  camW = mc2ToRender(uT.cameraPosMC2.xyz);
    vec3  Vw   = normalize(camW - wp);   // fragment -> eye, MC2 world
    float relief = 1.0 - smoothstep(0.0, 4.0, dot(planeLod, wn));
    float depth = MATV_CLIFF_POM_DEPTH / ts * relief;
    float steps = MATV_CLIFF_POM_STEPS;
    vec2 vpX = Vw.yz / max(abs(Vw.x), 0.30);
    vec2 vpY = Vw.xz / max(abs(Vw.y), 0.30);
    vec2 vpZ = Vw.xy / max(abs(Vw.z), 0.30);
    uvX = mix(uvX, mv_cliffParallaxPlane(uvX, vpX, depth, steps, planeLod.x, pomDx.yz, pomDy.yz), clamp(wn.x * 1.5, 0.0, 1.0));
    uvY = mix(uvY, mv_cliffParallaxPlane(uvY, vpY, depth, steps, planeLod.y, pomDx.xz, pomDy.xz), clamp(wn.y * 1.5, 0.0, 1.0));
    uvZ = mix(uvZ, mv_cliffParallaxPlane(uvZ, vpZ, depth, steps, planeLod.z, pomDx.xy, pomDy.xy), clamp(wn.z * 1.5, 0.0, 1.0));

    float hX0 = mv_cliffHeight(uvX, planeLod.x), hY0 = mv_cliffHeight(uvY, planeLod.y), hZ0 = mv_cliffHeight(uvZ, planeLod.z);
    if (!TERRAIN_CUT_DETAIL) {
    vec3 nX = textureLod(u_matNormalArray, vec3(uvX, float(MAT_LAYER_MARBLE_CLIFF)), planeLod.x).rgb * 2.0 - 1.0;
    vec3 nY = textureLod(u_matNormalArray, vec3(uvY, float(MAT_LAYER_MARBLE_CLIFF)), planeLod.y).rgb * 2.0 - 1.0;
    vec3 nZ = textureLod(u_matNormalArray, vec3(uvZ, float(MAT_LAYER_MARBLE_CLIFF)), planeLod.z).rgb * 2.0 - 1.0;
    vec3 triTilt = vec3(0.0, nX.x, nX.y) * wn.x
                 + vec3(nY.x, 0.0, nY.y) * wn.y
                 + vec3(nZ.x, nZ.y, 0.0) * wn.z;

    // Difference one texel at each plane's filtered mip, including non-2048 maps.
    vec3 hEps = exp2(planeLod) / float(textureSize(u_matNormalArray, 0).x);
    float hXu = mv_cliffHeight(uvX + vec2(hEps.x, 0.0), planeLod.x), hXv = mv_cliffHeight(uvX + vec2(0.0, hEps.x), planeLod.x);
    float hYu = mv_cliffHeight(uvY + vec2(hEps.y, 0.0), planeLod.y), hYv = mv_cliffHeight(uvY + vec2(0.0, hEps.y), planeLod.y);
    float hZu = mv_cliffHeight(uvZ + vec2(hEps.z, 0.0), planeLod.z), hZv = mv_cliffHeight(uvZ + vec2(0.0, hEps.z), planeLod.z);
    vec3 g = MATV_CLIFF_HEIGHT_NORMAL_STRENGTH / hEps;
    vec3 hnX = normalize(vec3(-(hXu - hX0) * g.x, -(hXv - hX0) * g.x, 1.0));
    vec3 hnY = normalize(vec3(-(hYu - hY0) * g.y, -(hYv - hY0) * g.y, 1.0));
    vec3 hnZ = normalize(vec3(-(hZu - hZ0) * g.z, -(hZv - hZ0) * g.z, 1.0));
    vec3 htTilt = vec3(0.0, hnX.x, hnX.y) * wn.x
                + vec3(hnY.x, 0.0, hnY.y) * wn.y
                + vec3(hnZ.x, hnZ.y, 0.0) * wn.z;
    float hMix = clamp(MATV_CLIFF_HEIGHT_NORMAL_STRENGTH * 0.5, 0.0, 1.0);
    triTilt = mix(triTilt, htTilt, hMix);

    vec3 triN = normalize(macroN + triTilt * relief * uT.normalCliffStrength);
    N = normalize(mix(N, triN, cb));
    }

    float disp = hX0 * wn.x + hY0 * wn.y + hZ0 * wn.z;
    baseColor *= mix(1.0, 0.62 + 0.38 * disp, cb);
}

// TERRAIN-CLIFF-ROCK: CC0 photoscan rock (albedo ratio + height, normal + roughness + AO; u_concreteDetail layers 2/3, cooked by
// tools/mc2texcook/cook_cliff_rock.py) on steep macro faces. The colormap smears vertically there, so the face colour becomes a
// palette tone (colormap taps around the face, pulled toward the mission's rock tint) times the scan's albedo ratio: MC2's colours,
// real rock structure. Height-blended into the slope transition. `wpDx`/`wpDy` = screen derivatives of the world position (uniform flow).
#define CR_TS uT.normalCliffPeriod
// Terrain-only MOVE rule (EditorData_save.cpp); object footprints never select rock.
float crTerrainCliff(vec2 xy) {
    vec2 q = vec2(xy.x + uT.halfMap, uT.halfMap - xy.y) / 128.0 - 0.5;
    q = clamp(q, 0.0, float(uT.mapSide - 2));
    vec2 f = smoothstep(vec2(0.0), vec2(1.0), fract(q));
    // The gradient texture has a one-vertex border. Gather the four raw
    // flags so the transition retains its smoothstep weights.
    vec4 cliff = textureGather(u_macroGradient, (floor(q) + 2.0) / float(uT.mapSide + 2), 3);
    return mix(mix(cliff.w, cliff.z, f.x), mix(cliff.x, cliff.y, f.x), f.y);
}
#define CN_TS uT.normalSlopePeriod
// Separate ground-rock asset (mat0).
// Low-contrast height colour preserves the authored palette rather than stamping the cliff scan.
void crNavigable(vec3 macroN, vec3 dx, vec3 dy, float weight, inout vec3 N, inout vec3 color) {
    if (weight <= 0.01) return;
    // Triplanar (steep ground rock no longer smears down the slope), hex-tiled, at the cliff scan's texel density.
    vec3 wp = v_worldPos;
    vec3 w = abs(macroN); w *= w; w *= w; w /= (w.x + w.y + w.z + 1e-5);
    float h = 0.0, used = 0.0; vec3 tilt = vec3(0.0);
    for (int i = 0; i < 3; ++i) {
        if (w[i] < 0.05) continue;
        vec2 uv = (i == 0 ? vec2(wp.y, -wp.z) : i == 1 ? vec2(wp.x, -wp.z) : wp.xy) / CN_TS;
        vec2 du = (i == 0 ? dx.yz : i == 1 ? dx.xz : dx.xy) / CN_TS, dv = (i == 0 ? dy.yz : i == 1 ? dy.xz : dy.xy) / CN_TS;
        vec4 a = hexTileGrad(u_matNormalArray, float(MAT_LAYER_ROCK), uv, du, dv, 1.0, true, vec4(0.5, 0.5, 0.5, 0.31), 5.0);   // 0.31 = the scan's mean height; mip 5 low-pass removed so no hex cell is tonally different
        vec2 t = a.rg * 2.0 - 1.0;
        tilt += (i == 0 ? vec3(0.0, t.x, t.y) : i == 1 ? vec3(t.x, 0.0, t.y) : vec3(t.x, t.y, 0.0)) * w[i];
        h += a.a * w[i]; used += w[i];
    }
    h /= max(used, 1e-4); tilt /= max(used, 1e-4);
    // TERRAIN-NORMAL-UNIFORM: colour classes that merely failed the grass/dirt thresholds (sand hue drift) land here on FLAT ground; there the
    // cliff-like contrast halves so the rock class does not stand out against sand. Slopes keep the full contrast.
    float contrast = mix(0.5, 1.0, smoothstep(0.95, 0.75, abs(macroN.z)));
    color *= mix(1.0, mix(1.0, (0.78 + 0.44 * h) * (0.9 + 0.2 * wpn_value(wp.xy / 900.0)), contrast), weight);   // macro variation + cliff-like contrast
    N = normalize(mix(N, normalize(macroN + tilt * 0.4 * uT.normalSlopeStrength), weight * 0.8));
}
void crApply(vec3 macroN, vec3 wpDx, vec3 wpDy, vec3 planeLod, float blocked, inout vec3 N, inout vec3 baseColor) {
    float cb = cliffRockWeight(abs(macroN.z));
    if (cb * blocked <= 0.01) return;
    vec3 wp = v_worldPos;
    vec3 w = abs(macroN); w *= w; w *= w; w /= (w.x + w.y + w.z + 1e-5);
    vec3 ah = vec3(0.0); float h = 0.0; vec3 tilt = vec3(0.0); float ao = 0.0;
    for (int i = 0; i < 3; ++i) {
        float wi = w[i];
        if (wi < 0.05) continue;
        // X plane: (y, -z); Y plane: (x, -z); Z plane: (x, -y). Image rows run top-down, so v = -up keeps the scan upright.
        vec2 uv  = (i == 0 ? vec2(wp.y, -wp.z) : i == 1 ? vec2(wp.x, -wp.z) : vec2(wp.x, -wp.y)) / CR_TS;
        vec2 du  = (i == 0 ? wpDx.yz : i == 1 ? wpDx.xz : wpDx.xy) / CR_TS;
        vec2 dv  = (i == 0 ? wpDy.yz : i == 1 ? wpDy.xz : wpDy.xy) / CR_TS;
        vec4 a = hexTileGrad(u_concreteDetail, 2.0, uv, du, dv, HEX_ROT_CLIFF, false, vec4(0.5));
        vec4 b = hexTileGrad(u_concreteDetail, 3.0, uv, du, dv, HEX_ROT_CLIFF, true, vec4(0.5, 0.5, 0.5, 0.85));
        vec2 t = vec2(b.x * 2.0 - 1.0, b.y * 2.0 - 1.0);   // GL normal: +y = image up = world up (or north on the Z plane)
        tilt += (i == 0 ? vec3(0.0, t.x, t.y) : i == 1 ? vec3(t.x, 0.0, t.y) : vec3(t.x, t.y, 0.0)) * wi;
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
    vec3 tone = baseColor;
    if (TS_colormapReady != 0) {
        vec2 c = vec2((wp.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits, (uT.atlasTopLeftY - wp.y) * uT.atlasOneOverWorldUnits);
        float o = 160.0 * uT.atlasOneOverWorldUnits;
        tone = 0.25 * (textureLod(u_colormap, c + vec2(o, o), 0.0).rgb + textureLod(u_colormap, c + vec2(-o, o), 0.0).rgb
                     + textureLod(u_colormap, c + vec2(o, -o), 0.0).rgb + textureLod(u_colormap, c + vec2(-o, -o), 0.0).rgb);
        tone *= cliffDelightGain(dot(tone, vec3(0.299, 0.587, 0.114)), mv_cliffRefLuma);
    }
    float tl = dot(tone, vec3(0.299, 0.587, 0.114));
    tone = mix(mix(vec3(tl), tone, 0.6), vec3(uT.tintRockR, uT.tintRockG, uT.tintRockB) * (tl / max(dot(vec3(uT.tintRockR, uT.tintRockG, uT.tintRockB), vec3(0.299, 0.587, 0.114)), 0.05)), 0.3) * 0.85;
    vec3 rock = tone * (ah * 2.0) * mix(1.0, ao, 0.8);
    baseColor = mix(baseColor, rock, m);
    N = normalize(mix(N, normalize(macroN + tilt * uT.normalCliffStrength), m));
}

// TERRAIN-BIOME arid (concreteDetail bit 4): desert cliffs and ground, all world-anchored and driven by slope and height. Steep faces are an
// exposed caprock: strata bands along world height with ledges that catch light, vertical joints, per-block facets and a darker weathered
// face. The mid slope below is talus: scattered broken blocks on scree. Flats get wind ripples that fade with the pixel footprint.
// Render-only: reads the macro normal and world position, never the sim heights. `px` = world units per pixel on the ground.
float crHash(vec2 p) { vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
void crDesert(vec3 macroN, float px, float wpxy, float rippleMask, bool noBlocks, inout vec3 N, inout vec3 baseColor) {
    vec3 wp = v_worldPos;
    float nz = abs(macroN.z);
    float face = 1.0 - smoothstep(0.30, 0.62, nz);                                // caprock / vertical face
    float talus = smoothstep(0.40, 0.60, nz) * (1.0 - smoothstep(0.78, 0.92, nz)); // broken-block slope
    float flats = smoothstep(0.90, 0.985, nz);
    vec2 hn = normalize(macroN.xy + vec2(1e-4));                                  // outward horizontal direction of the face
    vec2 hp = vec2(-hn.y, hn.x);                                                  // along the face
    if (face > 0.01) {
        float warp = wpn_value(wp.xy / 240.0) * 16.0 + wpn_value(wp.xy / 37.0) * 3.0;
        float s = wp.z + warp;
        float band = 0.5 + 0.5 * sin(s * 0.21) * (0.7 + 0.3 * sin(s * 0.047));     // thick beds, world anchored
        float fine = sin(s * 1.9 + wpn_value(wp.xy / 11.0) * 3.0);                  // cross-bedding laminae
        float u = dot(wp.xy, hp) / 15.0, v = s / 9.0;
        vec2 cell = vec2(floor(u + 0.35 * sin(v * 1.7)), floor(v));
        float blk = crHash(cell);
        vec2 f = fract(vec2(u + 0.35 * sin(v * 1.7), v));
        float joint = 1.0 - smoothstep(0.0, 0.07, min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * (1.0 + 0.4 * blk));
        float ledge = cos(s * 0.21) * 0.21 * (0.7 + 0.3 * sin(s * 0.047)) + fine * 0.10;
        vec3 facet = vec3(hn * (blk - 0.5) * 0.8, 0.0) + vec3(hp * (crHash(cell + 7.0) - 0.5) * 0.7, 0.0);
        float cap = 1.0 - smoothstep(0.16, 0.46, nz);                               // steepest band: the vertical caprock
        float streak = wpn_value(vec2(u * 0.55, s / 70.0));                         // desert-varnish streaks run down the face
        vec3 tilt = vec3(0.0, 0.0, ledge * (2.4 + 1.2 * cap)) + facet * (1.0 + 0.6 * cap) - vec3(hn * joint * (1.1 + 0.5 * cap), 0.0);   // strong normal: lit ledge tops, facets, recessed joints
        vec3 faceN = normalize(macroN + tilt * (1.0 - smoothstep(2.0, 9.0, px)));
        N = normalize(mix(N, faceN, face));
        float tone = mix(0.50, 1.0, band) * (0.86 + 0.28 * blk) * (1.0 - 0.55 * joint) * (0.92 + 0.08 * fine)
                   * (1.0 + 0.55 * ledge) * (1.0 - 0.30 * smoothstep(0.55, 0.9, streak));   // ledge tops catch light, undersides and streaks go dark
        baseColor *= mix(vec3(1.0), tone * mix(0.74, 0.58, cap) * vec3(1.0, 0.93, 0.86), face);  // darker, redder weathered caprock
    }
    if (talus > 0.01 && !noBlocks) {   // noBlocks: biome TalusBlocks = 0, the option without the scattered talus lumps
        // Scattered broken rock: two cell scales, each rock a jittered, rotated, elongated lump with a noise-ragged outline, in drifts.
        // Rocks show mostly as lit and shaded flanks (normal bump); albedo shifts only slightly so no dark round spots form.
        float rockTone = 0.0; vec2 bump = vec2(0.0);
        for (int s = 0; s < 2; ++s) {
            float cs = s == 0 ? 11.0 : 29.0;
            vec2 g = wp.xy / cs + float(s) * 17.3;
            vec2 gi = floor(g), gf = fract(g) - 0.5;
            float h = crHash(gi + float(s) * 5.0);
            vec2 off = (vec2(crHash(gi + 3.1), crHash(gi + 9.7)) - 0.5) * 0.5;
            float a = crHash(gi + 21.0) * 6.2831853;
            vec2 q = gf - off;
            vec2 qr = vec2(cos(a) * q.x + sin(a) * q.y, -sin(a) * q.x + cos(a) * q.y);
            qr.x *= 0.55 + 0.45 * crHash(gi + 4.4);                               // elongated along a random axis
            float rag = 1.0 + 0.9 * (wpn_value(wp.xy / (cs * 0.23) + h * 40.0) - 0.5);
            float r = length(qr) * rag;
            float size = (s == 0 ? 0.14 : 0.20) + 0.16 * h;
            float drift = smoothstep(0.50, 0.72, wpn_value(wp.xy / 110.0 + 4.0 + float(s) * 31.0));
            float m = step(0.45, h) * drift * (1.0 - smoothstep(size * 0.55, size, r));
            vec2 d = q / max(length(q), 1e-3);
            bump += -d * m * (s == 0 ? 1.2 : 1.8);
            rockTone = max(rockTone, m * (0.5 + 0.5 * crHash(gi + 8.8)));
        }
        N = normalize(mix(N, normalize(macroN + vec3(bump * (1.0 - smoothstep(1.0, 5.0, px)), 0.0)), talus));
        baseColor *= mix(1.0, 0.93 + 0.07 * (crHash(floor(wp.xy / 3.0)) - 0.5) * 2.0, talus * rockTone);
        baseColor *= 1.0 + 0.10 * talus * (crHash(floor(wp.xy / 3.0)) - 0.5);
        baseColor *= mix(vec3(1.0), vec3(1.06, 1.03, 0.98), talus * (1.0 - rockTone));   // pale scree between the rocks
    }
    if (flats > 0.01 && rippleMask > 0.01) {
        // Sparse, subtle wind ripples: two layers (different wavelength, wandering direction), crests curved by a domain warp and broken
        // into patches by low-frequency noise, so the sand reads as dune-field patches and never as uniform corduroy. Faded well before the
        // crests approach the pixel footprint (wpxy = world units per pixel on the ground).
        vec2 rg = vec2(0.0);
        for (int l = 0; l < 2; ++l) {
            float seed = float(l) * 13.7;
            float wl = l == 0 ? 21.0 : 37.0;
            float fade = 1.0 - smoothstep(wl * 0.06, wl * 0.22, wpxy);
            float dune = smoothstep(0.52, 0.74, wpn_value(wp.xy / 330.0 + seed)) * (l == 0 ? 1.0 : 0.7);
            if (fade * dune <= 0.001) continue;
            float ang = 0.9 + float(l) * 0.7 + 1.5 * (wpn_value(wp.xy / 850.0 + seed + 3.0) - 0.5);
            vec2 d = vec2(cos(ang), sin(ang));
            vec2 q = wp.xy + (vec2(wpn_value(wp.xy / 120.0 + seed), wpn_value(wp.xy / 120.0 + seed + 9.0)) - 0.5) * 80.0;
            float ph = dot(q, d) / wl * 6.2831853 + 5.0 * wpn_value(wp.xy / 260.0 + seed + 5.0);
            rg += d * (cos(ph) + 0.35 * cos(2.0 * ph)) * fade * dune;   // asymmetric crest: gentle windward, steep lee
        }
        N = normalize(vec3(N.xy - rg * 0.045 * flats * rippleMask, N.z));
    }
}
