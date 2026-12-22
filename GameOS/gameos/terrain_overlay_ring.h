// terrain_overlay_ring.h -- when the terrain overlay must skip a frame because the frame ring grew under a set the terrain run already bound. Pure, no Vulkan.
#pragma once

#include <cstdint>

namespace mc2vk {

// ringBound[k] = the ring buffer binding k points at (0 = not yet pointed: write_descriptors cleared it, sync_ring_bindings points it). Growth only
// counts when the terrain run bound the set this frame and a binding points at a different, non-null buffer; a set the overlay bound itself, or a
// cleared binding, is not growth and the overlay must draw.
template <class Handle>
inline bool overlayRingGrew(bool runBoundSet, const Handle (&ringBound)[4], const Handle (&ring)[4]) {
    if (!runBoundSet) return false;
    for (int k = 0; k < 4; ++k)
        if (ringBound[k] != Handle{} && ringBound[k] != ring[k]) return true;
    return false;
}

}  // namespace mc2vk
