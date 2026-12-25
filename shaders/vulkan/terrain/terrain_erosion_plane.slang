// TERRAIN-AMPLIFY-LAB: the stored 4 wu height detail of the map (plane of heightsFine after the flow plane: [magic][M][-][-][int16 pairs], delta in wu).
// Shared by the vertex shader (dense cliff blocks) and the terrain fragment shader. Needs heightsFine[] and uT.visualSide / uT.halfMap declared.
#ifndef MC2_TERRAIN_EROSION_PLANE_SLANG
#define MC2_TERRAIN_EROSION_PLANE_SLANG
int eroPlaneBase() { const int V = int(uT.visualSide); return 9 * V * V + (V + 2) * (V + 2) + V * V; }
bool eroVertical() { return heightsFine[eroPlaneBase() + 2] > 3.5; }   // header slot 2: bit value 4 = straight-up deltas
float mv_eroDelta(int2 c, int M, int base) {
    const int e = c.y * M + c.x;
    const uint w = asuint(heightsFine[base + 4 + (e >> 1)]);
    int v = int((w >> (16u * uint(e & 1))) & 0xFFFFu);
    v = (v ^ 0x8000) - 0x8000;
    const float u = heightsFine[base + 3];   // 0 = 1/2048 wu; a cliff sheet carries 1/512 (+-64 wu)
    return float(v) * (u > 0.0 ? u : 1.0 / 2048.0);
}
// Bilinear delta at a world XY (0 when the map has no stored detail). Vertices sit on the 4 wu grid or between, so bilinear is exact for them.
float eroDeltaBilinear(float2 w) {
    const int base = eroPlaneBase();
    if (heightsFine[base] < 0.5) return 0.0;
    const int M = int(heightsFine[base + 1]);
    const float2 fc = float2(w.x + uT.halfMap, uT.halfMap - w.y) / 4.0;
    const int2 i0 = clamp(int2(floor(fc)), int2(0), int2(M - 2));
    const float2 f = saturate(fc - float2(i0));
    return lerp(lerp(mv_eroDelta(i0, M, base), mv_eroDelta(i0 + int2(1, 0), M, base), f.x), lerp(mv_eroDelta(i0 + int2(0, 1), M, base), mv_eroDelta(i0 + int2(1, 1), M, base), f.x), f.y);
}
// 1 where the stored plane holds a value (a cliff sheet is present: the exporter never stores an exact 0 inside it), 0 outside; bilinear, so the edge is soft.
float mv_eroHas(int2 c, int M, int base) {
    const int e = c.y * M + c.x;
    const uint w = asuint(heightsFine[base + 4 + (e >> 1)]);
    return ((w >> (16u * uint(e & 1))) & 0xFFFFu) != 0u ? 1.0 : 0.0;
}
float eroPresence(float2 w) {
    const int base = eroPlaneBase();
    if (heightsFine[base] < 0.5) return 0.0;
    const int M = int(heightsFine[base + 1]);
    const float2 fc = float2(w.x + uT.halfMap, uT.halfMap - w.y) / 4.0;
    const int2 i0 = clamp(int2(floor(fc)), int2(0), int2(M - 2));
    const float2 f = saturate(fc - float2(i0));
    return lerp(lerp(mv_eroHas(i0, M, base), mv_eroHas(i0 + int2(1, 0), M, base), f.x), lerp(mv_eroHas(i0 + int2(0, 1), M, base), mv_eroHas(i0 + int2(1, 1), M, base), f.x), f.y);
}
#endif
