#pragma once
// Segmented-bar layout in final device pixels: n segments of one integer width separated by one integer gap, centred in
// [left, right). The row is laid out after the HUD scale and canvas remap, so every segment and gap is the same whole
// number of pixels at any resolution or UI scale (laid out in authored units, each edge rounded on its own and widths
// differed by a pixel). One source for the HUD flush and the unit tests.
#include <algorithm>
#include <cmath>

namespace mc2 {

// What a segmented bar asks the HUD flush for: the next HUD quad is its span; the flush draws the segments.
struct HudSegmentSpec {
    int count = 0;           // 0 = none armed
    int lit = 0;
    int variant = 0;         // 1 plain, 2 with dark backing, 3 taller with dark backing
    unsigned litColor = 0, emptyColor = 0, backColor = 0;
};

struct HudSegmentLayout {
    int x0 = 0;       // first pixel of the first segment
    int width = 1;    // every segment
    int gap = 1;      // between neighbours
    int leftover = 0; // pixels of [left, right) not covered; split between both ends (at most one extra on the right)
};

inline HudSegmentLayout hudSegmentLayout(int left, int right, int n) {
    HudSegmentLayout out;
    const int span = right - left;
    if (n < 1 || span < n) { out.x0 = left; return out; }
    const int maxGap = std::max(1, std::min(4, span / 12));
    const int preferred = std::max(1, static_cast<int>(std::lround(static_cast<double>(span) / 30.0)));
    int bestGap = 1, bestLeft = span + 1;
    for (int g = 1; g <= maxGap; ++g) {
        const int w = (span - (n - 1) * g) / n;
        if (w < 1) break;
        const int rest = span - (n - 1) * g - w * n;
        // up to 2 spare pixels still leave both ends within a pixel of the span (1 left, 1 right): among those prefer the gap
        // nearest the preferred one; with none that close, the least spare.
        const bool good = rest <= 2, bestGood = bestLeft <= 2;
        const bool better = (good && !bestGood) || (good == bestGood && (good ? std::abs(g - preferred) < std::abs(bestGap - preferred) : rest < bestLeft));
        if (better) { bestLeft = rest; bestGap = g; }
    }
    out.gap = bestGap;
    out.width = std::max(1, (span - (n - 1) * bestGap) / n);
    out.leftover = span - (n - 1) * bestGap - out.width * n;
    out.x0 = left + out.leftover / 2;
    return out;
}

} // namespace mc2
