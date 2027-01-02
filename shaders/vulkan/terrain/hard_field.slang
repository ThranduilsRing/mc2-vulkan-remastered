// The hard-ground distance field as the card holds it (uH_hardRecords, u_hardAtlas). The scene debug views 7 and 8 of the ground fragment shaders read it.
// Record words: [0] "HF01", [1] side in tiles, [2] atlas cells per row, [3] 1 valid, then per tile (row * side + col) the slab word and the road word.
// A record: block 0 all outside, 1 all inside, else the atlas cell block - 2 (34 x 34, one rim sample each side).
static const uint HF_BLOCK_MASK = 0x3fffu;
static const uint HF_SHARE_SHIFT = 14u;
static const uint HF_SOURCE_SHIFT = 19u;
static const uint HF_KIND_SHIFT = 22u;
static const uint HF_OWNER_SHIFT = 25u;

struct HardGround {
    bool valid;
    float slabDistance, roadDistance;
    uint slab, road;
};

// Signed distance in world units, + inside, saturated at 32; one linear read of the atlas.
float hfDistance(uint record, float2 tileCoord, uint perRow) {
    uint block = record & HF_BLOCK_MASK;
    if (block == 0u) return -32.0;
    if (block == 1u) return 31.75;
    uint cell = block - 2u;
    float2 pixel = float2(float(cell % perRow), float(cell / perRow)) * 34.0 + 1.0 + frac(tileCoord) * 32.0;
    uint w, h;
    u_hardAtlas.GetDimensions(w, h);
    float v = u_hardAtlas.SampleLevel(pixel / float2(float(w), float(h)), 0).x;
    return (v * 255.0 - 128.0) * 0.25;
}

HardGround hardGround(float2 worldXY) {
    HardGround g;
    g.valid = false; g.slabDistance = -32.0; g.roadDistance = -32.0; g.slab = 0u; g.road = 0u;
    uint length, stride;
    uH_hardRecords.GetDimensions(length, stride);
    if (length < 4u || uH_hardRecords[3] != 1u) return g;
    float2 tile = float2(worldXY.x + uT.halfMap, uT.halfMap - worldXY.y) / 128.0;
    uint side = uH_hardRecords[1];
    if (tile.x < 0.0 || tile.y < 0.0 || tile.x >= float(side) || tile.y >= float(side)) return g;
    uint at = 4u + 2u * (uint(tile.y) * side + uint(tile.x));
    if (at + 1u >= length) return g;
    g.valid = true;
    g.slab = uH_hardRecords[at]; g.road = uH_hardRecords[at + 1u];
    uint perRow = max(uH_hardRecords[2], 1u);
    g.slabDistance = hfDistance(g.slab, tile, perRow);
    g.roadDistance = hfDistance(g.road, tile, perRow);
    return g;
}

// Scene debug view 7 (hard bands): both planes' signed distance as bands of 4 wu, the zero lines drawn one pixel wide.
float3 hfBandsColor(HardGround g) {
    if (!g.valid) return float3(1.0, 0.0, 1.0);
    const float slabLine = max(fwidth(g.slabDistance), 1e-3);
    const float roadLine = max(fwidth(g.roadDistance), 1e-3);
    const float slabOdd = fmod(abs(floor(g.slabDistance / 4.0)), 2.0);
    const float roadOdd = fmod(abs(floor(g.roadDistance / 4.0)), 2.0);
    float3 c = float3(g.slabDistance >= 0.0 ? 0.80 : 0.22) - 0.07 * slabOdd;
    const float3 blue = g.roadDistance >= 0.0 ? float3(0.25, 0.45, 1.0) : float3(0.04, 0.08, 0.30);
    c = lerp(c, blue * (1.0 - 0.25 * roadOdd), 0.5);
    if (abs(g.roadDistance) < roadLine) c = float3(1.0, 0.9, 0.0);
    if (abs(g.slabDistance) < slabLine) c = float3(1.0);
    return c;
}

// Scene debug view 8 (hard mismatch): red where the field's slab plane disagrees with the slab the ground drew, orange for the road
// plane; the road plane is not compared on tiles the overlay pass or the sidecar draw. slabCover / roadCover are the ground's own
// coverages before the seabed, road merging and wear steps. A cache hit runs no cement block, so nothing is compared there.
float3 hfMismatchColor(HardGround g, float3 lit, float slabCover, float roadCover, bool compared) {
    if (!g.valid) return float3(1.0, 0.0, 1.0);
    float3 c = lit * 0.5;
    if (!compared) return c;
    if ((g.slabDistance >= 0.0) != (slabCover > 0.5)) return float3(1.0, 0.0, 0.0);
    const uint owner = (g.road >> HF_OWNER_SHIFT) & 3u;
    if (owner != 2u && owner != 3u && (g.roadDistance >= 0.0) != (roadCover > 0.5)) return float3(1.0, 0.5, 0.0);
    return c;
}
