#pragma once
// Pure validation for an indexed triangle list before it is expanded into a plain list.
// gosASSERT is compiled out in release, so draw code calls this instead of trusting the caller.
#include <cstdint>
#include <span>

inline bool indexedTrisValid(const void* vertices, int numVertices, std::span<const uint16_t> indices)
{
    if(!vertices || numVertices < 0 || (indices.size() % 3) != 0)
        return false;
    for(const uint16_t idx : indices)
        if(static_cast<int>(idx) >= numVertices)
            return false;
    return true;
}
