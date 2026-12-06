// Which static-prop types are self-lit cards (drawn double-sided). Header-only, so it is unit-tested.
#pragma once
#include <cstdint>
#include <span>

namespace mc2_prop {

// Vertex light tag the static-prop batcher writes into a self-lit card (shaders/vulkan/color_prop_tier1.vert reads the same value).
inline constexpr uint32_t kSelfLitCardTag = 0xfcffffffu;

// A stock self-lit card (the power generator's spinning Coil) tags every vertex 0xffffffff
// ("other light, add as authored"). An imported override (GLB/FBX, or the load placeholder) also
// defaults to 0xffffffff when it has no authored colours, so imports are never cards.
template <class Vertex>
inline bool isSelfLitTwoSidedCard(bool importedMesh, std::span<const Vertex> verts)
{
    if (importedMesh || verts.empty())
        return false;
    for (const Vertex& v : verts)
        if (v.aRGBLight != 0xffffffffu)
            return false;
    return true;
}

} // namespace mc2_prop
