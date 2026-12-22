// shadow_draw_plan.h -- how a list of caster draws is laid into the draw ring's chunks and indirect calls. Pure, no Vulkan.
// WHY: a ring chunk holds a fixed number of records and one vkCmdDrawIndexedIndirect takes at most maxDrawIndirectCount of them; a list that does not fit
// one chunk or one call is split into pieces, never truncated.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mc2vk {

// Spec floor of maxDrawIndirectCount when multiDrawIndirect is enabled.
constexpr uint32_t kMinMaxDrawIndirectCount = 65535;

struct DrawPiece { uint32_t chunk, first, count; };   // `count` draws of the list, written at record index `first` of chunk `chunk`

// Splits `n` draws into pieces of at most min(cap, maxIndirect) that each fit the room left in their chunk. (chunk, cursor) is the ring's write position
// (cursor = records already used in `chunk`); both advance past the planned pieces. A full chunk moves on to the next one.
inline std::vector<DrawPiece> planDrawPieces(size_t n, uint32_t cap, uint32_t maxIndirect, uint32_t& chunk, uint32_t& cursor) {
    std::vector<DrawPiece> out;
    if (!cap) return out;
    const uint32_t most = (std::min)(cap, maxIndirect ? maxIndirect : 1u);
    while (n) {
        if (cursor >= cap) { ++chunk; cursor = 0; }
        const uint32_t take = static_cast<uint32_t>((std::min<size_t>)({n, static_cast<size_t>(cap - cursor), static_cast<size_t>(most)}));
        out.push_back({chunk, cursor, take});
        cursor += take; n -= take;
    }
    return out;
}

}  // namespace mc2vk
