#pragma once
//===========================================================================//
// File:	 gameos/time.hpp
//
// Time API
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

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// *****************************	TIME API	******************************* //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
// Return the current game time in seconds. This is updated only once every game
// loop. At the start of the game it is set to 0.0
//
// Environment.MaxTimeDelta can be set to limit the largest time span returned by this call.
//  For example, if this value was set to 0.25 then the largest time difference between two
//  'game frames' will be 0.25 seconds. Any time greater than this will be ignored and it will
//  be reported to the game at only 'MinimumTimeDelta' has elapsed. This will smooth out CDROM
//  spin up times, or time spent inside the Visual C debugger.
//
//
// If 'RealTime' is set to 1 the time returned will NOT pause during ModalScripts. (And may be very different from normal gos_GetElapsedTime)
//
double __stdcall gos_GetElapsedTime( int RealTime=0 );












#pragma pack(pop)
