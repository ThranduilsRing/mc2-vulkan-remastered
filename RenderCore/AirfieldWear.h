// AirfieldWear.h -- the CPU side of the airfield wear mask (mc2_01). The formulas are the shader's own file, included here, so
// the two cannot differ. No dependencies. Inputs: world x, y and the distance inward from the concrete/road edge (wu).
//   mc2airfield::awEval(x, y, d, noGrass, tree).grass   0..1, how much grass may stand there
//   mc2airfield::awTint(painted, lum, channel, ..) the worn surface colour (blade foot)
// For the edge distance of a loaded mission use GameOS/gameos/airfield_wear_table.h.
#pragma once
#include <cmath>
#include <cstdint>

namespace mc2airfield {
using std::abs;
using std::floor;
using std::sqrt;
using uint = std::uint32_t;
#define AW_FN inline
#define AW_OUTF float&
#include "../shaders/vulkan/include/airfield_wear.slang"
#undef AW_OUTF
#undef AW_FN
}
