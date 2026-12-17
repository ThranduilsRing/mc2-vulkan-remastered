#pragma once

#include <cstdint>

// ACCESS-14 (ACCESS-COLORBLIND-1): one table for the friend/foe colours of the tactical map (radar) blips and
// sensor rings. Palette::Default is exactly the colours gametacmap.cpp drew before this header existed
// (tests/unit/test_iff_palette.cpp pins them); the other palettes are data only until an option selects one
// (a non-default palette is a look change and needs the owner's OK).
namespace mc2::iff {

enum class Palette : std::uint8_t { Default, Deuteranopia, Protanopia, Tritanopia };
inline constexpr int kPaletteCount = 4;

// Own = the player's units; Ally = same team, another commander; Neutral; Enemy.
enum class Relation : std::uint8_t { Own, Ally, Neutral, Enemy };
inline constexpr int kRelationCount = 4;

struct Colors {
    std::uint32_t blip;          // ARGB, unit not selected
    std::uint32_t blipSelected;  // ARGB, unit selected
    std::uint32_t ring;          // ARGB, sensor range ring
};

namespace detail {
inline constexpr Colors kTable[kPaletteCount][kRelationCount] = {
    // Default: the stock colours.
    {{0xff00cc00, 0xff4bff4b, 0xff00cc00},    // Own
     {0xff0000cc, 0xff4b4bff, 0xff0000cc},    // Ally
     {0xff0000ff, 0xff4c4cff, 0xff0000ff},    // Neutral
     {0xffff0000, 0xffff3f3f, 0xffff0000}},   // Enemy
    // Deuteranopia: blue / sky blue / yellow / vermillion (Okabe-Ito), no red-green pair.
    {{0xff0072b2, 0xff4da6dc, 0xff0072b2},
     {0xff56b4e9, 0xff9bd3f3, 0xff56b4e9},
     {0xfff0e442, 0xfff7f08e, 0xfff0e442},
     {0xffd55e00, 0xffff8f3d, 0xffd55e00}},
    // Protanopia: same hues, enemy brighter (reds read dark).
    {{0xff0072b2, 0xff4da6dc, 0xff0072b2},
     {0xff56b4e9, 0xff9bd3f3, 0xff56b4e9},
     {0xfff0e442, 0xfff7f08e, 0xfff0e442},
     {0xffe69f00, 0xffffc247, 0xffe69f00}},
    // Tritanopia: no blue-yellow pair.
    {{0xff009e73, 0xff4dc7a4, 0xff009e73},
     {0xff00c8c8, 0xff66e0e0, 0xff00c8c8},
     {0xffbbbbbb, 0xffe6e6e6, 0xffbbbbbb},
     {0xffd55e00, 0xffff8f3d, 0xffd55e00}},
};
}  // namespace detail

constexpr const Colors& colors(Relation relation, Palette palette = Palette::Default) {
    return detail::kTable[static_cast<int>(palette)][static_cast<int>(relation)];
}
constexpr std::uint32_t blipColor(Relation relation, bool selected, Palette palette = Palette::Default) {
    const Colors& c = colors(relation, palette);
    return selected ? c.blipSelected : c.blip;
}
constexpr std::uint32_t ringColor(Relation relation, Palette palette = Palette::Default) {
    return colors(relation, palette).ring;
}

// ACCESS-02: the options.cfg IffPalette value (0 Default, 1 Deuteranopia, 2 Protanopia, 3 Tritanopia); anything else
// reads Default, so a bad value never changes the map.
constexpr Palette paletteFromOption(int value) {
    return value >= 0 && value < kPaletteCount ? static_cast<Palette>(value) : Palette::Default;
}

// ACCESS-02: shape cues (options.cfg IffShapes, default OFF) so friend or foe never rests on colour alone. Own and Ally
// keep the plain blip; Enemy gets a diamond outline around it; Neutral a bar under it. The cue is drawn in the blip's
// own colour.
enum class Cue : std::uint8_t { None, Diamond, Bar };
constexpr Cue cueFor(Relation relation) {
    return relation == Relation::Enemy ? Cue::Diamond : relation == Relation::Neutral ? Cue::Bar : Cue::None;
}
struct Segment { float x0, y0, x1, y1; };
inline constexpr float kCueReach = 2.f;   // the cue sits this many blip half-sizes from the blip centre
// The cue's line segments around a blip centred on (cx, cy) with half-size half (tac-map HUD px). Returns the count.
constexpr int cueSegments(Cue cue, float cx, float cy, float half, Segment (&out)[4]) {
    const float r = half * kCueReach;
    if (cue == Cue::Diamond) {
        out[0] = {cx, cy - r, cx + r, cy};
        out[1] = {cx + r, cy, cx, cy + r};
        out[2] = {cx, cy + r, cx - r, cy};
        out[3] = {cx - r, cy, cx, cy - r};
        return 4;
    }
    if (cue == Cue::Bar) {
        out[0] = {cx - r, cy + r, cx + r, cy + r};
        return 1;
    }
    return 0;
}

}  // namespace mc2::iff
