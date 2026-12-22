#pragma once
#include <cstdint>

// WINDOWS-1221: a building's lit-window core is a "LitWin_" leaf the original draws untextured in the building's window colour,
// seen through the holes of its wall texture. BUILDING-GLASS-1 (vegetation_cutout.h) fills those holes with dark glass, which
// hides the core, so color_prop_tier1 lights that glass at night for the leaves that carry this bit.
namespace mc2::prop_lit_core {

// GpuStaticPropInstance.flags bit 8: a body leaf of a building whose lit-window core has its lights on.
inline constexpr uint32_t kInstanceFlag = 1u << 8;

// The core itself is a window leaf, lit by its own vertex tags, so only the other leaves of the building take the bit.
// An alpha-test leaf (instance bit 2) never takes it: shadow_prop.vert reads every bit above 7 of such a leaf as the forest bake
// (a lower shadow cutoff), so the two uses of bit 8 may not meet on one leaf.
constexpr uint32_t leafFlag(bool buildingHasLitCore, bool leafIsWindow, bool leafIsAlphaTest) {
    return buildingHasLitCore && !leafIsWindow && !leafIsAlphaTest ? kInstanceFlag : 0u;
}

} // namespace mc2::prop_lit_core
