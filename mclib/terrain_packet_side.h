// Exact-square terrain packet size check (no engine deps, unit tested).
#pragma once
#include <cstddef>

namespace mc2terrain {

// Side of the vertex grid a packet of `packetBytes` holds, or 0 when it is not exactly side*side vertices.
// A floor(sqrt) side let a 3602-vertex packet size a 60x60 grid and then copy 3602 vertices into it.
inline long exactSquareSide(size_t packetBytes, size_t vertexBytes) {
    if (vertexBytes == 0 || packetBytes == 0 || packetBytes % vertexBytes != 0) return 0;
    const size_t count = packetBytes / vertexBytes;
    size_t side = 0;
    while (side * side < count && side < 65536) ++side;
    return (side * side == count) ? static_cast<long>(side) : 0;
}

} // namespace mc2terrain
