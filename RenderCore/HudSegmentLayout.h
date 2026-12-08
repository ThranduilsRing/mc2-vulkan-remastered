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
    // Roster strip (mech bar + pips on one row): when strip is set the 4 vertices span [card inner left, card inner right] x
    // [name bar bottom, portrait frame top] and the f* fields are fractions of that span (the HUD transforms are affine).
    bool strip = false;
    int group = 0;                         // matches HudDrawCall::textGroup of the name text to centre in the blue bar
    float fMechL = 0, fDiv = 0, fPortR = 0; // x: mech-icon column left, portrait frame left edge, portrait frame's right line
    float fBlueTop = 0;                    // y: top of the blue name bar (negative: above the strip)
    float mechFill = 0;                    // 0..1 of the mech bar
    unsigned mechColor = 0, mechEmpty = 0;
    int forcedGap = 0;                     // >0: pips use exactly this gap (variant 0)
};

struct HudSegmentLayout {
    int x0 = 0;       // first pixel of the first segment
    int width = 1;    // every segment
    int gap = 1;      // between neighbours
    int leftover = 0; // pixels of [left, right) not covered; split between both ends (at most one extra on the right)
};

inline HudSegmentLayout hudSegmentLayout(int left, int right, int n, int forcedGap = 0) {
    HudSegmentLayout out;
    const int span = right - left;
    if (n < 1 || span < n) { out.x0 = left; return out; }
    const int maxGap = forcedGap > 0 ? forcedGap : std::max(1, std::min(4, span / 12));
    const int preferred = std::max(1, static_cast<int>(std::lround(static_cast<double>(span) / 30.0)));
    int bestGap = 1, bestLeft = span + 1;
    for (int g = forcedGap > 0 ? forcedGap : 1; g <= maxGap; ++g) {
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

// The roster strip in device pixels. The mech bar and the pip row share one top and bottom, centred in the strip between the
// name bar and the portrait frame (an odd spare pixel goes below); the gap between them is centred on the portrait frame's left
// edge; both outer ends sit flush on the mech-icon column and the portrait frame's right edge.
struct HudStripIn {
    int cardL = 0, cardR = 0;      // card inner frame [cardL, cardR)
    int stripT = 0, stripB = 0;    // [stripT, stripB): name bar bottom to portrait frame top
    int mechL = 0;                 // left of the mech-icon column
    int divider = 0;               // pixel column of the portrait frame's left edge
    int portraitR = 0;             // right of the portrait column (exclusive)
    int drawH = 1080;
    bool backed = false;           // one dark pixel around each bar
    bool tall = false;
};
struct HudStripLayout {
    int barTop = 0, barBottom = 0;   // shared by the mech bar and the pips: [barTop, barBottom)
    int mechL = 0, mechR = 0;        // [mechL, mechR)
    int pipL = 0, pipR = 0;          // [pipL, pipR)
    int ring = 0;                    // backing pixels around each bar
};

inline HudStripLayout hudStripLayout(const HudStripIn& in) {
    HudStripLayout o;
    o.ring = in.backed ? 1 : 0;
    const int S = std::max(1, in.stripB - in.stripT);
    int h = std::max(3, static_cast<int>(std::lround(in.drawH * 0.0042 * (in.tall ? 1.6 : 1.0))));
    h = std::max(1, std::min(h, S - 2 * o.ring));
    if (S - 2 * o.ring < 1) o.ring = 0;
    // Equal margins above and below: when the spare pixels are odd, make the bar one row thinner rather than leave one side wider.
    if (((S - (h + 2 * o.ring)) & 1) != 0 && h > 3) --h;
    const int total = h + 2 * o.ring;
    const int m = std::max(0, (S - total) / 2);
    o.barTop = in.stripT + m + o.ring;
    o.barBottom = o.barTop + h;
    // Both outer ends (the outer edge of the backing, else of the bar) sit flush on the mech-icon column's left edge and the
    // portrait frame's right edge: the same inset (zero) at each end.
    const int k = std::max(1, static_cast<int>(std::lround(in.drawH / 540.0)));
    o.mechL = in.mechL + o.ring;
    o.pipR = in.portraitR - o.ring;
    o.mechR = in.divider - k;
    o.pipL = in.divider + k + 1;
    if (o.mechR < o.mechL + 1) o.mechR = o.mechL + 1;
    if (o.pipR < o.pipL + 1) o.pipR = o.pipL + 1;
    return o;
}

} // namespace mc2
