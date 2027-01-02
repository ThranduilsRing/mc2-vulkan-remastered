#pragma once
//===========================================================================//
// File:	 gameos/debug.hpp
//
// Code armor: STOP, PAUSE, SPEW and the assertion macros
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"

#pragma pack(push,4)
//
//
//
//
//
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// **************************	  CODE ARMOR     ****************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
//
//
// Enter the visual C debugger
//
#if !defined(PLATFORM_WINDOWS)
#define ENTER_DEBUGGER raise(SIGTRAP);
#elif defined(_WIN64)
#define ENTER_DEBUGGER ::DebugBreak();
#else
#define ENTER_DEBUGGER _asm int 3
#endif
//
// Check !=0 only in debug builds (can be continued)
//
#ifdef _ARMOR
#define gosASSERT(x)	do { if(!(x)&&ErrorHandler(gos_ErrorVerify+gos_ErrorNoRegisters,#x)) ENTER_DEBUGGER } while(0)
#else
#define gosASSERT(x)	((void)0)
#endif
//
// Report an error if the condition is false
//
#ifdef _ARMOR
#define gosREPORT(x,Message)	do { if(!(x)&&ErrorHandler(gos_ErrorMessage+gos_ErrorNoRegisters,Message)) ENTER_DEBUGGER } while(0)
#else
#define gosREPORT(x,Message)	((void)0)
#endif
//
// STOP(x) and PAUSE(x): in every build we ship they write one line (to stderr, the log; on Windows also to the debugger), STOP also counts it (mc2_stop_count.h), and both RETURN. The code after them runs.
// gosASSERT, gosREPORT and SPEW are compiled to nothing outside a Debug build; so is the C assert() (RelWithDebInfo defines NDEBUG).
// New code: MC2_VERIFY (mc2_verify.h) for a broken rule, mc2::content::error (mclib/content_error.h) for a bad data file, and return the failure to the caller.
//
#define STOP(x)		do { if(InternalFunctionStop x) ENTER_DEBUGGER } while(0)
//
// Display a message and enter exception handler (can be continued)
//
#define PAUSE(x)	do { if(InternalFunctionPause x) ENTER_DEBUGGER } while(0)
//
// Displays a message to the debuglog or OutputDebugString  -  Three parameters are required.
//
// 1st parameter is the group of the message - different groups can be enabled or disabled by putting them in Environment.spew, 0 means all the time
//
//  eg: "Stuff_Math"
//
// 2nd parameter is a printf style string
//  eg: "%d beans used.",BeansUsed
//
#ifdef _ARMOR
#define SPEW(x)		InternalFunctionSpew x
#else
#define SPEW(x)		((void)0)
#endif

void* operator new(size_t size);
#if defined(PLATFORM_WINDOWS)
void operator delete(void* ptr);
#else
void operator delete(void* ptr) noexcept;
#endif

//
// Types used by GameOS
//

#ifndef GUID_DEFINED
#define GUID_DEFINED
struct _GUID
{
    unsigned long Data1;
    unsigned short Data2;
    unsigned short Data3;
    unsigned char Data4[8];
    bool operator==(const _GUID& rhs) const
    {
        return Data1 == rhs.Data1 && Data2 == rhs.Data2 && Data3 == rhs.Data3
            && memcmp(Data4, rhs.Data4, sizeof(Data4)) == 0;
    }  // operator==
    bool operator!=(const _GUID& rhs) const { return !(*this == rhs); }
}; using GUID = _GUID;
#endif /* GUID_DEFINED */


//
// Handles to internal structures
//
using HGOSAUDIO = class gosAudio*; // sebi
using HGOSMUSIC = struct gos_Music*;
using HGOSVIDEO = struct gos_Video*;
using HGOSFILE = struct gosFileStream*;
using HGOSFONT3D = class gosFont*;
using HGOSFORCEEFFECT = struct gosForceEffect*;
using HSTRRES = struct gos_StringRes*; //sebi
using HGOSRENDERMATERIAL = class gosRenderMaterial*; //sebi
// Application-level settings
#pragma pack(pop)
