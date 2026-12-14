#pragma once
// Pure validation for an indexed triangle list before it is expanded into a plain list.
// gosASSERT is compiled out in release, so draw code calls this instead of trusting the caller.
#include <cstdint>

inline bool indexedTrisValid(const void* vertices, int numVertices, const uint16_t* indices, int numIndices)
{
    if(!vertices || !indices || numVertices < 0 || numIndices < 0 || (numIndices % 3) != 0)
        return false;
    for(int i = 0; i < numIndices; ++i)
        if(static_cast<int>(indices[i]) >= numVertices)
            return false;
    return true;
}
