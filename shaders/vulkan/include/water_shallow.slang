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

#endif
