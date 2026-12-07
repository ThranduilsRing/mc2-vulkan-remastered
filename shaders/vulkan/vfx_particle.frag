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


// Procedural laser (flag bit 12, GameOS/gameos/beam_vfx.h): the stock fx_laser01..04 sprites are a glow whose cross-section is
// a bright core inside a wide halo; the pulse sprite (02) adds a travelling bulb. The profiles below are fitted to those sprites
// (core/halo gaussians per channel) so each weapon keeps its colour and proportion, but nothing is sampled: any resolution is sharp.
// uv.x = world distance from the muzzle, uv.y = 0..1 across the ribbon, colour.rgb = the muzzle-to-target tint, colour.a = end-cap and
// thin-ribbon energy. Same blend as the original sprite draw (ONE, ONE_MINUS_SRC_ALPHA).
struct BeamProfile { vec3 core; vec3 halo; vec2 acoef; vec2 sigma; };
const BeamProfile kBeamProfiles[4] = BeamProfile[](
    BeamProfile(vec3(0.0, 0.65, 0.65), vec3(1.03, 0.33, 0.33), vec2(0.26, 0.80), vec2(0.11, 0.28)),   // 01 red glow
    BeamProfile(vec3(1.0, 0.0, 1.0),   vec3(0.0, 1.0, 0.0),    vec2(0.00, 1.00), vec2(0.09, 0.15)),   // 02 pulse, green glow
    BeamProfile(vec3(0.71, 0.70, 0.0), vec3(0.27, 0.28, 1.09), vec2(0.26, 0.80), vec2(0.11, 0.28)),   // 03 blue glow
    BeamProfile(vec3(0.0, 0.46, 0.60), vec3(1.23, 0.52, 0.14), vec2(0.01, 1.01), vec2(0.08, 0.24)));  // 04 orange glow
const float kTubeSpan = 2.6;    // = mc2::beam_vfx::kTubeSpan: candidate-look tube ribbons are this many tube radii half-wide (the halo reaches their edge)
const float kCoreRadius = 0.46; // candidate-look hot-white core, in tube radii; the saturated sheath fills the rest of the inner beam (r < 1)
const float kHaloSigma = 1.05;  // candidate-look halo: gaussian falloff sigma in tube radii
const float kBeamEdgeAlpha = 63.0 / 255.0;   // the stock EdgeAlpha / BoltAlpha ramp across the ribbon (0x3f .. 0xff)

// Candidate look grain (MC2_BEAM_DEV look bit): value noise on (distance along the beam, position across it). The pattern scrolls with the
// sim's beam phase (startUV, carried in the vertex flags), so it travels along the beam with no history and no time uniform:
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
// in the beam's profile tint (profile id in the period byte). The vertex shader expanded it camera-facing: v_uv = unit corner.
vec4 fleckColor() {
    float q = dot(v_uv, v_uv);   // 0 at the centre, 1 at the middle of each quad edge
    uint p = clamp((v_flags >> 24u) & 7u, 0u, 4u);
    vec3 tint = p == 0u ? v_color.rgb : kBeamProfiles[p - 1u].halo * v_color.rgb;
    float core = exp(-q * 24.0), glow = exp(-q * 4.5) * (1.0 - smoothstep(0.6, 1.0, q));
    vec3 rgb = mix(tint, vec3(1.0), 0.75) * core * 3.0 + tint * glow * 1.1;
    float a = clamp(core * 0.9 + glow * 0.35, 0.0, 1.0);
    return beamFog(vec4(rgb * v_color.a, a * v_color.a));
}

vec4 beamColor() {
    uint pid = (v_flags >> 13u) & 7u;
    if (pid == 7u) return fleckColor();
    if (pid >= 5u) return ppcColor(pid);
    BeamProfile bp = kBeamProfiles[clamp(pid, 1u, 4u) - 1u];
    float d = v_uv.y - 0.5, scale = 1.0, amp = 1.0;
    if (pid == 2u) {
        // Pulse: one period = thin line, a bulb at 3/4, a dim notch, back to the line. Phase scrolls with the sim's startUV.
        float period = float(max((v_flags >> 24u) & 255u, 1u));
        float q = fract(float((v_flags >> 16u) & 255u) * (1.0 / 256.0) + v_uv.x / period);
        float b = (q - 0.75) / 0.14, n = (q - 0.875) / 0.05;
        scale = 1.0 + exp(-b * b);
        amp = 1.0 - 0.45 * exp(-n * n);
    }
    float x = d / scale;
    float gc = exp(-(x * x) / (bp.sigma.x * bp.sigma.x)), gh = exp(-(x * x) / (bp.sigma.y * bp.sigma.y));
    // The ribbon edge is a hard cut in the sprite; fade it out instead of leaving a line.
    float window = 1.0 - smoothstep(0.40, 0.5, abs(d));
    const bool hot = (v_flags & 2048u) != 0u;
    float ramp = mix(kBeamEdgeAlpha, 1.0, clamp(v_uv.y, 0.0, 1.0));
    float f = smoothstep(0.0, 1.0, v_color.a) * amp * window * 1.15;   // measured: the sprite beam carries ~15% more energy
    vec4 c;
    if (!hot) {
        vec3 rgb = clamp(bp.core * gc + bp.halo * gh, 0.0, 1.0);
        float a = clamp(bp.acoef.x * gc + bp.acoef.y * gh, 0.0, 1.0);
        c = vec4(rgb * v_color.rgb * f, a * ramp * f);
    } else {
        // Candidate look (MC2_BEAM_DEV look bit, flag bit 11): one solid round beam (beam_vfx.h buildTube) instead of the flat sprite
        // ribbon: an opaque inner beam with a hot-white core and a saturated sheath shaded like a cylinder (dark limb), and a wide
        // additive halo of the same colour with a gaussian falloff to zero at the ribbon edge. r = true distance from the beam axis
        // in inner-beam radii: the ribbon is kTubeSpan radii half-wide face-on and colour.a is its foreshortening (projected over
        // face-on width), so every ribbon turned around the axis draws the same profile wherever the depth test keeps it, and the
        // beam has one width and one look from any camera direction. A fine energy shimmer travels along it with the sim's scroll
        // phase (stateless) and the whole beam flickers slightly. Values above 1 are intended (HDR emission); there is no bloom
        // pass in the Vulkan chain, so the halo is authored here.
        const float w = v_color.a;
        float across = fwidth(v_uv.y), r = abs(2.0 * v_uv.y - 1.0) * kTubeSpan * w, aa = min(kTubeSpan * w * across, 0.45);
        float fade = smoothstep(0.0, 1.5, 1.0 / max(across, 1e-6));   // a ribbon under ~1.5 px wide fades instead of sparkling
        float period = float(max((v_flags >> 24u) & 255u, 1u));
        float phase = float((v_flags >> 16u) & 255u) * (1.0 / 256.0);
        // Energy shimmer: broad soft brightness waves travel along the beam with the sim's scroll phase (stateless, wraps seamlessly).
        // Deliberately low in frequency: a ribbon's lines of equal distance are sheared on screen, so fine bands read as a braid.
        // Under ~2 px per cell the pattern fades to its mean instead of sparkling.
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
        vec3 tint = bp.halo * v_color.rgb;
        vec3 sheath = tint * (0.45 + 1.1 * cyl + 0.8 * exp(-(r * r) / 0.5)) * surge * (0.88 + 0.24 * nz);
        vec3 col = sheath * (1.0 - core) + mix(vec3(1.0), tint, 0.12) * 1.1 * core;
        float halo = exp(-(r * r) / (kHaloSigma * kHaloSigma)) * (1.0 - smoothstep(0.7 * kTubeSpan, kTubeSpan, r));
        vec3 add = tint * halo * surge * (1.0 + 0.5 * nz);
        c = vec4((col * body + add) * fade * flick, body * fade);
    }
    return beamFog(c);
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
