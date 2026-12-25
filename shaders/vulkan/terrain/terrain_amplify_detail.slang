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

// One scale of the channel network: phasor noise (3x3 kernels of compact support, jittered grid, per-kernel wavelength, depth and phase) whose wave
// direction follows the CURRENT downhill gradient (base slope plus the scales already added, so side channels run into the bigger ones) with a
// steering drift. Returns the ridge value v in 0..1 (0 = channel floor) and the phase derivative factor dv/dphase.
void ampPhasor(float2 wp, float2 grad, float lam0, float seed, out float v, out float dvdp, out float2 perp) {
    const float ang = atan2(grad.y, grad.x) + 0.49 * (amp_vnoise(wp * (1.0 / (lam0 * 2.5)) + seed) - 0.5) * 2.0;
    const float2 dir = float2(cos(ang), sin(ang));
    perp = float2(-dir.y, dir.x);
    const float cs = lam0 * 1.6;
    const float2 i0 = floor(wp / cs) - 1.0;
    float re = 0.0, im = 0.0;
    [unroll] for (int k = 0; k < 9; ++k) {
        const float2 cell = i0 + float2(float(k % 3), float(k / 3));
        const float2 jit = float2(amp_h21(cell + seed), amp_h21(cell + 17.3 + seed)) - 0.5;
        const float lam = lam0 * (0.7 + 0.7 * amp_h21(cell + 9.7 + seed));
        const float amp = 0.35 + 0.65 * amp_h21(cell + 3.3 + seed);
        const float2 d = wp - (cell + 0.5 + 0.35 * jit) * cs;
        const float t = saturate(1.0 - dot(d, d) / (cs * cs));
        const float ph = 6.2831853 * (dot(d, perp) / lam + amp_h21(cell + 5.1 + seed));
        re += amp * t * t * cos(ph);
        im += amp * t * t * sin(ph);
    }
    const float phase = atan2(im, re);
    const float mag = clamp(length(float2(re, im)) * 1.6, 0.25, 1.0);
    const float sn = sin(phase);
    const float one = 1.0 - abs(sn);
    v = (1.0 - one * one) * mag;
    dvdp = 2.0 * one * sign(sn) * cos(phase) * mag * (6.2831853 / lam0);
}

// Branching erosion channels, five scales: 48, 16, 5.5, 1.9, 0.65 wu wavelength (depth 7, 2.6, 0.9, 0.32, 0.11 wu). baseN.xy is the gradient (-grad h);
// fpWu is the pixel footprint on the ground: a scale fades out before its wave is under ~2.8 pixels (no shimmer). Zero-mean in the shading.
AmpGully ampGully(float2 wp, float3 baseN, float conv, float fpWu, float strength) {
    AmpGully g;
    g.dn = float2(0.0);
    g.lum = 0.0;
    const float2 g0 = baseN.xy / max(baseN.z, 0.05);
    const float slope = length(g0);
    const float steep = smoothstep(0.15, 0.60, slope) * (0.55 + 0.45 * smoothstep(0.3, 1.0, slope));   // gentler on ordinary slopes, full on cliffs
    if (steep < 0.01 || strength <= 0.0) return g;
    float2 gc = g0;
    float cum = 0.0, prevA = 1.0, lumSum = 0.0;
    const float lam[5] = { 48.0, 16.0, 5.5, 1.9, 0.65 };
    const float dep[5] = { 7.0, 2.6, 0.9, 0.32, 0.11 };
    [unroll] for (int o = 0; o < 5; ++o) {
        const float fade = 1.0 - smoothstep(lam[o] / 7.0, lam[o] / 2.8, fpWu);
        if (fade < 0.01) { prevA = dep[o]; continue; }   // finer scales are smaller still: they are all faded
        float v, dvdp; float2 perp;
        const float seed = 13.7 * float(o + 1);
        ampPhasor(wp, gc, lam[o], seed, v, dvdp, perp);
        const float patch = smoothstep(0.38, 0.63, amp_vnoise(wp * (1.0 / (lam[o] * 3.0)) + seed * 1.7));
        const float side = (o == 0) ? 1.0 : saturate(0.35 + 0.65 * abs(cum) / (prevA * 0.6));
        const float hollow = 0.85 + 0.15 * clamp(-conv / 0.12, -1.0, 1.0);
        const float w = strength * steep * fade * (o == 0 ? 1.0 : side) * (0.45 + 0.55 * patch) * hollow;
        const float h = dep[o] * (v - 0.5) * w;
        const float2 dgrad = perp * (dep[o] * dvdp * w);     // d(h)/d(across), the wave runs across the downhill direction
        gc -= dgrad;                                           // the next scale sees the channels already cut
        cum += h;
        lumSum += (v - 0.62) * w * (o < 3 ? 1.0 : 0.6);
        prevA = dep[o];
    }
    g.dn = (gc - g0) * 0.7;
    g.lum = lumSum * 0.16;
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
