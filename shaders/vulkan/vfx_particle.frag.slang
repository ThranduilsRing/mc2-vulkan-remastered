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
// Native Slang port of vfx_particle.frag -- interface preserved exactly (locations
// 0/1/2/6/7 in, MRT locations 0/1 out, set 0 binding 0 UBO + binding 27 fog, set 1
// binding 0 atlas [nonuniform array of 64 + location 5 in the indexed variant], set 3
// terrain resources) -- see SLANG-CONVERT batch 07. GLSL textureLod is SampleLevel
// (explicit LOD 0), textureSize is GetDimensions, mix is lerp, fract is frac, and
// gl_FragCoord is passed into the fog helpers as fragCoord.xy (batch-02 precedent).
#include "include/terrain_frame_vk_set3.slang"
#include "include/fog_policy_b27.slang"

// Default to the implicit footprint until the explicit-gradient path passes pixel A/B.
[[vk::constant_id(0)]] const bool kDeferStaticShadow = false;

struct VfxVsParams {
    row_major float4x4 worldToClipGL;
    float4 camRight;
    float4 camUp;
};
[[vk::binding(0, 0)]] ConstantBuffer<VfxVsParams> U;

#ifdef VFX_INDEXED
[[vk::binding(0, 1)]] Sampler2D<float4> uPages[64];
// Premultiplied fold: one pipeline (ONE, ONE_MINUS_SRC_ALPHA) draws blend modes 0/1/2/5; the record's mode picks
//   0 alpha SRC_ALPHA/1-SRC_ALPHA: (rgb*a, a)   1 SRC_ALPHA/ONE: (rgb*a, 0)
//   2 ONE/ONE: (rgb, 0)                         5 ONE/1-SRC_ALPHA: (rgb, a)   [3 opaque and 4 ONE/SRC_ALPHA keep their pipelines]
// Scene alpha is never read after this pass (every consumer reads rgb), so only the rgb result must match the old modes.
float4 foldBlend(float4 c, uint v_blend) {
    if (v_blend == 3u || v_blend == 4u) return c;
    float a = clamp(c.a, 0.0, 1.0);
    return float4(c.rgb * ((v_blend == 0u || v_blend == 1u) ? a : 1.0), (v_blend == 0u || v_blend == 5u) ? a : 0.0);
}
#define VFX_OUT(c) foldBlend((c), v_blend)
// Direct indexed sample: keeps the NonUniform decorations on the sampled-image access
// chain (plan 3.8). A local-bind alias lets slangc prove the flat page index uniform
// and drop them on this chain (the GetDimensions size query below keeps its own).
#define VFX_SAMPLE(uv_) uPages[NonUniformResourceIndex(v_page)].SampleLevel((uv_), 0.0)
#else
[[vk::binding(0, 1)]] Sampler2D<float4> uAtlas;   // the draw group's sprite page
#define VFX_OUT(c) (c)
#define VFX_SAMPLE(uv_) uAtlas.SampleLevel((uv_), 0.0)
#endif

struct FOut {
    float4 color : SV_Target0;
    float4 normal : SV_Target1;
};

#include "include/retain_bindings.slang"
// Preserve the raw descriptor layout. Fold away the reads before shipping.
float particleKeepUnused()
{
    if (!retainUnusedBindings()) return 1.0;
    float a = u_colormap.Load(int3(0, 0, 0)).x;
    float b = u_cementArt.Load(int4(0, 0, 0, 0)).x;
    uint n4, s4;
    uC_cementWordsF.GetDimensions(n4, s4);
    float c = n4 > 0u ? float(uC_cementWordsF[0]) : 0.0;
    return (a < a || b < b || c < c) ? 0.0 : 1.0;
}

// Additive radiance and beam heads are emission. Alpha-blended smoke/dust
// receives the mission's diffuse night scale and ambient chroma.
bool effectIsEmissive(uint v_flags, uint v_blend) {
    return (v_flags & 1u) != 0u || v_blend == 1u || v_blend == 2u;
}

// Smoke has an isotropic diffuse response; only direct sun receives shadows.
// The caller supplies the mask sample, using either the implicit path or pre-discard gradients.
float3 effectIncidentLight(float3 v_worldPos, float staticShadow) {
    float3 N = float3(0, 0, 1);
    float shadow = min(staticShadow, terrainDynamicShadow(v_worldPos, N));
    float3 light = incidentLight(uEnv.ambLive.rgb, 0.5 * uEnv.sunLive.rgb, float3(1), shadow);
    if (uT.numPoolLights > 0) {
        float contactUnused = 0.0;
        light += tlp_terrainPoolLight(v_worldPos, uT.numPoolLights,
            uT.lightGridDim, float2(uT.lightGridMinX, uT.lightGridMinY),
            float2(uT.lightGridInvCellX, uT.lightGridInvCellY),
            uT.lightPoolSoft, uT.lightPoolMoverDim, uT.lightPoolMoverScale,
            uT.lightPoolMoverMax, uT.lightPoolCompress, 0.0, contactUnused, N, N, false, 0.0);
    }
    return light;
}

float4 fogEffect(float4 c, float2 fragCoordXY, float3 v_worldPos, uint v_blend) {
    float2 ndc = fragCoordXY * float2(U.camRight.w, U.camUp.w) - 1.0;
    float4 fog = mc2WorldFog(v_worldPos, ndc);
    // Additive light loses radiance to extinction but introduces no fog coverage.
    if (v_blend == 5u) {
        // Premultiplied (ONE, ONE_MINUS_SRC_ALPHA): the fog colour joins at the texel's own coverage, so a zero-coverage texel stays (0,0,0,0).
        c.rgb = c.rgb * (1.0 - fog.a) + fog.rgb * (fog.a * c.a);
        return c;
    }
    c.rgb = lerp(c.rgb, (v_blend == 1u || v_blend == 2u) ? float3(0) : fog.rgb, fog.a);
    return c;
}


// Procedural laser (flag bit 12, GameOS/gameos/beam_vfx.h): a solid round beam shaded from the weapon's own tint (colour.rgb, the
// muzzle-to-target colour) times the fitted glow colour of the stock sprite it replaces (fx_laser01..04 below), so each weapon keeps
// its colour; nothing is sampled: any resolution is sharp. uv.x = world distance from the muzzle, uv.y = 0..1 across the ribbon,
// colour.a = the ribbon's foreshortening. Same blend as the original sprite draw (ONE, ONE_MINUS_SRC_ALPHA).
static const float3 kBeamTint[4] = {
    float3(1.03, 0.33, 0.33),   // 01 red glow
    float3(0.0, 1.0, 0.0),      // 02 pulse, green glow
    float3(0.30, 0.90, 1.05),   // 03 heavy lasers: blue with a cyan lean (MW5 and BT2018 both draw large lasers cyan-blue)
    float3(1.23, 0.52, 0.14) };  // 04 orange glow
static const float kTubeSpan = 2.6;    // = mc2::beam_vfx::kTubeSpan: laser tube ribbons are this many tube radii half-wide (the halo reaches their edge)
static const float kHaloVariance = 1.1025;  // halo: gaussian falloff sigma in tube radii

// Beam body (own code; the MW5 laser's technique): brightness along the beam is a 3D gradient noise on an integer lattice, read
// as turbulence (|noise| summed, four lump octaves and two slow octaves), in the beam's own frame: x = metres from the muzzle,
// y = position across the beam, z = a per-beam slice. The four ribbons of a tube therefore read one field and nothing depends on
// the camera. One metre is 5.01 MC2 units.
//   lump octaves: cells 2.07 / 1.04 / 0.52 / 0.26 m, repeating every kLumpPeriod cells along the beam and scrolled by the sim's
//                 beam phase, one period per phase cycle, so the phase's 1 -> 0 wrap lands on the same pattern (stateless);
//   slow octaves: cells 16.6 / 8.3 m, fixed to the muzzle: the slow bright and dim stretches and the occasional dark gap.
// An octave whose cell falls under ~1.5 px gives way to the mean |noise|: a thin or distant beam keeps its energy as one
// continuous line instead of breaking into dashes or shimmering.
static const float kMetresPerUnit = 0.199600801; // glslang folded 1 / 5.01
static const float kLumpCellM = 2.07, kSlowCellM = 16.6, kLumpAcross = 0.35;
static const uint kLumpPeriod = 8u;
static const float kNoiseMean = 0.249;   // mean |noise| of the lattice noise below
static const float kLumpWeight = 3.1;    // 0.45 + 0.75 + 1.0 + 0.9
static const float kSlowWeight = 0.65;   // 0.30 + 0.35
uint beamHash(uint3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v.x;
}
// Gradient noise, about [-0.65, 0.65]. The lattice repeats every (mask + 1) cells along x; mask = ~0u never repeats.
float beamNoise(float3 p, uint mask) {
    float3 i = floor(p), f = p - i;
    float3 u = f * f * (f * (f * 6.0 - 15.0) + 10.0);
    int3 c = int3(i);
    float n = 0.0;
    for (int k = 0; k < 8; ++k) {
        float3 o = float3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        uint h = beamHash(uint3((c.x + int(o.x)) & int(mask), c.y + int(o.y), c.z + int(o.z)));
        float3 wt = lerp(1.0 - u, u, o);
        n += dot(float3(uint3(h, h >> 1u, h >> 2u) & uint3(1u)) * 2.0 - 1.0, f - o) * (wt.x * wt.y * wt.z);
    }
    return n * 0.924;   // corner gradients of length sqrt(3) used as unit gradients
}
// |noise| of one octave, or the mean once its cell is under ~1.5 px on screen.
float beamOctave(float3 p, uint mask, float cellPx) {
    return lerp(kNoiseMean, abs(beamNoise(p, mask)), smoothstep(1.0, 2.2, cellPx));
}
// 1 at the mean; white-hot lumps above about 1.1, dark gaps below about 0.4. `cellsPerPx` is the pixel footprint in cells of the
// first lump octave; `scrollPhase` runs 0..1 with the sim's beam phase.
float beamTurbulence(float alongM, float across, float slice, float scrollPhase, float cellsPerPx) {
    float3 q = float3(alongM / kLumpCellM - scrollPhase * float(kLumpPeriod), across, slice);
    float3 slowP = float3(alongM / kSlowCellM + 7.3, across * 0.5, slice + 11.0);
    float cellPx = 1.0 / max(cellsPerPx, 1e-6);   // pixels per cell of the first lump octave
    return (0.45 * beamOctave(q, kLumpPeriod - 1u, cellPx) + 0.75 * beamOctave(q * 2.0 + 3.1, kLumpPeriod * 2u - 1u, cellPx * 0.5) +
            1.0 * beamOctave(q * 4.0 + 6.2, kLumpPeriod * 4u - 1u, cellPx * 0.25) + 0.9 * beamOctave(q * 8.0 + 9.3, kLumpPeriod * 8u - 1u, cellPx * 0.125) +
            0.30 * beamOctave(slowP, ~0u, cellPx * 8.0) + 0.35 * beamOctave(slowP * 2.0 + 5.7, ~0u, cellPx * 4.0)) /
           ((kLumpWeight + kSlowWeight) * kNoiseMean);
}

// PPC crackle: value noise on (distance behind the bolt's head, position across it) over a hash lattice of kGrainWrap cells along it.
static const float kGrainCells = 8.0, kGrainSpeed = 7.0, kGrainWrap = kGrainCells * kGrainSpeed, kGrainAcross = 6.0;
float grainHash(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
float grainNoise(float2 q, float freq) {
    q *= freq;
    float2 i = floor(q), f = frac(q);
    f = f * f * (3.0 - 2.0 * f);
    float w = kGrainWrap * freq;
    float a = grainHash(float2(glsl_mod(i.x, w), i.y)), b = grainHash(float2(glsl_mod(i.x + 1.0, w), i.y));
    float c = grainHash(float2(glsl_mod(i.x, w), i.y + 1.0)), d = grainHash(float2(glsl_mod(i.x + 1.0, w), i.y + 1.0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Radiance is lost to fog extinction; the beam adds no fog coverage of its own.
float4 beamFog(float4 c, float2 fragCoordXY, float3 v_worldPos) {
    float2 ndc = fragCoordXY * float2(U.camRight.w, U.camUp.w) - 1.0;
    return c * (1.0 - mc2WorldFog(v_worldPos, ndc).a);
}

// PPC look (GameOS/gameos/ppc_arcs.h; profile 5 = lightning arc, 6 = bolt core/glow). uv.x = world distance behind the head, uv.y across,
// colour.a = end fade, colour.rgb = the bolt's tint. HDR emission with a white-hot centre; ONE / 1-SRC_ALPHA like the lasers.
float4 ppcColor(uint pid, float2 v_uv, float4 v_color, float2 fragCoordXY, float3 v_worldPos) {
    float d = v_uv.y - 0.5;
    float window = 1.0 - smoothstep(0.38, 0.5, abs(d));
    float crackle = 0.55 + 0.9 * grainNoise(float2(v_uv.x * 0.6, float(pid) * 3.0), 1.0);
    float3 blue = float3(0.12, 0.42, 1.0), cyan = float3(0.35, 0.9, 1.0), white = float3(0.8, 0.95, 1.0);
    float3 rgb; float a;
    if (pid == 5u) {
        // thin bright jagged arc: white-cyan hairline in a short cyan halo
        float c = exp(-(d * d) / (0.07 * 0.07)), g = exp(-(d * d) / (0.22 * 0.22));
        rgb = (white * c * 2.2 + cyan * g * 0.9) * crackle;
        a = clamp(c * 0.6 + g * 0.25, 0.0, 1.0);
    } else {
        // round tube: blue body with soft cylindrical falloff, a modest pale core line, no blown-out white
        float cyl = sqrt(max(1.0 - (d * d) / 0.1764, 0.0));
        float c = exp(-(d * d) / 0.0025), g = exp(-(d * d) / (0.3 * 0.3));
        rgb = blue * cyl * 3.0 * (0.8 + 0.4 * crackle) + cyan * g * 1.0 + white * c * 1.2;
        a = clamp(cyl * 0.8 + c * 0.4, 0.0, 1.0);
    }
    float f = v_color.a * window;
    return beamFog(float4(rgb * f, a * f), fragCoordXY, v_worldPos);
}

float4 beamColor(uint v_flags, float2 v_uv, float4 v_color, float2 fragCoordXY, float3 v_worldPos) {
    uint pid = (v_flags >> 13u) & 7u;
    if (pid >= 5u) return ppcColor(pid, v_uv, v_color, fragCoordXY, v_worldPos);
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
    float slice = float((v_flags >> 10u) & 3u) + frac(period * 0.618034) + 0.5;
    // Energy flows muzzle to target; the pulse lasers' stock phase runs the other way.
    float scrollPhase = pid == 2u ? 1.0 - phase : phase;
    float alongM = v_uv.x * kMetresPerUnit;
    float turb = beamTurbulence(alongM, rs * kLumpAcross, slice, scrollPhase, fwidth(alongM) / kLumpCellM);
    float flick = 0.94 + 0.12 * grainHash(float2(floor(phase * 32.0), 11.0));
    float surge = 1.0;
    if (pid == 2u) {
        // Pulse: a short bright segment travels the tube with the sim's startUV over a dimmer beam.
        float q = frac(phase + v_uv.x / period), b = (q - 0.75) / 0.14;
        surge = 0.55 + exp(-b * b);
    }
    // Cross-section: |cos|^15 across the ribbon, so the line is one tube radius wide at half-max and fades to nothing at the
    // ribbon's edge. A thin ribbon relaxes the exponent to keep the line about 1.5 px wide at half-max.
    float sect = pow(abs(cos(r * (1.5707963 / kTubeSpan))), lerp(6.0, 15.0, smoothstep(6.4, 20.0, ribbonPx)));
    float seam = smoothstep(0.40, 0.51, turb);                       // 0 inside a dark gap
    float hot = smoothstep(0.86, 1.10, turb) * sect * sect * sect;   // white-hot at the lumps' cores, weapon colour at their rims
    float3 tint = kBeamTint[clamp(pid, 1u, 4u) - 1u] * v_color.rgb;
    float cover = sect * (0.15 + 0.85 * seam);
    float3 col = (tint * 1.25 * (1.0 - hot) + float3(2.5) * hot) * surge;
    float halo = exp(-(r * r) / kHaloVariance) * (1.0 - smoothstep(1.82, kTubeSpan, r));
    float3 add = tint * halo * (0.45 + 0.55 * seam) * (0.85 + 0.45 * hot) * surge;
    return beamFog(float4((col * cover + add) * fade * flick, cover * fade), fragCoordXY, v_worldPos);
}

// Smoke puffs (missile trails): value noise over the puff's local coordinates, seeded per puff through the uv offset.
float puffHash(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float puffNoise(float2 p) {
    float2 i = floor(p), f = frac(p); f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(puffHash(i), puffHash(i + float2(1.0, 0.0)), f.x), lerp(puffHash(i + float2(0.0, 1.0)), puffHash(i + float2(1.0, 1.0)), f.x), f.y);
}
// Tears the soft disc's edge apart so it reads as turbulent smoke instead of a round ball. Only where the puff is big on screen
// (a small puff would just lose alpha for nothing); the keep factor puts back the alpha the erosion removes.
float puffErosion(float2 uvSeeded) {
    float2 cell = floor((uvSeeded + 2.0) * 0.25);           // the puff's seed cell: local coordinates stay within +-1.45 of 4*cell
    float2 local = uvSeeded - 4.0 * cell;
    float r = length(local);
    float pxPerUnit = 1.4 / max(length(fwidth(uvSeeded)), 1e-5);   // pixels across one unit of puff radius
    float amount = smoothstep(14.0, 60.0, pxPerUnit);
    if (amount <= 0.0) return 1.0;
    float2 q = local * 2.4 + cell * float2(1.37, 0.71);
    float n = 0.58 * puffNoise(q) + 0.30 * puffNoise(q * 2.3 + 17.0) + 0.12 * puffNoise(q * 5.1 + 3.0);
    float t = r * r * 0.95;
    float m = smoothstep(t - 0.14, t + 0.14, n + 0.12) * 1.14;   // keeps the alpha-weighted mean of the disc at 1.00 (offline estimate 1.003)
    return lerp(1.0, m, amount);
}

[shader("fragment")]
FOut main(
    [[vk::location(0)]] float2 v_uv,
    [[vk::location(1)]] float4 v_color,
    [[vk::location(2)]] nointerpolation uint v_flags,   // bit 0 = head sprite, bit 1 = pure-additive (OneOne) group
    [[vk::location(6)]] nointerpolation uint v_blend,
#ifdef VFX_INDEXED
    [[vk::location(5)]] nointerpolation uint v_page,
#endif
    [[vk::location(7)]] float3 v_worldPos,
    float4 fragCoord : SV_Position)
{
#ifdef VFX_INDEXED
    // Bind the nonuniform page element to a local first (batch-05 precedent);
    // the emitted access chain keeps its NonUniform decorations.
    Sampler2D<float4> atlas = uPages[NonUniformResourceIndex(v_page)];
#else
    Sampler2D<float4> atlas = uAtlas;
#endif
    FOut o;
    o.color = float4(0.0);
    o.normal = float4(0.0);
    float keep = particleKeepUnused();
    // Swept tubes advance U per profile beyond 1.0. Clamp only when authored:
    // clamping a repeating trail stretches its edge texel into a flat sheet.
    // Bit 4 carries the tube's MLR texture-address policy; meshes keep clamp.
    if ((v_flags & 4096u) != 0u) {
        o.color = VFX_OUT(beamColor(v_flags, v_uv, v_color, fragCoord.xy, v_worldPos));
        o.color.rgb *= keep;
        o.normal = float4(0.0);
        return o;
    }
    float2 maskUv = float2(0.0), maskDx = float2(0.0), maskDy = float2(0.0);
    if (kDeferStaticShadow) {
        maskUv = terrainStaticMaskUv(v_worldPos.xy);
        maskDx = ddx(maskUv);
        maskDy = ddy(maskUv);
    }
    float2 uv = v_uv;
    if ((v_flags & 16u) != 0u) {
        uint tw, th;
        atlas.GetDimensions(tw, th);
        float2 edge = 0.5 / float2(float(tw), float(th));
        uv = clamp(uv, edge, 1.0 - edge);
    }
    float4 tex = ((v_flags & 32u) != 0u ? float4(1.0) : VFX_SAMPLE(uv)) * keep;
    // Bit 13 (MC2_MECH_DUST_POOF_FIX, foot-dust cards): the dust page stores its coverage in RGB with alpha 0, so the alpha cut below
    // discarded every texel. Take the coverage from the brightest channel.
    if ((v_flags & 8192u) != 0u) tex.a = max(tex.a, max(tex.r, max(tex.g, tex.b)) * keep);
    if ((v_flags & 12u) != 0u) {
        float4 c = tex * v_color;
        const bool lit = !effectIsEmissive(v_flags, v_blend);
        float staticShadow = 1.0;
        if (lit && !kDeferStaticShadow) staticShadow = terrainStaticShadow(v_worldPos);
        // The alpha cut reads c.a alone, which the light never touches: it runs before the light walk.
        // ONE/srcA and ONE/1-srcA retain RGB even at alpha zero.
        if ((v_flags & 8u) != 0u && (v_flags & 2u) == 0u && (v_flags & 1536u) == 0u && c.a <= 0.0039) discard;
        if (lit) {
            if (kDeferStaticShadow) staticShadow = terrainStaticShadowGrad(v_worldPos, maskUv, maskDx, maskDy);
            c.rgb *= effectIncidentLight(v_worldPos, staticShadow);
        }
        if ((v_flags & 8u) != 0u) {
            if ((v_flags & 2u) != 0u) {
                if (max(max(c.r, c.g), c.b) <= 0.0001) discard;   // reads the lit RGB: stays after the light
            }
            // Bit 1024: ONE/ZERO opaque tube. Alpha is irrelevant; write full coverage.
            if ((v_flags & 1024u) != 0u) c.a = 1.0;
        }
        if ((v_flags & 2048u) != 0u) c.a *= puffErosion(v_uv);   // missile smoke puff (bit 11; the beam lane's flags carry bit 12)
        // Mesh SRC_ALPHA/ONE keeps its authored alpha. Tube ONE/ONE uses RGB.
        o.color = VFX_OUT(fogEffect(c, fragCoord.xy, v_worldPos, v_blend));
        o.normal = float4(0.0);
        return o;
    }
    // MC2 sprite pages mark transparent texels with magenta (0xFF00FF).
    if (tex.r > 0.9 && tex.g < 0.1 && tex.b > 0.9) discard;
    float4 c = tex * v_color;
    const bool lit = !effectIsEmissive(v_flags, v_blend);
    float staticShadow = 1.0;
    if (lit && !kDeferStaticShadow) staticShadow = terrainStaticShadow(v_worldPos);
    // OneOne (ONE,ONE) ignores alpha: the MLR path adds the sprite colour whatever the vertex alpha is
    // (the halo cards carry alpha 0), so such a group neither multiplies by nor discards on alpha.
    // The cut reads c.a alone, which neither the light nor the head brighten touches: it runs before the light walk.
    if ((v_flags & 2u) == 0u && c.a < 0.01) discard;
    if (lit) {
        if (kDeferStaticShadow) staticShadow = terrainStaticShadowGrad(v_worldPos, maskUv, maskDx, maskDy);
        c.rgb *= effectIncidentLight(v_worldPos, staticShadow);
    }
    // Head sprites (the bright leading particle of a beam / trail) draw 1.5x brighter.
    if ((v_flags & 1u) != 0u) c.rgb *= 1.5;
    if ((v_flags & 2u) != 0u) c.a = 1.0;
    o.color  = VFX_OUT(fogEffect(c, fragCoord.xy, v_worldPos, v_blend));
    o.normal = float4(0.0);   // GL VFX writes nothing to the normal target
    return o;
}
