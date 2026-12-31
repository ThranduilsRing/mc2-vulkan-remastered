// Road plane bits 17..22 belong to snow. Bits 26..29 are the street exits N, S, W, E.
static const uint RA_DECAL = 1u << 23;
static const uint RA_OVERLAY = 1u << 24;
static const uint RA_STREET = 1u << 25;

bool raOn() { return (TS_groundLook & 1048576) != 0 && uT.roadLayer >= 0; }

uint raTileWord(float2 wp) {
    int plane = uT.mapSide * uT.mapSide;
    if (!raOn() || uT.useCement == 0 || bufLength(uC_cementWordsF) < 2 * plane) return 0u;
    int2 tile = int2(floor(float2(wp.x + uT.halfMap, uT.halfMap - wp.y) / 128.0));
    if (any(tile < int2(0)) || any(tile >= int2(uT.mapSide))) return 0u;
    return uC_cementWordsF[plane + tile.x + tile.y * uT.mapSide];
}

bool raEligible(uint word, uint source, float2 wp) {
    if (!raOn() || (word & source) == 0u) return false;
    uint aw; float2 f;
    // mission 1 (place 0) has its own runway and road wear; the other abandoned places take this one
    return !(TS_wornTable && ((uT.concreteDetail >> 7) & 7) == 0 && cdAirfieldWord(wp, aw, f));
}

float raAsphalt(float3 rgb) {
    float hi = max(rgb.r, max(rgb.g, rgb.b)), lo = min(rgb.r, min(rgb.g, rgb.b));
    return (1.0 - smoothstep(0.16, 0.30, (hi - lo) / max(hi, 1e-3))) *
           (1.0 - smoothstep(0.31, 0.36, dot(rgb, float3(0.299, 0.587, 0.114))));
}

// Wear the unlit art before coverage mixes in ground, which can be the same colour as yellow paint. Aged asphalt: paler and warmer
// than the stock tone, darker wheel lanes and repair patches, the scan's cracks, dust along the sides; the pale side strips lose
// their clean grey too. Marks keep about 70 % of their strength.
// 1 = open country (aged pale), 0 = a street between slabs (darker). On the last half tile before the other kind both run to 1/2, so the
// road changes its tone over 25 m and not on a tile edge.
float raCountry(uint word, float2 wp, bool eastWest) {
    float own = (word & RA_STREET) != 0u ? 0.0 : 1.0;
    float along = frac(((eastWest ? wp.x : wp.y) + uT.halfMap) / 128.0) - 0.5;
    float2 way = (along < 0.0 ? -128.0 : 128.0) * (eastWest ? float2(1.0, 0.0) : float2(0.0, 1.0));
    uint next = raTileWord(wp + way);
    if ((next & (RA_OVERLAY | RA_STREET)) == 0u || ((next ^ word) & RA_STREET) == 0u) return own;
    return lerp(own, 0.5, smoothstep(0.0, 0.5, abs(along)));
}

float3 raArt(float3 rgb, uint word, float2 wp, float2 dx, float2 dy) {
    float lum = dot(rgb, float3(0.299, 0.587, 0.114));
    float hi = max(rgb.r, max(rgb.g, rgb.b)), lo = min(rgb.r, min(rgb.g, rgb.b));
    float grey = 1.0 - smoothstep(0.16, 0.30, (hi - lo) / max(hi, 1e-3));
    float asphalt = grey * (1.0 - smoothstep(0.31, 0.36, lum));
    // Street tiles carry the base's concrete beside the road in the same greys: only open-country road art has the pale side strips.
    uint sides = (word >> 26) & 15u;
    bool eastWest = (sides & 12u) != 0u && (sides & 3u) == 0u;
    float country = raCountry(word, wp, eastWest);
    float strip = (word & RA_STREET) != 0u ? 0.0
                : grey * smoothstep(0.31, 0.36, lum) * (1.0 - smoothstep(0.45, 0.49, lum));   // brighter: a pad's concrete
    float yellow = smoothstep(0.08, 0.20, (min(rgb.r, rgb.g) - rgb.b) / max(rgb.r, 1e-3)) * smoothstep(0.33, 0.39, lum);

    float2 q = eastWest ? wp.yx : wp;   // x across the road, y along it
    float foot = min(length(dx), length(dy));
    float blotch = awNoise(wp.x, wp.y, 41.0, 209), fine = awNoise(wp.x, wp.y, 9.0, 211);
    float tone = 1.0 + 0.30 * (blotch - 0.5) + 0.16 * (fine - 0.5);
    float dust = 0.0;
    if (sides == 3u || sides == 12u) {
        float across = abs(frac((q.x + uT.halfMap) / 128.0) - 0.5) * 128.0;
        tone -= 0.15 * (1.0 - smoothstep(2.0, 5.5, abs(across - 9.0)));
        dust = smoothstep(13.0, 24.0, across + 9.0 * (fine - 0.5) + 6.0 * (blotch - 0.5));
        // a repair patch on one lane of about every fourth 13 m of road, squarely cut and darker
        float2 cell = float2(q.x + uT.halfMap, q.y + uT.halfMap) / float2(128.0, 64.0);
        float pick = awNoise(floor(cell.x) * 977.0, floor(cell.y) * 613.0, 1.0, 217);
        if (pick > 0.75) {
            float side = frac(pick * 57.0) < 0.5 ? -1.0 : 1.0;
            float2 at = float2((frac(cell.x) - 0.5) * 128.0 * side - 8.5, (frac(cell.y) - 0.5) * 64.0);
            float2 past = abs(at) - float2(6.5, 9.0 + 12.0 * frac(pick * 23.0));
            tone -= 0.20 * saturate(0.5 - max(past.x, past.y) / max(foot, 0.35));
        }
    }
    // streets stay darker: they must read against the pad's concrete
    float3 aged = float3(lerp(lum * 1.0, lum * 1.16 + 0.012, country)) * float3(1.03, 1.0, 0.955);
    if ((uT.roadLayer & 256) != 0 && foot < 5.0) {
        float2 gx = eastWest ? dx.yx : dx, gy = eastWest ? dy.yx : dy;
        float2 crack = u_airfieldCracks.SampleGrad(float3(q / 512.0, 1.0), gx / 512.0, gy / 512.0).rg;
        tone -= dot(crack, float2(0.60, 0.22)) * saturate((5.0 - foot) / 3.0);
    }
    float3 art = lerp(rgb, aged * max(tone, 0.35), asphalt);
    float3 shoulder = lerp(float3(0.275) * max(tone, 0.35), float3(lum * 0.80) * float3(1.04, 1.0, 0.93) * (0.72 + 0.56 * blotch), country);
    art = lerp(art, shoulder, strip);
    art = lerp(art, float3(0.300, 0.268, 0.215) * (0.8 + 0.4 * fine), dust * 0.55 * max(asphalt, strip));
    return lerp(art, float3(0.30, 0.295, 0.28) * max(tone, 0.5), yellow * saturate(0.30 + 0.9 * (fine - 0.5)));
}

// The paving's art at a point, also over a tile's edge; where the road goes on as a piece of its own, that piece. Nothing there = clear.
float4 raTap(float2 wp, float2 gx, float2 gy) {
    float2 at = float2(wp.x + uT.halfMap, uT.halfMap - wp.y) / 128.0;
    int2 tile = int2(floor(at));
    if (any(tile < int2(0)) || any(tile >= int2(uT.mapSide))) return float4(1.0, 1.0, 1.0, 0.0);
    int index = tile.x + tile.y * uT.mapSide;
    uint word = uC_cementWordsF[index];
    if ((word & 0xc0000000u) != 0x80000000u) word = uC_cementWordsF[uT.mapSide * uT.mapSide + index];
    if ((word & 0x80000000u) == 0u) return float4(1.0, 1.0, 1.0, 0.0);
    return u_cementArt.SampleGrad(float3(frac(at), float(word & 0xffffu)), gx, gy);
}

float raWhite(float3 rgb) { return smoothstep(0.63, 0.69, dot(rgb, float3(0.299, 0.587, 0.114))); }

// The road's whole body in a street tile: asphalt, its grey side strips and the marks painted on it; not the slab beside it.
float raBody(float4 art) {
    float lum = dot(art.rgb, float3(0.299, 0.587, 0.114));
    float yellow = smoothstep(0.08, 0.20, (min(art.r, art.g) - art.b) / max(art.r, 1e-3));
    return art.a * max(1.0 - smoothstep(0.46, 0.52, lum), max(yellow, raWhite(art.rgb)));
}

// A street lies on the concrete as one layer of asphalt (owner 12-31), side strips included: a slightly ragged edge, a lit rim towards the
// sun, and on the other side its shadow on the slab. The marks stay straight: only the edge is moved. `country`: 1 = keep the strips, for the
// join with an open road. Returns the light on `rgb`. Three readings of the art, near only.
float raLayer(float2 wp, float2 gx, float2 gy, float foot, float2 sunXY, float country, inout float3 rgb) {
    float see = saturate((2.6 - foot) / 1.2);
    float2 at = wp + see * ((float2(awNoise(wp.x, wp.y, 8.0, 221), awNoise(wp.x, wp.y, 8.0, 222)) - 0.5) * 1.8 +
                            (float2(awNoise(wp.x, wp.y, 2.0, 223), awNoise(wp.x, wp.y, 2.0, 224)) - 0.5) * 1.3);
    float2 way = dot(sunXY, sunXY) < 1e-6 ? float2(1.0, 0.0) : normalize(sunXY);
    way *= max(1.5, foot * 1.2);
    float4 mid = raTap(at, gx, gy), a = raTap(at + way, gx, gy), b = raTap(at - way, gx, gy);
    // the rim of a white mark is as grey as the slab: whatever lies at a mark is road, and has no edge
    float mark = max(max(raWhite(rgb), raWhite(mid.rgb) * mid.a), max(raWhite(a.rgb) * a.a, raWhite(b.rgb) * b.a));
    float here = max(raBody(mid), mark), was = raBody(float4(rgb, 1.0));
    float lum = dot(rgb, float3(0.299, 0.587, 0.114));
    float strip = smoothstep(0.31, 0.36, lum) * (1.0 - smoothstep(0.56, 0.60, lum)) *
                  (1.0 - smoothstep(0.08, 0.16, (max(rgb.r, max(rgb.g, rgb.b)) - rgb.b) / max(rgb.r, 1e-3)));
    float3 road = lerp(rgb, float3(0.275), max(strip, 1.0 - was) * (1.0 - country) * (1.0 - raWhite(rgb)));
    float3 slab = lerp(rgb, float3(0.59, 0.577, 0.54), was);   // the stock slab's grey where the edge draws back
    rgb = lerp(slab, road, here);
    if (see <= 0.0 || dot(sunXY, sunXY) < 1e-6) return 1.0;
    float sun = max(raBody(a), mark), lee = max(raBody(b), mark);
    float light = 1.0 + here * (0.40 * (1.0 - sun) - 0.16 * (1.0 - lee)) - (1.0 - here) * (0.50 * sun + 0.14 * lee);
    return lerp(1.0, light, see);
}

void raPaving(float2 wp, float2 gx, float2 gy, bool transition, float2 sunXY, inout float3 rgb, inout float road) {
    uint word = raTileWord(wp);
    if (transition) {
        // Transparent cutouts are black. Only the overlaid road's coverage should set the cache's asphalt flag.
        if (raEligible(word, RA_OVERLAY, wp)) road = 0.0;
    } else if (raEligible(word, RA_STREET, wp)) {
        float2 scale = float2(1, -1) * uT.cementWUPT;
        uint sides = (word >> 26) & 15u;
        float country = raCountry(word, wp, (sides & 12u) != 0u && (sides & 3u) == 0u);
        float light = raLayer(wp, gx, gy, min(length(gx), length(gy)) * uT.cementWUPT, sunXY, country, rgb);
        road = raAsphalt(rgb);
        rgb = raArt(rgb, word, wp, gx * scale, gy * scale) * light;
    }
}

// Replace the stock relief sample live so the material cache cannot blur away the grain.
MaterialDetail raGrain(float2 wp, float2 dx, float2 dy) {
    const float k = 1.0 / 16.0;
    float4 s = u_concreteDetail.SampleGrad(float3(wp * k, float(uT.roadLayer & 255)), dx * k, dy * k);
    MaterialDetail d;
    d.n = normalize(float3((s.xy - 0.5) * float2(1.1, -1.1), 1.0));
    d.roughness = 0.85;
    d.ao = 1.0;
    d.lum = clamp(1.0 + (s.w - 0.5) * 2.6, 0.6, 1.4);
    d.height = s.z;
    return d;
}
