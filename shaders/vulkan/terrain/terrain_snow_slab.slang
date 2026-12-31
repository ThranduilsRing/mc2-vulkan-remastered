// Snow on paving and roads of a snow map (uT.groundRockLook bit 262144; on only with the snow look, bit 256).
// The material map's snow channel under a hard surface holds the share of the ground around it (spreadPavingSnow). On
// paving that share sets a threshold in the melt-time map: rounded bays, islands and bridges at every strength. On roads
// one smooth field of the distance to the road's edge, the snow beside and noise: a ragged bank leaning in. Where the
// road art lies comes from the road word (bits 17-20: the sides its street reaches); its paint shapes nothing.
bool mv_snowSlabOn() { return (TS_groundLook & (256 | 262144)) == (256 | 262144) && !TS_authoredMaterialsOnly; }

// The road-plane cement word of a tile (0 off the map).
uint mv_snowRoadWord(int2 tile) {
    const int plane = uT.mapSide * uT.mapSide;
    if (any(tile < int2(0)) || any(tile >= int2(uT.mapSide)) || bufLength(uC_cementWordsF) < 2 * plane) return 0u;
    return uC_cementWordsF[plane + tile.x + tile.y * uT.mapSide];
}

// How much slab or road is painted at a world place: the paving cell (solid, its art's alpha, or a transition's corner
// wedges) or the road's art, whichever covers more.
float mv_snowPaved(float2 p) {
    const float2 g = float2(p.x + uT.halfMap, uT.halfMap - p.y) / 128.0;
    const int2 tile = int2(floor(g));
    if (any(tile < int2(0)) || any(tile >= int2(uT.mapSide))) return 0.0;
    const float2 uv = frac(float2(p.x, -p.y) / uT.cementWUPT);
    const uint word = uC_cementWordsF[tile.x + tile.y * uT.mapSide];
    float paved = 0.0;
    if ((word & 0x80000000u) != 0u) {
        if ((word & 0x40000000u) == 0u) return 1.0;
        if ((word & 0x00800000u) != 0u)
            paved = u_cementArt.SampleLevel(float3(uv, float(word & 0xffffu)), 1.0).a;
        else {
            const uint cfg = ((word >> 24u) & 63u) + 1u;   // corners: 8 north-west, 4 north-east, 2 south-east, 1 south-west
            const float2 f = frac(g);
            paved = smoothstep(0.35, 0.65, lerp(lerp((cfg & 8u) != 0u ? 1.0 : 0.0, (cfg & 4u) != 0u ? 1.0 : 0.0, f.x),
                                                lerp((cfg & 1u) != 0u ? 1.0 : 0.0, (cfg & 2u) != 0u ? 1.0 : 0.0, f.x), f.y));
        }
    }
    const uint roadWord = mv_snowRoadWord(tile);
    if ((roadWord & 0x80000000u) != 0u)
        paved = max(paved, u_cementArt.SampleLevel(float3(uv, float(roadWord & 0xffffu)), 1.0).a);
    return paved;
}

// Lays the snow on the slab's colour; gives the covered share of the pixel's slab (times its concrete share) and adds it to
// materialSnow, so the snow's light and shade treat it like the snow beside it.
float mv_snowSlab(float4 materials, float concrete, inout float3 colour, inout float materialSnow) {
    const float share = materials.z;
    const float2 wind = snowWindTo(uEnv.sunDirLive.xy), across = float2(-wind.y, wind.x);
    const float2 q = float2(dot(v_worldPos.xy, wind), dot(v_worldPos.xy, across));
    const float footprint = min(length(mv_snowDx), length(mv_snowDy));
    // The melt-time map (mclib/snow_melt_map.h, 220 wu a tile): bare where a spot's time is under the share that has gone
    // here (1 - share: the walls, the wrecks, the high middle of the slab, the bare ground around; spreadPavingSnow).
    const float layer = float(uT.snowLayer + 3);
    const float2 bent = v_worldPos.xy + 16.0 * (float2(mv_snowNoise(v_worldPos.xy / 95.0 + 3.7).x, mv_snowNoise(v_worldPos.xy / 95.0 + 9.2).x) - 0.5) +
        6.0 * (float2(mv_snowNoise(v_worldPos.xy / 13.0 + 1.3).x, mv_snowNoise(v_worldPos.xy / 13.0 + 7.9).x) - 0.5);   // ragged edge
    const float4 t = u_matNormalArray.SampleGrad(float3(bent / 220.0, layer), mv_snowDx / 220.0, mv_snowDy / 220.0);
    // a second reading, turned and larger, moves the strength about so the tile does not repeat
    const float other = u_matNormalArray.SampleGrad(float3(mv_snowRot(bent, kSnowFineRot) / 690.0 + 0.37, layer),
        mv_snowRot(mv_snowDx, kSnowFineRot) / 690.0, mv_snowRot(mv_snowDy, kSnowFineRot) / 690.0).r;
    // under about an eighth gone nothing has a cause yet: no lone blots
    const float melted = saturate((1.0 - share - 0.12) / 0.88);
    const float gone = saturate(melted + 2.0 * (other - 0.5) * melted * (1.0 - melted));
    const float2 slope = (t.gb - 0.5) * 0.08;
    const float inside = (t.r - gone) / max(length(slope), 0.004);   // wu into the snow from the melt field's edge
    // The edge frays into crumbs: the snow's own height (the crust scan at 2 m) and noise of about 1 m and 15 cm, only in a
    // band of 1.5 m either side, so there is no speckle anywhere else. About 5.3 wu a metre.
    const float crust = u_matNormalArray.SampleGrad(float3(v_worldPos.xy / 11.0, float(MAT_LAYER_SNOW_CRUST)), mv_snowDx / 11.0, mv_snowDy / 11.0).a;
    const float fineFade = 1.0 - smoothstep(1.0, 2.5, footprint);
    const float band = 1.0 - smoothstep(5.0, 9.0, abs(inside));
    const float frayed = inside + band * (7.0 * (crust - 0.5) + 6.0 * (mv_snowNoise(v_worldPos.xy / 5.3).x - 0.5) +
                                          fineFade * (3.0 * (mv_snowNoise(v_worldPos.xy / 1.7 + 4.0).x - 0.5)));
    const float soft = 0.5 * footprint;
    const float lies = smoothstep(0.02, 0.14, share);
    // thin before it ends: the slab shows grey through the last metre and a half
    float paved = smoothstep(-0.7 - soft, 0.9 + soft, frayed) * lerp(0.5, 0.96, smoothstep(0.0, 8.0, inside));
    // left inside the bare places: long flat islands of thin snow, about a quarter of the ground
    const float2 bentQ = float2(dot(bent, wind), dot(bent, across));
    const float left = 0.65 * mv_snowNoise(bentQ / float2(58.0, 17.0) + 12.0).x + 0.35 * mv_snowNoise(bentQ / float2(21.0, 8.0)).x +
                       0.12 * (crust - 0.5);
    // leftover snow shows more deep inside a big bare place
    const float deep = smoothstep(6.0, 20.0, -inside);
    const float island = smoothstep(0.58 - 0.05 * deep, 0.70 - 0.05 * deep, left) *
                         lerp(0.40 + 0.12 * deep, 0.66 + 0.14 * deep, mv_snowNoise(v_worldPos.xy / 13.0 + 8.0).x);
    paved = max(paved, island) * lies;

    // The road here: the distance to the middle line of its street (from the tile's middle to each side it reaches).
    const float2 g = float2(v_worldPos.x + uT.halfMap, uT.halfMap - v_worldPos.y) / 128.0;
    const int2 tile = clamp(int2(floor(g)), int2(0), int2(uT.mapSide - 1));
    const float2 f = frac(g), at = 128.0 * f;   // x east, y south
    const uint roadWord = mv_snowRoadWord(tile);
    float dist = 1000.0;
    float2 mid = float2(64.0, 64.0);
    for (int d = 0; d < 4; ++d) {
        if ((roadWord & (0x20000u << d)) == 0u) continue;
        const float2 foot = d == 0 ? float2(64.0, clamp(at.y, 0.0, 64.0)) : d == 1 ? float2(64.0, clamp(at.y, 64.0, 128.0))
                          : d == 2 ? float2(clamp(at.x, 0.0, 64.0), 64.0) : float2(clamp(at.x, 64.0, 128.0), 64.0);
        const float from = length(at - foot);
        if (from < dist) { dist = from; mid = foot; }
    }
    const float halfWidth = 19.0;   // wu: the street's painted half width (19 to 20)
    const float onRoad = 1.0 - smoothstep(halfWidth + 5.0, halfWidth + 12.0, dist);
    float bank = 0.0, roadCover = 0.0;
    if (onRoad > 0.0) {
        const float2 out_ = (at - mid) / max(dist, 0.001);
        const float2 normal = float2(out_.x, -out_.y), along = float2(-normal.y, normal.x);
        // the snow of the ground beside: 3 to 6 m off the edge, over 9 m of road
        const float2 beside = v_worldPos.xy + normal * (halfWidth + 22.0 - dist);
        float lying = 0.0;
        for (int i = -1; i <= 1; ++i) {
            const float2 w = beside + along * (24.0 * float(i)) + normal * (i == 0 ? 8.0 : -4.0);
            lying += u_materialWeights.SampleLevel(float2(w.x - uT.atlasTopLeftX, uT.atlasTopLeftY - w.y) * uT.atlasOneOverWorldUnits, 0.0).z;
        }
        const float snowy = smoothstep(0.15, 0.55, lying / 3.0);
        // the bank takes 0.3 to 1 m of each side: it wanders slowly (8 to 20 m), frayed by 10 to 30 cm
        const float reach = snowy * (1.2 + 3.6 * smoothstep(0.25, 0.75, mv_snowNoise(v_worldPos.xy / 70.0 + 83.0).x));
        const float edge = dist - (halfWidth - reach) + 1.8 * (mv_snowNoise(v_worldPos.xy / 4.0).x - 0.5) + 1.4 * (crust - 0.5);
        bank = smoothstep(-0.5 - soft, 0.8 + soft, edge) * smoothstep(0.0, 0.2, snowy);
        // an even thin dusting over the lane, a little less in the wheel tracks
        const float track = 1.0 - smoothstep(2.0, 5.0, abs(dist - 8.0));
        const float veil = 0.44 * smoothstep(0.03, 0.45, share) * smoothstep(0.0, 0.3, snowy) * (1.0 - 0.2 * track) *
                           (0.9 + 0.2 * mv_snowNoise(v_worldPos.xy / 40.0 + 27.0).x);
        roadCover = max(0.95 * bank, veil);
    }
    float cover = lerp(paved, roadCover, onRoad);
    // A road that stops in open ground goes under the snow over its last 20 m, raggedly (bit 21: its end crosses the
    // tile; bit 22: it stops at the tile's middle -- markRoadEnds).
    float buried = 0.0;
    if ((roadWord & 0x600000u) != 0u) {
        int endSide = -1;
        for (int d = 0; d < 4; ++d) {
            const bool here = (roadWord & (0x20000u << d)) != 0u;
            if ((roadWord & 0x400000u) != 0u) {
                if ((roadWord & (0x20000u << (d ^ 1))) != 0u) endSide = d;
            } else if (here) {
                const int2 step_ = d == 0 ? int2(0, -1) : d == 1 ? int2(0, 1) : d == 2 ? int2(-1, 0) : int2(1, 0);
                if ((mv_snowRoadWord(tile + step_) & (0x20000u << (d ^ 1))) == 0u) endSide = d;
            }
        }
        if (endSide >= 0) {
            const float ragged = 24.0 * (mv_snowNoise(v_worldPos.xy / 17.0 + 71.0).x - 0.5);
            const float open_ = 128.0 * (endSide == 0 ? f.y : endSide == 1 ? 1.0 - f.y : endSide == 2 ? f.x : 1.0 - f.x);
            buried = (roadWord & 0x400000u) != 0u ? (1.0 - smoothstep(-30.0, 80.0, open_ - 64.0 + ragged)) * (1.0 - smoothstep(114.0, 128.0, open_))
                                                  : 1.0 - smoothstep(0.0, 128.0, open_ + ragged);
            // the street only: the slab beside it keeps its melted places
            buried *= 1.0 - smoothstep(27.0, 40.0, 128.0 * abs((endSide < 2 ? f.x : f.y) - 0.5) + 0.25 * ragged);
        }
    }
    // the end breaks into patches: snow from the sides and as ragged islands with a hard edge, by the melt field
    float closed = 0.0;
    if (buried > 0.0) {
        const float gained = saturate(buried * (1.0 + 0.9 * smoothstep(5.0, 19.0, dist)));
        const float spot = u_matNormalArray.SampleGrad(float3(bent / 48.0 + 0.19, layer), mv_snowDx / 48.0, mv_snowDy / 48.0).r +
                           0.16 * (crust - 0.5) + 0.3 * (mv_snowNoise(v_worldPos.xy / 7.0).x - 0.5);
        closed = smoothstep(-0.03, 0.03, 1.2 * gained - 0.1 - spot) * lies;
        cover = lerp(cover, 1.0, closed);
    }
    const float day = saturate((uEnv.sceneLight.x - 0.55) / 0.45);
    mv_snowCoverValue = 1.0;   // closed, quiet snow: no tussocks of the thin-snow field on a slab
    mv_snowEdge = float2(0.0);
    // (by night mv_snowColour keeps what it is given: give it a lifted, moonlit slab; on a road a flat one, so the snow
    // shows no paint)
    float3 white = mv_snowColour(lerp(colour, float3(0.30, 0.30, 0.31), onRoad) * float3(1.75, 1.85, 2.1), day);
    white = lerp(white, white * float3(0.80, 0.80, 0.79), onRoad * (1.0 - bank) * (1.0 - closed));   // the dusting on a road is dirtier
    // the bare slab: its own concrete, neutral grey beside blue snow, old stains; a road keeps its colour and lines
    const float bareSlab = (1.0 - onRoad) * lies;
    const float stain = 0.65 * mv_snowNoise(v_worldPos.xy / 37.0 + 5.0).x + 0.35 * mv_snowNoise(v_worldPos.xy / 9.5).x;
    const float3 grey = dot(colour, float3(0.299, 0.587, 0.114)) * float3(0.98, 1.0, 1.04);
    colour = lerp(colour, grey * (0.94 + 0.34 * stain), 0.9 * bareSlab);
    // damp beside the snow: only on some stretches, mostly on the sunny side of a place, up to 1.5 m, fading inward
    const float2 up = slope / max(length(slope), 1e-5);   // into the snow, world xy
    const float2 sun = uEnv.sunDirLive.xy / max(length(uEnv.sunDirLive.xy), 1e-4);
    const float side = dot(-up, sun);
    const float reachWet = 9.0 * saturate(2.6 * (mv_snowNoise(v_worldPos.xy / 31.0 + 19.0).x - 0.5) + 0.35 * side);
    const float wet = (1.0 - smoothstep(0.0, max(reachWet, 0.01), -inside)) * smoothstep(0.2, 2.0, reachWet) * bareSlab;
    colour *= lerp(float3(1.0), float3(0.81, 0.82, 0.85), wet);
    // the snow's edge stands a little over the slab: the flank toward the sun is light
    const float toSun = side * (1.0 - smoothstep(2.0, 5.0, footprint)) * day * bareSlab;
    white *= 1.0 + 0.14 * smoothstep(-0.4, 1.0, frayed) * (1.0 - smoothstep(2.0, 6.0, frayed)) * clamp(toSun, -0.8, 0.8);
    const float ground = materialSnow * (1.0 - concrete);
    cover *= concrete;
    // a road's painted lines keep their colour through the dusting (only the hue; the paint shapes nothing)
    const float3 hue = colour - dot(colour, float3(0.299, 0.587, 0.114));
    colour = lerp(colour, white, saturate(cover / max(1.0 - ground, 0.004)));
    colour += hue * (0.8 * onRoad * (1.0 - bank) * (1.0 - closed) * saturate(cover));
    materialSnow = ground + cover * lerp(1.0, 0.6, onRoad * (1.0 - bank) * (1.0 - closed));
    float taken = cover * smoothstep(0.4, 0.95, cover);   // how much of the concrete relief goes under
    // The slab is whole inside and ends in no line: snow lies over its painted rim and the last 1 to 3 m, raggedly, with a
    // little earth. A melted place ends by itself, rounded and ragged, never on the border's straight line: the snow
    // closes over the slab by how much of the ground around (two rings, their size wandering) is no longer slab.
    if (onRoad < 1.0) {
        const float2 p = v_worldPos.xy;   // world y is north
        const float2 uv = float2(v_worldPos.x - uT.atlasTopLeftX, uT.atlasTopLeftY - v_worldPos.y) * uT.atlasOneOverWorldUnits;
        float unpaved = 0.0;
        float2 toward = float2(0.0), dir = float2(0.9239, 0.3827);
        // the rim's width itself wanders, 0.6 to 3.5 m, so no run of it follows the border
        const float rimReach = 3.0 + 16.0 * smoothstep(0.3, 0.7, mv_snowNoise(p / 29.0 + 61.0).x);
        for (int i = 0; i < 8; ++i) {
            const float gap = 1.0 - mv_snowPaved(p + rimReach * dir);
            unpaved += gap;
            toward += gap * dir;
            dir = float2(dir.x - dir.y, dir.x + dir.y) * 0.7071068;
        }
        float spill = 0.0;
        if (unpaved > 0.0) {
            for (int i = 0; i < 8; ++i) {
                unpaved += 1.0 - mv_snowPaved(p + 0.5 * rimReach * dir);
                dir = float2(dir.x - dir.y, dir.x + dir.y) * 0.7071068;
            }
            const float open_ = unpaved / 16.0;   // about .5 on a straight border, .75 at a corner
            const float ragged = 0.6 * mv_snowNoise(p / 23.0 + 7.0).x + 0.4 * mv_snowNoise(p / 7.0).x - 0.5;
            spill = max(smoothstep(0.04, 0.14, open_ * (1.0 + 2.2 * ragged)), smoothstep(0.36, 0.48, open_ + 0.12 * ragged));
            spill *= (1.0 - onRoad) * lies;
        }
        if (spill > 0.0) {
            const float2 away = toward / max(length(toward), 1e-3) * 20.0 * uT.atlasOneOverWorldUnits * float2(1.0, -1.0);
            const float4 beyond = u_materialWeights.SampleLevel(uv + away, 0.0);
            // mostly snow; earth shows only where the ground beside has little of it
            const float earthy = 0.7 * smoothstep(0.58, 0.78, mv_snowNoise(v_worldPos.xy / 8.0 + 23.0).x + 0.45 * (0.35 - beyond.z));
            const float3 soil = u_colormap.SampleLevel(uv + 2.0 * away, 1.0).rgb;
            const float3 earth = lerp(soil, dot(soil, float3(0.299, 0.587, 0.114)) * float3(1.08, 1.0, 0.88), 0.6) *
                                 (0.7 + 0.5 * mv_snowNoise(v_worldPos.xy / 2.2).x);
            colour = lerp(colour, lerp(white, earth, earthy * 0.85), spill);
            materialSnow = lerp(materialSnow, 1.0 - earthy, spill * concrete);
            taken = lerp(taken, concrete, spill);
        }
    }
    return taken;
}
