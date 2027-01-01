#pragma once
// The one answer to "is this hard ground, and how far is its edge": a signed distance per sample, kept in
// 34 x 34 byte blocks per edge tile. Pure: the caller supplies the levels, nothing here reads the game.
#include "../../code/save_archive.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace mc2hard {

constexpr int kSlab = 0;
constexpr int kRoad = 1;
constexpr int kTile = 32;                    // samples a tile side
constexpr float kSampleWu = 4.0f;
constexpr float kTileWu = kTile * kSampleWu;
constexpr int kBlockSide = kTile + 2;        // the tile plus a rim of one sample
constexpr int kBlockBytes = kBlockSide * kBlockSide;
constexpr int kSearch = 9;                   // nearest sample of the other sign, in samples
constexpr int kBand = 8;                     // saturation: 32 wu
constexpr int kWin = kTile + 2 * kSearch + 2; // 52: every sample a rim sample can see
constexpr int kWinOrigin = kSearch + 1;      // tile sample 0 sits here in the window
constexpr uint32_t kMaxBlocks = 12544;
constexpr uint32_t kIndexMask = 0x3FFF;

struct TileInfo { uint8_t source = 0, kind = 0, owner = 0; };

struct Field {
    int side = 0;
    bool overflow = false;
    std::vector<uint32_t> records;   // [2 * (row * side + col) + plane]
    std::vector<uint8_t> blocks;     // block index i >= 2 starts at (i - 2) * kBlockBytes
    size_t peakScratchBytes = 0;
    uint32_t realBlocks() const { return static_cast<uint32_t>(blocks.size() / kBlockBytes); }
};

inline float decode(uint8_t b) { return (b - 128) * 0.25f; }

// One window of levels around a tile and what the distance needs from it; a fixed size whatever the map.
struct Workspace {
    uint8_t lv[kWin * kWin];
    uint8_t mixed[(kWin - 1) * (kWin - 1)];  // cell whose four corners are not all one sign
    int32_t toIn[kWin * kWin];               // squared samples to the nearest level >= 128
    int32_t toOut[kWin * kWin];
    float dist[kBlockBytes];
    bool anyMixed = false;
};

namespace detail {

constexpr int kFar = 1023;  // a column with no source: squared, still far past the search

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

// Squared distance from every window sample to the nearest sample with (level >= 128) == wantInside.
// The column pass is two sweeps, the row pass the envelope.
inline void edt2d(const uint8_t* lv, bool wantInside, int32_t* out) {
    int f[kWin], d[kWin];
    for (int x = 0; x < kWin; ++x) {
        int run = kFar;
        for (int y = 0; y < kWin; ++y) {
            run = ((lv[y * kWin + x] >= 128) == wantInside) ? 0 : std::min(run + 1, kFar);
            out[y * kWin + x] = run;
        }
        run = kFar;
        for (int y = kWin - 1; y >= 0; --y) {
            run = ((lv[y * kWin + x] >= 128) == wantInside) ? 0 : std::min(run + 1, kFar);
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
    for (int y = 0; y < kWin; ++y)
        for (int x = 0; x < kWin; ++x) {
            const int sx = x0 + x, sy = y0 + y;
            ws.lv[y * kWin + x] = (sx < 0 || sy < 0 || sx >= n || sy >= n) ? 0 : level(plane, sx, sy);
        }
    bool hasIn = false, hasOut = false;
    for (int i = 0; i < kWin * kWin; ++i) (ws.lv[i] >= 128 ? hasIn : hasOut) = true;
    ws.anyMixed = hasIn && hasOut;
    if (!ws.anyMixed) return;
    for (int y = 0; y < kWin - 1; ++y)
        for (int x = 0; x < kWin - 1; ++x) {
            const bool a = ws.lv[y * kWin + x] >= 128, b = ws.lv[y * kWin + x + 1] >= 128;
            const bool c = ws.lv[(y + 1) * kWin + x] >= 128, d = ws.lv[(y + 1) * kWin + x + 1] >= 128;
            ws.mixed[y * (kWin - 1) + x] = !(a == b && b == c && c == d);
        }
}

// Signed wu distance of window sample (wx, wy), + inside, saturated at 32. Never more than the nearest
// sample of the other sign: the contour lies between the two.
inline float sampleDistance(const Workspace& ws, int wx, int wy) {
    const bool inside = ws.lv[wy * kWin + wx] >= 128;
    const int d2 = inside ? ws.toOut[wy * kWin + wx] : ws.toIn[wy * kWin + wx];
    if (d2 > kSearch * kSearch) return inside ? 32.0f : -32.0f;
    float best = float(std::min(kBand * kBand, d2));
    // Cells nearest first, so the bound shrinks early and the far ones are never looked at.
    for (int k = 0; float(k * k) < best; ++k)
        for (int rowSide = 0; rowSide < 2; ++rowSide) {
            const int cj = rowSide ? wy + k : wy - 1 - k;
            for (int m = 0; float(k * k + m * m) < best; ++m)
                for (int colSide = 0; colSide < 2; ++colSide) {
                    const int ci = colSide ? wx + m : wx - 1 - m;
                    if (ws.mixed[cj * (kWin - 1) + ci]) best = cellSegments2(ws, ci, cj, float(wx), float(wy), best);
                }
        }
    const float wu = std::sqrt(best) * kSampleWu;
    return inside ? wu : -wu;
}

struct Seen { uint16_t in = 0, out = 0; };

// A contour cell whose centre is within 4 samples of the block puts an opposite sample within 6 of a block
// sample, so the block surely holds an edge byte, without the distance transform.
inline bool certainEdge(const Workspace& ws) {
    if (!ws.anyMixed) return false;
    for (int cj = 5; cj <= 45; ++cj)
        for (int ci = 5; ci <= 45; ++ci)
            if (ws.mixed[cj * (kWin - 1) + ci]) return true;
    return false;
}

// Does the block hold a byte other than 0 or 255? A sample within 7 samples of the other sign surely does;
// only the ring from 7 to 9 samples needs the refined distance.
inline bool hasEdgeByte(const Workspace& ws) {
    bool ring = false;
    for (int by = 0; by < kBlockSide; ++by)
        for (int bx = 0; bx < kBlockSide; ++bx) {
            const int i = (by + kWinOrigin - 1) * kWin + bx + kWinOrigin - 1;
            const int d2 = ws.lv[i] >= 128 ? ws.toOut[i] : ws.toIn[i];
            if (d2 <= 49) return true;
            ring |= d2 <= kSearch * kSearch;
        }
    if (!ring) return false;
    for (int by = 0; by < kBlockSide; ++by)
        for (int bx = 0; bx < kBlockSide; ++bx) {
            const uint8_t b = quantise(sampleDistance(ws, bx + kWinOrigin - 1, by + kWinOrigin - 1));
            if (b != 0 && b != 255) return true;
        }
    return false;
}

// Fills toIn / toOut; false when the window holds one sign only and the block is uniform.
inline bool prepare(Workspace& ws) {
    if (!ws.anyMixed) return false;
    edt2d(ws.lv, true, ws.toIn);
    edt2d(ws.lv, false, ws.toOut);
    return true;
}

// All 34 x 34 signed distances of one tile. false: the window holds one sign only and the block is uniform.
inline bool blockDistances(Workspace& ws, float* out) {
    if (!prepare(ws)) return false;
    for (int by = 0; by < kBlockSide; ++by)
        for (int bx = 0; bx < kBlockSide; ++bx)
            out[by * kBlockSide + bx] = sampleDistance(ws, bx + kWinOrigin - 1, by + kWinOrigin - 1);
    return true;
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
    f.peakScratchBytes = sizeof(Workspace);
    auto ws = std::make_unique<Workspace>();

    // Per tile and plane, 4 bytes far below the records: which of the nine places a neighbour's window takes from
    // this tile (the tile, and the 10-sample strips and corners facing each neighbour) hold an inside / an outside
    // sample. A uniform tile whose neighbours show it nothing of the other sign has a uniform window and is never
    // read again.
    const size_t tiles = size_t(side) * side;
    std::vector<detail::Seen> seen(2 * tiles);
    uint16_t colBits[kTile], rowBits[kTile];
    for (int i = 0; i < kTile; ++i) {
        colBits[i] = rowBits[i] = 0;
        for (int a = -1; a <= 1; ++a) {
            const bool ok = a < 0 ? i >= kTile - kSearch - 1 : a > 0 ? i <= kSearch : true;
            for (int b = -1; b <= 1; ++b) if (ok) {
                colBits[i] |= 1 << ((b + 1) * 3 + a + 1);
                rowBits[i] |= 1 << ((a + 1) * 3 + b + 1);
            }
        }
    }
    for (int ty = 0; ty < side; ++ty)
        for (int tx = 0; tx < side; ++tx)
            for (int plane = 0; plane < 2; ++plane) {
                detail::Seen& s = seen[2 * (size_t(ty) * side + tx) + plane];
                for (int y = 0; y < kTile; ++y)
                    for (int x = 0; x < kTile; ++x) {
                        const uint16_t bits = colBits[x] & rowBits[y];
                        (level(plane, tx * kTile + x, ty * kTile + y) >= 128 ? s.in : s.out) |= bits;
                    }
            }
    auto clsAt = [&](int tx, int ty, int plane) -> int {   // 0 all outside, 1 all inside, 2 mixed
        const detail::Seen& s = seen[2 * (size_t(ty) * side + tx) + plane];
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
                const detail::Seen& n = seen[2 * (size_t(ny) * side + nx) + plane];
                if ((c == 1 ? n.out : n.in) & (1 << ((dy + 1) * 3 + dx + 1))) return true;
            }
        return false;
    };

    // Budget first, before any record or block is allocated. Every real block is a window, so the windows bound
    // them; only when that bound is over the budget are the blocks counted.
    uint32_t count = 0;
    for (int ty = 0; ty < side && count <= kMaxBlocks; ++ty)
        for (int tx = 0; tx < side && count <= kMaxBlocks; ++tx)
            for (int plane = 0; plane < 2; ++plane)
                if (needsWindow(tx, ty, plane)) ++count;
    if (count > kMaxBlocks) {
        count = 0;
        for (int ty = 0; ty < side && count <= kMaxBlocks; ++ty)
            for (int tx = 0; tx < side && count <= kMaxBlocks; ++tx)
                for (int plane = 0; plane < 2; ++plane) {
                    if (!needsWindow(tx, ty, plane)) continue;
                    detail::fillWindow(*ws, side, level, plane, tx, ty);
                    if (detail::certainEdge(*ws) || (detail::prepare(*ws) && detail::hasEdgeByte(*ws))) ++count;
                }
        if (count > kMaxBlocks) { f.overflow = true; return f; }
    }

    f.records.assign(2 * tiles, 0);
    f.blocks.reserve(size_t(count) * kBlockBytes);
    uint8_t bytes[kBlockBytes];
    for (int ty = 0; ty < side; ++ty)
        for (int tx = 0; tx < side; ++tx)
            for (int plane = 0; plane < 2; ++plane) {
                uint32_t index;
                int inside;
                if (!needsWindow(tx, ty, plane)) {
                    index = clsAt(tx, ty, plane);
                    inside = index ? kTile * kTile : 0;
                } else {
                    detail::fillWindow(*ws, side, level, plane, tx, ty);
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
                const uint32_t share = static_cast<uint32_t>((inside + 32) / 64);
                const TileInfo ti = info(plane, tx, ty);
                assert(ti.source < 8 && ti.kind < 8 && ti.owner < 4);
                assert(index <= kIndexMask);
                f.records[2 * (size_t(ty) * side + tx) + plane] =
                    index | (std::max<uint32_t>(share, inside ? 1u : 0u) << 14) | (uint32_t(ti.source & 7) << 19) |
                    (uint32_t(ti.kind & 7) << 22) | (uint32_t(ti.owner & 3) << 25);
            }
    return f;
}

// Bilinear in the tile's own block: the rim makes that enough at a border.
inline float distanceAt(const Field& f, int plane, float wx, float wy, float halfMap) {
    const float px = wx + halfMap, py = halfMap - wy;
    const int col = static_cast<int>(std::floor(px / kTileWu)), row = static_cast<int>(std::floor(py / kTileWu));
    if (col < 0 || row < 0 || col >= f.side || row >= f.side) return -32.0f;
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
