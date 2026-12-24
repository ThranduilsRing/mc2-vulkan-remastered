//--------------------------------------------------------------------------
// LZ Compress Routine
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include <utility>
#include <zlib.h> // compress, compressBound

#include "lz.h"

// The name is historical: the output is a zlib stream at the default level.
size_t LZCompress(MemoryPtr dest, MemoryPtr src, size_t srcLen)
{
    // zlib counts in uLong, which has 32 bits on Windows; close to its limit the size bound wraps around.
    const auto srcBytes = static_cast<uLong>(srcLen);
    uLongf packedBytes = compressBound(srcBytes);
    const bool countable = std::in_range<uLong>(srcLen) && packedBytes >= srcBytes;
    return countable && compress(dest, &packedBytes, src, srcBytes) == Z_OK ? packedBytes : 0;
}
