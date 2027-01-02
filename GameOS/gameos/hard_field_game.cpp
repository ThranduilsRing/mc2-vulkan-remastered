// The game's hard-ground distance field: what each drawer draws, read from the same words and art the drawers read.
#include "hard_field_game.h"
#include "hard_sources.h"
#include "gos_terrain_indirect_internal.h"
#include "../../mclib/texture_assets.h"
#include "mc2fmt.h"
#include "texture_decode.h"
#include "terrain_field_store.h"
#include "terrain_surface_cook.h"
#include <chrono>
#include <cstdio>
#include <memory>
#include <unordered_map>

int  gos_terrain_indirect_getCementAtlasGridSide();
bool gos_terrain_indirect_isTransitionMaskReady();

namespace gos_terrain_indirect {

uint64_t HardSurfaceVersion();

mc2hard::Field g_hardField;

namespace {

// The overlay pass's fixed UV window (the bake's kOldMin/Max), the same one the coverage field samples.
constexpr float kArtMin = 0.0078125f, kArtMax = 0.9921875f;
constexpr size_t kMaxNamedTiles = 64;

HardFieldInputs g_preview;
std::vector<uint32_t> g_pending;   // tiles named by mutations since the last build
bool g_all = true;                 // a change that names no tile
bool g_valid = false;

struct Key {
    long mapSide = 0;
    int atlasW = 0, grid = 0;
    uint64_t atlasVersion = 0, kinds = 0;
    bool transition = false;
    uint64_t content = 0, surface = 0;   // owner + words; the hard-surface version
    bool stable(const Key& o) const {
        return mapSide == o.mapSide && atlasW == o.atlasW && grid == o.grid && atlasVersion == o.atlasVersion &&
               kinds == o.kinds && transition == o.transition;
    }
    bool operator==(const Key& o) const { return stable(o) && content == o.content && surface == o.surface; }
};
Key g_key;
bool g_keyValid = false;
std::vector<uint64_t> g_tileHash;   // per tile: owner, both words, kind, as of the last build
uint64_t g_edgeHash = 0;            // the words of the last vertex row and column

struct Context {
    long mapSide = 0;
    int side = 0;
    std::vector<mc2hard::TileInfo> info[2];
    std::vector<uint8_t> flat[2];   // per tile: 0 all outside, 1 all inside, 2 needs the decoder
    // A tile that needs the decoder is decoded once (32 x 32 levels) and kept: every window around it reads each sample again.
    std::vector<int32_t> slot[2];   // tile -> pool tile, -1 none yet
    std::vector<uint8_t> fresh[2];  // the pool tile answers for the tile's present words and art
    std::vector<uint8_t> pool[2];
    std::unordered_map<uint32_t, std::shared_ptr<const RenderCore::KtxImage>> art;   // tiles drawn from their own overlay art
    std::vector<std::vector<uint8_t>> layers;   // alpha of each cement atlas cell at the shader's 16 level; empty = not cut yet
};
Context g_ctx;

uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001b3ull; }

// The two word planes the drawers read: the store's, and for the road plane the bake's own until it publishes.
struct Words {
    const uint32_t* p[2] = {};
    long mapSide = 0;
    uint32_t at(int plane, long row, long col) const {
        if (plane < 0 || plane > 1 || !p[plane] || row < 0 || col < 0 || row >= mapSide || col >= mapSide) return 0;
        return p[plane][static_cast<size_t>(row) * mapSide + col];
    }
};

uint8_t hexDigit(unsigned v) { return static_cast<uint8_t>(v < 10 ? '0' + v : 'a' + v - 10); }

}  // namespace

void SetHardFieldPreview(HardFieldInputs&& inputs) { g_preview = std::move(inputs); }
void ClearHardFieldPreview() { g_preview = HardFieldInputs{}; }
void HardFieldMarkAll() { g_all = true; g_pending.clear(); }
void HardFieldMarkTile(uint32_t tile) { if (!g_all) g_pending.push_back(tile); }

const mc2hard::Field& HardField() {
    const long mapSide = Terrain::realVerticesMapSide;
    const auto* store = gos_TerrainFieldStore();
    const size_t plane = mapSide > 0 ? static_cast<size_t>(mapSide) * static_cast<size_t>(mapSide) : 0;

    Words words;
    words.mapSide = mapSide;
    const bool previewOk = g_preview.mapSide == mapSide && g_preview.owner.size() == plane && g_preview.words.size() >= 2 * plane;
    if (store && plane && store->cementWords().size() >= plane) {
        words.p[0] = store->cementWords().data();
        if (store->cementWords().size() >= 2 * plane) words.p[1] = store->cementWords().data() + plane;
        else if (previewOk) words.p[1] = g_preview.words.data() + plane;
    }
    const bool published = RoadOwnerSide() == mapSide;
    const auto ownerAt = [&](long row, long col) -> uint8_t {
        if (published) return RoadOwner(row, col);
        return g_preview.owner[static_cast<size_t>(row) * mapSide + col];
    };

    if (!Terrain::mapData || mapSide <= 1 || !words.p[0] || !(published || previewOk)) {
        if (g_keyValid || g_valid) { g_hardField = mc2hard::Field{}; g_ctx = Context{}; }
        g_keyValid = false;
        g_valid = false;
        return g_hardField;
    }

    const auto& atlas = store->cementAtlas();
    const int grid = gos_terrain_indirect_getCementAtlasGridSide();
    const bool atlasOk = grid > 0 && atlas.width > 0 && atlas.width == atlas.height && atlas.width % grid == 0 &&
                         atlas.texels.size() >= static_cast<size_t>(atlas.width) * atlas.width * 4u;
    const bool transition = gos_terrain_indirect_isTransitionMaskReady();
    const int side = static_cast<int>(mapSide - 1);
    const size_t tiles = static_cast<size_t>(side) * side;

    const bool kindsOk = mc2terrain::fieldKinds.size() == plane;
    const bool legacyKindsOk = !kindsOk && mc2terrain::roadTiles.size() == plane;
    const auto kindOf = [&](long row, long col) -> uint8_t {
        const size_t i = static_cast<size_t>(row) * mapSide + col;
        if (kindsOk) return static_cast<uint8_t>(mc2terrain::fieldKinds[i]);
        if (legacyKindsOk) return static_cast<uint8_t>(mc2terrain::roadTiles[i]);
        return 0;
    };

    Key key;
    key.mapSide = mapSide;
    key.atlasW = atlasOk ? atlas.width : 0;
    key.grid = atlasOk ? grid : 0;
    key.atlasVersion = atlas.version;
    key.transition = transition;
    key.surface = HardSurfaceVersion();
    key.kinds = kindsOk ? plane : legacyKindsOk ? plane + 1 : 0;
    uint64_t content = 0xcbf29ce484222325ull;
    for (long r = 0; r < side; ++r)
        for (long c = 0; c < side; ++c) {
            key.kinds = mix(key.kinds, kindOf(r, c));
            content = mix(content, ownerAt(r, c));
        }
    for (int p = 0; p < 2; ++p)
        for (size_t i = 0; i < plane && words.p[p]; ++i) content = mix(content, words.p[p][i]);
    key.content = content;
    if (g_keyValid && key == g_key) return g_hardField;

    // A partial rebuild is sound only when every changed tile lies in a window a mutation named.
    std::vector<uint64_t> tileHash(tiles);
    uint64_t edgeHash = 0xcbf29ce484222325ull;
    for (long r = 0; r < mapSide; ++r)
        for (long c = 0; c < mapSide; ++c) {
            uint64_t h = mix(mix(0xcbf29ce484222325ull, words.at(0, r, c)), words.at(1, r, c));
            if (r < side && c < side) tileHash[static_cast<size_t>(r) * side + c] = mix(mix(h, ownerAt(r, c)), kindOf(r, c));
            else edgeHash = mix(edgeHash, h);
        }

    const auto start = std::chrono::steady_clock::now();
    const bool fullNeeded = !g_keyValid || !g_valid || !key.stable(g_key) || g_all || g_pending.empty() ||
                            g_pending.size() > kMaxNamedTiles || g_ctx.side != side || g_ctx.mapSide != mapSide ||
                            g_tileHash.size() != tiles || g_edgeHash != edgeHash;

    const int tileSide = atlasOk ? atlas.width / grid : 0;
    const int side16 = tileSide > 0 ? mc2hard::cementLodSide(tileSide) : 1;
    if (fullNeeded) {
        g_ctx = Context{};
        g_ctx.mapSide = mapSide;
        g_ctx.side = side;
        g_ctx.info[0].assign(tiles, {});
        g_ctx.info[1].assign(tiles, {});
        g_ctx.flat[0].assign(tiles, 0);
        g_ctx.flat[1].assign(tiles, 0);
        for (int p = 0; p < 2; ++p) { g_ctx.slot[p].assign(tiles, -1); g_ctx.fresh[p].assign(tiles, 0); }
        g_ctx.layers.assign(atlasOk ? static_cast<size_t>(grid) * grid : 0, {});
    }

    const auto wordAt = [&](int pl, int row, int col) -> uint32_t { return words.at(pl, row, col); };
    const auto atlas16 = [&](int layer, int x, int y) -> double {
        if (!atlasOk || layer < 0 || static_cast<size_t>(layer) >= g_ctx.layers.size()) return 0.0;
        auto& cut = g_ctx.layers[layer];
        if (cut.empty()) {
            const int ox = (layer % grid) * tileSide, oy = (layer / grid) * tileSide;
            std::vector<uint8_t> cell(static_cast<size_t>(tileSide) * tileSide * 4u);
            for (int y2 = 0; y2 < tileSide; ++y2)
                std::memcpy(cell.data() + static_cast<size_t>(y2) * tileSide * 4u,
                            atlas.texels.data() + (static_cast<size_t>(oy + y2) * atlas.width + ox) * 4u, static_cast<size_t>(tileSide) * 4u);
            cell = mc2hard::halveToLevel(std::move(cell), tileSide, [](const std::vector<uint8_t>& px, uint32_t w, uint32_t h) {
                return mc2tex::boxDownsampleRgba8(px, w, h);
            });
            cut.resize(static_cast<size_t>(side16) * side16, 0);
            for (size_t i = 0; i < cut.size() && i * 4u + 3u < cell.size(); ++i) cut[i] = cell[i * 4u + 3u];
        }
        if (x < 0 || y < 0 || x >= side16 || y >= side16) return 0.0;
        return cut[static_cast<size_t>(y) * side16 + x];
    };

    // The overlay art of one tile at the drawer's UV window, bilinear.
    const auto art = [&](int row, int col, double u, double v) -> double {
        const auto found = g_ctx.art.find(static_cast<uint32_t>(row) * side + col);
        if (found == g_ctx.art.end()) return 0.0;
        const RenderCore::KtxImage& img = *found->second;
        const int w = img.width, h = img.height;
        const double px = (kArtMin + (kArtMax - kArtMin) * u) * w - 0.5, py = (kArtMin + (kArtMax - kArtMin) * v) * h - 0.5;
        const int x0 = static_cast<int>(std::floor(px)), y0 = static_cast<int>(std::floor(py));
        const double fx = px - x0, fy = py - y0;
        const auto tap = [&](int x, int y) -> double {
            x = std::clamp(x, 0, w - 1);
            y = std::clamp(y, 0, h - 1);
            return img.pixels[(static_cast<size_t>(y) * w + x) * 4u + 3u];
        };
        const double a = tap(x0, y0), b = tap(x0 + 1, y0), c = tap(x0, y0 + 1), d = tap(x0 + 1, y0 + 1);
        return std::clamp(std::round((a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy), 0.0, 255.0);
    };

    const auto classify = [&](uint32_t t) {
        const int row = static_cast<int>(t) / side, col = static_cast<int>(t) % side;
        mc2hard::TileInfo slab, road;
        const auto source = mc2hard::slabSource(words.at(0, row, col), transition);
        if (source != mc2hard::SlabSource::None) { slab.source = static_cast<uint8_t>(source); slab.owner = 1; }
        g_ctx.art.erase(t);
        mc2hard::RoadSource rs = mc2hard::RoadSource::None;
        switch (ownerAt(row, col)) {
        case RoadOwnerGroundRoad: rs = mc2hard::RoadSource::RoadArt; road.owner = 1; break;
        case RoadOwnerOverlayPass: rs = mc2hard::RoadSource::Decal; road.owner = 2; break;
        case RoadOwnerSidecar: rs = mc2hard::RoadSource::Sidecar; road.owner = 3; break;
        default: break;
        }
        if (rs == mc2hard::RoadSource::Decal || rs == mc2hard::RoadSource::Sidecar) {
            const MapData::WorldQuadTerrainCacheEntry* e = Terrain::mapData->getTerrainFaceCacheEntry(row, col);
            std::shared_ptr<const RenderCore::KtxImage> img;
            if (e && e->overlayHandle < static_cast<DWORD>(mc2::textures::kTextureAssetLimit)) img = mc2::textures::image(e->overlayHandle);
            const bool ok = img && img->vkFormat == 37 && img->width > 0 && img->height > 0 &&
                            img->pixels.size() >= static_cast<size_t>(img->width) * img->height * 4u;
            if (ok) g_ctx.art[t] = std::move(img);
            else rs = mc2hard::RoadSource::NoImage;
        }
        if (rs != mc2hard::RoadSource::None) { road.source = static_cast<uint8_t>(rs); road.kind = kindOf(row, col); }
        g_ctx.info[0][t] = slab;
        g_ctx.info[1][t] = road;
        g_ctx.flat[0][t] = slab.source == static_cast<uint8_t>(mc2hard::SlabSource::None) ? 0
                         : slab.source == static_cast<uint8_t>(mc2hard::SlabSource::Pure) ? 1 : 2;
        g_ctx.flat[1][t] = road.source == static_cast<uint8_t>(mc2hard::RoadSource::None) ? 0
                         : road.source == static_cast<uint8_t>(mc2hard::RoadSource::NoImage) ? 1 : 2;
        g_ctx.fresh[0][t] = g_ctx.fresh[1][t] = 0;
    };

    const auto decodeTile = [&](int pl, size_t t) -> const uint8_t* {
        if (g_ctx.slot[pl][t] < 0) {
            g_ctx.slot[pl][t] = static_cast<int32_t>(g_ctx.pool[pl].size() / (mc2hard::kTile * mc2hard::kTile));
            g_ctx.pool[pl].resize(g_ctx.pool[pl].size() + mc2hard::kTile * mc2hard::kTile);
        }
        uint8_t* out = g_ctx.pool[pl].data() + static_cast<size_t>(g_ctx.slot[pl][t]) * mc2hard::kTile * mc2hard::kTile;
        if (!g_ctx.fresh[pl][t]) {
            const int ty = static_cast<int>(t) / side, tx = static_cast<int>(t) % side;
            const auto source = static_cast<mc2hard::RoadSource>(g_ctx.info[1][t].source);
            for (int sy = 0; sy < mc2hard::kTile; ++sy)
                for (int sx = 0; sx < mc2hard::kTile; ++sx)
                    out[sy * mc2hard::kTile + sx] = pl == 0
                        ? mc2hard::slabLevel(transition, ty, tx, sx, sy, side16, wordAt, atlas16)
                        : mc2hard::roadLevel(source, ty, tx, sx, sy, side16, wordAt, atlas16, art);
            g_ctx.fresh[pl][t] = 1;
        }
        return out;
    };
    const auto level = [&](int pl, int x, int y) -> uint8_t {
        const size_t t = static_cast<size_t>(y >> 5) * side + (x >> 5);
        const uint8_t flat = g_ctx.flat[pl][t];
        if (flat != 2) return flat ? 255 : 0;
        return decodeTile(pl, t)[(y & 31) * mc2hard::kTile + (x & 31)];
    };
    const auto info = [&](int pl, int tx, int ty) -> mc2hard::TileInfo { return g_ctx.info[pl][static_cast<size_t>(ty) * side + tx]; };

    size_t rebuilt = 0;
    double classifyMs = 0;
    if (fullNeeded) {
        for (uint32_t t = 0; t < tiles; ++t) classify(t);
        classifyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        g_hardField =mc2hard::build(side, level, info);
    } else {
        std::vector<uint32_t> affected;
        for (const uint32_t t : g_pending) {
            if (t >= tiles) continue;
            const int row = static_cast<int>(t) / side, col = static_cast<int>(t) % side;
            for (int y = std::max(0, row - 2); y <= std::min(side - 1, row + 2); ++y)
                for (int x = std::max(0, col - 2); x <= std::min(side - 1, col + 2); ++x) affected.push_back(y * side + x);
        }
        std::sort(affected.begin(), affected.end());
        affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
        size_t changedOutside = 0;
        for (size_t t = 0; t < tiles; ++t)
            if (tileHash[t] != g_tileHash[t] && !std::binary_search(affected.begin(), affected.end(), static_cast<uint32_t>(t))) ++changedOutside;
        if (changedOutside) {
            HardFieldMarkAll();
            g_keyValid = false;
            return HardField();
        }
        for (const uint32_t t : affected) classify(t);
        mc2hard::rebuildTiles(g_hardField, g_pending, level, info);
        rebuilt = affected.size();
    }
    g_pending.clear();
    g_all = false;
    g_tileHash = std::move(tileHash);
    g_edgeHash = edgeHash;
    g_key = key;
    g_keyValid = true;

    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (g_hardField.overflow) {
        g_valid = false;
        mc2::fmt::print_out("HARD_FIELD: overflow blocks={}\n", g_hardField.realBlocks());
        return g_hardField;
    }
    g_valid = true;

    size_t slabTiles = 0, roadTiles = 0, roadArt = 0, decal = 0, sidecar = 0, noImage = 0, kindEmpty = 0;
    for (size_t t = 0; t < tiles; ++t) {
        slabTiles += g_ctx.info[0][t].source != 0;
        const mc2hard::TileInfo& r = g_ctx.info[1][t];
        roadTiles += r.source != 0;
        roadArt += r.source == static_cast<uint8_t>(mc2hard::RoadSource::RoadArt);
        decal += r.source == static_cast<uint8_t>(mc2hard::RoadSource::Decal);
        sidecar += r.source == static_cast<uint8_t>(mc2hard::RoadSource::Sidecar);
        noImage += r.source == static_cast<uint8_t>(mc2hard::RoadSource::NoImage);
        kindEmpty += r.kind == 0 && (r.source == static_cast<uint8_t>(mc2hard::RoadSource::RoadArt) ||
                                     r.source == static_cast<uint8_t>(mc2hard::RoadSource::Decal));
    }
    const auto digest = mc2hard::digest(g_hardField);
    char hex[17] = {};
    for (int i = 0; i < 8; ++i) { hex[2 * i] = static_cast<char>(hexDigit(digest[i] >> 4)); hex[2 * i + 1] = static_cast<char>(hexDigit(digest[i] & 15u)); }
    mc2::fmt::print_out("HARD_FIELD: tiles={} slab_tiles={} road_tiles={} blocks={} bytes={} scratch={} ms={:.2f} rebuilt={} digest={}\n",
        tiles, slabTiles, roadTiles, g_hardField.liveBlocks(),
        g_hardField.records.size() * sizeof(uint32_t) + g_hardField.blocks.size(), g_hardField.peakScratchBytes, ms, rebuilt, hex);
    if (fullNeeded)
        mc2::fmt::print_out("HARD_FIELD: road_art={} decal={} sidecar={} no_image={} art_or_decal_kind0={} classify_ms={:.2f}\n", roadArt, decal, sidecar, noImage, kindEmpty, classifyMs);
    return g_hardField;
}

HardAt hardAt(float wx, float wy) {
    HardAt h;
    h.valid = g_valid;
    if (!g_valid) return h;
    const float halfMap = static_cast<float>(Terrain::halfVerticesMapSide) * Terrain::worldUnitsPerVertex;
    const mc2hard::Field& f = g_hardField;
    const float px = wx + halfMap, py = halfMap - wy;
    const int col = static_cast<int>(std::floor(px / mc2hard::kTileWu)), row = static_cast<int>(std::floor(py / mc2hard::kTileWu));
    h.slabDistance = mc2hard::distanceAt(f, mc2hard::kSlab, wx, wy, halfMap);
    h.roadDistance = mc2hard::distanceAt(f, mc2hard::kRoad, wx, wy, halfMap);
    if (col >= 0 && row >= 0 && col < f.side && row < f.side) {
        h.slabRecord = f.records[2 * (static_cast<size_t>(row) * f.side + col) + mc2hard::kSlab];
        h.roadRecord = f.records[2 * (static_cast<size_t>(row) * f.side + col) + mc2hard::kRoad];
    }
    return h;
}

}  // namespace gos_terrain_indirect
