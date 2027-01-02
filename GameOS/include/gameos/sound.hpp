#pragma once
//===========================================================================//
// File:	 gameos/sound.hpp
//
// Sound API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"
#include "video.hpp"

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// ****************************	   SOUND API	 ****************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
// This define serves as a reminder that access to global sound properties such as
// overall volume and panning is handled on channel -1. Use the define below for
// legibility.
//
inline constexpr int gosAudio_Mixer = -1;

////////////////////////////////////////////////////////////////////////////////////////////////////////
// These properties can be assigned to any channel via the gosAudio_AllocateChannelSliders
// function-- only allocate the sliders you intend to use on each channel-- this improves
// both hardware and software performance.
//
enum gosAudio_Properties
{
	gosAudio_Common = 1,				//
	gosAudio_Volume = 2,				// Volume can be adjusted independently of mixer (0.0 = silence, 1.0 = full volume)
	gosAudio_Panning = 4,				// Panning can be adjusted independently of mixer (-1.0 = left, 0 = center, +1 = right)
	gosAudio_Frequency = 8,				// Frequency can be adjust independently of mixer (< 1.0 = lower freq, 1.0 = normal, 2 = 2x, etc.)
	gosAudio_SeekTime = 16,				// RESERVED
	gosAudio_Position = 32,				// * The 3D position can be set
	gosAudio_Velocity = 64,				// * The 3D velocity can be set
	gosAudio_FrontOrientation = 128,	// Mixer only: set the front and top orientation of "ears." The front vector points in the direction
	gosAudio_TopOrientation = 256, 		// of the listener's nose, and the top vector points out the top of the listener's head. By default,
										// the front vector is (0,0,1.0) and the top vector is (0,1.0,0).
	gosAudio_MinMaxDistance = 512,		// * Under minimum distance, volume is max; Over maximum distance, volume is zero
	gosAudio_Doppler = 1024,			// Mixer only: 1.0f is real world, 2.0f is twice real world
	gosAudio_Rolloff = 2048,			// Mixer only: 1.0f is real world, 2.0f is twice real world
	gosAudio_Distance = 4096,			// Mixer only: position/velocity adjustment: 1.0f = same, 2.0f = double position/velocity
	gosAudio_Reverb = 8192,				// .0f to 2.0f ( < 1.0 = muffled, > 1.0 = exagerated)
	gosAudio_Decay = 16384,				// .1f to 20.0f (in seconds)
	gosAudio_ConeAngles = 32768,		// expressed as degrees. 1st parameters is inner (full volume), second is outer (fully attenuated)
	gosAudio_ConeOrientation = 65536	// direction in which the cone points.
};

////////////////////////////////////////////////////////////////////////////////////////////////////////
// This enum is used to set or return the client's speaker configuration. Note that gosAudio_DegreeArc<x> may be bitwise OR'd into
// the speaker type if the speaker type is gosAudio_Stereo.
//
enum gosAudio_SpeakerConfig				
{
	gosAudio_Headphones = 1,			// The client system uses a pair of headphones for aural feedback
	gosAudio_Monaural = 2,				// The client system has only one speaker attached
	gosAudio_Quadraphonic = 4,			// The system is using a four-speaker system
	gosAudio_Stereo = 8,				// This is a typical system configuration: two speakers, left and right
	gosAudio_Surround = 16,				// The client system has several (more than four) speakers wired in
	gosAudio_DegreeArc5 = 32,			// For a stereo system, the user may specify the arc over which the two speaker lie
	gosAudio_DegreeArc10 = 64,
	gosAudio_DegreeArc20 = 128,
	gosAudio_DegreeArc180 = 256
};

////////////////////////////////////////////////////////////////////////////////////////////////////////
// Sound Channels can be in one of the following states
//
enum class gosAudio_PlayMode : int
{
	gosAudio_PlayOnce,				// Play the channel's resource once and then end
	gosAudio_Loop,					// Continually play the channel's resource, looping after each iteration
	gosAudio_Pause,					// Pause the sound, a Continue will resume the sound from where it was paused
	gosAudio_Continue,				// SET ONLY: continue a sound that was paused.
	gosAudio_Stop,					// Silence the channel and stop processing the resource
};
using enum gosAudio_PlayMode;
////////////////////////////////////////////////////////////////////////////////////////////////////////
// Resource Types
//
enum class gosAudio_ResourceType : int
{
	gosAudio_CachedFile,			// Pull a WAV file from disk, parse it, and copy the raw sound data into system memory
	gosAudio_UserMemory,			// Use a preloaded WAV already in the client's system memory. Note: This memory must remain intact until this resource is destroyed
	gosAudio_UserMemoryDecode,		// Use a preloaded WAV already in the client's system memory. Note: Unlike UserMemory, UserMemoryDecode deciphers the waveformat itself.
	gosAudio_UserMemoryPlayList,	// Play a series of same-format WAVs back to back, played from memory-mapped WAVs
	gosAudio_StreamedFile,			// Leave the sound data on disk, streaming only the data when needed. Note: only volume and pan affect streamed files
	gosAudio_StreamedMusic,			// Leave the sound data on disk, play a non-PCM/ADPCM song.
	gosAudio_StreamedFP				// Streamed from a file pointer
};
using enum gosAudio_ResourceType;

////////////////////////////////////////////////////////////////////////////////////////////////////////
// The format structure, for describing the format of sound resources
//
struct _gosAudio_Format
{
	WORD  wFormatTag;				// Waveform-audio format type. 1=PCM, 2=Microsoft ADPCM.
	WORD  nChannels; 				// 1=Mono, 2=Stereo.
    DWORD nSamplesPerSec;			// Sample rate, 11025Hz, 22050Hz or 44100Hz.
	DWORD nAvgBytesPerSec;          // Normally, nBlockAlign * nSamplesPerSec
	WORD  nBlockAlign; 				// Normally, wBitsPerSample / 8 * nChannels
    WORD  wBitsPerSample;			// Bits per sample for the wFormatTag format type. If wFormatTag is 1 (PCM), then wBitsPerSample should be equal to 8 or 16.
	WORD  cbSize;					// Size, in bytes, of extra format information appended to the end of the WAVEFORMATEX structure. For PCM's, this should be set to 0. For ADPCM, this should be set to 32.
}; using gosAudio_Format = _gosAudio_Format;

////////////////////////////////////////////////////////////////////////////////////////////////////////
// For gosAudio_UserMemoryPlayList resources, fill in the structure below and pass it in. The information
// in the structure itself as well as the pointers within the arrays will be copied, so the structures
// can be discarded once the resource has been created
//
struct gosAudio_PlayList
{
	DWORD		m_dwListLength;		// Number of sample in the playlist
	DWORD *		m_lpSoundData;		// A array of pointers pointing to the start of each memory-mapped WAV file.
	DWORD *		m_lpDataLength;		// The size of each corresponding sample in the playlist
};

////////////////////////////////////////////////////////////////////////////////////////////////////////
// This structure is used to return important information about a particular resource.
//
struct _gosAudio_ResourceInfo
{
	char *					lpstrPath;		// the path or name of the resource queried
	gosAudio_ResourceType	eType;			// see above
	gosAudio_Format			sFormat;		// 1 = PCM, 2 = ADPCM
	DWORD					dwSizeInBytes;	// size of the data portion of the WAV
	float					fDuration;		// in seconds
}; using gosAudio_ResourceInfo = _gosAudio_ResourceInfo;

////////////////////////////////////////////////////////////////////////////////////////////////////////
// GetChannelInfo returns all the following information when inquiring about a channel. Note that
// the later portion is specific to the Mixer (channel -1)
//
struct _gosAudio_ChannelInfo
{
	HGOSAUDIO			hAudio;
	DWORD				dwProperties;				// A bitwise flag field specifying which sliders have been allocated to it.
	gosAudio_PlayMode	ePlayMode;					// The current playmode of the channel
	float				fVolume;					// The current volume (0.0 - 1.0) of the channel
	float				fPanning;					// The current panning (-1.0 - +1.0) of the channel
	float				fFrequency;					// The current frequency (>0 - +#) of the channel
	float				fCompletionRatio;			// 0-100.0.
	float				fPosX, fPosY, fPosZ;		// If the channel is 3d, the position of the emitter/listener
	float				fVelX, fVelY, fVelZ;		// If the channel is 3d, the velocity of the emitter/listener
	float				fMinDistance, fMaxDistance;	// MinDistance under which sound is at full volume, MaxDistance after which sound too far away to be heard
	float				fConeInner, fConeOuter;		// The dimensions of the sound cone, in degrees
	float				fConeX, fConeY, fConeZ;		// The rotations applied to the sound cone, in radians

//////////////////////////////////////////////////////////////////////////////////
//	Mixer (channel -1) related
//
	DWORD				dwSpeakerConfig;			// The speaker setup of the mixer
	float				fFrontX, fFrontY, fFrontZ;	// The forward-facing vector of the user's "ears"
	float				fTopX, fTopY, fTopZ;		// The top-pointing vector of the listener
	float				fDoppler;					// Typically 1.0, this can be manipulated for a desired effect
	float				fRolloff;					// Typically 1.0, this can be change to match a desired effect
	float				fDistance;					// Typically 1.0, this defines meters/unit within the sound system
	float				fReverb;					// If available, the reverbation factor of all channels
	float				fDecay;						// If available, the decay factor of all channels
}; using gosAudio_ChannelInfo = _gosAudio_ChannelInfo;

//////////////////////////////////////////////////////////////////////////////////
// Creates a resource to be played later
//
void __stdcall gosAudio_CreateResource( HGOSAUDIO* hgosaudio, enum gosAudio_ResourceType,  mc2::czstring file_name, gosAudio_Format* ga_wf = nullptr, void* data = nullptr, int size = 0, bool only2D = 0);
void __stdcall gosAudio_CreateResource( HGOSAUDIO * hgosaudio, mc2::czstring identifier_name, HGOSFILE file, DWORD offset, bool only2D = 0);

//////////////////////////////////////////////////////////////////////////////////
// Destroy a resource; any sounds currently playing using the ResourceID will be
//  stopped.
//  Any memory the SoundAPI associated with the resource will be freed.
//
void __stdcall gosAudio_DestroyResource( HGOSAUDIO* hgosaudio );

//////////////////////////////////////////////////////////////////////////////////
// This prepares the channel for a specific type of sound playback. Optimally,
// allocate only the properties that will need modification. Use a bitwise'd group
// of gosAudio_Properties to set what is needed.
//
void __stdcall gosAudio_AllocateChannelSliders( int Channel, DWORD properties);

//////////////////////////////////////////////////////////////////////////////////
// Prepare a channel to play a resource of any type.
//
void __stdcall gosAudio_AssignResourceToChannel( int Channel, HGOSAUDIO hgosaudio);

//////////////////////////////////////////////////////////////////////////////////
// Get and Set functions only operate if a channel has the property enabled
//  Channel number -1 used in SetVolume and SetPanning will alter the windows master
//  volume and balance
void __stdcall gosAudio_SetChannelSlider( int Channel, enum gosAudio_Properties, float value1, float value2 = 0.0f, float value3 = 0.0f );
void __stdcall gosAudio_GetChannelSlider( int Channel, enum gosAudio_Properties, float* value1, float* value2 = nullptr, float* value3 = nullptr );
// ACCESS-09: relative gain (0..1) applied after the volume mapping and clamp; reset to 1 by gosAudio_AssignResourceToChannel.
void __stdcall gosAudio_SetChannelGainScale( int Channel, float scale );
// ACCESS-09: fold the final mix to mono (every channel = the mean). Off by default; only a change reaches the mixer.
void __stdcall gosAudio_SetMonoDownmix( bool on );


//////////////////////////////////////////////////////////////////////////////////
// Play, Loop, Stop, Pause, or Continue a particular channel
//
void __stdcall gosAudio_SetChannelPlayMode( int Channel, enum gosAudio_PlayMode ga_pm );
//////////////////////////////////////////////////////////////////////////////////
// Determine the current play mode of a channel
//
gosAudio_PlayMode __stdcall gosAudio_GetChannelPlayMode( int Channel );




















#pragma pack(pop)
