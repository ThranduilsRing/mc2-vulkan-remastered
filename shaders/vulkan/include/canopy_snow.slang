// Snow on a living tree whose foot stands on snow-coloured painted ground. u_colormap and uT are the ground's own
// (set 1, already bound for the pass). Everything is fixed to the map and the tree: no earlier frames, no pixel noise.
static const float3 kSnowAlbedo = float3(.50, .57, .69);   // linear, bluish white

// Share of snow around the foot: 3 x 3 samples 32 units apart at mip 2, each judged on its own, because painted snow is
// speckled and its mean is only grey. Snow is bright and neutral to blue; rock and concrete are darker, sand and
// limestone are warmer (red over blue).
// The map has its shadows painted in: snow in shade is dark and blue. It counts only with bright snow close by, so that
// blue-grey rock on maps without snow stays rock.
float3 snowTexel(float2 at, float mip) {
    return u_colormap.SampleLevel(float2(at.x - uT.atlasTopLeftX, uT.atlasTopLeftY - at.y) * uT.atlasOneOverWorldUnits, mip).rgb;
}
float brightSnow(float3 c) {
    float high = max(max(c.r, max(c.g, c.b)), .004), low = min(c.r, min(c.g, c.b));
    return smoothstep(.38, .52, dot(c, float3(.299, .587, .114)) + .8 * (c.b - c.r)) *
           (1. - smoothstep(.16, .28, (high - low) / high)) * (1. - smoothstep(.08, .13, (c.r - c.b) / high));
}
float shadedSnow(float3 c) {
    float high = max(max(c.r, max(c.g, c.b)), .004);
    return smoothstep(.02, .12, (c.b - c.r) / high) * smoothstep(-.01, .07, (c.b - c.g) / high) *
           smoothstep(.08, .16, dot(c, float3(.299, .587, .114)));
}
float groundSnow(float2 root) {
    if ((uT.groundRockLook & 256) != 0) {   // the ground lays its own snow on this map: the tree follows that cover
        float cover = 2. * groundSnowCover(root);
        cover += groundSnowCover(root + float2(28., 0.));
        cover += groundSnowCover(root - float2(28., 0.));
        cover += groundSnowCover(root + float2(0., 28.));
        cover += groundSnowCover(root - float2(0., 28.));
        return smoothstep(.05, .60, cover / 6.);
    }
    if (uT.colormapReady == 0) return 0.;
    float bright = 0., all = 0., near = 0.;
    [unroll] for (int k = 0; k < 9; ++k) {
        float2 step = float2(k % 3 - 1, k / 3 - 1);
        float3 c = snowTexel(root + 32. * step, 2.);
        float lit = brightSnow(c);
        bright += lit;
        all += max(lit, shadedSnow(c));
        near += brightSnow(snowTexel(root + 160. * step, 3.));
    }
    return smoothstep(.02, .40, lerp(bright, all, smoothstep(.02, .12, near / 9.)) / 9.);
}

float snowHash(int3 v) {
    uint h = uint(v.x) * 73856093u ^ uint(v.y) * 19349663u ^ uint(v.z) * 83492791u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float(h >> 24) / 255.;
}
float snowNoise(float3 p) {
    int3 i = int3(floor(p));
    float3 f = smoothstep(0., 1., p - floor(p));
    return lerp(lerp(lerp(snowHash(i), snowHash(i + int3(1, 0, 0)), f.x), lerp(snowHash(i + int3(0, 1, 0)), snowHash(i + int3(1, 1, 0)), f.x), f.y),
                lerp(lerp(snowHash(i + int3(0, 0, 1)), snowHash(i + int3(1, 0, 1)), f.x), lerp(snowHash(i + int3(0, 1, 1)), snowHash(i + 1), f.x), f.y), f.z);
}

// With the ground's own snow (whiter than the painted one): more on every tree, most of it on the crown's side away from the sun, which is also the lee side.
float leeSnow(float2 fromTrunk, float2 toSun) {
    if ((uT.groundRockLook & 256) == 0) return 0.;
    return .17 + .24 * dot(fromTrunk / max(length(fromTrunk), 1.), snowWindTo(toSun));
}

// Snow lies on what faces up; the noise breaks its edge into clumps. More snow on the ground reaches steeper faces.
float snowCover(float ground, float up, float3 rest) {
    float edge = lerp(.75, .28, ground);
    return ground * smoothstep(edge, edge + .35, up + 1.1 * (snowNoise(rest / 11.) - .5));
}
