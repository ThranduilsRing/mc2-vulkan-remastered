#pragma once
//===========================================================================//
// File:	 gameos/memory.hpp
//
// File and memory API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"
#include "video.hpp"
#include "sound.hpp"
#include "localization.hpp"
#include "font.hpp"

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// ****************************	   FILE API	   ******************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
//
// Read a whole file into memory.
//
// The whole file in read into memory, MemoryImage will point to the start of the file,
// Size will be the size of the file.
//
void __stdcall gos_GetFile( mc2::czstring FileName, BYTE** MemoryImage, SIZE_T* Size );


//
// Opens a memory mapped file - returns a handle that must be passed to the Close function below.
//
void* __stdcall gos_OpenMemoryMappedFile( mc2::czstring FileName, BYTE** MemoryImage, DWORD* Size );

//
// Closes a memory mapped file
//
auto __stdcall gos_CloseMemoryMappedFile(void* address) -> void;


















//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// **************************	   MEMORY API	   **************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
//
// IMPORTANT: to gather information about memory leaks in your application, you
// must have "GameOS_Memory" in your Environment.spew variable. Also, you can
// adjust the call stack trace info via the Environment.memoryTraceLevel variable.
// A good default level is 5. Also be aware that in Profile and Release
// compilation modes, no call stack information is gathered.
//
//////////////////////////////////////////////////////////////////////////////////

// Allocations use the engine allocator.
void* __stdcall gos_Malloc(size_t bytes);
void __stdcall gos_Free(void* ptr);












#pragma pack(pop)
