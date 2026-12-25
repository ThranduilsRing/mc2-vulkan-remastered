// TERRAIN-AMPLIFY-LAB: shader-side ground detail that the 32 wu visual grid cannot hold. Own code (phasor-noise idea: Tricard et al. 2019, kernels with a
// local phase, one wave direction per pixel taken from the downhill direction). Three switches ride in uT._csmPad1 as 10-bit fields (value/3):
//   bits 0-9 curvature material shift, 10-19 gullies (MC2_TERRAIN_GULLY), 20-29 height-aware blend (MC2_TERRAIN_HEIGHTBLEND); all 0 = off, nothing changes.
// Needs uT (terrain_frame.slang). Included once by the terrain fragment shaders.
#ifndef MC2_TERRAIN_AMPLIFY_DETAIL_SLANG
#define MC2_TERRAIN_AMPLIFY_DETAIL_SLANG

struct AmpCfg { float mat; float gully; float blend; };
AmpCfg ampCfg() {
    const uint b = asuint(uT._csmPad1);
    AmpCfg c;
    c.mat = float(b & 1023u) * (3.0 / 1023.0);
    c.gully = float((b >> 10u) & 1023u) * (3.0 / 1023.0);
    c.blend = float((b >> 20u) & 1023u) * (3.0 / 1023.0);
    return c;
}

float amp_h21(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float amp_vnoise(float2 p) {
    const float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(amp_h21(i), amp_h21(i + float2(1.0, 0.0)), f.x), lerp(amp_h21(i + float2(0.0, 1.0)), amp_h21(i + float2(1.0, 1.0)), f.x), f.y);
}

struct AmpGully { float2 dn; float lum; };

// Gullies 4-8 wu wide running down the slope. baseN.xy is the gradient (-grad h, points downhill); conv is the fine-gradient divergence (>0 convex, <0 hollow);
// fpWu is the pixel footprint on the ground. Zero-mean in height and in luminance; fades out once a wave is under ~3 pixels (no shimmer).
AmpGully ampGully(float2 wp, float3 baseN, float conv, float fpWu, float strength) {
    AmpGully g;
    g.dn = float2(0.0);
    g.lum = 0.0;
    const float len = length(baseN.xy);
    const float slope = len / max(baseN.z, 0.05);
    const float steep = smoothstep(0.16, 0.50, slope) * (1.0 - smoothstep(1.3, 2.0, slope));   // the cliff faces keep their own relief
    const float lambda = 6.0 * (0.75 + 0.5 * amp_vnoise(wp * (1.0 / 70.0) + 3.0));
    const float fade = 1.0 - smoothstep(lambda / 7.0, lambda / 2.8, fpWu);
    const float w0 = strength * steep * fade;
    if (w0 < 0.01) return g;
    const float2 down = baseN.xy / max(len, 1e-5);
    const float2 perp = float2(-down.y, down.x);
    // patches: gullies start and stop along the slope; hollows hold more of them
    const float patch = smoothstep(0.30, 0.62, amp_vnoise(float2(dot(wp, down), dot(wp, perp) * 0.5) * (1.0 / 38.0) + 11.0));
    const float hollow = 0.75 + 0.25 * clamp(-conv / 0.12, -1.0, 1.0) + 0.25;
    const float w = w0 * patch * hollow;
    if (w < 0.01) return g;
    // phasor noise: four kernels (8 wu grid, jittered), each with a random local phase along the wave direction
    const float cs = 8.0;
    const float2 gp = wp / cs;
    const float2 i0 = floor(gp - 0.5);
    float re = 0.0, im = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const float2 cell = i0 + float2(float(k & 1), float(k >> 1));
        const float2 jit = float2(amp_h21(cell), amp_h21(cell + 17.3)) - 0.5;
        const float2 d = wp - (cell + 0.5 + 0.6 * jit) * cs;
        const float kw = exp(-dot(d, d) * (1.0 / (0.55 * cs * cs)));
        const float ph = 6.2831853 * (dot(d, perp) / lambda + amp_h21(cell + 5.1));
        re += kw * cos(ph);
        im += kw * sin(ph);
    }
    const float phase = atan2(im, re);
    const float s = sin(phase);
    const float prof = abs(s) - 0.63662;                       // rounded crests, sharp troughs; zero mean
    const float dprof = sign(s) * cos(phase) * (6.2831853 / lambda);
    // depth ~0.45 wu: the tilt is -depth * dprof across the slope
    g.dn = -perp * (0.45 * dprof * w);
    g.lum = prof * w * 0.55;
    return g;
}

// Height-aware blend of rock (x), grass (y), dirt (z): each layer gets its own height field, the borders follow the higher one. The total share
// of the three stays. w.w (sand/other) is untouched.
float4 ampHeightBlend(float4 w, float2 wp, float nz, float strength, float fpWu) {
    const float k = strength * (1.0 - smoothstep(2.5, 6.0, fpWu));
    const float sum0 = w.x + w.y + w.z;
    if (k < 0.01 || sum0 < 0.02) return w;
    const float nr = amp_vnoise(wp * (1.0 / 5.0) + 2.0) * 0.65 + amp_vnoise(wp * (1.0 / 17.0) + 9.0) * 0.35;
    const float ng = amp_vnoise(wp * (1.0 / 4.0) + 31.0) * 0.6 + amp_vnoise(wp * (1.0 / 13.0) + 5.0) * 0.4;
    const float nd = amp_vnoise(wp * (1.0 / 7.0) + 63.0) * 0.5 + amp_vnoise(wp * (1.0 / 21.0) + 41.0) * 0.5;
    const float rockLift = 0.25 * smoothstep(0.1, 0.4, 1.0 - nz);   // rock stands proud on slopes, soil collects in the hollows
    const float3 h = float3(nr + rockLift, ng, nd);
    const float3 s = w.xyz + (0.7 * k) * (h - 0.5);
    const float m = max(s.x, max(s.y, s.z));
    const float3 o = max(s - (m - 0.22 / (0.4 + k)), 0.0);
    const float so = o.x + o.y + o.z;
    if (so < 1e-4) return w;
    float4 r = w;
    r.xyz = o * (sum0 / so);
    return r;
}

#endif
