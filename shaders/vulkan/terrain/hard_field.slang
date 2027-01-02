// The hard-ground distance field as the card holds it (uH_hardRecords, u_hardAtlas). Included by nothing yet.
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
    uint length;
    uH_hardRecords.GetDimensions(length);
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
