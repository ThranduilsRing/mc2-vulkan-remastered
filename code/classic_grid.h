// MECHLAB-LOCATIONS-FIX-1: the CLASSIC critical grid as pure geometry. The LOCATIONS view must never be limited by
// this grid: a stock chassis auto-places a LOCATIONS add into virtual rows BELOW the grid when the grid is full, and
// CLASSIC is blocked while any item lies outside it (nothing is dropped or moved).
#pragma once
#include <optional>
#include <utility>
#include <vector>

namespace mc2::classic_grid {

struct Rect { long x = 0, y = 0, w = 1, h = 1; };

inline bool overlaps(const Rect& a, const Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
inline bool outside(long gridW, long gridH, const Rect& r) {
    return r.x < 0 || r.y < 0 || r.x + r.w > gridW || r.y + r.h > gridH;
}
inline bool anyOutside(long gridW, long gridH, const std::vector<Rect>& placed) {
    for (const Rect& r : placed) if (outside(gridW, gridH, r)) return true;
    return false;
}
inline bool free(const std::vector<Rect>& placed, const Rect& r) {
    for (const Rect& p : placed) if (overlaps(p, r)) return false;
    return true;
}
// First free cell inside the grid (row-major), as the legacy scan does.
inline std::optional<std::pair<long, long>> firstGridCell(long gridW, long gridH, long w, long h, const std::vector<Rect>& placed) {
    for (long j = 0; j + h <= gridH; ++j)
        for (long i = 0; i + w <= gridW; ++i)
            if (free(placed, {i, j, w, h})) return std::pair{i, j};
    return std::nullopt;
}
// First free cell in the virtual rows below the grid; always found for a few dozen items of width <= gridW.
inline std::optional<std::pair<long, long>> firstOffGridCell(long gridW, long gridH, long w, long h, const std::vector<Rect>& placed) {
    if (w < 1 || h < 1 || w > gridW) return std::nullopt;
    for (long j = gridH; j < gridH + 54 * h; ++j)
        for (long i = 0; i + w <= gridW; ++i)
            if (free(placed, {i, j, w, h})) return std::pair{i, j};
    return std::nullopt;
}

} // namespace mc2::classic_grid
