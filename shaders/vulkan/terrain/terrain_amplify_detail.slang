// TERRAIN-AMPLIFY-LAB: shader-side ground detail that the 32 wu visual grid cannot hold. Own code (phasor-noise idea: Tricard et al. 2019, kernels with a
// local phase, one wave direction per pixel taken from the downhill direction). Switches ride in uT._csmPad1 (value/3):
//   bits 0-7 curvature material shift, 8-15 gullies (MC2_TERRAIN_GULLY), 16-23 height-aware blend (MC2_TERRAIN_HEIGHTBLEND), 24-29 ground break-up (MC2_TERRAIN_GROUNDBREAK), 30-31 layer-off; all 0 = off, nothing changes.
// Needs uT (terrain_frame.slang). Included once by the terrain fragment shaders.
#ifndef MC2_TERRAIN_AMPLIFY_DETAIL_SLANG
#define MC2_TERRAIN_AMPLIFY_DETAIL_SLANG

struct AmpCfg { float mat; float gully; float blend; float brk; };
AmpCfg ampCfg() {
    const uint b = asuint(uT._csmPad1);
    AmpCfg c;
    c.mat = float(b & 255u) * (3.0 / 255.0);
    c.gully = float((b >> 8u) & 255u) * (3.0 / 255.0);
    c.blend = float((b >> 16u) & 255u) * (3.0 / 255.0);
    c.brk = float((b >> 24u) & 63u) * (3.0 / 63.0);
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

// Branching erosion channels, five scales: 48, 16, 5.5, 1.9, 0.65 wu wavelength (depth 7, 2.6, 0.9, 0.32, 0.11 wu), evaluated ON THE SURFACE: the pattern is
// laid on the plane the face looks at (XY for ground, XZ or YZ for steep faces, blended by the normal), so one wu of pattern is one wu of rock, not one wu
// seen from above. One plane's evaluation: p is the position in that plane's axes (wu), gdir the downhill direction projected into it, slopeMag the
// gradient magnitude. Returns the cumulative gradient change in the plane (the tilt) and the shading.
void ampChannelsPlane(float2 p, float2 gdir, float slopeMag, float conv, float fpWu, float strength, float seed0, out float2 dgrad, out float lum) {
    dgrad = float2(0.0);
    lum = 0.0;
    float2 gc = gdir * slopeMag, g0 = gc;
    float cum = 0.0, prevA = 1.0;
    const float lam[5] = { 48.0, 16.0, 5.5, 1.9, 0.65 };
    const float dep[5] = { 7.0, 2.6, 0.9, 0.32, 0.11 };
    [unroll] for (int o = 0; o < 5; ++o) {
        const float fade = 1.0 - smoothstep(lam[o] / 10.0, lam[o] / 4.0, fpWu);
        if (fade < 0.01) { prevA = dep[o]; continue; }   // finer scales are smaller still: they are all faded
        float v, dvdp; float2 perp;
        const float seed = seed0 + 13.7 * float(o + 1);
        ampPhasor(p, gc, lam[o], seed, v, dvdp, perp);
        const float patch = smoothstep(0.38, 0.63, amp_vnoise(p * (1.0 / (lam[o] * 3.0)) + seed * 1.7));
        const float side = (o == 0) ? 1.0 : saturate(0.35 + 0.65 * abs(cum) / (prevA * 0.6));
        const float hollow = 0.85 + 0.15 * clamp(-conv / 0.12, -1.0, 1.0);
        const float w = strength * fade * side * (0.45 + 0.55 * patch) * hollow;
        cum += dep[o] * (v - 0.5) * w;
        gc -= perp * (dep[o] * dvdp * w);               // the next scale sees the channels already cut
        lum += (v - 0.62) * w * (o < 3 ? 1.0 : 0.6);
        prevA = dep[o];
    }
    dgrad = gc - g0;
    lum *= 0.16;
}

AmpGully ampGully(float3 wpos, float3 n, float conv, float fpWu, float strength) {
    AmpGully g;
    g.dn = float2(0.0);
    g.lum = 0.0;
    const bool checker = strength > 2.5;   // MC2_TERRAIN_GULLY > 2.5: a 5 wu square checkerboard on the surface instead of channels (coordinate proof)
    const float slope = length(n.xy) / max(n.z, 0.05);
    const float steep = smoothstep(0.15, 0.60, slope) * (0.55 + 0.45 * smoothstep(0.3, 1.0, slope));   // gentler on ordinary slopes, full on cliffs
    if (!checker && (steep < 0.01 || strength < 0.02)) return g;
    const float3 d3 = normalize(float3(n.z * n.x, n.z * n.y, n.z * n.z - 1.0 + 1e-4));   // downhill, in the surface
    float3 wgt = n * n; wgt *= wgt; wgt *= wgt; wgt /= (wgt.x + wgt.y + wgt.z);                          // x: YZ plane, y: XZ plane, z: XY plane
    if (checker && strength > 2.95) wgt = float3(0.0, 0.0, 1.0);   // GULLY 3: the old top-down projection, for the before picture
    float3 tilt = float3(0.0);
    float lum = 0.0;
    [unroll] for (int k = 0; k < 3; ++k) {
        const float wk = (k == 0) ? wgt.x : (k == 1) ? wgt.y : wgt.z;
        if (wk < 0.06) continue;
        const float3 e1 = (k == 0) ? float3(0, 1, 0) : (k == 1) ? float3(1, 0, 0) : float3(1, 0, 0);
        const float3 e2 = (k == 2) ? float3(0, 1, 0) : float3(0, 0, 1);
        const float2 pp = float2(dot(wpos, e1), dot(wpos, e2));
        if (checker) {
            const float2 q = floor(pp / 5.0);
            lum += wk * (fmod(q.x + q.y + 64.0, 2.0) - 0.5) * 1.2;
            continue;
        }
        float2 dg; float l;
        ampChannelsPlane(pp, normalize(float2(dot(d3, e1), dot(d3, e2)) + 1e-5), slope, conv, fpWu, strength * steep, 3.1 * float(k), dg, l);
        tilt += wk * (-(dg.x * e1 + dg.y * e2)) * 0.7;
        lum += wk * l;
    }
    if (!checker) {
        const float3 n2 = normalize(n + tilt);
        g.dn = n2.xy / max(n2.z, 0.2) - n.xy / max(n.z, 0.2);
    }
    g.lum = lum;
    return g;
}

// Ground break-up: five rotated value-noise octaves at 0.45 / 1.2 / 2.5 / 9 / 34 m (1 m = 5 wu), each faded out once its wavelength is under ~2-5 pixels,
// energy-normalised; drives value, relief and a dusty tint together. Formula after the NVIDIA forest demo's terrainGroundClumpD (terrain_shaderio.h L732-770),
// own code. .x = clump (zero mean), .yz = its gradient in units of phase (dimensionless slope scale).
float3 ampGroundBreak(float2 wp, float fpWu) {
    const float wl[5]  = { 2.25, 6.0, 12.5, 45.0, 170.0 };
    const float amp[5] = { 0.90, 1.00, 0.75, 0.65, 0.75 };
    const float off[5] = { 5.1, 19.7, 61.3, 113.9, 191.7 };
    const float rot[5] = { 0.0, 0.91, 1.87, 2.64, 3.57 };
    float sum = 0.0, wsq = 0.0; float2 g = float2(0.0);
    [unroll] for (int o = 0; o < 5; ++o) {
        const float w = amp[o] * smoothstep(2.0, 5.0, wl[o] / max(fpWu, 1e-4));
        wsq += amp[o] * amp[o];   // normalise by the full set so fading octaves do not brighten the rest
        if (w < 0.002) continue;
        const float c = cos(rot[o]), sn = sin(rot[o]);
        const float2 p = float2(c * wp.x - sn * wp.y, sn * wp.x + c * wp.y) / wl[o] + off[o];
        const float n0 = amp_vnoise(p);
        const float2 gl = float2(amp_vnoise(p + float2(0.1, 0.0)) - n0, amp_vnoise(p + float2(0.0, 0.1)) - n0) * 10.0;
        sum += (n0 - 0.5) * w;
        g += w * float2(c * gl.x + sn * gl.y, -sn * gl.x + c * gl.y);
    }
    const float nrm = rsqrt(max(wsq, 1e-4));
    return float3(sum * nrm, g * nrm);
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
