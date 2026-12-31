// Further scanned cliffs (asset k >= 1; 0 is the headland with its analytic rectangle). Their table follows the headland's surface in
// heightsFine: [count][16 params per asset][planes]. The includer declares uT and heightsFine.
// params: 0 x0, 1 y0, 2 1/step, 3 nx, 4 ny, 5 plane offset in the table, 6 top z, 7 rim lo, 8 rim hi, 9 rim noise, 10 join length, 11 bridge.
static uint gCliffAsset = 0;

int cliffTable() { return uT._csmPad1 + 576 * 384; }
int cliffCount() { return uT._csmPad1 > 0 ? int(heightsFine[cliffTable()]) : 0; }
float cliffParam(uint k, int i) { return heightsFine[cliffTable() + 1 + 16 * int(k - 1) + i]; }

// The first further asset stands in for the headland (param 15 > .5 = its exposure): no rectangle, no asset 0.
bool headlandReplaced() {
    if (cliffCount() == 0) return false;
    return cliffParam(1, 15) > .5;
}

// plane 0 = cut distance, 1 = blend distance from the inland border, 2 = render height. Outside the grid: far outside.
float cliffPlane(uint k, int plane, float2 wp) {
    float2 q = (wp - float2(cliffParam(k, 0), cliffParam(k, 1))) * cliffParam(k, 2);
    const int nx = int(cliffParam(k, 3)), ny = int(cliffParam(k, 4));
    if (q.x < 0.0 || q.y < 0.0 || q.x >= float(nx - 1) || q.y >= float(ny - 1)) return -1e6;
    const int i = cliffTable() + int(cliffParam(k, 5)) + plane * nx * ny + int(q.x) + nx * int(q.y);
    const float2 t = frac(q);
    return lerp(lerp(heightsFine[i], heightsFine[i + 1], t.x), lerp(heightsFine[i + nx], heightsFine[i + nx + 1], t.x), t.y);
}
// The further assets whose grid reaches into this 32-unit cell (bit k - 1 = asset k), baked at load: one buffer read, so
// cliffs elsewhere cost nothing. It is a 401 x 401 raster behind the parameters.
uint cliffMaskAt(float2 wp) {
    const int n = cliffCount();
    const float2 g = (wp + 6400.0) / 32.0;
    if (n == 0 || g.x < 0.0 || g.y < 0.0 || g.x >= 401.0 || g.y >= 401.0) return 0;
    return uint(heightsFine[cliffTable() + 1 + 16 * n + int(g.x) + 401 * int(g.y)]);
}
// The asset whose grid holds this place (the grids do not overlap the headland's rectangle): no vertex data needed, so the
// headland's vertex shader stays byte for byte what it was.
uint cliffAssetAt(float2 wp) {
    for (uint m = cliffMaskAt(wp); m != 0; m &= m - 1) {
        const uint k = firstbitlow(m) + 1;
        if (cliffPlane(k, 1, wp) > -1e5) return k;
    }
    return 0;
}
bool cliffAssetsCut(float2 wp) {
    for (uint m = cliffMaskAt(wp); m != 0; m &= m - 1)
        if (cliffPlane(firstbitlow(m) + 1, 0, wp) >= 0.0) return true;
    return false;
}
