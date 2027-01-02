#pragma once
//===========================================================================//
// File:	 gameos/video.hpp
//
// Video API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// ******************************	VIDEO  API	  ***************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////
// An enumeration of the various commands to the Video playback API.
enum gosVideo_Command
{
	gosVideo_SeekTime = 1, 			// Seek to a frame or timestamp in hVideo
	gosVideo_SetCoords	= 2,		// Set the destination coordinates of <hVideo> via <dwOriginX/Y>
	gosVideo_SetScale = 4,			// Change the scale of <hVideo> on the fly via <fScaleOfX/Y>
	gosVideo_Volume = 8,			// Set the volume of the multiVideo
	gosVideo_Panning = 16			// Set the pan of the multiVideo
};

//////////////////////////////////////////////////////////////////////////////////
// An enumeration of the various states the video playback can be in.
enum class gosVideo_PlayMode : int
{
	gosVideo_PlayOnceHide,		// The Video is currently playing (will hide when done)
	gosVideo_PlayOnceHold,		// The Video is currently playing (will hold when done)
	gosVideo_Loop,				// The Video is currently in continuous play mode
	gosVideo_Stop,				// The Video is stopped
	gosVideo_Pause,				// The Video has been paused
	gosVideo_Continue			// SET ONLY: continue a paused Video
};
using enum gosVideo_PlayMode;

//////////////////////////////////////////////////////////////////////////////////
// This structure is used to send and receive information about a particular video
// resource. Each command (above) requires specific info to be initialized in the
// structure below in order to properly carry out that command. For this data,
// consult the comments listed under the appropriate command (listed above).
struct _gosVideo_Info
{
	char *					lpstrPath;		// string specified path to data
	gosVideo_PlayMode		ePlayMode;		// the play mode (see above)
	gosVideo_PlayMode		ePlayStatus;	// the play mode (see above)
	DWORD					dwOriginX;		// x coord on dest. surf for video
	DWORD					dwOriginY;		// y coord on dest. surf for video
	float					fScaleOfX;		// ratio of displayed to orgininal width
	float					fScaleOfY;		// ratio of displayed to orgininal height
	float					fDurationSec;	// read-only duration of video (hundredth of a second)
	float					fSoFarSec;		// current play position (hundredth of a second)
	unsigned char *			lpData;			// RGB data
	DWORD					dwSurfaceWidth;	// read-only width of video surface
	DWORD					dwSurfaceHeight;// read-only height of vidoe surface
	DWORD					dwPitch;		// read-only pitch of video surface
	DWORD					dwWidth;		// read-only width of video
	DWORD					dwHeight;		// read-only height of vidoe
}; using gosVideo_ResourceInfo = _gosVideo_Info;

//////////////////////////////////////////////////////////////////////////////////
// Send a command to an existing video resource or create a new video resource.
// Consult the structures/enums listed above for more information.
//
void __stdcall gosVideo_CreateResource( HGOSVIDEO* Handle, char* filename );
void __stdcall gosVideo_CreateResourceAsTexture( HGOSVIDEO* Handle, DWORD* hTex, char* filename );
void __stdcall gosVideo_DestroyResource( HGOSVIDEO* Handle );
void __stdcall gosVideo_GetResourceInfo( HGOSVIDEO Handle, gosVideo_ResourceInfo* gvi );

void __stdcall gosVideo_SetPlayMode( HGOSVIDEO Handle, enum gosVideo_PlayMode gvpm );
void __stdcall gosVideo_Command( HGOSVIDEO Handle, enum gosVideo_Command vc, float x, float y = 0.0f );


















#pragma pack(pop)
