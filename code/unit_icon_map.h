#pragma once
// The part map of a unit icon (mech paperdoll, rear torso, vehicle): which body part each opaque pixel belongs to and how
// bright it is, decided once when the icon is blitted. Every damage state is painted from it; no state is read back from
// the painted texture. The sheet paints a part in three shades with the part number added to the red channel; an icon that
// is scaled or comes from a mod has blended pixels where neither shade nor number survive, so those take the part of the
// nearest pixel that has one.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

namespace unit_icon_map {

constexpr uint8_t kNoPart = 0xff;
constexpr uint8_t kBlended = 0xff;   // shade of a pixel that matched none of the three shades exactly

struct PartMap {
    int width = 0, height = 0;
    std::vector<uint32_t> original;   // the pixels as blitted (undamaged)
    std::vector<uint8_t> part;        // 0..7, or kNoPart (outline, gap, transparent)
    std::vector<uint8_t> shade;       // 0..2 of the sheet's shades when the pixel matched exactly, else kBlended
    bool whole = false;               // the picture has no part colours at all (art outside the sheet's palette): all of it is part 0
};

// Outline and background: grey (also black) or magenta, the key colours the sheets draw around the parts.
inline bool isOutline(uint32_t px) {
    const int r = (px >> 16) & 0xff, g = (px >> 8) & 0xff, b = px & 0xff;
    const bool grey = r < 0x70 && std::abs(r - g) <= 6 && std::abs(g - b) <= 6;
    const bool magenta = r > 0xc0 && b > 0xc0 && g < 0x40;
    return grey || magenta;
}

// The unscaled picture a scaled icon was drawn from: authored, so its shades are exact.
struct Source {
    const uint32_t* pixels = nullptr;
    int width = 0, height = 0;
};

// colors: the sheet's undamaged shades [3]. Each opaque pixel is exact (a shade, part number in red), outline, or blended.
// source (when known) decides the part of every blended pixel: the part of the source pixel under it; without one the part is
// that of the nearest exact pixel of the picture itself.
inline PartMap build(const uint32_t* pixels, long pitch, int w, int h, const uint32_t (*colors)[3], const Source* source = nullptr) {
    PartMap m;
    m.width = w;
    m.height = h;
    m.original.resize(static_cast<size_t>(w) * h);
    m.part.assign(m.original.size(), kNoPart);
    m.shade.assign(m.original.size(), kBlended);
    std::vector<uint8_t> pending(m.original.size(), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * w + x;
            const uint32_t px = pixels[static_cast<size_t>(y) * pitch + x];
            m.original[i] = px;
            if (!(px >> 24)) continue;
            bool exact = false;
            for (int ci = 0; ci < 3 && !exact; ++ci) {
                const uint32_t base = colors[0][ci];
                if ((px & 0xff00ffff) != (base & 0xff00ffff)) continue;
                const int d = static_cast<int>((px >> 16) & 0xff) - static_cast<int>((base >> 16) & 0xff);
                if (d >= 0 && d < 8) { m.part[i] = static_cast<uint8_t>(d); m.shade[i] = static_cast<uint8_t>(ci); exact = true; }
            }
            if (!exact && !isOutline(px)) pending[i] = 1;
        }
    PartMap sourceMap;
    if (source && source->pixels && source->width > 0 && source->height > 0) {
        sourceMap = build(source->pixels, source->width, source->width, source->height, colors);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(y) * w + x;
                if (!pending[i]) continue;
                const int sx = std::min(source->width - 1, (2 * x + 1) * source->width / (2 * w));
                const int sy = std::min(source->height - 1, (2 * y + 1) * source->height / (2 * h));
                int votes[8] = {};
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = sx + dx, ny = sy + dy;
                        if (nx < 0 || ny < 0 || nx >= source->width || ny >= source->height) continue;
                        const uint8_t p = sourceMap.part[static_cast<size_t>(ny) * source->width + nx];
                        if (p < 8) votes[p] += (dx == 0 && dy == 0) ? 4 : (dx == 0 || dy == 0) ? 2 : 1;
                    }
                const int best = static_cast<int>(std::max_element(votes, votes + 8) - votes);
                if (votes[best] > 0) { m.part[i] = static_cast<uint8_t>(best); pending[i] = 0; }
            }
    }
    // A blended pixel takes the part of its nearest labelled neighbour, growing outwards one ring at a time.
    for (bool grew = true; grew;) {
        grew = false;
        std::vector<std::pair<size_t, uint8_t>> take;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(y) * w + x;
                if (!pending[i]) continue;
                int votes[8] = {};
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                        const uint8_t p = m.part[static_cast<size_t>(ny) * w + nx];
                        if (p < 8) votes[p] += (dx == 0 || dy == 0) ? 2 : 1;
                    }
                const int best = static_cast<int>(std::max_element(votes, votes + 8) - votes);
                if (votes[best] > 0) take.emplace_back(i, static_cast<uint8_t>(best));
            }
        for (const auto& [i, p] : take) { m.part[i] = p; pending[i] = 0; grew = true; }
    }
    // A part of the source that no pixel of the scaled icon carries (a shrink can swallow a small one) takes the free pixel nearest
    // to where it sits in the source.
    for (int part = 0; part < 8 && !sourceMap.part.empty(); ++part) {
        if (std::find(m.part.begin(), m.part.end(), part) != m.part.end()) continue;
        long sumX = 0, sumY = 0, n = 0;
        for (int y = 0; y < sourceMap.height; ++y)
            for (int x = 0; x < sourceMap.width; ++x)
                if (sourceMap.part[static_cast<size_t>(y) * sourceMap.width + x] == part) { sumX += x; sumY += y; ++n; }
        if (!n) continue;
        const int cx = static_cast<int>(sumX * w / n / sourceMap.width), cy = static_cast<int>(sumY * h / n / sourceMap.height);
        // A free pixel if there is one in reach, else one of a part that keeps another pixel.
        for (int pass = 0; pass < 2; ++pass) {
            bool placed = false;
            for (int r = 0; r <= 4 && !placed; ++r)
                for (int y = std::max(0, cy - r); y <= std::min(h - 1, cy + r) && !placed; ++y)
                    for (int x = std::max(0, cx - r); x <= std::min(w - 1, cx + r) && !placed; ++x) {
                        const size_t i = static_cast<size_t>(y) * w + x;
                        if (!(m.original[i] >> 24) || isOutline(m.original[i])) continue;
                        if (pass == 0 ? m.part[i] != kNoPart : (m.part[i] == kNoPart || std::count(m.part.begin(), m.part.end(), m.part[i]) < 2)) continue;
                        m.part[i] = static_cast<uint8_t>(part);
                        placed = true;
                    }
            if (placed) break;
        }
    }
    // Art that does not use the sheet's palette has no part anywhere: the whole figure is painted, by its own brightness.
    if (std::all_of(m.part.begin(), m.part.end(), [](uint8_t p) { return p == kNoPart; })) {
        for (size_t i = 0; i < m.part.size(); ++i)
            if ((m.original[i] >> 24) && !isOutline(m.original[i])) { m.part[i] = 0; m.whole = true; }
    }
    return m;
}

// The pixels as they stand now become the undamaged picture (after the caller cleared what it does not keep).
inline void recapture(PartMap& m, const uint32_t* pixels, long pitch) {
    for (int y = 0; y < m.height; ++y)
        for (int x = 0; x < m.width; ++x) m.original[static_cast<size_t>(y) * m.width + x] = pixels[static_cast<size_t>(y) * pitch + x];
}

inline int luma(uint32_t px) { return (static_cast<int>((px >> 16) & 0xff) * 30 + static_cast<int>((px >> 8) & 0xff) * 59 + static_cast<int>(px & 0xff) * 11) / 100; }

// The colour of one pixel in a damage state: an exact shade takes that state's shade (part number kept in red, as the sheet
// has it); a blended pixel takes the state's colour at its own brightness, so the shading stays.
inline uint32_t paint(const PartMap& m, size_t i, int state, const uint32_t (*colors)[3]) {
    const uint32_t px = m.original[i];
    if (state == 0) return px;
    if (m.shade[i] < 3) {
        const uint32_t c = colors[state][m.shade[i]];
        return (c & 0xff00ffff) | ((((c >> 16) & 0xff) + m.part[i]) << 16);
    }
    // The three undamaged shades by brightness, and the state's shades in the same order.
    int order[3] = {0, 1, 2};
    std::sort(order, order + 3, [&](int a, int b) { return luma(colors[0][a]) < luma(colors[0][b]); });
    const int y = luma(px);
    auto channel = [&](int sh, int s) { return static_cast<float>((colors[state][order[sh]] >> s) & 0xff); };
    float out[3];
    const int ly[3] = {luma(colors[0][order[0]]), luma(colors[0][order[1]]), luma(colors[0][order[2]])};
    for (int c = 0; c < 3; ++c) {
        const int s = 16 - 8 * c;
        if (y <= ly[0]) out[c] = channel(0, s) * (ly[0] > 0 ? static_cast<float>(y) / ly[0] : 1.f);
        else if (y >= ly[2]) out[c] = channel(2, s);
        else {
            const int lo = y < ly[1] ? 0 : 1;
            const float t = static_cast<float>(y - ly[lo]) / std::max(1, ly[lo + 1] - ly[lo]);
            out[c] = channel(lo, s) + (channel(lo + 1, s) - channel(lo, s)) * t;
        }
    }
    const auto q = [](float v) { return static_cast<uint32_t>(std::clamp(v + 0.5f, 0.f, 255.f)); };
    return (px & 0xff000000) | (q(out[0]) << 16) | (q(out[1]) << 8) | q(out[2]);
}

// Paint every pixel of one part in a state.
inline void paintPart(const PartMap& m, uint32_t* dest, long pitch, int part, int state, const uint32_t (*colors)[3]) {
    for (int y = 0; y < m.height; ++y)
        for (int x = 0; x < m.width; ++x) {
            const size_t i = static_cast<size_t>(y) * m.width + x;
            if (m.part[i] == part) dest[static_cast<size_t>(y) * pitch + x] = paint(m, i, state, colors);
        }
}

}  // namespace unit_icon_map
