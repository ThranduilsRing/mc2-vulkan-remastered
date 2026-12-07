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
// muzzle-to-target colour) times the fitted glow colour of the stock sprite it replaces (fx_laser01..04 below), so each weapon keeps
// its colour; nothing is sampled: any resolution is sharp. uv.x = world distance from the muzzle, uv.y = 0..1 across the ribbon,
// colour.a = the ribbon's foreshortening. Same blend as the original sprite draw (ONE, ONE_MINUS_SRC_ALPHA).
const vec3 kBeamTint[4] = vec3[](
    vec3(1.03, 0.33, 0.33),   // 01 red glow
    vec3(0.0, 1.0, 0.0),      // 02 pulse, green glow
    vec3(0.30, 0.90, 1.05),   // 03 heavy lasers: blue with a cyan lean (MW5 and BT2018 both draw large lasers cyan-blue)
    vec3(1.23, 0.52, 0.14));  // 04 orange glow
const float kTubeSpan = 2.6;    // = mc2::beam_vfx::kTubeSpan: laser tube ribbons are this many tube radii half-wide (the halo reaches their edge)
const float kHaloSigma = 1.05;  // halo: gaussian falloff sigma in tube radii

// Beam body (own code; the MW5 laser's technique): brightness along the beam is a 3D gradient noise on an integer lattice, read
// as turbulence (|noise| summed, four lump octaves and two slow octaves), in the beam's own frame: x = metres from the muzzle,
// y = position across the beam, z = a per-beam slice. The four ribbons of a tube therefore read one field and nothing depends on
// the camera. One metre is 5.01 MC2 units.
//   lump octaves: cells 2.07 / 1.04 / 0.52 / 0.26 m, repeating every kLumpPeriod cells along the beam and scrolled by the sim's
//                 beam phase, one period per phase cycle, so the phase's 1 -> 0 wrap lands on the same pattern (stateless);
//   slow octaves: cells 16.6 / 8.3 m, fixed to the muzzle: the slow bright and dim stretches and the occasional dark gap.
// An octave whose cell falls under ~1.5 px gives way to the mean |noise|: a thin or distant beam keeps its energy as one
// continuous line instead of breaking into dashes or shimmering.
const float kUnitsPerMetre = 5.01;
const float kLumpCellM = 2.07, kSlowCellM = 16.6, kLumpAcross = 0.35;
const uint kLumpPeriod = 8u;
const float kNoiseMean = 0.249;   // mean |noise| of the lattice noise below
const float kLumpWeight = 3.1;    // 0.45 + 0.75 + 1.0 + 0.9
const float kSlowWeight = 0.65;   // 0.30 + 0.35
uint beamHash(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v.x;
}
// Gradient noise, about [-0.65, 0.65]. The lattice repeats every (mask + 1) cells along x; mask = ~0u never repeats.
float beamNoise(vec3 p, uint mask) {
    vec3 i = floor(p), f = p - i;
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    ivec3 c = ivec3(i);
    float n = 0.0;
    for (int k = 0; k < 8; ++k) {
        vec3 o = vec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        uint h = beamHash(uvec3((c.x + int(o.x)) & int(mask), c.y + int(o.y), c.z + int(o.z)));
        vec3 wt = mix(1.0 - u, u, o);
        n += dot(vec3(uvec3(h, h >> 1u, h >> 2u) & uvec3(1u)) * 2.0 - 1.0, f - o) * (wt.x * wt.y * wt.z);
    }
    return n * 0.924;   // corner gradients of length sqrt(3) used as unit gradients
}
// |noise| of one octave, or the mean once its cell is under ~1.5 px on screen.
float beamOctave(vec3 p, uint mask, float cellPx) {
    return mix(kNoiseMean, abs(beamNoise(p, mask)), smoothstep(1.0, 2.2, cellPx));
}
// 1 at the mean; white-hot lumps above about 1.1, dark gaps below about 0.4. `cellsPerPx` is the pixel footprint in cells of the
// first lump octave; `scrollPhase` runs 0..1 with the sim's beam phase.
float beamTurbulence(float alongM, float across, float slice, float scrollPhase, float cellsPerPx) {
    vec3 q = vec3(alongM / kLumpCellM - scrollPhase * float(kLumpPeriod), across, slice);
    vec3 slowP = vec3(alongM / kSlowCellM + 7.3, across * 0.5, slice + 11.0);
    float cellPx = 1.0 / max(cellsPerPx, 1e-6);   // pixels per cell of the first lump octave
    return (0.45 * beamOctave(q, kLumpPeriod - 1u, cellPx) + 0.75 * beamOctave(q * 2.0 + 3.1, kLumpPeriod * 2u - 1u, cellPx * 0.5) +
            1.0 * beamOctave(q * 4.0 + 6.2, kLumpPeriod * 4u - 1u, cellPx * 0.25) + 0.9 * beamOctave(q * 8.0 + 9.3, kLumpPeriod * 8u - 1u, cellPx * 0.125) +
            0.30 * beamOctave(slowP, ~0u, cellPx * 8.0) + 0.35 * beamOctave(slowP * 2.0 + 5.7, ~0u, cellPx * 4.0)) /
           ((kLumpWeight + kSlowWeight) * kNoiseMean);
}

// PPC crackle: value noise on (distance behind the bolt's head, position across it) over a hash lattice of kGrainWrap cells along it.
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

vec4 beamColor() {
    uint pid = (v_flags >> 13u) & 7u;
    if (pid >= 5u) return ppcColor(pid);
    // One solid round beam (beam_vfx.h buildTube): a narrow bright line over a wide additive halo of the weapon colour. r = true
    // distance from the beam axis in inner-beam radii: the ribbon is kTubeSpan radii half-wide face-on and colour.a is its
    // foreshortening (projected over face-on width), so every ribbon turned around the axis draws the same profile wherever the
    // depth test keeps it, and the beam has one width and one look from any camera direction. Along the beam the turbulence
    // (beamTurbulence) makes white-hot lumps in the saturated weapon colour, thin seams and the occasional dark gap; the whole
    // beam flickers slightly. Values above 1 are intended (HDR emission); there is no bloom pass in the Vulkan chain, so the
    // halo is authored here.
    const float w = v_color.a;
    float across = fwidth(v_uv.y), ribbonPx = 1.0 / max(across, 1e-6);
    float rs = (2.0 * v_uv.y - 1.0) * kTubeSpan * w, r = abs(rs);
    float fade = smoothstep(0.0, 1.5, ribbonPx);   // a ribbon under ~1.5 px wide fades instead of sparkling
    float period = float(max((v_flags >> 24u) & 255u, 1u));
    float phase = float((v_flags >> 16u) & 255u) * (1.0 / 256.0);
    // Beams of one weapon type share a slice unless fired from elsewhere: the two seed bits come from the muzzle position.
    float slice = float((v_flags >> 10u) & 3u) + fract(period * 0.618034) + 0.5;
    // Energy flows muzzle to target; the pulse lasers' stock phase runs the other way.
    float scrollPhase = pid == 2u ? 1.0 - phase : phase;
    float alongM = v_uv.x * (1.0 / kUnitsPerMetre);
    float turb = beamTurbulence(alongM, rs * kLumpAcross, slice, scrollPhase, fwidth(alongM) / kLumpCellM);
    float flick = 0.94 + 0.12 * grainHash(vec2(floor(phase * 32.0), 11.0));
    float surge = 1.0;
    if (pid == 2u) {
        // Pulse: a short bright segment travels the tube with the sim's startUV over a dimmer beam.
        float q = fract(phase + v_uv.x / period), b = (q - 0.75) / 0.14;
        surge = 0.55 + exp(-b * b);
    }
    // Cross-section: |cos|^15 across the ribbon, so the line is one tube radius wide at half-max and fades to nothing at the
    // ribbon's edge. A thin ribbon relaxes the exponent to keep the line about 1.5 px wide at half-max.
    float sect = pow(abs(cos(r * (1.5707963 / kTubeSpan))), mix(6.0, 15.0, smoothstep(6.4, 20.0, ribbonPx)));
    float seam = smoothstep(0.40, 0.51, turb);                       // 0 inside a dark gap
    float hot = smoothstep(0.86, 1.10, turb) * sect * sect * sect;   // white-hot at the lumps' cores, weapon colour at their rims
    vec3 tint = kBeamTint[clamp(pid, 1u, 4u) - 1u] * v_color.rgb;
    float cover = sect * (0.15 + 0.85 * seam);
    vec3 col = (tint * 1.25 * (1.0 - hot) + vec3(2.5) * hot) * surge;
    float halo = exp(-(r * r) / (kHaloSigma * kHaloSigma)) * (1.0 - smoothstep(0.7 * kTubeSpan, kTubeSpan, r));
    vec3 add = tint * halo * (0.45 + 0.55 * seam) * (0.85 + 0.45 * hot) * surge;
    return beamFog(vec4((col * cover + add) * fade * flick, cover * fade));
}

// Smoke puffs (missile trails): value noise over the puff's local coordinates, seeded per puff through the uv offset.
float puffHash(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float puffNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(puffHash(i), puffHash(i + vec2(1.0, 0.0)), f.x), mix(puffHash(i + vec2(0.0, 1.0)), puffHash(i + vec2(1.0, 1.0)), f.x), f.y);
}
// Tears the soft disc's edge apart so it reads as turbulent smoke instead of a round ball. Only where the puff is big on screen
// (a small puff would just lose alpha for nothing); the keep factor puts back the alpha the erosion removes.
float puffErosion(vec2 uvSeeded) {
    vec2 cell = floor((uvSeeded + 2.0) * 0.25);           // the puff's seed cell: local coordinates stay within +-1.45 of 4*cell
    vec2 local = uvSeeded - 4.0 * cell;
    float r = length(local);
    float pxPerUnit = 1.4 / max(length(fwidth(uvSeeded)), 1e-5);   // pixels across one unit of puff radius
    float amount = smoothstep(14.0, 60.0, pxPerUnit);
    if (amount <= 0.0) return 1.0;
    vec2 q = local * 2.4 + cell * vec2(1.37, 0.71);
    float n = 0.58 * puffNoise(q) + 0.30 * puffNoise(q * 2.3 + 17.0) + 0.12 * puffNoise(q * 5.1 + 3.0);
    float t = r * r * 0.95;
    float m = smoothstep(t - 0.14, t + 0.14, n + 0.12) * 1.14;   // keeps the alpha-weighted mean of the disc at 1.00 (offline estimate 1.003)
    return mix(1.0, m, amount);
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
        if ((v_flags & 2048u) != 0u) c.a *= puffErosion(v_uv);   // missile smoke puff (bit 11; the beam lane's flags carry bit 12)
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
