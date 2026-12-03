//--------------------------------------------------------------------------
// LZ Compress Routine
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include <climits>
#include <zlib.h>

#include "lz.h"

size_t LZCompress(MemoryPtr output, MemoryPtr input, size_t inputSize)
{
    if (inputSize > ULONG_MAX)
        return 0;

    const auto bytes = static_cast<uLong>(inputSize);
    uLongf stored = compressBound(bytes);
    if (stored < bytes || compress(output, &stored, input, bytes) != Z_OK)
        return 0;
    return stored;
}
