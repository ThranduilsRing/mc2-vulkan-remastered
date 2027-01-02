#pragma once
//===========================================================================//
// File:	 gameos/prelude.hpp
//
// Compiler setup, platform split and the base includes every GameOS topic needs
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
// Compiler warning suppression (MSVC builds only).
#if defined(PLATFORM_WINDOWS)
#pragma warning(disable: 4725 4127 4200 4201 4514)  // fdiv, constant conditional, zero-size array, nameless struct, unreferenced inline
#endif

#if defined(_ICECAP)
#include "icecap.h"
#endif

#include <inttypes.h>
#include <cstdarg>
#include <string>   // TERRAIN-SHADOW-GUARD-1: mc2TerrainShadowSunDefine()
#include <span>
#include "../../../mclib/mc2_czstring.h"
// <new> is deliberately not included: GameOS supplies its own operator new / delete.
// Platform split: calling conventions and the cycle counter.
#if !defined(PLATFORM_WINDOWS)
// The calling-convention keywords mean nothing off Windows.
#define __stdcall
#define _stdcall
#define __cdecl
#include <stdlib.h>  // size_t
#include <errno.h>
#include <signal.h>  // raise, SIGTRAP
#include <string.h>
#include "../platform_windows.h"

static inline uint64_t rdtsc()
{
	return mc2ReadCycleCounter();
}
#else  // PLATFORM_WINDOWS
#include <memory.h>
#include "../../../Platform/win32/NativeSdk.hpp"
static inline uint64_t rdtsc()
{
	return __rdtsc();
}
#endif
// Vector and matrix types.
#include "utils/vec.h"

