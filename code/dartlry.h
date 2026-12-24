//***************************************************************************
//
//	dartlry.h -- File contains the Artillery Strike Object
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef DARTLRY_H
#define DARTLRY_H

//---------------------------------------------------------------------------

class ArtilleryChunk;
using ArtilleryChunkPtr = ArtilleryChunk*;

class ArtilleryType;
using ArtilleryTypePtr = ArtilleryType*;

class Artillery;
using ArtilleryPtr = Artillery*;

class CameraDroneType;
using CameraDroneTypePtr = CameraDroneType*;

class CameraDrone;
using CameraDronePtr = CameraDrone*;

//---------------------------------------------------------------------------

enum {
	ARTILLERY_SMALL,
	ARTILLERY_LARGE,
	ARTILLERY_SENSOR,
	NUM_ARTILLERY_TYPES
};

// A script's strike: ours, or MechCommander 1's object number (its missions and the stock orders library use them; they did nothing).
constexpr long scriptStrikeType(long type) {
	switch (type) {
		case 248: case 507: return ARTILLERY_LARGE;
		case 249: case 508: return ARTILLERY_SMALL;
		case 250: case 509: return ARTILLERY_SENSOR;
		default: return type;
	}
}
static_assert(scriptStrikeType(507) == ARTILLERY_LARGE && scriptStrikeType(508) == ARTILLERY_SMALL && scriptStrikeType(1) == ARTILLERY_LARGE);

//***************************************************************************

#endif

