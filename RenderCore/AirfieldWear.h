// AirfieldWear.h -- the CPU side of the airfield wear mask (mc2_01). The formulas are the shader's own file, included here, so
// the two cannot differ. No dependencies. Inputs: world x, y and the distance inward from the concrete/road edge (wu).
//   mc2airfield::awEval(x, y, d, noGrass, tree).grass   0..1, how much grass may stand there
//   mc2airfield::awTint(painted, lum, channel, ..) the worn surface colour (blade foot)
// For the edge distance of a loaded mission use GameOS/gameos/airfield_wear_table.h.
#pragma once
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace mc2airfield {
using std::abs;
using std::floor;
using std::sqrt;
using uint = std::uint32_t;
#define AW_FN inline
#define AW_OUTF float&
#include "../shaders/vulkan/include/airfield_sites.slang"
// One paved rectangle per mission; the shader picks the same one by uT.concreteDetail bits 128..512 (terrain/concrete_detail.slang).
struct AwSite { float x0, y0; int nx, ny; };
inline constexpr AwSite kAwSites[] = {AW_SITES};
inline constexpr const char* kAwMissions[] = {"mc2_01", "mc2_16", "mc2_14", "mc2_11", "mc2_m04", "mc2_m05", "mc2_06", "-"};
static_assert(std::size(kAwSites) == std::size(kAwMissions) && std::size(kAwSites) <= 8);
static_assert(std::size(kAwSites) == AW_NO_SITE + 1);
// The place of a mission's name (without folder and ending, any case); AW_NO_SITE for every other mission.
inline int siteOf(std::string_view name) {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    for (int i = 0; i < AW_NO_SITE; ++i) {
        const std::string_view stem = kAwMissions[i];
        bool same = name.size() == stem.size();
        for (size_t k = 0; same && k < stem.size(); ++k) same = low(name[k]) == stem[k];
        if (same) return i;
    }
    return AW_NO_SITE;
}
// How worn whole concrete is at a world point: 1 at an abandoned place, 0.5 at mc2_06's base, a quarter everywhere else (cd_amount in the shader).
inline float strengthAt(std::string_view mission, float x, float y) {
    const int i = siteOf(mission);
    const AwSite& s = kAwSites[i];
    if (!(x >= s.x0 && y >= s.y0 && x < s.x0 + 8.0f * s.nx && y < s.y0 + 8.0f * s.ny)) return AW_LIVED_IN;
    return i == AW_HALF_SITE ? 0.5f : 1.0f;
}
inline int g_awSite = AW_NO_SITE;   // written by mc2airfield::setMission
#define AW_HOME (::mc2airfield::g_awSite == 0)   // mc2_01: its runways and dirt lie at fixed places
#define AW_AMOUNT (::mc2airfield::g_awSite == AW_HALF_SITE ? 0.5f : 1.0f)
#define AW_X0 (::mc2airfield::kAwSites[::mc2airfield::g_awSite].x0)
#define AW_Y0 (::mc2airfield::kAwSites[::mc2airfield::g_awSite].y0)
#define AW_NX (::mc2airfield::kAwSites[::mc2airfield::g_awSite].nx)
#define AW_NY (::mc2airfield::kAwSites[::mc2airfield::g_awSite].ny)
#include "../shaders/vulkan/include/airfield_wear.slang"
#undef AW_OUTF
#undef AW_FN
}
