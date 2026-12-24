//---------------------------------------------------------------------------
//
// LZ Compress/Decompress Headers
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef LZ_H
#define LZ_H
#include <stddef.h> // size_t in the public compression signatures

//---------------------------------------------------------------------------
using MemoryPtr = unsigned char*;
size_t LZDecomp (MemoryPtr dest, MemoryPtr src, size_t srcLen, size_t destMax);
// Packs src into dest as one plain zlib stream; returns the bytes stored, 0 on failure. There is no size to check dest
// against: it must have room for zlib's compressBound(srcLen).
size_t LZCompress(MemoryPtr dest, MemoryPtr src, size_t srcLen);

//---------------------------------------------------------------------------
#endif
