// local_light_shadow.h -- LOCAL-LIGHTS-2: the shadow tiles of the nearest coned local lights (building searchlights).
//
// WHAT: a few coned pool lights get a 512^2 depth tile in one D16 atlas (kCols x kRows tiles). The pool producer
// (gos_terrain_lighting.cpp) picks the lights each frame and writes tile+1 into bits 4-7 of the pool record's lightType;
// the VK shadow island renders the tiles (static casters baked once per tile assignment, mechs every frame); every pool
// receiver (terrain, overlays, props, vegetation cards, mechs) samples the tile of a light that has one
// (light_pool_attenuation.hglsl lpa_localShadow).
// WHY no matrix buffer: the projection is a pure function of the pool record (position, packed aim + cone, far
// distance), so receivers rebuild it in the shader and no receiver needs a new buffer binding. lightMatrix() below and
// lpa_localShadow MUST stay in lockstep.
#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <span>
#include <vector>

namespace mc2localshadow {

inline constexpr uint32_t kCols = 4, kRows = 2, kTiles = kCols * kRows;
inline constexpr uint32_t kTileSide = 512;
inline constexpr uint32_t kAtlasW = kCols * kTileSide, kAtlasH = kRows * kTileSide;
// The lamps sit on (often inside) their building's geometry: casters closer than kNear along the aim are
// clipped so the housing does not shadow its own beam. Lockstep with lpa_localShadow.
inline constexpr float kNear = 12.0f;
inline constexpr float kFovMargin = 1.05f;

// LIGHTS-R4: lightType bit 3 = a mover's lamp (gos_terrain_lighting.h kPoolMoverLampBit; lockstep).
inline constexpr uint32_t kMoverLampBit = 1u << 3;
// Bit 2 marks a night mech lamp (gos_terrain_lighting.cpp). Its lamp sits on the mech's hull, so its near plane is set
// past the hull (kContactNear) instead of at the housing: the mech no longer shadows its own beam while everything
// beyond the hull (its arms, other mechs, buildings, trees) casts over the lamp's full reach.
inline constexpr uint32_t kContactBit = 1u << 2;
inline constexpr float kContactNear = 26.0f;   // OWNERFB-23b: a little of the hull now self-shadows the beam (was 30)
// The near plane of a tile's projection. Lockstep with lpa_localShadow.
inline constexpr float nearPlane(uint32_t packed) { return (packed & kContactBit) ? kContactNear : kNear; }

// One tile's light: the pool record fields the projection is built from. key identifies the light AND its
// projection, so a tile whose key is unchanged keeps its baked static casters.
// Mover tiles have no stable key. Night mech lamps refresh nearby prop casters each frame.
struct Tile {
    uint32_t used = 0;
    uint32_t mover = 0;
    float pos[3] = {0, 0, 0};       // MC2 world frame
    uint32_t packedType = 0;        // the pool record's lightType without the tile bits
    float farDistance = 0.0f;
    uint64_t key = 0;
};

inline void decodeAim(uint32_t packed, float out[3]) {
    float ex = static_cast<float>((packed >> 8) & 255u) * (2.0f / 255.0f) - 1.0f;
    float ey = static_cast<float>((packed >> 16) & 255u) * (2.0f / 255.0f) - 1.0f;
    float z = 1.0f - std::fabs(ex) - std::fabs(ey);
    if (z < 0.0f) {
        const float ox = ex, oy = ey;
        ex = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
        ey = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
    }
    const float l = std::sqrt(ex * ex + ey * ey + z * z);
    out[0] = ex / l; out[1] = ey / l; out[2] = z / l;
}

inline float tanHalf(uint32_t packed) {
    const float c = static_cast<float>(packed >> 24) * (1.0f / 255.0f);
    const float cc = c > 1e-3f ? c : 1e-3f;
    const float s2 = 1.0f - c * c;
    return std::sqrt(s2 > 1e-6f ? s2 : 1e-6f) / cc * kFovMargin;
}

// World (MC2 frame) -> clip of one tile, column-major (GL_FALSE upload, GLSL mat4 * vec4).
// clip = (x/t, y/t, A z + B, z) in the light's (right, up, forward) basis; depth A + B/z is in [0,1] over [kNear, far].
inline void lightMatrix(const Tile& tile, float m[16]) {
    float f[3];
    decodeAim(tile.packedType, f);
    float up[3] = {0.0f, 0.0f, 1.0f};
    if (std::fabs(f[2]) >= 0.95f) { up[0] = 1.0f; up[2] = 0.0f; }
    float r[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    r[0] /= rl; r[1] /= rl; r[2] /= rl;
    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const float t = tanHalf(tile.packedType);
    const float N = nearPlane(tile.packedType);
    const float F = tile.farDistance > N + 1.0f ? tile.farDistance : N + 1.0f;
    const float A = F / (F - N), B = -F * N / (F - N);
    const float* p = tile.pos;
    const float dr = r[0] * p[0] + r[1] * p[1] + r[2] * p[2];
    const float du = u[0] * p[0] + u[1] * p[1] + u[2] * p[2];
    const float df = f[0] * p[0] + f[1] * p[1] + f[2] * p[2];
    const float rows[4][4] = {
        {r[0] / t, r[1] / t, r[2] / t, -dr / t},
        {u[0] / t, u[1] / t, u[2] / t, -du / t},
        {A * f[0], A * f[1], A * f[2], -A * df + B},
        {f[0], f[1], f[2], -df}};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) m[c * 4 + row] = rows[row][c];
}

// ---- tile assignment (the pool producer selects; the shadow island reads) ----
inline Tile g_tiles[kTiles];

inline const Tile* currentTiles(uint32_t* count) {
    if (count) *count = kTiles;
    return g_tiles;
}

inline uint64_t tileKey(const float pos[3], uint32_t packed, float farDistance) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    for (int a = 0; a < 3; ++a) mix(static_cast<uint64_t>(static_cast<int64_t>(std::lround(pos[a] * 4.0f))));
    mix(packed & ~0xF0u);
    mix(static_cast<uint64_t>(std::lround(farDistance)));
    return h ? h : 1;
}

// Mover (mech) lamps hold at most half the tiles while static lamps want them: a squad's lamps near the camera would
// otherwise push every building lamp out of the atlas.
inline constexpr uint32_t kMaxMoverTiles = kTiles / 2;
// A mover lamp keeps last frame's tile when it is this close (MC2 units) to that tile's lamp: its tile then re-bakes only
// when it has moved past kContactRebakeMove (vulkan_shadow_island_live.cpp), not every time the movers reshuffle.
inline constexpr float kMoverStick = 8.0f;
// A night mech lamp's tile re-bakes its static casters once the lamp has moved this far (MC2 units) or its aim, cone or reach
// changed. The receivers' depth bias (lpa_localShadow: 3 + 0.06 z) covers the stale lamp offset in between.
inline constexpr float kContactRebakeMove = 0.5f;

// Picks up to kTiles coned pool lights nearest the camera (MC2 XY), at most kMaxMoverTiles of them mover lamps while static
// lamps fill the rest, keeps static lights in the tiles they held last frame (so its baked static casters stay valid) and
// mover lamps in the tile of their lamp's last position, and writes tile+1 into bits 4-7 of the chosen records. `enabled`
// false clears every tile (no record then carries a tile). Light = gos_terrain_lighting::GpuTerrainLight.
template <class Light>
inline void selectTiles(std::span<Light> lights, float camX, float camY, bool enabled) {
    const uint32_t count = static_cast<uint32_t>(lights.size());
    struct Cand { uint32_t index; float d2; uint64_t key; int tile; };
    Cand stat[kTiles], mov[kTiles];
    uint32_t nStat = 0, nMov = 0;
    const auto offer = [](Cand* list, uint32_t& n, const Cand& c) {
        if (n < kTiles) { list[n++] = c; return; }
        uint32_t worst = 0;
        for (uint32_t k = 1; k < n; ++k) if (list[k].d2 > list[worst].d2) worst = k;
        if (c.d2 < list[worst].d2) list[worst] = c;
    };
    if (enabled) {
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t lt = lights[i].lightType;
            if ((lt & 0xFu) == 0u || (lt >> 24) == 0u || lights[i]._pad1 > 0.5f) continue;
            const float dx = lights[i].position[0] - camX, dy = lights[i].position[1] - camY;
            const Cand c{i, dx * dx + dy * dy, 0, -1};
            if ((lt & kMoverLampBit) != 0u) offer(mov, nMov, c); else offer(stat, nStat, c);
        }
    }
    // The fair share: movers take up to half, or more when too few static lamps are near; the nearest of each class win.
    const auto byDistance = [](const Cand& a, const Cand& b) { return a.d2 < b.d2; };
    std::sort(stat, stat + nStat, byDistance);
    std::sort(mov, mov + nMov, byDistance);
    const uint32_t movTake = std::min(nMov, std::max(kMaxMoverTiles, kTiles - std::min(nStat, kTiles)));
    const uint32_t statTake = std::min(nStat, kTiles - movTake);
    Cand best[kTiles];
    uint32_t nBest = 0;
    for (uint32_t k = 0; k < statTake; ++k) best[nBest++] = stat[k];
    for (uint32_t k = 0; k < movTake; ++k) best[nBest++] = mov[k];
    bool kept[kTiles] = {};
    for (uint32_t k = 0; k < nBest; ++k) {
        const Light& L = lights[best[k].index];
        // A mover lamp has no stable key because it moves every frame.
        if ((L.lightType & kMoverLampBit) != 0u) continue;
        best[k].key = tileKey(L.position, L.lightType, L.farDistance);
        for (uint32_t t = 0; t < kTiles; ++t)
            if (!kept[t] && g_tiles[t].used && !g_tiles[t].mover && g_tiles[t].key == best[k].key) { best[k].tile = static_cast<int>(t); kept[t] = true; break; }
    }
    for (uint32_t k = 0; k < nBest; ++k) {
        const Light& L = lights[best[k].index];
        if ((L.lightType & kMoverLampBit) == 0u) continue;
        int nearest = -1;
        float nearestD2 = kMoverStick * kMoverStick;
        for (uint32_t t = 0; t < kTiles; ++t) {
            if (kept[t] || !g_tiles[t].used || !g_tiles[t].mover) continue;
            const float dx = g_tiles[t].pos[0] - L.position[0], dy = g_tiles[t].pos[1] - L.position[1], dz = g_tiles[t].pos[2] - L.position[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < nearestD2) { nearestD2 = d2; nearest = static_cast<int>(t); }
        }
        if (nearest < 0) continue;
        Tile& T = g_tiles[nearest];
        T.pos[0] = L.position[0]; T.pos[1] = L.position[1]; T.pos[2] = L.position[2];
        T.packedType = L.lightType & ~0xF0u;
        T.farDistance = L.farDistance;
        best[k].tile = nearest;
        kept[nearest] = true;
    }
    for (uint32_t k = 0; k < nBest; ++k) {
        if (best[k].tile >= 0) continue;
        for (uint32_t t = 0; t < kTiles; ++t) {
            if (kept[t]) continue;
            const Light& L = lights[best[k].index];
            Tile& T = g_tiles[t];
            T.used = 1;
            T.mover = (L.lightType & kMoverLampBit) != 0u ? 1u : 0u;
            T.pos[0] = L.position[0]; T.pos[1] = L.position[1]; T.pos[2] = L.position[2];
            T.packedType = L.lightType & ~0xF0u;
            T.farDistance = L.farDistance;
            T.key = best[k].key;
            best[k].tile = static_cast<int>(t);
            kept[t] = true;
            break;
        }
    }
    for (uint32_t t = 0; t < kTiles; ++t) if (!kept[t]) g_tiles[t].used = 0;
    for (uint32_t k = 0; k < nBest; ++k)
        if (best[k].tile >= 0)
            lights[best[k].index].lightType = (lights[best[k].index].lightType & ~0xF0u) | ((static_cast<uint32_t>(best[k].tile) + 1u) << 4);
}

// A night mech lamp's tile keeps the caster list it picked while its lamp stays within this distance (MC2 units) of where it
// picked: the list is picked with this much extra reach, so it holds every caster the lamp can reach from anywhere in between.
inline constexpr float kCasterCacheMove = 16.0f;

// The static casters that can shadow tile `T`: within its reach (plus `margin`) and not behind its aim, grouped by type id
// (indices into `leaves`). Leaf = GpuStaticPropInstance (modelMatrix in the Stuff frame, typeID).
template <class Leaf>
inline void pickTileCasters(const std::vector<Leaf>& leaves, const Tile& T, std::vector<uint32_t>& pick, float margin = 0.0f) {
    float aim[3];
    decodeAim(T.packedType, aim);
    const float reach = T.farDistance + 40.0f + margin;
    pick.clear();
    for (uint32_t i = 0; i < leaves.size(); ++i) {
        const float* m = leaves[i].modelMatrix;
        const float d[3] = {-m[3] - T.pos[0], m[11] - T.pos[1], m[7] - T.pos[2]};   // Stuff -> MC2 (-x, z, y)
        if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > reach * reach) continue;
        if (d[0] * aim[0] + d[1] * aim[1] + d[2] * aim[2] < -40.0f - margin) continue;
        pick.push_back(i);
    }
    std::sort(pick.begin(), pick.end(), [&](uint32_t a, uint32_t b) { return leaves[a].typeID < leaves[b].typeID; });
}

} // namespace mc2localshadow
