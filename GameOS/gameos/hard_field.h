#pragma once
// The one answer to "is this hard ground, and how far is its edge": a signed distance per sample, kept in
// 34 x 34 byte blocks per edge tile. Pure: the caller supplies the levels, nothing here reads the game.
#include "../../code/save_archive.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

namespace mc2hard {

constexpr int kSlab = 0;
constexpr int kRoad = 1;
constexpr int kTile = 32;                    // samples a tile side
constexpr float kSampleWu = 4.0f;
constexpr float kTileWu = kTile * kSampleWu;
constexpr int kBlockSide = kTile + 2;        // the tile plus a rim of one sample
constexpr int kBlockBytes = kBlockSide * kBlockSide;
constexpr int kSearch = 9;                   // how far a block sample looks, in samples
constexpr int kBand = 8;                     // saturation: 32 wu
constexpr int kWin = kTile + 2 * kSearch + 2; // 52: every sample a rim sample can see
constexpr int kWinOrigin = kSearch + 1;      // tile sample 0 sits here in the window
constexpr int kStrip = 8;                    // tiles wide a classification strip is, whatever the map
constexpr uint32_t kMaxBlocks = 12544;
constexpr uint32_t kIndexMask = 0x3FFF;

struct TileInfo { uint8_t source = 0, kind = 0, owner = 0; };

struct Field {
    int side = 0;
    bool overflow = false;
    std::vector<uint32_t> records;   // [2 * (row * side + col) + plane]
    std::vector<uint8_t> blocks;     // block index i >= 2 starts at (i - 2) * kBlockBytes
    size_t peakScratchBytes = 0;
    std::vector<uint32_t> freeBlocks;     // block indices (>= 2) inside `blocks` that no record uses, ascending
    std::vector<uint32_t> changedBlocks;  // block indices whose bytes the last rebuildTiles wrote
    uint64_t version = 0;                 // from nextVersion(): raised by every build and rebuild
    uint32_t realBlocks() const { return static_cast<uint32_t>(blocks.size() / kBlockBytes); }
    uint32_t liveBlocks() const { return realBlocks() - static_cast<uint32_t>(freeBlocks.size()); }
};

// One counter for the whole process, so a field built for the next mission never repeats a version of the last.
inline uint64_t nextVersion() {
    static std::atomic<uint64_t> counter{0};
    return ++counter;
}

inline float decode(uint8_t b) { return (b - 128) * 0.25f; }

// One window of levels around a tile and what the distance needs from it; a fixed size whatever the map.
struct Workspace {
    uint8_t lv[kWin * kWin];
    uint8_t mixed[(kWin - 1) * (kWin - 1)];  // cell whose four corners are not all one sign
    uint8_t corner[kWin * kWin];             // sample that is a corner of a mixed cell
    int32_t toCorner[kWin * kWin];           // squared samples to the nearest such corner
    float dist[kBlockBytes];
    bool anyMixed = false;                   // the window holds both signs
    bool transformed = false;                // the distance transform has run on it (its stack arrays were live)
};

// Stack arrays of the distance transform (edt1d: v, z; edt2d: f, d), live beside the Workspace.
constexpr size_t kTransformLocals = kWin * sizeof(int) * 3 + (kWin + 1) * sizeof(float);

namespace detail {

constexpr int kFar = 1023;  // a column with no source: squared, still far past the band

// Felzenszwalb and Huttenlocher lower envelope of parabolas over one line.
inline void edt1d(const int* f, int n, int* out) {
    int v[kWin];
    float z[kWin + 1];
    int k = 0;
    v[0] = 0;
    z[0] = -1e30f;
    z[1] = 1e30f;
    for (int q = 1; q < n; ++q) {
        float s;
        for (;;) {
            s = (float(f[q] + q * q) - float(f[v[k]] + v[k] * v[k])) / float(2 * q - 2 * v[k]);
            if (s <= z[k]) --k; else break;
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e30f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q) ++k;
        out[q] = (q - v[k]) * (q - v[k]) + f[v[k]];
    }
}

// Squared distance from every window sample to the nearest source. The column pass is two sweeps, the row pass
// the envelope.
inline void edt2d(const uint8_t* src, int32_t* out) {
    int f[kWin], d[kWin];
    for (int x = 0; x < kWin; ++x) {
        int run = kFar;
        for (int y = 0; y < kWin; ++y) {
            run = src[y * kWin + x] ? 0 : std::min(run + 1, kFar);
            out[y * kWin + x] = run;
        }
        run = kFar;
        for (int y = kWin - 1; y >= 0; --y) {
            run = src[y * kWin + x] ? 0 : std::min(run + 1, kFar);
            const int m = std::min(out[y * kWin + x], run);
            out[y * kWin + x] = m * m;
        }
    }
    for (int y = 0; y < kWin; ++y) {
        for (int x = 0; x < kWin; ++x) f[x] = out[y * kWin + x];
        edt1d(f, kWin, d);
        for (int x = 0; x < kWin; ++x) out[y * kWin + x] = d[x];
    }
}

inline float pointSegment2(float px, float py, float x0, float y0, float x1, float y1) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    float t = len2 > 0.0f ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float ex = x0 + t * dx - px, ey = y0 + t * dy - py;
    return ex * ex + ey * ey;
}

// Smallest squared distance (sample units) from (px, py) to the marching-squares segments of cell (ci, cj).
// A saddle is resolved by the mean of the four levels, so the rule depends on this cell alone.
inline float cellSegments2(const Workspace& ws, int ci, int cj, float px, float py, float best) {
    static constexpr int cx[4] = {0, 1, 1, 0}, cy[4] = {0, 0, 1, 1};
    int lev[4];
    bool in[4];
    for (int k = 0; k < 4; ++k) {
        lev[k] = ws.lv[(cj + cy[k]) * kWin + ci + cx[k]];
        in[k] = lev[k] >= 128;
    }
    float sx[4], sy[4];
    bool cross[4];
    int n = 0;
    for (int s = 0; s < 4; ++s) {
        const int u = s, v = (s + 1) & 3;
        cross[s] = in[u] != in[v];
        if (!cross[s]) continue;
        ++n;
        const float t = float(128 - lev[u]) / float(lev[v] - lev[u]);
        sx[s] = ci + cx[u] + t * float(cx[v] - cx[u]);
        sy[s] = cj + cy[u] + t * float(cy[v] - cy[u]);
    }
    auto seg = [&](int a, int b) {
        best = std::min(best, pointSegment2(px, py, sx[a], sy[a], sx[b], sy[b]));
    };
    if (n == 2) {
        int a = -1, b = -1;
        for (int s = 0; s < 4; ++s) if (cross[s]) (a < 0 ? a : b) = s;
        seg(a, b);
    } else if (n == 4) {
        const bool centreIn = lev[0] + lev[1] + lev[2] + lev[3] >= 512;
        for (int k = 0; k < 4; ++k) if (in[k] != centreIn) seg((k + 3) & 3, k);
    }
    return best;
}

inline uint8_t quantise(float signedWu) {
    const long q = std::lround(128.0f + signedWu / 0.25f);
    return static_cast<uint8_t>(signedWu >= 0.0f ? std::clamp(q, 128L, 255L) : std::clamp(q, 0L, 127L));
}

template <class Level>
void fillWindow(Workspace& ws, int side, Level&& level, int plane, int tx, int ty) {
    const int n = side * kTile;
    const int x0 = tx * kTile - kWinOrigin, y0 = ty * kTile - kWinOrigin;
    const int xa = std::max(0, -x0), xb = std::min(kWin, n - x0);   // columns inside the map
    for (int y = 0; y < kWin; ++y) {
        uint8_t* row = ws.lv + y * kWin;
        const int sy = y0 + y;
        if (sy < 0 || sy >= n || xa >= xb) { std::memset(row, 0, kWin); continue; }
        if (xa > 0) std::memset(row, 0, xa);
        for (int x = xa; x < xb; ++x) row[x] = level(plane, x0 + x, sy);
        if (xb < kWin) std::memset(row + xb, 0, kWin - xb);
    }
    bool hasIn = false, hasOut = false;
    for (int i = 0; i < kWin * kWin; ++i) (ws.lv[i] >= 128 ? hasIn : hasOut) = true;
    ws.anyMixed = hasIn && hasOut;
    if (!ws.anyMixed) return;
    std::memset(ws.corner, 0, sizeof ws.corner);
    for (int y = 0; y < kWin - 1; ++y)
        for (int x = 0; x < kWin - 1; ++x) {
            const int i = y * kWin + x;
            const bool a = ws.lv[i] >= 128, b = ws.lv[i + 1] >= 128;
            const bool c = ws.lv[i + kWin] >= 128, d = ws.lv[i + kWin + 1] >= 128;
            const bool m = !(a == b && b == c && c == d);
            ws.mixed[y * (kWin - 1) + x] = m;
            if (m) ws.corner[i] = ws.corner[i + 1] = ws.corner[i + kWin] = ws.corner[i + kWin + 1] = 1;
        }
}

// Cells within the band of a sample, nearest first. A cell is a unit square between four samples, so its
// distance to a sample is the distance to its nearest corner sample: an integer squared.
struct Probe { int8_t di, dj; uint8_t d2; };
struct ProbeTable {
    Probe p[256];
    int n = 0;
    int first[kBand * kBand + 1];   // first entry with d2 >= the index
    ProbeTable() {
        for (int b = -kBand; b <= kBand; ++b)
            for (int a = -kBand; a <= kBand; ++a) {
                const int dx = a > 0 ? a : (a < -1 ? -a - 1 : 0), dy = b > 0 ? b : (b < -1 ? -b - 1 : 0);
                if (dx * dx + dy * dy < kBand * kBand) p[n++] = {int8_t(a), int8_t(b), uint8_t(dx * dx + dy * dy)};
            }
        std::stable_sort(p, p + n, [](const Probe& l, const Probe& r) { return l.d2 < r.d2; });
        for (int v = 0, i = 0; v <= kBand * kBand; ++v) {
            while (i < n && p[i].d2 < v) ++i;
            first[v] = i;
        }
    }
};

// Signed wu distance of window sample (wx, wy), + inside, saturated at 32: the smallest distance to every
// contour segment of a cell within the band, nearest cells first, stopping when no farther cell can improve.
inline float sampleDistance(const Workspace& ws, int wx, int wy) {
    static const ProbeTable table;
    const bool inside = ws.lv[wy * kWin + wx] >= 128;
    const int near2 = ws.toCorner[wy * kWin + wx];
    if (near2 >= kBand * kBand) return inside ? 32.0f : -32.0f;
    float best = float(kBand * kBand);
    for (int i = table.first[near2]; i < table.n && float(table.p[i].d2) < best; ++i) {
        const int ci = wx + table.p[i].di, cj = wy + table.p[i].dj;
        if (ws.mixed[cj * (kWin - 1) + ci]) best = cellSegments2(ws, ci, cj, float(wx), float(wy), best);
    }
    const float wu = std::sqrt(best) * kSampleWu;
    return inside ? wu : -wu;
}

// Fills the corner distances; false when the window holds one sign only and the block is uniform.
inline bool prepare(Workspace& ws) {
    if (!ws.anyMixed) return false;
    edt2d(ws.corner, ws.toCorner);
    ws.transformed = true;
    return true;
}

// A contour cell in the scanned rectangle has its farthest corner less than 6 samples from a block sample, so
// the block surely holds a non-saturated byte, without the distance transform.
inline bool certainEdge(const Workspace& ws) {
    if (!ws.anyMixed) return false;
    for (int cj = 5; cj <= 45; ++cj)
        for (int ci = 5; ci <= 45; ++ci)
            if (ws.mixed[cj * (kWin - 1) + ci]) return true;
    return false;
}

// All 34 x 34 signed distances of one tile. false: the window holds one sign only and the block is uniform.
inline bool blockDistances(Workspace& ws, float* out) {
    if (!prepare(ws)) return false;
    for (int by = 0; by < kBlockSide; ++by)
        for (int bx = 0; bx < kBlockSide; ++bx)
            out[by * kBlockSide + bx] = sampleDistance(ws, bx + kWinOrigin - 1, by + kWinOrigin - 1);
    return true;
}

// Does the block hold a byte other than 0 or 255?
inline bool hasEdgeByte(Workspace& ws) {
    if (!blockDistances(ws, ws.dist)) return false;
    for (float d : ws.dist) {
        const uint8_t b = quantise(d);
        if (b != 0 && b != 255) return true;
    }
    return false;
}

struct Seen { uint16_t in = 0, out = 0; };

// Group borders of a tile: the two 10-sample strips facing the neighbours and the middle. Static data, not scratch.
inline constexpr int kEdge[4] = {0, kSearch + 1, kTile - kSearch - 1, kTile};

// The classification strip of build(): 3 tile rows x (kStrip + 2) tiles x 2 planes, and the 3 x 3 group masks.
constexpr size_t kClassifyBytes = 3 * (kStrip + 2) * 2 * sizeof(Seen) + 9 * sizeof(uint16_t);

inline uint32_t makeRecord(uint32_t index, int inside, const TileInfo& ti) {
    assert(ti.source < 8 && ti.kind < 8 && ti.owner < 4);
    assert(index <= kIndexMask);
    const uint32_t share = static_cast<uint32_t>((inside + 32) / 64);
    return index | (std::max<uint32_t>(share, inside ? 1u : 0u) << 14) | (uint32_t(ti.source & 7) << 19) |
           (uint32_t(ti.kind & 7) << 22) | (uint32_t(ti.owner & 3) << 25);
}

inline void putLE(std::vector<uint8_t>& v, uint64_t x, int bytes) {
    for (int i = 0; i < bytes; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}

} // namespace detail

// Float distances of one tile's block (34 x 34, rim included), before quantising. Uniform window: signed 32.
template <class Level>
void blockFloat(int side, Level&& level, int plane, int tx, int ty, float* out) {
    auto ws = std::make_unique<Workspace>();
    detail::fillWindow(*ws, side, level, plane, tx, ty);
    if (!detail::blockDistances(*ws, out)) {
        const float v = ws->lv[kWinOrigin * kWin + kWinOrigin] >= 128 ? 32.0f : -32.0f;
        std::fill(out, out + kBlockBytes, v);
    }
}

template <class Level, class Info>
Field build(int side, Level&& level, Info&& info) {
    Field f;
    f.side = side;
    f.version = nextVersion();
    std::unique_ptr<Workspace> ws;  // made when the first window is read
    auto win = [&]() -> Workspace& { if (!ws) ws = std::make_unique<Workspace>(); return *ws; };
    bool staged = false;            // the quantised block is live only once the budget is passed
    auto peak = [&] {
        return detail::kClassifyBytes + (ws ? sizeof(Workspace) : 0) + (ws && ws->transformed ? kTransformLocals : 0) +
               (staged ? size_t(kBlockBytes) : 0);
    };

    // Per tile and plane, 4 bytes far below the records: which of the nine places a neighbour's window takes from
    // this tile (the tile, and the 10-sample strips and corners facing each neighbour) hold an inside / an outside
    // sample. A uniform tile whose neighbours show it nothing of the other sign has a uniform window and is never
    // read again. The tile is read in 3 x 3 groups that share one answer.
    // The map is walked in strips kStrip tiles wide; only tile rows ty-1..ty+1 of the strip and one tile to each
    // side are held, a fixed size. Tiles next to a strip are scanned again by it: about 1.25 times the reads.
    const size_t tiles = size_t(side) * side;
    detail::Seen cache[3][kStrip + 2][2];
    int x0 = 0;
    auto seenAt = [&](int tx, int ty, int plane) -> detail::Seen& { return cache[ty % 3][tx - x0 + 1][plane]; };
    uint16_t groupBits[3][3];
    for (int gy = 0; gy < 3; ++gy)
        for (int gx = 0; gx < 3; ++gx) {
            groupBits[gy][gx] = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    auto ok = [&](int d, int g) { return d < 0 ? g == 2 : d > 0 ? g == 0 : true; };
                    if (ok(dx, gx) && ok(dy, gy)) groupBits[gy][gx] |= 1 << ((dy + 1) * 3 + dx + 1);
                }
        }
    auto scanRow = [&](int ty) {
        for (int tx = std::max(0, x0 - 1); tx <= std::min(side - 1, x0 + kStrip); ++tx)
            for (int plane = 0; plane < 2; ++plane) {
                detail::Seen& s = seenAt(tx, ty, plane);
                s = {};
                for (int gy = 0; gy < 3; ++gy)
                    for (int gx = 0; gx < 3; ++gx) {
                        uint8_t mn = 255, mx = 0;
                        for (int y = detail::kEdge[gy]; y < detail::kEdge[gy + 1]; ++y)
                            for (int x = detail::kEdge[gx]; x < detail::kEdge[gx + 1]; ++x) {
                                const uint8_t v = level(plane, tx * kTile + x, ty * kTile + y);
                                mn = std::min(mn, v);
                                mx = std::max(mx, v);
                            }
                        if (mx >= 128) s.in |= groupBits[gy][gx];
                        if (mn < 128) s.out |= groupBits[gy][gx];
                    }
            }
    };
    auto loadRows = [&](int ty) {  // before visiting tile row ty
        if (ty == 0) scanRow(0);
        if (ty + 1 < side) scanRow(ty + 1);
    };
    auto clsAt = [&](int tx, int ty, int plane) -> int {   // 0 all outside, 1 all inside, 2 mixed
        const detail::Seen& s = seenAt(tx, ty, plane);
        return s.out == 0 ? 1 : s.in == 0 ? 0 : 2;
    };
    auto needsWindow = [&](int tx, int ty, int plane) {
        const int c = clsAt(tx, ty, plane);
        if (c == 2) return true;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy) continue;
                const int nx = tx + dx, ny = ty + dy;
                if (nx < 0 || ny < 0 || nx >= side || ny >= side) { if (c == 1) return true; continue; }
                const detail::Seen& n = seenAt(nx, ny, plane);
                if ((c == 1 ? n.out : n.in) & (1 << ((dy + 1) * 3 + dx + 1))) return true;
            }
        return false;
    };

    // Budget first, before any record or block is allocated. Every real block is a window, so the windows bound
    // them; only when that bound is over the budget are the blocks counted.
    uint32_t count = 0;
    for (x0 = 0; x0 < side && count <= kMaxBlocks; x0 += kStrip)
        for (int ty = 0; ty < side && count <= kMaxBlocks; ++ty) {
            loadRows(ty);
            for (int tx = x0; tx < std::min(side, x0 + kStrip); ++tx)
                for (int plane = 0; plane < 2; ++plane)
                    if (needsWindow(tx, ty, plane)) ++count;
        }
    if (count > kMaxBlocks) {
        count = 0;
        for (x0 = 0; x0 < side && count <= kMaxBlocks; x0 += kStrip)
            for (int ty = 0; ty < side && count <= kMaxBlocks; ++ty) {
                loadRows(ty);
                for (int tx = x0; tx < std::min(side, x0 + kStrip); ++tx)
                    for (int plane = 0; plane < 2; ++plane) {
                        if (!needsWindow(tx, ty, plane)) continue;
                        detail::fillWindow(win(), side, level, plane, tx, ty);
                        if (detail::certainEdge(*ws) || detail::hasEdgeByte(*ws)) ++count;
                    }
            }
        if (count > kMaxBlocks) { f.overflow = true; f.peakScratchBytes = peak(); return f; }
    }

    staged = true;
    f.records.assign(2 * tiles, 0);
    f.blocks.reserve(size_t(count) * kBlockBytes);
    uint8_t bytes[kBlockBytes];
    for (x0 = 0; x0 < side; x0 += kStrip)
    for (int ty = 0; ty < side; ++ty) {
        loadRows(ty);
        for (int tx = x0; tx < std::min(side, x0 + kStrip); ++tx)
            for (int plane = 0; plane < 2; ++plane) {
                uint32_t index;
                int inside;
                if (!needsWindow(tx, ty, plane)) {
                    index = clsAt(tx, ty, plane);
                    inside = index ? kTile * kTile : 0;
                } else {
                    detail::fillWindow(win(), side, level, plane, tx, ty);
                    inside = 0;
                    for (int y = 0; y < kTile; ++y)
                        for (int x = 0; x < kTile; ++x)
                            inside += ws->lv[(y + kWinOrigin) * kWin + x + kWinOrigin] >= 128;
                    if (!detail::blockDistances(*ws, ws->dist)) {
                        index = ws->lv[kWinOrigin * kWin + kWinOrigin] >= 128 ? 1 : 0;
                    } else {
                        bool all0 = true, all255 = true;
                        for (int i = 0; i < kBlockBytes; ++i) {
                            bytes[i] = detail::quantise(ws->dist[i]);
                            all0 &= bytes[i] == 0;
                            all255 &= bytes[i] == 255;
                        }
                        if (all0) index = 0;
                        else if (all255) index = 1;
                        else {
                            index = 2 + f.realBlocks();
                            f.blocks.insert(f.blocks.end(), bytes, bytes + kBlockBytes);
                        }
                    }
                }
                f.records[2 * (size_t(ty) * side + tx) + plane] = detail::makeRecord(index, inside, info(plane, tx, ty));
            }
    }
    f.peakScratchBytes = peak();
    return f;
}

// Recomputes the named tiles and every tile within 2 of them (a changed sample moves distances up to 32 wu, and
// the rim of a neighbour's block), reading `level` fresh. The result equals a full build of the same levels
// except for block order. The final block count is checked before the field is touched.
template <class Level, class Info>
void rebuildTiles(Field& f, std::span<const uint32_t> tiles, Level&& level, Info&& info) {
    f.changedBlocks.clear();
    if (f.records.empty()) return;  // overflowed or never built: only a full build can help
    const int side = f.side;
    std::vector<uint32_t> affected;
    for (const uint32_t t : tiles) {
        if (t >= size_t(side) * side) continue;
        const int row = static_cast<int>(t) / side, col = static_cast<int>(t) % side;
        for (int y = std::max(0, row - 2); y <= std::min(side - 1, row + 2); ++y)
            for (int x = std::max(0, col - 2); x <= std::min(side - 1, col + 2); ++x) affected.push_back(y * side + x);
    }
    std::sort(affected.begin(), affected.end());
    affected.erase(std::unique(affected.begin(), affected.end()), affected.end());

    struct Fresh { size_t rec; uint32_t kind; int inside; size_t at; };  // kind 0 / 1 uniform, 2 a block at staged[at]
    std::vector<Fresh> fresh;
    std::vector<uint8_t> staged;
    auto ws = std::make_unique<Workspace>();
    for (const uint32_t t : affected)
        for (int plane = 0; plane < 2; ++plane) {
            detail::fillWindow(*ws, side, level, plane, static_cast<int>(t) % side, static_cast<int>(t) / side);
            Fresh n{2 * size_t(t) + plane, 0, 0, staged.size()};
            for (int y = 0; y < kTile; ++y)
                for (int x = 0; x < kTile; ++x) n.inside += ws->lv[(y + kWinOrigin) * kWin + x + kWinOrigin] >= 128;
            if (!detail::blockDistances(*ws, ws->dist)) {
                n.kind = ws->lv[kWinOrigin * kWin + kWinOrigin] >= 128 ? 1 : 0;
            } else {
                staged.resize(staged.size() + kBlockBytes);
                bool all0 = true, all255 = true;
                for (int i = 0; i < kBlockBytes; ++i) {
                    const uint8_t b = staged[n.at + i] = detail::quantise(ws->dist[i]);
                    all0 &= b == 0;
                    all255 &= b == 255;
                }
                n.kind = all0 ? 0 : all255 ? 1 : 2;
                if (n.kind != 2) staged.resize(n.at);
            }
            fresh.push_back(n);
        }

    uint32_t gone = 0, gained = 0;
    for (const Fresh& n : fresh) {
        const bool had = (f.records[n.rec] & kIndexMask) >= 2;
        gone += had && n.kind != 2;
        gained += !had && n.kind == 2;
    }
    f.version = nextVersion();
    if (f.liveBlocks() - gone + gained > kMaxBlocks) {
        f.overflow = true;
        f.records.clear(); f.blocks.clear(); f.freeBlocks.clear();
        return;
    }
    for (const Fresh& n : fresh) {  // releases come first, so a tile that gains a block can take the index
        const uint32_t old = f.records[n.rec] & kIndexMask;
        if (old >= 2 && n.kind != 2) f.freeBlocks.insert(std::lower_bound(f.freeBlocks.begin(), f.freeBlocks.end(), old), old);
    }
    for (const Fresh& n : fresh) {
        uint32_t index = n.kind;
        if (n.kind == 2) {
            index = f.records[n.rec] & kIndexMask;
            bool written = false;
            if (index >= 2) {
                written = std::memcmp(f.blocks.data() + size_t(index - 2) * kBlockBytes, staged.data() + n.at, kBlockBytes) != 0;
            } else if (!f.freeBlocks.empty()) {
                index = f.freeBlocks.front();
                f.freeBlocks.erase(f.freeBlocks.begin());
                written = std::memcmp(f.blocks.data() + size_t(index - 2) * kBlockBytes, staged.data() + n.at, kBlockBytes) != 0;
            } else {
                index = 2 + f.realBlocks();
                f.blocks.resize(f.blocks.size() + kBlockBytes);
                written = true;
            }
            std::memcpy(f.blocks.data() + size_t(index - 2) * kBlockBytes, staged.data() + n.at, kBlockBytes);
            if (written) f.changedBlocks.push_back(index);
        }
        const size_t t = n.rec / 2;
        f.records[n.rec] = detail::makeRecord(index, n.inside, info(int(n.rec & 1), int(t % side), int(t / side)));
    }
    std::sort(f.changedBlocks.begin(), f.changedBlocks.end());
}

// Bilinear in the tile's own block: the rim makes that enough at a border.
inline float distanceAt(const Field& f, int plane, float wx, float wy, float halfMap) {
    const float px = wx + halfMap, py = halfMap - wy;
    const int col = static_cast<int>(std::floor(px / kTileWu)), row = static_cast<int>(std::floor(py / kTileWu));
    if (f.records.empty() || col < 0 || row < 0 || col >= f.side || row >= f.side) return -32.0f;
    const uint32_t index = f.records[size_t(2) * (size_t(row) * f.side + col) + plane] & kIndexMask;
    if (index == 0) return -32.0f;
    if (index == 1) return decode(255);
    // Block sample 1 is tile sample 0, whose centre is half a sample in from the tile edge.
    const float u = std::clamp((px - col * kTileWu) / kSampleWu - 0.5f + 1.0f, 0.0f, float(kBlockSide - 1));
    const float v = std::clamp((py - row * kTileWu) / kSampleWu - 0.5f + 1.0f, 0.0f, float(kBlockSide - 1));
    const int x0 = std::min(int(u), kBlockSide - 2), y0 = std::min(int(v), kBlockSide - 2);
    const float fx = u - x0, fy = v - y0;
    const uint8_t* b = f.blocks.data() + size_t(index - 2) * kBlockBytes;
    auto at = [&](int x, int y) { return decode(b[y * kBlockSide + x]); };
    return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) +
           (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
}

// What the card holds: one word buffer [magic, side, cells per row, valid, 2 * side * side records] and one R8 image of
// 34 x 34 cells, block index b (from 2) at cell b - 2. The image is square and sized by the highest live block index, so a
// freed low index under a surviving high one costs a cell of zeros and no record is rewritten.
constexpr uint32_t kGpuMagic = 0x48463031u;   // "HF01"
constexpr size_t kGpuByteCap = size_t(16) << 20;   // records and image together

struct GpuImage {
    std::vector<uint32_t> words{kGpuMagic, 0, 1, 0};
    std::vector<uint8_t> atlas{0};
    uint32_t cellsPerRow = 1;
    uint32_t atlasSide = 1;
    bool valid() const { return words.size() > 3 && words[3] == 1; }
};

// The pixel of sample (sx, sy) of block `index`; its 1-sample rim is the cell's first and last pixel.
inline void gpuPixel(uint32_t cellsPerRow, uint32_t index, int sx, int sy, uint32_t& px, uint32_t& py) {
    const uint32_t cell = index - 2;
    px = (cell % cellsPerRow) * kBlockSide + 1 + sx;
    py = (cell / cellsPerRow) * kBlockSide + 1 + sy;
}

// Invalid (the dummy) for an empty, overflowed or malformed field, and for one over the byte cap; decided before anything is allocated.
inline GpuImage packForGpu(const Field& f) {
    GpuImage out;
    const size_t tiles = size_t(f.side) * f.side;
    if (f.side <= 0 || f.records.size() != 2 * tiles) return out;
    uint32_t top = 1;
    for (const uint32_t r : f.records) {
        const uint32_t index = r & kIndexMask;
        if (index >= 2 && index - 2 < f.realBlocks()) top = std::max(top, index);
    }
    const uint32_t cells = std::max<uint32_t>(top - 1, 1);
    uint32_t perRow = 1;
    while (perRow * perRow < cells) ++perRow;
    const size_t side = size_t(perRow) * kBlockSide;
    if (4 * (4 + 2 * tiles) + side * side > kGpuByteCap) return out;
    out.words.assign(4 + 2 * tiles, 0);
    out.words[0] = kGpuMagic; out.words[1] = uint32_t(f.side); out.words[2] = perRow; out.words[3] = 1;
    std::copy(f.records.begin(), f.records.end(), out.words.begin() + 4);
    out.cellsPerRow = perRow;
    out.atlasSide = uint32_t(side);
    out.atlas.assign(side * side, 0);
    for (const uint32_t r : f.records) {
        const uint32_t index = r & kIndexMask;
        if (index < 2 || index - 2 >= f.realBlocks()) continue;
        uint32_t px, py;
        gpuPixel(perRow, index, -1, -1, px, py);
        const uint8_t* src = f.blocks.data() + size_t(index - 2) * kBlockBytes;
        for (int y = 0; y < kBlockSide; ++y) std::memcpy(out.atlas.data() + (py + y) * side + px, src + y * kBlockSide, kBlockSide);
    }
    return out;
}

// Independent of block order: a real block is hashed by content, its index is zeroed.
inline mc2::save::Digest digest(const Field& f) {
    mc2::save::Sha256 h;
    std::vector<uint8_t> head;
    detail::putLE(head, static_cast<uint64_t>(f.side), 8);
    h.update(head);
    for (size_t t = 0; t < size_t(f.side) * f.side; ++t)
        for (int plane = 0; plane < 2 && !f.records.empty(); ++plane) {
            uint32_t rec = f.records[2 * t + plane];
            const uint32_t index = rec & kIndexMask;
            std::vector<uint8_t> part;
            if (index >= 2) rec &= ~kIndexMask;
            detail::putLE(part, rec, 4);
            part.push_back(index == 0 ? 0 : index == 1 ? 1 : 2);
            h.update(part);
            if (index >= 2)
                h.update({f.blocks.data() + size_t(index - 2) * kBlockBytes, size_t(kBlockBytes)});
        }
    return h.finish();
}

} // namespace mc2hard
