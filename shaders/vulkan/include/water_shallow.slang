#ifndef WATER_SHALLOW_VEIL
#define WATER_SHALLOW_VEIL

// WATER-SHALLOW-1. Opacity of the water sheet as a function of the water column under it. A flat 0.87 veiled
// everything in a 5-15 wu wade (a mech's legs, the floor) as if it stood deep ("buried", owner 2026-11-10); a thin
// column now stays clear and the full veil is reached by ~25 wu (a floor of 0.40 keeps shore shelves and the coast rim legible). The offline regression compiles this exact function.
static const float kVeilMin = 0.40;
static const float kVeilWu = 9.0;

float ws_column_veil(float thickness) {
    return lerp(kVeilMin, 1.0f, 1.0f - exp(-max(thickness, 0.0f) / kVeilWu));
}

// Shore variety 5: soft = the depth from the 128 wu height grid, depth = the true one of the fine surface. The bed drops off a shelf within one or two
// fine cells; the soft depth hides that step. Beside steep land its grid is dry, so it may never count for less than the first 34 wu of true
// water: past them hardly any light returns from the bed, and without them a deeper place shows the bed again (owner 12-22 20:43).
static const float kShelfWu = 34.0;
float ws_shelf_depth(float soft, float depth) { return max(soft, min(depth, kShelfWu)); }
// The depth that colours and dims: the true one at the edge (the sand shows through) and past 70 wu, the shelf depth in between.
float ws_colour_depth(float soft, float depth) {
    return lerp(depth, ws_shelf_depth(soft, depth), smoothstep(3.0, 26.0, depth) * (1.0 - smoothstep(48.0, 70.0, depth)));
}

#endif
