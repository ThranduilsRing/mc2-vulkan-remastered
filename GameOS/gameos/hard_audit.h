// The audit of the hard-ground field: it equals what is drawn, and every difference to the CPU coverage has a name.
// Pure and std only, so the doctest tier covers it; the engine side (words, art, coverage, worn table) is in hard_field_game.cpp.
#ifndef MC2_HARD_AUDIT_H
#define MC2_HARD_AUDIT_H

#include "hard_field.h"
#include "hard_sources.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace mc2hard::audit {

// The values of gos_terrain_indirect::RoadOwnerKind, checked there by static_assert.
constexpr uint8_t kOwnerGroundSlab = 1, kOwnerGroundRoad = 2, kOwnerSidecar = 3, kOwnerOverlayPass = 4, kOwnerUnresolved = 5;
constexpr uint8_t kKindSoft = 4;   // terrain::FieldKind::Soft

// What the bake inputs and the words say about one tile, derived afresh from them and not from the field's records.
struct Tile {
    SlabSource slabSource = SlabSource::None;
    bool maskOffTransition = false;   // a transition word without own alpha while the transition mask is off
    uint8_t roadOwner = 0;
    RoadSource roadSource = RoadSource::None;
    uint8_t kind = 0;
};

struct Places {
    size_t count = 0;
    float x[5] = {}, y[5] = {};
    void add(float wx, float wy) {
        if (count < 5) { x[count] = wx; y[count] = wy; }
        ++count;
    }
};

struct Input {
    const Field* field = nullptr;
    int side = 0;          // tiles a side
    float halfMap = 0.0f;  // wu
    const std::vector<uint8_t>* level[2] = {};   // side * 32 squared, the sources' levels of each plane
    const std::vector<Tile>* tiles = nullptr;
};

struct Corner { float wx, wy; bool hard; };   // a corner of the worn table: where it is and what the table says

struct Result {
    bool ok = false;
    size_t tiles = 0;
    size_t slab = 0, road = 0, uni = 0, rec = 0, farOff = 0;   // part A: differing signs, differing union, records, samples off the bound
    double maxNear = 0.0;      // the largest |stored| found outside the bounds that the independent contours give
    double maxLevelNear = 0.0; // the largest |stored| at samples whose level is 120..136
    size_t b[8] = {};          // b[0] = unexplained
    Places bAt[8];
    size_t c1 = 0, c2 = 0;
    Places cAt[2];
    size_t holes = 0;
    Places holeAt;
};

inline int sampleCount(int side) { return side * kTile; }
inline float worldX(const Input& in, int x) { return (x + 0.5f) * kSampleWu - in.halfMap; }
inline float worldY(const Input& in, int y) { return in.halfMap - (y + 0.5f) * kSampleWu; }

// The byte the field holds for sample (x, y) of a plane; 128 and up is inside.
inline uint8_t storedByte(const Field& f, int plane, int x, int y) {
    const uint32_t index = f.records[size_t(2) * (size_t(y >> 5) * f.side + (x >> 5)) + plane] & kIndexMask;
    if (index == 0) return 0;
    if (index == 1) return 255;
    return f.blocks[size_t(index - 2) * kBlockBytes + size_t((y & 31) + 1) * kBlockSide + size_t((x & 31) + 1)];
}

inline bool drawnAt(const Input& in, int x, int y) {
    const size_t i = size_t(y) * sampleCount(in.side) + x;
    const Tile& t = (*in.tiles)[size_t(y >> 5) * in.side + (x >> 5)];
    return (*in.level[0])[i] >= 128 || ((*in.level[1])[i] >= 128 && t.kind != kKindSoft);
}

inline uint32_t expectedRecordBits(const Tile& t, int plane, int inside) {
    uint32_t source = 0, kind = 0, owner = 0;
    if (plane == 0) {
        source = static_cast<uint32_t>(t.slabSource);
        owner = t.slabSource != SlabSource::None ? 1u : 0u;
    } else {
        source = static_cast<uint32_t>(t.roadSource);
        kind = t.roadSource != RoadSource::None ? t.kind : 0u;
        owner = t.roadOwner == kOwnerGroundRoad ? 1u : t.roadOwner == kOwnerOverlayPass ? 2u : t.roadOwner == kOwnerSidecar ? 3u : 0u;
    }
    const uint32_t share = static_cast<uint32_t>((inside + 32) / 64);
    return (std::max<uint32_t>(share, inside ? 1u : 0u) << 14) | (source << 19) | (kind << 22) | (owner << 25);
}

// Which named difference explains a sample where the CPU coverage and the drawing disagree. Only a replay that turns the
// drawn answer into the CPU's answer assigns a class; sidecars, missing art and unresolved draws are named by what they
// are and stay unverified. boxSum is the number of drawn samples in the 3 x 3 around it; ruleHard is the coverage's own
// cement-word (corner) rule at the sample: B1 and B2 need it to turn the drawn answer into the CPU's.
inline int classifyB(const Tile& t, bool cpu, bool drawn, uint8_t slabLevel, uint8_t roadLevel, int boxSum, bool ruleHard) {
    const bool roadDraws = roadLevel >= 128 && t.kind != kKindSoft;
    const bool replayed = ruleHard || roadDraws, slabDrawn = slabLevel >= 128;
    if (t.slabSource == SlabSource::CookedCorner && replayed == cpu && ruleHard != slabDrawn) return 1;
    if (t.maskOffTransition && replayed == cpu && ruleHard != slabDrawn) return 2;
    if (t.roadOwner == kOwnerSidecar) return 3;
    if (t.roadSource == RoadSource::NoImage) return 4;
    if (t.roadOwner == kOwnerUnresolved) return 5;
    if (t.kind == kKindSoft && cpu && !drawn && (slabLevel >= 128 || roadLevel >= 128)) return 6;
    if (t.roadOwner == kOwnerGroundSlab && t.slabSource == SlabSource::None && cpu && !drawn) return 6;
    const auto closeTo = [](uint8_t l) { return l >= 96 && l <= 160; };
    if ((closeTo(slabLevel) || (closeTo(roadLevel) && t.kind != kKindSoft)) && (boxSum * 2 > 9) == cpu && cpu != drawn) return 7;
    return 0;
}

// Drawn hard ground within `reach` samples on both of two opposite sides.
inline bool flanked(const Input& in, int x, int y, int reach) {
    const int n = sampleCount(in.side);
    const auto seen = [&](int dx, int dy) {
        for (int k = 1; k <= reach; ++k) {
            const int px = x + dx * k, py = y + dy * k;
            if (px < 0 || py < 0 || px >= n || py >= n) return false;
            if (drawnAt(in, px, py)) return true;
        }
        return false;
    };
    return (seen(-1, 0) && seen(1, 0)) || (seen(0, -1) && seen(0, 1));
}

// One plane's stored distances against the contours of its own levels, found again by brute force: a mixed cell is a lower
// bound (the contour lies in it), the nearest opposite sample an upper bound (the contour lies between).
inline void checkPlane(const Input& in, int plane, Result& r) {
    const int n = sampleCount(in.side), N = n + 1;   // cells run -1..n-1: the map's rim is outside
    const std::vector<uint8_t>& lv = *in.level[plane];
    const auto L = [&](int x, int y) { return x >= 0 && y >= 0 && x < n && y < n && lv[size_t(y) * n + x] >= 128; };
    const auto mixedAt = [&](int cx, int cy) {
        const bool a = L(cx, cy), b = L(cx + 1, cy), c = L(cx, cy + 1), d = L(cx + 1, cy + 1);
        return !(a == b && b == c && c == d);
    };
    std::vector<int32_t> sat(size_t(N) * N, 0);   // mixed cells above and left of each cell, cell (cx, cy) at [cy + 1][cx + 1]
    const auto S = [&](int cx, int cy) -> int32_t { return cx < -1 || cy < -1 ? 0 : sat[size_t(cy + 1) * N + cx + 1]; };
    for (int cy = -1; cy < n; ++cy)
        for (int cx = -1; cx < n; ++cx)
            sat[size_t(cy + 1) * N + cx + 1] = (mixedAt(cx, cy) ? 1 : 0) + S(cx - 1, cy) + S(cx, cy - 1) - S(cx - 1, cy - 1);
    constexpr int R = kSearch;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const bool inside = L(x, y);
            const uint8_t byte = storedByte(*in.field, plane, x, y);
            if ((byte >= 128) != inside) { (plane == 0 ? r.slab : r.road)++; continue; }
            const double s = std::fabs(decode(byte));
            const int x0 = std::max(-1, x - R), x1 = std::min(n - 1, x + R), y0 = std::max(-1, y - R), y1 = std::min(n - 1, y + R);
            const int32_t inWindow = S(x1, y1) - S(x0 - 1, y1) - S(x1, y0 - 1) + S(x0 - 1, y0 - 1);
            double lo = kSampleWu * kBand, hi = lo;
            if (inWindow) {
                double nearest = 1e9, opposite = 1e9;
                for (int cy = y0; cy <= y1; ++cy)
                    for (int cx = x0; cx <= x1; ++cx)
                        if (mixedAt(cx, cy)) {
                            const double dx = std::max({double(cx - x), 0.0, double(x - cx - 1)});
                            const double dy = std::max({double(cy - y), 0.0, double(y - cy - 1)});
                            nearest = std::min(nearest, std::hypot(dx, dy));
                        }
                for (int py = y - R; py <= y + R; ++py)
                    for (int px = x - R; px <= x + R; ++px)
                        if (L(px, py) != inside) opposite = std::min(opposite, std::hypot(double(px - x), double(py - y)));
                lo = std::min(lo, nearest * kSampleWu);
                hi = std::min(hi, opposite * kSampleWu);
            } else {
                lo = 31.75;   // nothing near: the byte saturates (inside tops at 31.75)
            }
            const double dev = std::max({lo - s, s - hi, 0.0});
            r.maxNear = std::max(r.maxNear, dev);
            r.farOff += dev > 1.0;
            const uint8_t l = lv[size_t(y) * n + x];
            if (l >= 120 && l <= 136) r.maxLevelNear = std::max(r.maxLevelNear, s);
        }
}

// cpuAt(wx, wy) is today's coverage > 0.5; ruleAt(row, col, u, v) its cement-word rule. Corners are the worn table's, empty when it does not apply.
template <class Cpu, class Rule>
Result run(const Input& in, Cpu cpuAt, Rule ruleAt, const std::vector<Corner>& corners) {
    Result r;
    if (!in.field || in.field->side != in.side || in.side <= 0 || in.field->records.empty() || !in.tiles || !in.level[0] || !in.level[1]) return r;
    const int n = sampleCount(in.side);
    r.tiles = size_t(in.side) * in.side;
    r.ok = r.tiles > 0;

    // Part A: records, then both planes and the union.
    for (int ty = 0; ty < in.side; ++ty)
        for (int tx = 0; tx < in.side; ++tx)
            for (int plane = 0; plane < 2; ++plane) {
                int inside = 0;
                for (int sy = 0; sy < kTile; ++sy)
                    for (int sx = 0; sx < kTile; ++sx) inside += (*in.level[plane])[size_t(ty * kTile + sy) * n + tx * kTile + sx] >= 128;
                const uint32_t rec = in.field->records[size_t(2) * (size_t(ty) * in.side + tx) + plane];
                const uint32_t want = expectedRecordBits((*in.tiles)[size_t(ty) * in.side + tx], plane, inside);
                r.rec += (rec & ~kIndexMask) != want;
            }
    checkPlane(in, 0, r);
    checkPlane(in, 1, r);

    std::vector<uint8_t> hard(size_t(n) * n, 0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const bool drawn = drawnAt(in, x, y);
            hard[size_t(y) * n + x] = drawn;
            const Tile& t = (*in.tiles)[size_t(y >> 5) * in.side + (x >> 5)];
            const bool stored = storedByte(*in.field, 0, x, y) >= 128 || (storedByte(*in.field, 1, x, y) >= 128 && t.kind != kKindSoft);
            r.uni += stored != drawn;
        }

    // Part B.
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const bool drawn = hard[size_t(y) * n + x];
            const float wx = worldX(in, x), wy = worldY(in, y);
            if (cpuAt(wx, wy) == drawn) continue;
            int box = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int px = x + dx, py = y + dy;
                    if (px >= 0 && py >= 0 && px < n && py < n) box += hard[size_t(py) * n + px];
                }
            const size_t i = size_t(y) * n + x;
            const int cls = classifyB((*in.tiles)[size_t(y >> 5) * in.side + (x >> 5)], !drawn, drawn, (*in.level[0])[i], (*in.level[1])[i], box,
                                   ruleAt(y >> 5, x >> 5, sampleCentre(x & 31), sampleCentre(y & 31)) > 0.5f);
            ++r.b[cls];
            r.bAt[cls].add(wx, wy);
        }

    // Part C.
    for (const Corner& c : corners) {
        const int x = static_cast<int>(std::floor((c.wx + in.halfMap) / kSampleWu)), y = static_cast<int>(std::floor((in.halfMap - c.wy) / kSampleWu));
        if (x < 0 || y < 0 || x >= n || y >= n || !c.hard || hard[size_t(y) * n + x]) continue;
        const int cls = flanked(in, x, y, 8) ? 0 : 1;
        (cls ? r.c2 : r.c1)++;
        r.cAt[cls].add(c.wx, c.wy);
    }

    // Part D: groups of not-drawn samples (eight-connected) that touch no map edge and are at most 32 wu wide.
    std::vector<uint8_t> seen(hard.size(), 0);
    std::vector<int32_t> stack;
    for (int y0 = 0; y0 < n; ++y0)
        for (int x0 = 0; x0 < n; ++x0) {
            if (hard[size_t(y0) * n + x0] || seen[size_t(y0) * n + x0]) continue;
            int minX = x0, maxX = x0, minY = y0, maxY = y0;
            double sx = 0, sy = 0;
            size_t cnt = 0;
            bool edge = false;
            stack.assign(1, y0 * n + x0);
            seen[size_t(y0) * n + x0] = 1;
            while (!stack.empty()) {
                const int at = stack.back();
                stack.pop_back();
                const int x = at % n, y = at / n;
                minX = std::min(minX, x); maxX = std::max(maxX, x); minY = std::min(minY, y); maxY = std::max(maxY, y);
                sx += x; sy += y; ++cnt;
                edge |= x == 0 || y == 0 || x == n - 1 || y == n - 1;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int px = x + dx, py = y + dy;
                        if (px < 0 || py < 0 || px >= n || py >= n) continue;
                        const size_t j = size_t(py) * n + px;
                        if (hard[j] || seen[j]) continue;
                        seen[j] = 1;
                        stack.push_back(py * n + px);
                    }
            }
            if (edge || maxX - minX + 1 > 8 || maxY - minY + 1 > 8) continue;
            ++r.holes;
            r.holeAt.add(worldX(in, static_cast<int>(sx / cnt)), worldY(in, static_cast<int>(sy / cnt)));
        }
    return r;
}

}  // namespace mc2hard::audit

#endif
