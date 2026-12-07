// VK-FIELD-VFX-1 -- textured billboard FS for the VK particle island: the
// default-mode body of shaders/particle_billboard.frag (sprite sample times the
// per-particle tint, colour-key discard, head brighten, low-alpha discard). The
// GL debug views and the soft / lit / distortion / blackbody options are not
// ported; each is off by default in GL.
//
// Straight-alpha output (rgb, a): the pipeline blend factors are
//   alpha    group: SRC_ALPHA / ONE_MINUS_SRC_ALPHA  (matches GL alpha)
//   additive group: SRC_ALPHA / ONE                  (matches GL additive)
// so the FS emits straight color; the src-alpha factor premultiplies in HW.
#version 450
#extension GL_GOOGLE_include_directive : require
#define TERRAIN_RESOURCE_SET 3
#include "include/terrain_frame_vk.glsl"
#define MC2_FOG_GPU 1
#define MC2_FOG_SET 0
#define MC2_FOG_BINDING 27
#include "../include/fog_policy.hglsl"
layout(set = 0, binding = 0, std140) uniform VfxVsParams {
    mat4 worldToClipGL;
    vec4 camRight;
    vec4 camUp;
} U;
layout(location = 7) in vec3 v_worldPos;

layout(location = 6) flat in uint v_blend;

#ifdef VFX_INDEXED
#extension GL_EXT_nonuniform_qualifier : require
layout(set = 1, binding = 0) uniform sampler2D uPages[64];
layout(location = 5) flat in uint v_page;
#define uAtlas uPages[nonuniformEXT(v_page)]
// Premultiplied fold: one pipeline (ONE, ONE_MINUS_SRC_ALPHA) draws blend modes 0/1/2/5; the record's mode picks
//   0 alpha SRC_ALPHA/1-SRC_ALPHA: (rgb*a, a)   1 SRC_ALPHA/ONE: (rgb*a, 0)
//   2 ONE/ONE: (rgb, 0)                         5 ONE/1-SRC_ALPHA: (rgb, a)   [3 opaque and 4 ONE/SRC_ALPHA keep their pipelines]
// Scene alpha is never read after this pass (every consumer reads rgb), so only the rgb result must match the old modes.
vec4 foldBlend(vec4 c) {
    if (v_blend == 3u || v_blend == 4u) return c;
    float a = clamp(c.a, 0.0, 1.0);
    return vec4(c.rgb * ((v_blend == 0u || v_blend == 1u) ? a : 1.0), (v_blend == 0u || v_blend == 5u) ? a : 0.0);
}
#define VFX_OUT(c) foldBlend(c)
#else
layout(set = 1, binding = 0) uniform sampler2D uAtlas;   // the draw group's sprite page
#define VFX_OUT(c) (c)
#endif

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in uint v_flags;   // bit 0 = head sprite, bit 1 = pure-additive (OneOne) group

layout(location = 0) out vec4 o_color;   // shared scene color0
layout(location = 1) out vec4 o_normal;  // shared scene normal (writemask 0 -> inert)

// Additive radiance and beam heads are emission. Alpha-blended smoke/dust
// receives the mission's diffuse night scale and ambient chroma.
bool effectIsEmissive() {
    return (v_flags & 1u) != 0u || v_blend == 1u || v_blend == 2u;
}

// Smoke has an isotropic diffuse response; only direct sun receives shadows.
vec3 effectIncidentLight() {
    vec3 N = vec3(0, 0, 1);
    float shadow = min(terrainStaticShadow(v_worldPos), terrainDynamicShadow(v_worldPos, N));
    vec3 light = incidentLight(uEnv.ambLive.rgb, 0.5 * uEnv.sunLive.rgb, vec3(1), shadow);
    if (uT.numPoolLights > 0) {
        float contactUnused = 0.0;
        light += tlp_terrainPoolLight(v_worldPos, uT.numPoolLights,
            uT.lightGridDim, vec2(uT.lightGridMinX, uT.lightGridMinY),
            vec2(uT.lightGridInvCellX, uT.lightGridInvCellY),
            uT.lightPoolSoft, uT.lightPoolMoverDim, uT.lightPoolMoverScale,
            uT.lightPoolMoverMax, uT.lightPoolCompress, 0.0, contactUnused, N, N, false, 0.0);
    }
    return light;
}

vec4 fogEffect(vec4 c) {
    vec2 ndc = gl_FragCoord.xy * vec2(U.camRight.w, U.camUp.w) - 1.0;
    vec4 fog = mc2WorldFog(v_worldPos, ndc);
    // Additive light loses radiance to extinction but introduces no fog coverage.
    c.rgb = mix(c.rgb, (v_blend == 1u || v_blend == 2u) ? vec3(0) : fog.rgb, fog.a);
    return c;
}


// Procedural laser (flag bit 12, GameOS/gameos/beam_vfx.h): a solid round beam shaded from the weapon's own tint (colour.rgb, the
// muzzle-to-target colour) times the fitted halo colour of the stock sprite it replaces (fx_laser01..04 below), so each weapon keeps
// its colour; nothing is sampled: any resolution is sharp. uv.x = world distance from the muzzle, uv.y = 0..1 across the ribbon,
// colour.a = the ribbon's foreshortening. Same blend as the original sprite draw (ONE, ONE_MINUS_SRC_ALPHA).
const vec3 kBeamTint[4] = vec3[](
    vec3(1.03, 0.33, 0.33),   // 01 red glow
    vec3(0.0, 1.0, 0.0),      // 02 pulse, green glow
    vec3(0.27, 0.28, 1.09),   // 03 blue glow
    vec3(1.23, 0.52, 0.14));  // 04 orange glow
const float kTubeSpan = 2.6;    // = mc2::beam_vfx::kTubeSpan: laser tube ribbons are this many tube radii half-wide (the halo reaches their edge)
const float kCoreRadius = 0.34; // hot-white core, in tube radii; the saturated sheath fills the rest of the inner beam (r < 1)
const float kHaloSigma = 1.05;  // halo: gaussian falloff sigma in tube radii

// Broad shimmer waves and the PPC crackle: value noise on (distance along the beam, position across it). The laser pattern scrolls
// with the sim's beam phase (startUV, carried in the vertex flags), so it travels along the beam with no history and no time uniform:
// kGrainCells cells per scroll period, hash lattice of kGrainCells * kGrainSpeed cells, so the phase wrapping 1 -> 0 shifts the field by
// exactly the lattice length and does not pop.
const float kGrainCells = 8.0, kGrainSpeed = 7.0, kGrainWrap = kGrainCells * kGrainSpeed, kGrainAcross = 6.0;
float grainHash(vec2 p) { p = fract(p * vec2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return fract((p.x + p.y) * p.x); }
float grainNoise(vec2 q, float freq) {
    q *= freq;
    vec2 i = floor(q), f = fract(q);
    f = f * f * (3.0 - 2.0 * f);
    float w = kGrainWrap * freq;
    float a = grainHash(vec2(mod(i.x, w), i.y)), b = grainHash(vec2(mod(i.x + 1.0, w), i.y));
    float c = grainHash(vec2(mod(i.x, w), i.y + 1.0)), d = grainHash(vec2(mod(i.x + 1.0, w), i.y + 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Crisp sparkle grains: one sharp-edged pebble per lattice cell (some cells stay empty; grains vary in size and brightness and
// keep clear of the cell edges, so neighbours leave a gap). `c` = (along the beam in cells, across in rows of `row` tube radii),
// `cellsL` cells to a scroll period, `px` = screen px per cell along and per row across: the edge is 0.8 px wide. The lattice
// closes over one period, so the phase wrapping 1 -> 0 shifts it by exactly its length: the stream travels muzzle to target and
// never pops.
const float kGrainRow = 0.5, kGrainWide = 6.0, kGrainMinPx = 3.2, kGrainMean = 0.4, kGrainFloor = 0.4, kGrainGain = 1.5, kGrainHot = 1.2;
float grainCrisp(vec2 c, float cellsL, vec2 px) {
    vec2 e = vec2(c.x, c.y + 0.5);
    vec2 ci = floor(e), cf = fract(e);
    ci.x = mod(ci.x, cellsL);
    vec4 h = vec4(grainHash(ci + 0.37), grainHash(ci + 5.13), grainHash(ci + 13.3), grainHash(ci + 9.71));
    vec2 ext = vec2(0.26 + 0.07 * h.x, 0.26 + 0.07 * h.y);   // half-extents in cells
    vec2 d = (cf - (0.5 + vec2(h.z - 0.5, h.w - 0.5) * vec2(0.2, 0.1))) / ext;   // unit ellipse, inside the cell
    float rim = 1.0 + 0.2 * sin(3.0 * atan(d.y, d.x + 1e-6) + 6.2831853 * h.z);   // three lobes: a pebble, not a bead
    float aa = 0.4 / min(ext.x * px.x, ext.y * px.y);
    float lit = step(0.08, grainHash(ci + 21.7)) * (0.7 + 0.6 * grainHash(ci + 3.3));
    return (1.0 - smoothstep(rim - aa, rim + aa, length(d))) * lit;
}

// Radiance is lost to fog extinction; the beam adds no fog coverage of its own.
vec4 beamFog(vec4 c) {
    vec2 ndc = gl_FragCoord.xy * vec2(U.camRight.w, U.camUp.w) - 1.0;
    return c * (1.0 - mc2WorldFog(v_worldPos, ndc).a);
}

// PPC look (GameOS/gameos/ppc_arcs.h; profile 5 = lightning arc, 6 = bolt core/glow). uv.x = world distance behind the head, uv.y across,
// colour.a = end fade, colour.rgb = the bolt's tint. HDR emission with a white-hot centre; ONE / 1-SRC_ALPHA like the lasers.
vec4 ppcColor(uint pid) {
    float d = v_uv.y - 0.5;
    float window = 1.0 - smoothstep(0.38, 0.5, abs(d));
    float crackle = 0.55 + 0.9 * grainNoise(vec2(v_uv.x * 0.6, float(pid) * 3.0), 1.0);
    vec3 blue = vec3(0.12, 0.42, 1.0), cyan = vec3(0.35, 0.9, 1.0), white = vec3(0.8, 0.95, 1.0);
    vec3 rgb; float a;
    if (pid == 5u) {
        // thin bright jagged arc: white-cyan hairline in a short cyan halo
        float c = exp(-(d * d) / (0.07 * 0.07)), g = exp(-(d * d) / (0.22 * 0.22));
        rgb = (white * c * 2.2 + cyan * g * 0.9) * crackle;
        a = clamp(c * 0.6 + g * 0.25, 0.0, 1.0);
    } else {
        // round tube: blue body with soft cylindrical falloff, a modest pale core line, no blown-out white
        float cyl = sqrt(max(1.0 - (d * d) / (0.42 * 0.42), 0.0));
        float c = exp(-(d * d) / (0.05 * 0.05)), g = exp(-(d * d) / (0.3 * 0.3));
        rgb = blue * cyl * 3.0 * (0.8 + 0.4 * crackle) + cyan * g * 1.0 + white * c * 1.2;
        a = clamp(cyl * 0.8 + c * 0.4, 0.0, 1.0);
    }
    float f = v_color.a * window;
    return beamFog(vec4(rgb * f, a * f));
}

// Energy fleck (profile 7, GameOS/gameos/beam_vfx.h buildFlecks): a round soft HDR spark with its own small glow, white-hot centre
// in the beam's tint (profile id in the period byte). The vertex shader expanded it camera-facing: v_uv = unit corner.
vec4 fleckColor() {
    float q = dot(v_uv, v_uv);   // 0 at the centre, 1 at the middle of each quad edge
    uint p = clamp((v_flags >> 24u) & 7u, 0u, 4u);
    vec3 tint = p == 0u ? v_color.rgb : kBeamTint[p - 1u] * v_color.rgb;
    float core = exp(-q * 24.0), glow = exp(-q * 4.5) * (1.0 - smoothstep(0.6, 1.0, q));
    vec3 rgb = mix(tint, vec3(1.0), 0.75) * core * 3.0 + tint * glow * 1.1;
    float a = clamp(core * 0.9 + glow * 0.35, 0.0, 1.0);
    return beamFog(vec4(rgb * v_color.a, a * v_color.a));
}

vec4 beamColor() {
    uint pid = (v_flags >> 13u) & 7u;
    if (pid == 7u) return fleckColor();
    if (pid >= 5u) return ppcColor(pid);
    // One solid round beam (beam_vfx.h buildTube): an opaque inner beam with a hot-white core and a saturated sheath shaded like a
    // cylinder (dark limb), packed with energy grain, and a wide additive halo of the same colour with a gaussian falloff to zero at
    // the ribbon edge. r = true distance from the beam axis in inner-beam radii: the ribbon is kTubeSpan radii half-wide face-on and
    // colour.a is its foreshortening (projected over face-on width), so every ribbon turned around the axis draws the same profile
    // wherever the depth test keeps it, and the beam has one width and one look from any camera direction. The grain and the broad
    // shimmer travel along it with the sim's scroll phase (stateless) and the whole beam flickers slightly. Values above 1 are
    // intended (HDR emission); there is no bloom pass in the Vulkan chain, so the halo is authored here.
    const float w = v_color.a;
    float across = fwidth(v_uv.y), rs = (2.0 * v_uv.y - 1.0) * kTubeSpan * w, r = abs(rs), aa = min(kTubeSpan * w * across, 0.45);
    float fade = smoothstep(0.0, 1.5, 1.0 / max(across, 1e-6));   // a ribbon under ~1.5 px wide fades instead of sparkling
    float period = float(max((v_flags >> 24u) & 255u, 1u));
    float phase = float((v_flags >> 16u) & 255u) * (1.0 / 256.0);
    // Crisp energy grains over the whole body. The lattice is 16 << code cells to a period (about one tube radius each), split
    // or coarsened by powers of two along the beam so a cell keeps kGrainMinPx on screen instead of dropping under the pixel.
    // A beam a few px wide is one row of grains that span it whole; a wide one is a band of kGrainRow radii rows with grains
    // about as long as they are tall. Under ~1 px per cell the grains fade to their mean; the dim body under them keeps the line.
    float cells = float(16u << ((v_flags >> 10u) & 3u));
    // fwidth(v_uv.x) is world units per px along the beam, fwidth(v_uv.y) uv per px across the ribbon: invert both for screen px.
    float basePx = period / (max(fwidth(v_uv.x), 1e-6) * cells);                       // screen px per lattice cell along the beam
    float pxRadius = 1.0 / (2.0 * kTubeSpan * max(w, 1e-3) * max(across, 1e-6));      // screen px per tube radius
    float band = smoothstep(6.0, 10.0, pxRadius), row = max(kGrainRow, kGrainMinPx / max(pxRadius, 1e-3));
    float target = max(kGrainMinPx, 0.8 * band * row * pxRadius);
    float cellsL = cells / exp2(clamp(ceil(log2(target / basePx)), -1.0, log2(cells)));
    float bead = v_uv.x / period * cellsL - phase * cellsL, cellPx = basePx * cells / cellsL;
    float crisp = mix(grainCrisp(vec2(bead, rs / kGrainWide), cellsL, vec2(cellPx, kGrainWide * pxRadius)),
        grainCrisp(vec2(bead, rs / row), cellsL, vec2(cellPx, row * pxRadius)), band);
    float resolved = 1.0 - smoothstep(0.5, 0.95, 1.0 / max(cellPx, 1e-4));
    // Energy shimmer: broad soft brightness waves travel along the beam with the sim's scroll phase (stateless, wraps seamlessly).
    // Deliberately low in frequency; under ~2 px per cell the pattern fades to its mean instead of sparkling.
    float along = v_uv.x / period * kGrainCells - phase * kGrainWrap;
    float live = 1.0 - smoothstep(0.35, 0.9, fwidth(along));
    float nz = mix(0.5, grainNoise(vec2(along, 2.0), 12.0 / kGrainWrap), live);
    float flick = 0.94 + 0.12 * grainHash(vec2(floor(phase * 32.0), 11.0));
    float surge = 1.0;
    if (pid == 2u) {
        // Pulse: a short bright segment travels the tube with the sim's startUV over a dimmer beam.
        float q = fract(phase + v_uv.x / period), b = (q - 0.75) / 0.14;
        surge = 0.55 + exp(-b * b);
    }
    float core = 1.0 - smoothstep(kCoreRadius - aa, kCoreRadius + aa, r);
    float cyl = sqrt(max(1.0 - r * r, 0.0));
    float body = 1.0 - smoothstep(1.0 - aa, 1.0 + aa, r);
    vec3 tint = kBeamTint[clamp(pid, 1u, 4u) - 1u] * v_color.rgb;
    vec3 sheath = tint * (0.3 + 0.65 * cyl + 0.4 * exp(-(r * r) / 0.5)) * surge * (0.88 + 0.24 * nz);
    // The grains carry the body's brightness and the halo's; between them both stay dim, so the beam reads as one line of
    // separate grains with small gaps. Each grain is white-hot at the centre and takes the weapon colour toward the edge. The
    // halo outside the beam is untouched.
    float grain = kGrainFloor + kGrainGain * mix(kGrainMean, crisp, resolved);
    vec3 col = (sheath * (1.0 - core) + mix(vec3(1.0), tint, 0.12) * 0.7 * core) * grain
        + kGrainHot * (surge * crisp * resolved * exp(-(r * r) / 0.45));
    float halo = exp(-(r * r) / (kHaloSigma * kHaloSigma)) * (1.0 - smoothstep(0.7 * kTubeSpan, kTubeSpan, r));
    vec3 add = tint * halo * surge * (1.0 + 0.5 * nz) * mix(1.0, grain, body);
    return beamFog(vec4((col * body + add) * fade * flick, body * fade));
}

void main() {
    // Swept tubes advance U per profile beyond 1.0. Clamp only when authored:
    // clamping a repeating trail stretches its edge texel into a flat sheet.
    // Bit 4 carries the tube's MLR texture-address policy; meshes keep clamp.
    if ((v_flags & 4096u) != 0u) {
        o_color = VFX_OUT(beamColor());
        o_normal = vec4(0.0);
        return;
    }
    vec2 uv = v_uv;
    if ((v_flags & 16u) != 0u) {
        vec2 edge = 0.5 / vec2(textureSize(uAtlas, 0));
        uv = clamp(uv, edge, 1.0 - edge);
    }
    vec4 tex = (v_flags & 32u) != 0u ? vec4(1.0) : textureLod(uAtlas, uv, 0.0);
    if ((v_flags & 12u) != 0u) {
        vec4 c = tex * v_color;
        if (!effectIsEmissive()) c.rgb *= effectIncidentLight();
        if ((v_flags & 8u) != 0u) {
            if ((v_flags & 2u) != 0u) {
                if (max(max(c.r, c.g), c.b) <= 0.0001) discard;
            // ONE/srcA and ONE/1-srcA retain RGB even at alpha zero.
            } else if ((v_flags & 1536u) == 0u && c.a <= 0.0039) discard;
            // Bit 1024: ONE/ZERO opaque tube. Alpha is irrelevant; write full coverage.
            if ((v_flags & 1024u) != 0u) c.a = 1.0;
        }
        // Mesh SRC_ALPHA/ONE keeps its authored alpha. Tube ONE/ONE uses RGB.
        o_color = VFX_OUT(fogEffect(c));
        o_normal = vec4(0.0);
        return;
    }
    // MC2 sprite pages mark transparent texels with magenta (0xFF00FF).
    if (tex.r > 0.9 && tex.g < 0.1 && tex.b > 0.9) discard;
    vec4 c = tex * v_color;
    if (!effectIsEmissive()) c.rgb *= effectIncidentLight();
    // Head sprites (the bright leading particle of a beam / trail) draw 1.5x brighter.
    if ((v_flags & 1u) != 0u) c.rgb *= 1.5;
    // OneOne (ONE,ONE) ignores alpha: the MLR path adds the sprite colour whatever the vertex alpha is
    // (the halo cards carry alpha 0), so such a group neither multiplies by nor discards on alpha.
    if ((v_flags & 2u) != 0u) c.a = 1.0;
    else if (c.a < 0.01) discard;
    o_color  = VFX_OUT(fogEffect(c));
    o_normal = vec4(0.0);   // GL VFX writes nothing to the normal target
}
