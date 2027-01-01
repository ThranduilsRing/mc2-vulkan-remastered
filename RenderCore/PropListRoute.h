#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

// Static-prop colour island draw lists: the single source of the eight-list layout (vulkan_color_prop_island.cpp,
// color_prop_cull.comp.slang read the same slots). Command-buffer order is opaque, core, fringe, late; each stage has a
// single-sided list followed by a double-sided one (+kDouble: cull none, back-face lighting).
namespace PropList {
constexpr uint32_t kOpaque = 0, kCore = 2, kFringe = 4, kLate = 6, kDouble = 1, kCount = 8;
constexpr uint32_t kOpaqueDoubleSided = kOpaque + kDouble;
constexpr uint32_t kNoList = ~0u;

struct CoreRoute { uint32_t list; bool alphaTestable; bool opaquePrefix; bool doubleSidedSeen; };

// Core-pass list of one packet. Routed per packet by its baked alpha-test bit (not by the type's alpha class, which
// is true for every packet of an alpha-mixed type, trunks included). A packet stays in an opaque list only while every
// earlier packet of its type was opaque, so a coplanar later packet still wins the GEQUAL tie against an earlier one.
// Single-sided packets take the back-face-culling opaque pipeline; double-sided ones (tree materials) cull nothing.
// kOpaque draws before kOpaqueDoubleSided, so a single-sided packet after a double-sided opaque one ends the prefix
// (it goes to kCore) to keep the type's draw order monotonic: kOpaque -> kOpaqueDoubleSided -> kCore.
// A packet in a core list keeps its own double-sided half (+kDouble).
constexpr CoreRoute routeCore(bool opaquePrefix, int alphaTest, bool doubleSided, bool doubleSidedSeen = false) {
    const bool testable = alphaTest != 0;
    const bool prefix = opaquePrefix && !testable && (doubleSided || !doubleSidedSeen);
    return {(prefix ? kOpaque : kCore) + (doubleSided ? kDouble : 0u), testable, prefix,
            doubleSidedSeen || (prefix && doubleSided)};
}

// Tier 0 is the full-detail mesh and keeps its soft fringe; coarser override-tree tiers take the hard cutout only.
constexpr bool tierSkipsFringe(uint32_t tier) { return tier >= 1; }

// Soft-fringe re-draw list of one packet, or kNoList. Only packets the fragment shader can alpha-test (the per-packet
// bit) get one: class 1 -> kFringe, class 2 -> kLate. An opaque packet of an alpha-ON type (a trunk) gets none; a
// coarse tier (lodSkipsLate) takes the hard cutout only.
constexpr uint32_t routeFringe(int alphaTest, bool doubleSided, bool lodSkipsLate) {
    if (alphaTest == 0 || lodSkipsLate) return kNoList;
    return (alphaTest == 2 ? kLate : kFringe) + (doubleSided ? kDouble : 0u);
}

// A crown's soft-fringe and late rows are clipped whole by the vertex shader (color_prop_tier1.vert.slang, "Tree on a fringe
// row"), so the caller leaves them out. Same test as the shader: the table is on the card, the type has a crown (canopyY > 0,
// or < -4096 for the turned form; exactly -4096 is none) and the instance is no window (flags bit 1).
constexpr bool crownDropsFringe(bool hotReady, float canopyY, bool window) {
    return hotReady && (canopyY > 0.0f || canopyY < -4096.0f) && !window;
}

// The shader's canopy word of a type: row typeID*3+1, .w of the 12-float entry; 0 when the entry is not wholly in the table.
inline float canopyYOfType(std::span<const float> hot, uint32_t typeID) {
    const size_t base = static_cast<size_t>(typeID) * 12u;
    return base + 11u < hot.size() ? hot[base + 7u] : 0.0f;
}

// One run of one type: true when it has a crown and no instance is a window. Looks at the instances only for a type
// that has a crown.
template<class Instance>
bool runDropsFringe(bool hotReady, std::span<const float> hot, uint32_t typeID, std::span<const Instance> run) {
    if (!crownDropsFringe(hotReady, canopyYOfType(hot, typeID), false)) return false;
    for (const Instance& inst : run)
        if (inst.flags & 2u) return false;
    return true;
}

// Topology key of a run: type in the upper half (its top bit carries the fringe decision), recipe in the lower.
constexpr uint64_t runKey(uint32_t type, uint32_t recipe, bool dropsFringe) {
    return (static_cast<uint64_t>(type) << 32) | recipe | (dropsFringe ? (1ull << 63) : 0ull);
}
}
