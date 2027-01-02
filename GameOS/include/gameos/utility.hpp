#pragma once
//===========================================================================//
// File:	 gameos/utility.hpp
//
// Utility API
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
#include "memory.hpp"
#include "input.hpp"
#include "time.hpp"
#include "registry.hpp"
#include "net_status.hpp"

#pragma pack(push,4)

//////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////
// *************************    UTILITY API	  ************************* //
//////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////
//
// Seed the random number generator
//
void __stdcall gos_srand( unsigned int seed );
//
// Return a random number between 0 and 32767
//
int __stdcall gos_rand();





















#pragma pack(pop)
