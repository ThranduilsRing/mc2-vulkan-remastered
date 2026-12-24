#pragma once
// 1093 (owner 12-22): rivers flow in one direction. One flow per map vertex for the still water of narrow, long bodies (rivers, channels),
// solved for the whole river and never guessed from the local shore (the line field of 12-18 did that and was taken out): a stream with the
// banks as walls, in at the upstream end, out at the downstream end (Laplace potential, Dirichlet at the ends, no flow through a bank).
// Upstream is the end with the higher land round it; into a lake or the sea is always downstream. Pure: the same map gives the same field.
// The water shader reads vx, vy (world wu per second) from the plane after the open-sea field (shaders/vulkan/include/river_flow.slang).
#include "open_water.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace mc2::riverflow {

constexpr int kCellWu = openwater::kCellWu;
constexpr int kNarrowWu = 400;        // water whose widest local distance to land (within 3 vertices) is up to this is a river: up to ~770 wu (150 m) across the stock rivers, which are 4 to 6 vertices wide
constexpr int kGapCells = 3;          // a ford or a bridge of up to this many land vertices joins two pieces of one river
constexpr int kMinLengthWu = 768;     // a stream is at least 6 vertices from end to end (much longer than wide)
// Which narrow water is a stream (1217): bays, inlets and channels between a lake and its islands are narrow too, and stay still.
constexpr float kStreamLong = 8.0f;        // water that comes in from outside the map is a stream when it is 8 times as long as it is wide
constexpr float kStreamWidthWu = 900.0f;   // ... or a part of a water body that is this long and, on average, no wider than this
constexpr float kStreamMinWidthWu = 200.0f;   // a strip one vertex wide is a scar of the height grid, no river
constexpr int kMaxTerminals = 8;
constexpr float kWuPerM = 5.0f;       // 1 wu = 0.2 m
constexpr float kSlowMs = 1.0f, kFastMs = 2.0f, kRefWidthWu = 600.0f;   // 1 to 2 m/s in the middle, faster where narrow (the stock rivers, 500 to 770 wu across, sat on the old 0.5 floor: too slow to see)
constexpr int kFadeWu = 512;          // the flow dies away over this run into a lake or the sea

struct River {
    int cells = 0;          // vertices of the stream, bridges included
    int source = -1;        // a vertex of the upstream end
    int sink = -1;          // a vertex of the (first) downstream end
    float lengthWu = 0;     // longest way through the stream
    bool intoWater = false; // the downstream end is a lake or the sea
};

struct Field {
    std::vector<float> vx, vy;    // world wu per second (x east, y north), 0 off the rivers; side * side like the heights
    std::vector<float> ux, uy;    // unit direction, 0 off the rivers
    std::vector<float> phi;       // the potential, 1 at the upstream ends to 0 at the downstream ones, 0 off the rivers
    std::vector<int> river;       // river id per vertex, -1 none
    std::vector<char> bridge;     // 1: a land vertex of a ford or bridge gap that the stream passes
    std::vector<River> rivers;
};

// reverse: [Water] RiverReverse = 1 in a map's .fit turns every river that has no lake or sea at one end the other way round.
inline Field build(std::span<const float> heights, int side, float waterLevel, const openwater::Field& open, bool reverse = false) {
    Field out;
    if (side < 2 || heights.size() < static_cast<size_t>(side) * side) return out;
    const size_t n = static_cast<size_t>(side) * side;
    out.vx.assign(n, 0.0f); out.vy.assign(n, 0.0f); out.ux.assign(n, 0.0f); out.uy.assign(n, 0.0f); out.phi.assign(n, 0.0f);
    out.river.assign(n, -1); out.bridge.assign(n, 0);
    constexpr int kFar = 1 << 30;
    auto wet = [&](size_t i) { return heights[i] < waterLevel; };
    auto sea = [&](size_t i) { return wet(i) && i < open.value.size() && open.value[i] > 0.0f; };
    auto xOf = [&](size_t i) { return static_cast<int>(i % side); };
    auto yOf = [&](size_t i) { return static_cast<int>(i / side); };
    auto at = [&](int x, int y) { return static_cast<size_t>(x) + static_cast<size_t>(y) * side; };
    auto inside = [&](int x, int y) { return x >= 0 && y >= 0 && x < side && y < side; };
    auto step = [](int dx, int dy) { return dx != 0 && dy != 0 ? 181 : kCellWu; };

    // Distance to land through the water (the map edge is no land), then the widest it gets within 3 vertices: the local half width.
    std::vector<int> dLand(n, kFar);
    for (size_t i = 0; i < n; ++i) if (!wet(i)) dLand[i] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (int pass = 0; pass < 2; ++pass)
            for (size_t k = 0; k < n; ++k) {
                const size_t i = pass == 0 ? k : n - 1 - k;
                if (!wet(i)) continue;
                const int x = xOf(i), y = yOf(i);
                int d = dLand[i];
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if ((dx | dy) != 0 && inside(x + dx, y + dy) && dLand[at(x + dx, y + dy)] != kFar)
                            d = std::min(d, dLand[at(x + dx, y + dy)] + step(dx, dy));
                if (d != dLand[i]) { dLand[i] = d; changed = true; }
            }
    }
    std::vector<char> narrow(n, 0);
    std::vector<int> widestD(n, 0);
    for (size_t i = 0; i < n; ++i) {
        if (!wet(i) || sea(i)) continue;
        const int x = xOf(i), y = yOf(i);
        if (x == 0 || y == 0 || x == side - 1 || y == side - 1) continue;   // the outer ring: the water goes on past the edge, its width and way are unknown
        int widest = 0;
        for (int dy = -3; dy <= 3; ++dy)
            for (int dx = -3; dx <= 3; ++dx)
                if (inside(x + dx, y + dy) && wet(at(x + dx, y + dy))) widest = std::max(widest, dLand[at(x + dx, y + dy)]);
        widestD[i] = widest;
        narrow[i] = widest <= kNarrowWu;
    }
    // The mask of a stream: narrow water plus the land vertices of a gap (up to 3) between the open ends of two pieces, straight across.
    std::vector<char> mask(narrow);
    auto openEnd = [&](int x, int y, int dx, int dy) {   // no narrow water on the forward side of this vertex (ahead, ahead left, ahead right)
        for (int s = -1; s <= 1; ++s) {
            const int ax = x + dx - s * dy, ay = y + dy + s * dx;
            if (inside(ax, ay) && narrow[at(ax, ay)]) return false;
        }
        return true;
    };
    for (size_t i = 0; i < n; ++i) {
        if (!narrow[i]) continue;
        const int x = xOf(i), y = yOf(i);
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if ((dx | dy) == 0 || !openEnd(x, y, dx, dy)) continue;
                for (int k = 2; k <= kGapCells + 1; ++k) {
                    const int tx = x + dx * k, ty = y + dy * k;
                    if (!inside(tx, ty)) break;
                    if (wet(at(tx, ty))) {
                        if (narrow[at(tx, ty)] && openEnd(tx, ty, -dx, -dy))
                            for (int m = 1; m < k; ++m) mask[at(x + dx * m, y + dy * m)] = 1, out.bridge[at(x + dx * m, y + dy * m)] = 1;
                        break;
                    }
                }
            }
    }
    for (size_t i = 0; i < n; ++i) if (out.bridge[i] && wet(i)) out.bridge[i] = 0;

    // Land height round a vertex: the mean of the dry vertices within 5, for the choice of the upstream end.
    auto landAround = [&](size_t i) {
        double sum = 0; int cnt = 0;
        const int x = xOf(i), y = yOf(i);
        for (int dy = -5; dy <= 5; ++dy)
            for (int dx = -5; dx <= 5; ++dx)
                if (inside(x + dx, y + dy) && !wet(at(x + dx, y + dy))) { sum += heights[at(x + dx, y + dy)]; ++cnt; }
        return cnt ? static_cast<float>(sum / cnt) : -1e30f;
    };

    // Shortest way through a set of vertices (index = the place in the set, -1 outside) from some of them.
    auto geodesicIn = [&](const std::vector<size_t>& set, const std::vector<int>& index, const std::vector<size_t>& from) {
        std::vector<int> d(set.size(), kFar);
        for (size_t f : from) d[index[f]] = 0;
        for (bool changed = true; changed;) {
            changed = false;
            for (int pass = 0; pass < 2; ++pass)
                for (size_t k = 0; k < set.size(); ++k) {
                    const size_t kk = pass == 0 ? k : set.size() - 1 - k;
                    const int x = xOf(set[kk]), y = yOf(set[kk]);
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            if ((dx | dy) == 0 || !inside(x + dx, y + dy) || index[at(x + dx, y + dy)] < 0) continue;
                            const int dj = d[index[at(x + dx, y + dy)]];
                            if (dj != kFar && dj + step(dx, dy) < d[kk]) { d[kk] = dj + step(dx, dy); changed = true; }
                        }
                }
        }
        return d;
    };
    // The water that hangs together with a vertex, without the vertices of `without` (-1 = none of them), over fords of up to 2 vertices.
    struct Body { std::vector<size_t> cells; bool edge = false, sea = false; };
    auto bodyOf = [&](size_t from, const std::vector<int>* without, std::vector<char>& done) {
        Body b;
        b.cells.push_back(from); done[from] = 1;
        for (size_t q = 0; q < b.cells.size(); ++q) {
            const size_t c = b.cells[q];
            const int x = xOf(c), y = yOf(c);
            b.edge |= x == 0 || y == 0 || x == side - 1 || y == side - 1;
            b.sea |= sea(c) && open.value[c] >= 1.0f;
            for (int dy = -3; dy <= 3; ++dy)
                for (int dx = -3; dx <= 3; ++dx) {
                    if (!inside(x + dx, y + dy)) continue;
                    const size_t j = at(x + dx, y + dy);
                    if (!done[j] && wet(j) && (without == nullptr || (*without)[j] < 0)) { done[j] = 1; b.cells.push_back(j); }
                }
        }
        return b;
    };
    auto longFor = [](double lengthWu, size_t cells) { return static_cast<float>(lengthWu * lengthWu / (double(cells) * kCellWu * kCellWu)); };   // length / mean width

    std::vector<char> seen(n, 0);
    for (size_t s0 = 0; s0 < n; ++s0) {
        if (!mask[s0] || seen[s0]) continue;
        std::vector<size_t> cells{s0};   // the component, 8-connected
        seen[s0] = 1;
        for (size_t q = 0; q < cells.size(); ++q) {
            const int x = xOf(cells[q]), y = yOf(cells[q]);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if ((dx | dy) != 0 && inside(x + dx, y + dy) && mask[at(x + dx, y + dy)] && !seen[at(x + dx, y + dy)]) {
                        seen[at(x + dx, y + dy)] = 1; cells.push_back(at(x + dx, y + dy));
                    }
        }
        if (cells.size() < 4) continue;
        std::sort(cells.begin(), cells.end());
        std::vector<int> local(n, -1);   // index in cells
        for (size_t k = 0; k < cells.size(); ++k) local[cells[k]] = static_cast<int>(k);
        auto geodesic = [&](const std::vector<size_t>& from) { return geodesicIn(cells, local, from); };
        auto farthest = [&](const std::vector<int>& d) {
            size_t best = 0;
            for (size_t k = 1; k < d.size(); ++k) if (d[k] != kFar && d[k] > d[best]) best = k;
            return best;
        };
        // Terminals. Contact clusters: stream vertices beside wide water (a lake or the sea): always downstream.
        std::vector<char> contact(cells.size(), 0);
        for (size_t k = 0; k < cells.size(); ++k) {
            if (out.bridge[cells[k]]) continue;
            const int x = xOf(cells[k]), y = yOf(cells[k]);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (inside(x + dx, y + dy) && wet(at(x + dx, y + dy)) && !narrow[at(x + dx, y + dy)]) contact[k] = 1;
        }
        struct Term { std::vector<size_t> cells; bool wide = false, lake = false; float land = 0; };   // lake: wide water inside the map, not only the outer ring
        std::vector<Term> terms;
        std::vector<char> taken(cells.size(), 0);
        for (size_t k = 0; k < cells.size(); ++k) {
            if (!contact[k] || taken[k]) continue;
            Term t; t.wide = true;
            std::vector<size_t> q{k}; taken[k] = 1;
            for (size_t h = 0; h < q.size(); ++h) {
                t.cells.push_back(cells[q[h]]);
                const int cx = xOf(cells[q[h]]), cy = yOf(cells[q[h]]);
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int ax = cx + dx, ay = cy + dy;
                        t.lake |= ax > 0 && ay > 0 && ax < side - 1 && ay < side - 1 && wet(at(ax, ay)) && !narrow[at(ax, ay)];
                    }
                const int x = xOf(cells[q[h]]), y = yOf(cells[q[h]]);
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx)
                        if (inside(x + dx, y + dy) && local[at(x + dx, y + dy)] >= 0) {
                            const int l = local[at(x + dx, y + dy)];
                            if (contact[l] && !taken[l]) { taken[l] = 1; q.push_back(static_cast<size_t>(l)); }
                        }
            }
            terms.push_back(std::move(t));
        }
        auto tipAt = [&](size_t k, int rim) {
            Term t; const auto d = geodesic({cells[k]});
            for (size_t j = 0; j < cells.size(); ++j) if (d[j] <= rim) t.cells.push_back(cells[j]);
            return t;
        };
        if (terms.empty()) {
            const auto d0 = geodesic({cells[0]});
            terms.push_back(tipAt(farthest(d0), 181));
        }
        // Tips: the end of a branch lies off the shortest way between every two terminals by at least a stream length. (A vertex that is only
        // far from the ends, like the middle of a straight river, lies on that way and is no tip.)
        std::vector<std::vector<int>> dmap;
        auto mapOf = [&](const Term& t) { return geodesic(t.cells); };
        for (const auto& t : terms) dmap.push_back(mapOf(t));
        while (static_cast<int>(terms.size()) < kMaxTerminals) {
            size_t best = cells.size();
            int bestScore = 0;
            if (terms.size() == 1) {
                best = farthest(dmap[0]);
                bestScore = dmap[0][best];
            } else {
                for (size_t k = 0; k < cells.size(); ++k) {
                    int score = kFar, nearest = kFar;
                    for (size_t i = 0; i < terms.size(); ++i) nearest = std::min(nearest, dmap[i][k]);
                    if (nearest < kMinLengthWu / 2) continue;   // beside an end (a shore chain of a lake), not off the way between two
                    for (size_t i = 0; i < terms.size(); ++i)
                        for (size_t j = i + 1; j < terms.size(); ++j) {
                            int dij = kFar;
                            for (size_t c : terms[j].cells) dij = std::min(dij, dmap[i][local[c]]);
                            score = std::min(score, dmap[i][k] + dmap[j][k] - dij);
                        }
                    if (score > bestScore) { bestScore = score; best = k; }
                }
            }
            if (best >= cells.size() || bestScore < kMinLengthWu) break;
            terms.push_back(tipAt(best, 181));
            dmap.push_back(mapOf(terms.back()));
        }
        if (terms.size() < 2) continue;   // a stub on a lake: no river
        for (auto& t : terms) {
            double sum = 0;
            for (size_t c : t.cells) sum += landAround(c);
            t.land = static_cast<float>(sum / t.cells.size());
        }
        // Roles: wide-water ends are sinks, tips are sources; with only one kind the highest land is the source.
        int wideCount = 0, lakes = 0;
        for (const auto& t : terms) wideCount += t.wide, lakes += t.lake;
        std::vector<char> isSource(terms.size(), 0);
        if (wideCount > 0 && wideCount < static_cast<int>(terms.size()) && !(reverse && lakes == 0)) {
            for (size_t k = 0; k < terms.size(); ++k) isSource[k] = !terms[k].wide;
        } else {
            size_t best = 0;
            for (size_t k = 1; k < terms.size(); ++k) {
                const bool better = reverse && lakes == 0 ? terms[k].land < terms[best].land : terms[k].land > terms[best].land;
                if (better) best = k;
            }
            isSource[best] = 1;
        }

#ifdef RIVER_DEBUG
        for (size_t k = 0; k < terms.size(); ++k) std::fprintf(stderr, "term %zu wide=%d cells=%zu x=%d y=%d land=%f src=%d\n", k, int(terms[k].wide), terms[k].cells.size(), xOf(terms[k].cells[0]), yOf(terms[k].cells[0]), terms[k].land, int(isSource[k]));
#endif
        std::vector<size_t> sources, sinks;
        for (size_t k = 0; k < terms.size(); ++k) (isSource[k] ? sources : sinks).insert(isSource[k] ? sources.end() : sinks.end(), terms[k].cells.begin(), terms[k].cells.end());
        const auto dSink = geodesic(sinks), dSource = geodesic(sources);
        // Without an inlet nothing flows: water that lies inside the map is still, however long and narrow. What comes in from the map edge is a stream when
        // it links two waters that both reach the edge (one of them no open sea) and that nothing else joins,
        // or when it is long. A bay, an inlet, a short link of two lakes or a channel round an island is none of these and stays still.
        int lengthWu = 0;
        for (int d : dSink) if (d != kFar) lengthWu = std::max(lengthWu, d);
        int fromOutside = 0, inlandSides = 0;
        bool atRim = false, rimSide = false;
        std::vector<char> done(n, 0);
        for (size_t k = 0; k < cells.size(); ++k)
            for (int dy = -3; dy <= 3; ++dy)
                for (int dx = -3; dx <= 3; ++dx) {
                    const int x = xOf(cells[k]) + dx, y = yOf(cells[k]) + dy;
                    if (!inside(x, y)) atRim = true;   // it runs off the map itself, also where the outermost vertices are dry
                    if (!inside(x, y) || !wet(at(x, y)) || local[at(x, y)] >= 0 || done[at(x, y)]) continue;
                    const Body b = bodyOf(at(x, y), &local, done);
                    rimSide |= b.edge && std::all_of(b.cells.begin(), b.cells.end(), [&](size_t c) { return xOf(c) == 0 || yOf(c) == 0 || xOf(c) == side - 1 || yOf(c) == side - 1; });
                    fromOutside += b.edge; inlandSides += b.edge && !b.sea;
                }
        fromOutside += atRim && !rimSide;
        bool stream = (fromOutside >= 2 && inlandSides >= 1) || (fromOutside > 0 && longFor(lengthWu, cells.size()) >= kStreamLong);
        if (!stream) {   // a reach of a long, narrow body
            std::fill(done.begin(), done.end(), char(0));
            Body whole = bodyOf(cells[0], nullptr, done);
            std::sort(whole.cells.begin(), whole.cells.end());
            std::vector<int> index(n, -1);
            for (size_t k = 0; k < whole.cells.size(); ++k) index[whole.cells[k]] = static_cast<int>(k);
            auto reach = [&](const std::vector<int>& d) { size_t best = 0; for (size_t k = 0; k < d.size(); ++k) if (d[k] != kFar && (d[best] == kFar || d[k] > d[best])) best = k; return best; };
            const auto first = geodesicIn(whole.cells, index, {whole.cells[0]});
            const auto second = geodesicIn(whole.cells, index, {whole.cells[reach(first)]});
            const double span = second[reach(second)];
            stream = whole.edge && span > 0 && longFor(span, whole.cells.size()) >= kStreamLong && whole.cells.size() * double(kCellWu) * kCellWu / span <= kStreamWidthWu;
        }
        if (!stream || cells.size() * double(kCellWu) * kCellWu / std::max(lengthWu, 1) < kStreamMinWidthWu) continue;
        // The potential: 1 at the sources, 0 at the sinks, no flux through the banks (only vertices of the stream count as neighbours).
        std::vector<float> phi(cells.size());
        std::vector<char> fixedV(cells.size(), 0);
        for (size_t k = 0; k < cells.size(); ++k) {
            const float a = static_cast<float>(dSink[k]), b = static_cast<float>(dSource[k]);
            phi[k] = a + b > 0.0f ? a / (a + b) : 0.5f;
        }
        for (size_t c : sources) { fixedV[local[c]] = 1; phi[local[c]] = 1.0f; }
        for (size_t c : sinks) { fixedV[local[c]] = 1; phi[local[c]] = 0.0f; }
        if (std::count(fixedV.begin(), fixedV.end(), char(0)) == 0) continue;   // the ends cover the whole piece: a link of a few vertices between two lakes
        for (int it = 0; it < 800; ++it) {
            float worst = 0.0f;
            for (size_t k = 0; k < cells.size(); ++k) {
                const size_t kk = (it & 1) ? cells.size() - 1 - k : k;
                if (fixedV[kk]) continue;
                const int x = xOf(cells[kk]), y = yOf(cells[kk]);
                double sum = 0, wsum = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if ((dx | dy) == 0 || !inside(x + dx, y + dy) || local[at(x + dx, y + dy)] < 0) continue;
                        const double w = dx != 0 && dy != 0 ? 0.7071 : 1.0;
                        sum += w * phi[local[at(x + dx, y + dy)]]; wsum += w;
                    }
                if (wsum == 0) continue;
                const float next = phi[kk] + 1.5f * (static_cast<float>(sum / wsum) - phi[kk]);
                worst = std::max(worst, std::fabs(next - phi[kk]));
                phi[kk] = std::clamp(next, 0.0f, 1.0f);
            }
            if (worst < 1e-5f) break;
        }
        // Direction: minus the gradient, a least-squares fit over the stream neighbours (exact for a linear potential, also at a wall).
        std::vector<float> gx(cells.size(), 0.0f), gy(cells.size(), 0.0f);
        for (size_t k = 0; k < cells.size(); ++k) {
            const int x = xOf(cells[k]), y = yOf(cells[k]);
            double axx = 0, axy = 0, ayy = 0, bx = 0, by = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if ((dx | dy) == 0 || !inside(x + dx, y + dy) || local[at(x + dx, y + dy)] < 0) continue;
                    const double dp = phi[local[at(x + dx, y + dy)]] - phi[k];
                    axx += dx * dx; axy += dx * dy; ayy += dy * dy; bx += dp * dx; by += dp * dy;
                }
            const double det = axx * ayy - axy * axy;
            if (det < 1e-9) {   // a stream one vertex wide: the neighbours lie on one line, and the slope along it is all there is
                double lx = 0, ly = 0, num = 0, den = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if ((dx | dy) == 0 || !inside(x + dx, y + dy) || local[at(x + dx, y + dy)] < 0) continue;
                        if (lx == 0 && ly == 0) { const double l = std::sqrt(double(dx * dx + dy * dy)); lx = dx / l; ly = dy / l; }
                        const double along = dx * lx + dy * ly;
                        num += (phi[local[at(x + dx, y + dy)]] - phi[k]) * along; den += along * along;
                    }
                if (den > 0) { gx[k] = static_cast<float>(-num / den * lx); gy[k] = static_cast<float>(-num / den * ly); }
                continue;
            }
            gx[k] = static_cast<float>(-(ayy * bx - axy * by) / det);
            gy[k] = static_cast<float>(-(axx * by - axy * bx) / det);
        }
        auto unit = [](float& x, float& y) { const float l = std::sqrt(x * x + y * y); if (l > 1e-9f) { x /= l; y /= l; } else x = y = 0.0f; };
        for (size_t k = 0; k < cells.size(); ++k) unit(gx[k], gy[k]);
        for (int pass = 0; pass < 12; ++pass) {   // smoothing along the stream, so no two neighbours turn far apart
            auto sx = gx, sy = gy;
            for (size_t k = 0; k < cells.size(); ++k) {
                const int x = xOf(cells[k]), y = yOf(cells[k]);
                float ax = 2.0f * gx[k], ay = 2.0f * gy[k];
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if ((dx | dy) != 0 && inside(x + dx, y + dy) && local[at(x + dx, y + dy)] >= 0) { ax += gx[local[at(x + dx, y + dy)]]; ay += gy[local[at(x + dx, y + dy)]]; }
                unit(ax, ay);
                sx[k] = ax; sy[k] = ay;
            }
            gx = sx; gy = sy;
        }
        const int id = static_cast<int>(out.rivers.size());
        River r;
        r.cells = static_cast<int>(cells.size());
        r.source = static_cast<int>(sources.front());
        r.sink = static_cast<int>(sinks.front());
        r.intoWater = wideCount > 0;
        r.lengthWu = static_cast<float>(lengthWu);
        out.rivers.push_back(r);
        for (size_t k = 0; k < cells.size(); ++k) {
            const size_t i = cells[k];
            out.river[i] = id;
            out.phi[i] = phi[k];
            const float widthWu = std::max(2.0f * static_cast<float>(std::max(widestD[i], kCellWu)), 200.0f);
            const float ms = std::clamp(kRefWidthWu / widthWu, kSlowMs, kFastMs);
            const float fade = std::clamp(static_cast<float>(dSink[k]) / static_cast<float>(kFadeWu), 0.0f, 1.0f);
            const float speed = ms * kWuPerM * fade * fade * (3.0f - 2.0f * fade);
            // Grid y runs south: the world y of the flow is the other way round.
            out.ux[i] = gx[k]; out.uy[i] = -gy[k];
            out.vx[i] = out.ux[i] * speed; out.vy[i] = out.uy[i] * speed;
        }
    }
    return out;
}

inline std::string describe(const Field& f) {
    std::string s = "rivers=" + std::to_string(f.rivers.size());
    for (const River& r : f.rivers)
        s += " | " + std::to_string(r.cells) + " cells " + std::to_string(static_cast<int>(r.lengthWu)) + " wu " + (r.intoWater ? "into water" : "by land");
    return s;
}

}   // namespace mc2::riverflow
