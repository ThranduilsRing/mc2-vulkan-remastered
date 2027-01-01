#include "mc2_czstring.h"
#include "../code/tick_commit.h"
#include "Gates/preferences_legacy.h"
#include "sim_overlap.h"
#include "gameos_music_cache.h"
//---------------------------------------------------------------------------
// soundsys.cpp - This file is the sound system code
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//---------------------------------------------------------------------------
// Include files
#ifndef SOUNDSYS_H
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include"soundsys.h"
#endif

#ifndef SOUNDS_H
#include"sounds.h"
#endif

#ifndef CAMERA_H
#include"camera.h"
#endif

#include "platform_stdlib.h"

#include "Platform/VideoAudio.hpp"
#include <cstdio>
#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <array>
#include <format>
#include "../GameOS/gameos/utils/mc2log.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "access_audio.h"            // ACCESS-09 UI sounds volume
#include "sound_bank_source.h"
#include "fst_hash.h"
#include "vfs.h"
#include "Platform/NativeFile.hpp"
#include "Gates/render_options.h"

bool objectiveObservationEnabled();
void objectiveObservationWav(const char*, const char*, int, const char*, bool);

//---------------------------------------------------------------------------
// static globals
bool useSound = TRUE;
bool useMusic = TRUE;

namespace {
// The seven palette announcements have session lifetime. Playback borrows a
// resource; the sound system releases the cache when the device shuts down.
std::array<HGOSAUDIO, MAX_SUPPORT_SAMPLES> supportResources{};
// Borrowed only while SoundSystem owns the archive; warming runs on its thread.
PacketFile* supportPreloadFile = nullptr;
void releaseSupportPlayback(HGOSAUDIO& handle)
{
    if (handle && std::find(supportResources.begin(), supportResources.end(), handle) != supportResources.end())
        handle = nullptr;
    else
        gosAudio_DestroyResource(&handle);
}
}

constexpr float MAX_SENSOR_UPDATE_TIME = 5.0f;	//Seconds

float		SoundSystem::digitalMasterVolume = 0.99f;
float		SoundSystem::SFXVolume = 0.6f;
float		SoundSystem::musicVolume = 0.4f;
float		SoundSystem::radioVolume = 0.6f;
float		SoundSystem::bettyVolume = 0.7f;
long		SoundSystem::largestSensorContact = -1;

constexpr float FALLOFF_DISTANCE = 1500.0f;

// Limits on counts and packet sizes read from the sound setup and packet files; a larger value means a damaged file.
constexpr unsigned long MAX_SOUND_BITES = 4096;
constexpr long MAX_DIGITAL_MUSIC = 1024;
constexpr long MAX_SOUND_PACKET_BYTES = 64l * 1024l * 1024l;

void preloadSupportSample(unsigned id)
{
    if (!supportPreloadFile || id >= supportResources.size() || supportResources[id] ||
        id >= supportPreloadFile->getNumPackets()) return;
    if (supportPreloadFile->seekPacket(id) != NO_ERR) return;
    const long size = supportPreloadFile->getPacketSize();
    if (size <= 0 || size > MAX_SOUND_PACKET_BYTES) return;
    std::vector<uint8_t> wave(size);
    if (supportPreloadFile->readPacket(id, wave.data()))
        SoundSystem::createWaveResource(&supportResources[id], wave, "support.pak/" + std::to_string(id));
    if (supportResources[id])
        std::fprintf(stderr, "[AUDIO_CUE] resource=%p path=packet:support.pak/%lu caller=preloadSupport\n", static_cast<void*>(supportResources[id]), static_cast<unsigned long>(id));
}

// The channel a music crossfade slot plays on: slot 0 is STREAM1CHANNEL, slot 1 is STREAM2CHANNEL.
static int musicSlotChannel (int slot)
{
	return (slot == 0) ? STREAM1CHANNEL : STREAM2CHANNEL;
}

//---------------------------------------------------------------------------
// class SoundSystem
//---------------------------------------------------------------------------
void SoundSystem::destroy (void)
{
	pendingStreams.clear();
    supportPreloadFile = nullptr;
    releaseSupportPlayback(supportHandle);
    for (auto& resource : supportResources) gosAudio_DestroyResource(&resource);
    for (auto& sound : sounds) gosAudio_DestroyResource(&sound.resourceHandle);
    for (MusicSlot& slot : musicSlots) gosAudio_DestroyResource(&slot.handle);
    for (HGOSAUDIO* handle : {&stream3Handle, &bettyHandle, &supportHandle})
        gosAudio_DestroyResource(handle);
	gosAudio_ClearMusicCache();
	sounds.clear();
	digitalMusic.clear();
	bettySoundBite.clear();
	supportSoundBite.clear();

    soundDataFile.reset();
    bettyDataFile.reset();
    supportDataFile.reset();

}

//---------------------------------------------------------------------------
// The sound bank cannot be used as found: keep nothing of it, so every playback path sees an empty bank and stays silent.
bool SoundSystem::bankUnreadable ()
{
	MC2_LOG(Audio, Error, "sound bank unreadable: the game goes on without the sounds it could not read");
	sounds.clear();
	numSoundBites = 0;
	digitalMusic.clear();
	numDMS = 0;
	supportPreloadFile = nullptr;
	soundDataFile.reset();
	bettyDataFile.reset();
	supportDataFile.reset();
	numBettySamples = numSupportSamples = 0;
	return false;
}

//---------------------------------------------------------------------------
// The four files behind the bank as File::open would read them now.
static mc2::SoundBankSources currentBankSources ()
{
	mc2::SoundBankSources sources;
	const char* const dirs[4] = {soundPath, CDsoundPath, CDsoundPath, CDsoundPath};
	const char* const names[4] = {"sound.snd", "sound.pak", "betty.pak", "support.pak"};
	for (int i = 0; i < 4; i++)
	{
		std::string path = std::string(dirs[i]) + names[i];
		fst_normalize_loose_key_inplace(path.data());
		mc2::vfs::OpenedFile opened = mc2::vfs::openRead(path.c_str(), nullptr, true);
		if (opened.fd != -1)
			mc2::platform::CloseLooseFile(opened.fd);
		if (!opened.found())
			continue;
		sources[i].present = true;
		sources[i].archive = opened.layer + "|" + opened.owner + "|" + opened.physicalPath;
		sources[i].member = opened.pakMember.empty() && opened.fstMember >= 0 ? std::to_string(opened.fstMember) : opened.pakMember;
	}
	return sources;
}

//---------------------------------------------------------------------------
// Reads the bank again when another layer now serves one of its files. Only between missions: the pilots' radios borrow the packet files.
void SoundSystem::reloadForModLayers ()
{
	if (!useSound || !mc2::soundBankChanged(bankSources, currentBankSources()))
		return;
	for (int i = 0; i <= STREAM3CHANNEL; i++)
		gosAudio_SetChannelPlayMode(i, gosAudio_Stop);	// nothing may play from a resource that goes
	SoundSystem::destroy();
	init();
	init("sound");
	bankReloads++;
	MC2_LOG(Audio, Info, "sound bank read again for the mod layers: {} sound bites", numSoundBites);
}

//---------------------------------------------------------------------------
long SoundSystem::init (mc2::czstring soundFileName)
{
	gosAudio_ClearMusicCache();
	if (useSound)
	{
		bankSources = currentBankSources();
		readBank(soundFileName);
		for (int i=0;i<MAX_DIGITAL_SAMPLES+4;i++)
		{
			gosAudio_AllocateChannelSliders(i,gosAudio_Volume | gosAudio_Panning);
		}
	}

	digitalMasterVolume = static_cast<float>(DigitalMasterVolume) / 256.0f;
	SFXVolume = static_cast<float>(sfxVolume) / 256.0f;
	musicVolume = static_cast<float>(MusicVolume) / 256.0f;
	radioVolume = static_cast<float>(RadioVolume) / 256.0f;
	bettyVolume = static_cast<float>(BettyVolume) / 256.0f;

	musicSlots[0].id = musicSlots[1].id = 0;

	return(NO_ERR);
}

//---------------------------------------------------------------------------
bool SoundSystem::readBank (mc2::czstring soundFileName)
{
	{
		FullPathFileName soundName;
		soundName.init(soundPath,soundFileName,".snd");
		
		FitIniFile soundFile;
		long result = soundFile.open(soundName);
		if (result != NO_ERR) return bankUnreadable();

		result = soundFile.seekBlock("SoundSetup");
		if (result != NO_ERR) return bankUnreadable();

		result = soundFile.readIdFloat("MaxSoundDistance",maxSoundDistance);
		if (result != NO_ERR || !std::isfinite(maxSoundDistance) || maxSoundDistance <= 0.0f)
			maxSoundDistance = FALLOFF_DISTANCE;

		//-----------------------------------------------------------------------
		// Startup the Sound packet File with the sound Blocks in it.
		// This works by sound ID.  The sound ID is the packet number.
		// When ordered to play a sample, the sound system check to see if that
		// sound ID is in the cache.  If not, it is loaded.  If there is no more
		// room, any idle sounds are flushed in order of priority.
		soundDataFile = std::make_unique<PacketFile>();
		
		FullPathFileName soundDataPath;
		soundDataPath.init(CDsoundPath,soundFileName,".pak");
		
		result = soundDataFile->open(soundDataPath);
		if (result != NO_ERR)
		{
			MC2_LOG(Audio, Error, "sound bank: {} cannot be opened; its sounds are silent", static_cast<const char*>(soundDataPath));
			soundDataFile.reset();	// a refused table can leave its packet count behind
		}
		
		bettyDataFile = std::make_unique<PacketFile>();
		
		FullPathFileName bettyDataPath;
		bettyDataPath.init(CDsoundPath,"Betty",".pak");
		
		result = bettyDataFile->open(bettyDataPath);
		if (result != NO_ERR)
		{
			MC2_LOG(Audio, Error, "sound bank: {} cannot be opened; Betty is silent", static_cast<const char*>(bettyDataPath));
			bettyDataFile.reset();
		}
		numBettySamples = bettyDataFile ? bettyDataFile->getNumPackets() : 0;
		
		supportDataFile = std::make_unique<PacketFile>();
		
		FullPathFileName supportDataPath;
		supportDataPath.init(CDsoundPath,"support",".pak");
		
		result = supportDataFile->open(supportDataPath);
		if (result != NO_ERR)
		{
			MC2_LOG(Audio, Error, "sound bank: {} cannot be opened; the support voice is silent", static_cast<const char*>(supportDataPath));
			supportDataFile.reset();
		}
		numSupportSamples = supportDataFile ? supportDataFile->getNumPackets() : 0;
		supportPreloadFile = supportDataFile.get();
 		//-----------------------------------------------------------------------
		// Load all of the sound Bite data.  Do not load actual packet unless
		// preload field is TRUE.
		result = soundFile.seekBlock("SoundBites");
		if (result != NO_ERR) return bankUnreadable();

		result = soundFile.readIdULong("numBites",numSoundBites);
		if (result != NO_ERR) return bankUnreadable();

		//-----------------------------------------------------------------------
		// Preallocate SoundBites
		if (numSoundBites > MAX_SOUND_BITES)
		{
			MC2_LOG(Audio, Error, "sound setup: {} sound bites is over the limit of {}; none are loaded", numSoundBites, MAX_SOUND_BITES);
			numSoundBites = 0;
		}
		sounds.assign(numSoundBites,SoundBite());
		
		for (long i=0;i<static_cast<long>(numSoundBites);i++)
		{
			char biteBlock[20];
			auto biteBlockEnd = std::format_to_n(biteBlock, sizeof(biteBlock) - 1, "SoundBite{}", i).out;
			*biteBlockEnd = '\0';
			
			result = soundFile.seekBlock(biteBlock);
			if (result != NO_ERR) return bankUnreadable();
			
			result = soundFile.readIdULong("priority",sounds[i].priority);
			if (result != NO_ERR) return bankUnreadable();
			
			result = soundFile.readIdULong("cache",sounds[i].cacheStatus);
			if (result != NO_ERR) return bankUnreadable();
			
			result = soundFile.readIdULong("soundId",sounds[i].soundId);
			if (result != NO_ERR) return bankUnreadable();
			
			// Keep the catalog resident; decode a bite only when it is played.
			// Mission-only effects must not hold up the startup movie.

			result = soundFile.readIdFloat("volume",sounds[i].volume);
			if (result != NO_ERR) return bankUnreadable();
		}		

		//---------------------------------------------------------------
		// Load the digital Music Data Strings
		result = soundFile.seekBlock("DigitalMusic");
		if (result != NO_ERR) return bankUnreadable();
			
		result = soundFile.readIdLong("NumDMS",numDMS);
		if (result != NO_ERR) return bankUnreadable();

		result = soundFile.readIdFloat("StreamFadeDownTime",streamFadeDownTime);
		if (result != NO_ERR) return bankUnreadable();

		result = soundFile.readIdULong("StreamBitDepth",digitalStreamBitDepth);
		if (result != NO_ERR) return bankUnreadable();
			
		result = soundFile.readIdULong("StreamChannels",digitalStreamChannels);
		if (result != NO_ERR) return bankUnreadable();

		if (numDMS < 0 || numDMS > MAX_DIGITAL_MUSIC)
		{
			MC2_LOG(Audio, Error, "sound setup: {} digital music entries is outside 0..{}; none are loaded", numDMS, MAX_DIGITAL_MUSIC);
			numDMS = 0;
		}
		digitalMusic.assign(numDMS,DigitalMusicEntry());

		for (int i=0;i<numDMS;i++)
		{
			char digitalMSId[20];
			auto digitalMSIdEnd = std::format_to_n(digitalMSId, sizeof(digitalMSId) - 1, "DMS{}", i).out;
			*digitalMSIdEnd = '\0';

			char digitalMSBId[20];
			auto digitalMSBIdEnd = std::format_to_n(digitalMSBId, sizeof(digitalMSBId) - 1, "DMSLoop{}", i).out;
			*digitalMSBIdEnd = '\0';

			char digitalMSVId[25];
			auto digitalMSVIdEnd = std::format_to_n(digitalMSVId, sizeof(digitalMSVId) - 1, "DMSVolume{}", i).out;
			*digitalMSVIdEnd = '\0';

			char musicName[30];
			result = soundFile.readIdString(digitalMSId,musicName,29);
			if (result != NO_ERR) return bankUnreadable();
			digitalMusic[i].id = musicName;

			result = soundFile.readIdBoolean(digitalMSBId,digitalMusic[i].loop);
			if (result != NO_ERR) return bankUnreadable();

			result = soundFile.readIdFloat(digitalMSVId,digitalMusic[i].volume);
			if (result != NO_ERR)
				digitalMusic[i].volume = 1.0f;

			// Script music requests must not synchronously decode ADPCM inside the mission brain.
			if (useMusic && strncmp(musicName, "NONE", 4) != 0) {
				FullPathFileName path;
				path.init(soundPath, musicName, ".wav");
				gosAudio_PreloadMusic(static_cast<const char*>(path));
			}
		}

		soundFile.close();
		return true;
	}
}

//---------------------------------------------------------------------------
// Creates the audio resource for a wave held in memory. A wave without a readable header creates nothing and is logged, so a
// damaged sample is silent instead of read past its buffer.
bool SoundSystem::createWaveResource (HGOSAUDIO *handle, const std::vector<uint8_t>& wave, std::string_view label)
{
	const auto view = parseWaveSamples(wave);
	MC2_WAVEFORMATEX waveFormat{};
	if (view)
		std::memcpy(&waveFormat, view->format.data(), std::min(sizeof(waveFormat), view->format.size()));
	if (waveFormat.nChannels == 0)
	{
		MC2_LOG(Audio, Warn, "sound: sample {} ({} bytes) has no readable wave header; it is not played", label.empty() ? "?" : label, wave.size());
		return false;
	}

	gosAudio_Format soundFormat;
	soundFormat.wFormatTag = 1;				//PCM
	soundFormat.nChannels = waveFormat.nChannels;
	soundFormat.nSamplesPerSec = waveFormat.nSamplesPerSec;
	soundFormat.nAvgBytesPerSec = waveFormat.nAvgBytesPerSec;
	soundFormat.nBlockAlign = waveFormat.nBlockAlign;
	soundFormat.wBitsPerSample = waveFormat.nBlockAlign / waveFormat.nChannels * 8;
	soundFormat.cbSize = 0;

	gosAudio_CreateResource(handle,gosAudio_UserMemory, nullptr, &soundFormat,
		const_cast<MemoryPtr>(view->samples.data()), static_cast<DWORD>(view->samples.size()));
	return true;
}

//---------------------------------------------------------------------------
void SoundSystem::preloadSoundBite (long soundId)
{
	// Mod sound setups can name optional bites absent from their older pack.
	if (soundId < 0 || static_cast<unsigned long>(soundId) >= numSoundBites ||
		!soundDataFile || soundId >= soundDataFile->getNumPackets())
		return;
	long result = soundDataFile->seekPacket(soundId);
	if (result != NO_ERR)
		return;
		
	//-------------------------------------------------------------
	// If there is a packet in this spot, load it.
	// First, check if there is enough room in the sound heap
	// and if not, free up any samples whose cache status says dump.
	unsigned long packetSize = soundDataFile->getPacketSize();
	if (packetSize > 0)
	{
		SoundBite *thisSoundBite = (&(sounds[soundId]));
		gosAudio_DestroyResource(&thisSoundBite->resourceHandle);
			
		if (packetSize > MAX_SOUND_PACKET_BYTES)
		{
			MC2_LOG(Audio, Warn, "sound: bite {} has a bad size ({} bytes); it is silent", soundId, packetSize);
			return;
		}
		if (thisSoundBite->biteData.empty())
			thisSoundBite->biteData.resize(packetSize);

		if (!soundDataFile->readPacket(soundId,thisSoundBite->biteData.data()))
		{
			MC2_LOG(Audio, Warn, "sound: bite {} could not be read; it is silent", soundId);
			thisSoundBite->biteData.clear();
			return;
		}
		
		if (!createWaveResource(&thisSoundBite->resourceHandle,thisSoundBite->biteData,"sound.pak/" + std::to_string(soundId)))
			thisSoundBite->resourceHandle = nullptr;
		if (thisSoundBite->resourceHandle)
			std::fprintf(stderr, "[AUDIO_CUE] resource=%p path=packet:sfx/%ld caller=SoundSystem::preloadSoundBite\n", static_cast<void*>(thisSoundBite->resourceHandle), soundId);
	}
}

//---------------------------------------------------------------------------
// One music slot's frame: the fade rule, then the end-of-stream decision. Both slots run through here, slot 0 first.
void SoundSystem::updateMusicSlot (int slot)
{
	MusicSlot& s = musicSlots[slot];
	const int channel = musicSlotChannel(slot);

	float volLevel = 1.0f;
	const MusicFadeStep step = advanceMusicFade(s.fade, frameLength, streamFadeDownTime, volLevel);

	if ((step == MusicFadeStep::FadingDown) || (step == MusicFadeStep::FadingUp))
	{
		gosAudio_SetChannelSlider(channel, gosAudio_Volume, digitalMasterVolume * volLevel * musicVolume * digitalMusic[s.id].volume);
	}
	else if (step == MusicFadeStep::Ended)
	{
		if (s.handle)
			gosAudio_DestroyResource(&s.handle);
		s.handle = nullptr;
		s.fade.active = FALSE;
	}

	if (s.fade.active && s.handle && (gosAudio_GetChannelPlayMode(channel) == gosAudio_Stop))
	{
		if (s.handle)
			gosAudio_DestroyResource(&s.handle);

		s.handle = nullptr;
		s.fade.time = 0.0;
		s.fade.active = FALSE;
	}
}

//---------------------------------------------------------------------------
void SoundSystem::update (void)
{
	if (useSound)
		gosAudio_SetMonoDownmix(mc2::options::current().monoAudio);   // ACCESS-09: installs/removes the post-mix fold on a change only

	if (useSound && (isRaining != oldRaining))
	{
		//Play the isRaining SoundEffect at the soundEffect level in a loop.
		if (isRaining && (isRaining < numSoundBites))
		{
			if (!sounds[isRaining].resourceHandle)
				preloadSoundBite(isRaining);
			long ourChannel = FIRE_CHANNEL;
	
			gosAudio_SetChannelSlider(ourChannel,gosAudio_Panning, 0.0);
			float vol = sounds[isRaining].volume;
			channelBaseGain[ourChannel] = vol;
			gosAudio_SetChannelSlider(ourChannel,gosAudio_Volume, (digitalMasterVolume * vol * SFXVolume));
			channelSampleId[ourChannel] = isRaining;
			channelInUse[ourChannel] = TRUE;
				
			if (!sounds[isRaining].biteData.empty())
			{
				gosAudio_AssignResourceToChannel( ourChannel, sounds[isRaining].resourceHandle );
				gosAudio_SetChannelPlayMode( ourChannel, gosAudio_Loop );
			}
			
			oldRaining = isRaining;
		}
		else
		{
			//Stop the sound Effect by fading it to zero!
			oldRaining = isRaining;
			gosAudio_PlayMode sampleStatus = gosAudio_GetChannelPlayMode(FIRE_CHANNEL);
			if ( sampleStatus == gosAudio_PlayOnce || sampleStatus == gosAudio_Loop )
			{
				fadeDown[FIRE_CHANNEL] = TRUE;
			}
		}
 	}
	
	if (useSound && !bettySoundBite.empty())
	{
		//---------------------------------------------------
		// Check if betty is done.  If so, whack the memory
		gosAudio_PlayMode sampleStatus = gosAudio_GetChannelPlayMode(BETTY_CHANNEL);
		if (sampleStatus != gosAudio_PlayOnce)
		{
			gosAudio_DestroyResource(&bettyHandle);
			bettySoundBite.clear();
			bettyHandle = nullptr;
		}
	}

	if (useSound && supportHandle)
	{
		//---------------------------------------------------
		// Check if betty is done.  If so, whack the memory
		gosAudio_PlayMode sampleStatus = gosAudio_GetChannelPlayMode(SUPPORT_CHANNEL);
		if (sampleStatus != gosAudio_PlayOnce)
		{
			releaseSupportPlayback(supportHandle);
			supportSoundBite.clear();
		}
	}
	
	if (useSound && stream3Handle)
	{
		gosAudio_PlayMode sampleStatus = gosAudio_GetChannelPlayMode(STREAM3CHANNEL);
		if (!stream3Active && (sampleStatus != gosAudio_PlayOnce))
		{
			stream3Active = true;
			gosAudio_SetChannelPlayMode( STREAM3CHANNEL, gosAudio_PlayOnce );
		}
				
		sampleStatus = gosAudio_GetChannelPlayMode(STREAM3CHANNEL);
		if (stream3Active && sampleStatus != gosAudio_PlayOnce)
		{
			gosAudio_DestroyResource(&stream3Handle);
			stream3Handle = nullptr;
			stream3Active = false;
		}
	}
	
	updateDigitalStreams();
	if ((largestSensorContact > -1) && (sensorBeepUpdateTime > MAX_SENSOR_UPDATE_TIME))
	{
		playDigitalSample(SENSOR2);
		sensorBeepUpdateTime = 0.0f;
	}

	//Start the music change we requested playing!!
	// This avoids the stupid sound bug of starting more then one stream per frame!!
	for (int slot = 0; slot < 2; ++slot)
	{
		if (musicSlots[slot].handle && !musicSlots[slot].fade.active)
		{
			musicSlots[slot].fade.active = true;
			gosAudio_SetChannelPlayMode( musicSlotChannel(slot), digitalMusic[musicSlots[slot].id].loop ? gosAudio_Loop : gosAudio_PlayOnce);
		}
	}

 	if (useMusic && (musicSlots[0].fade.active || musicSlots[1].fade.active))
	{
		updateMusicSlot(0);
		updateMusicSlot(1);

		if (!musicSlots[0].fade.active && !musicSlots[1].fade.active)
			currentMusicId = -1;
	}

	if (pendingMusicId >= 0 && (!musicSlots[0].fade.active || !musicSlots[1].fade.active))
	{
		const long pending = pendingMusicId;
		pendingMusicId = -1;
		playDigitalMusic(pending);
	}

	if (useSound)
	{
		//-----------------------------------------------
		// Check all samples to see if one should end.
		for (long i=0;i<MAX_DIGITAL_SAMPLES;i++)
		{
			gosAudio_PlayMode sampleStatus = gosAudio_GetChannelPlayMode(i);
			if (sampleStatus == gosAudio_PlayOnce || sampleStatus == gosAudio_Loop)
			{
				if (fadeDown[i])
				{
					float vol;
					gosAudio_GetChannelSlider(i, gosAudio_Volume, &vol);
					vol = std::max(vol, 0.1f);

					gosAudio_SetChannelSlider(i, gosAudio_Volume, vol-0.1f);
					gosAudio_GetChannelSlider(i, gosAudio_Volume, &vol);
					if (vol == 0.0f)
					{
						fadeDown[i] = FALSE;
						gosAudio_SetChannelPlayMode(i, gosAudio_Stop);
					}
				}
			}
			else
			{
				fadeDown[i] = FALSE;
				channelSampleId[i] = -1;
				channelInUse[i] = FALSE;
			}
		}
	}

	if (!gamePaused)
		sensorBeepUpdateTime += frameLength;
}

//---------------------------------------------------------------------------
std::optional<long> SoundSystem::playDigitalMusic (long musicId)
{
    if (mc2::tick::defer(mc2::tick::Queue::Sound, [this, musicId] { playDigitalMusic(musicId); })) return std::nullopt;
    mc2::overlap::assertMainThread("SoundSystem::playDigitalMusic");
	//-------------------------------------------------------------------
	// Make sure we have a real music filename.
	if (useMusic)
	{
		if ((musicId >= 0) && (musicId < numDMS) && (strncmp(digitalMusic[musicId].id.c_str(),"NONE",4) != 0))
		{
			if (musicId == currentMusicId)
			{
				pendingMusicId = -1;
				return std::nullopt;
			}
				
			if (useSound)
			{
				//---------------------------------------------------------------------------------------------
				// Just start tune.  No fade necessary.  Set fadeTime to 0.0 to tell update to leave it alone.
				// Use Stream1 by default.
				FullPathFileName digitalStream;
				digitalStream.init(soundPath,digitalMusic[musicId].id.c_str(),".wav");

				//---------------------------------------------
				// Gotta check if music file is there
				// new sound system can't handle it if its not.
				if (fileExists(digitalStream))
				{
					int slot;
					if (!musicSlots[0].fade.active && !musicSlots[1].fade.active)
					{
						slot = 0;
					}
					else if (!musicSlots[1].fade.active)
					{
						slot = 1;

						//Need to check if stream1 ever got all the way faded up!
						musicSlots[0].fade.time = (musicSlots[0].fade.time > 0.0f) ? std::min(musicSlots[0].fade.time - streamFadeDownTime, -0.001f) : -streamFadeDownTime;	// resume from the current gain
					}
					else if (!musicSlots[0].fade.active)
					{
						slot = 0;

						//Need to check if stream2 ever got all the way faded up!
						musicSlots[1].fade.time = (musicSlots[1].fade.time > 0.0f) ? std::min(musicSlots[1].fade.time - streamFadeDownTime, -0.001f) : -streamFadeDownTime;	// resume from the current gain
					}
					else
					{
						pendingMusicId = musicId;	// starts when a slot frees; a later request replaces it
						return std::nullopt;
					}

					MusicSlot& s = musicSlots[slot];
					const int channel = musicSlotChannel(slot);

					if (s.handle)
					{
						gosAudio_DestroyResource(&s.handle);
						s.handle = nullptr;
					}

					gosAudio_CreateResource(&s.handle, gosAudio_StreamedFile, static_cast<const char *>(digitalStream));

					s.fade.time = streamFadeDownTime;

					gosAudio_SetChannelSlider( channel, gosAudio_Volume, 0.0f );
					gosAudio_SetChannelSlider( channel, gosAudio_Panning,0.0f );
					gosAudio_AssignResourceToChannel( channel, s.handle );

					currentMusicId = musicId;
					s.id = musicId;
				}
			}
		}
	}

	return(NO_ERR);
}

//---------------------------------------------------------------------------
std::optional<long> SoundSystem::playDigitalStream (mc2::czstring streamName)
{
    if (mc2::tick::collecting()) {
        const std::string name = streamName ? streamName : "";
        mc2::tick::defer(mc2::tick::Queue::Sound, [this, name] { playDigitalStream(name.c_str()); });
        return std::nullopt;
    }
    mc2::overlap::assertMainThread("SoundSystem::playDigitalStream");
    // Disabled requests still report their objective sink result synchronously.
    if (!useSound) return startDigitalStream(streamName);
    if (useSound && streamName) pendingStreams.emplace_back(streamName);
    updateDigitalStreams();
    return NO_ERR;
}

std::optional<long> SoundSystem::startDigitalStream(mc2::czstring streamName)
{
	const char* accepted = "disabled";
	std::string resourcePath;
	bool resourceAccepted = false;
	long result = NO_ERR;
	if (useSound)
	{
		char actualName[1024];
		_splitpath(streamName,nullptr,nullptr,actualName,nullptr);

		FullPathFileName digitalStream;
		digitalStream.init(soundPath,actualName,".wav");
		if (objectiveObservationEnabled()) { resourcePath = digitalStream; }

		accepted = "missing";
		if (fileExists(digitalStream))
		{
			if (!stream3Active)
			{
				if (stream3Handle)
				{
					gosAudio_DestroyResource(&stream3Handle);
					stream3Handle = nullptr;
				}
						
				gosAudio_CreateResource(&stream3Handle, gosAudio_StreamedFile, static_cast<const char *>(digitalStream));
				
				stream3Active = false;
				
				gosAudio_AssignResourceToChannel( STREAM3CHANNEL, stream3Handle );
				gosAudio_SetChannelSlider( STREAM3CHANNEL,gosAudio_Volume, digitalMasterVolume * bettyVolume );
				gosAudio_SetChannelSlider( STREAM3CHANNEL, gosAudio_Panning,0.0f );
				accepted = stream3Handle ? "resource_created_channel_assigned" : "resource_rejected";
				resourceAccepted = stream3Handle != nullptr;
			}
			else
			{
				accepted = "busy";
				result = -1;
			}
		}
	}

	if (useSound && streamName && std::string_view(accepted) == "missing") {
		// A script or mod names a wave that no layer holds: say so once, instead of staying silent.
		static std::set<std::string> reported;
		if (!reported.contains(streamName)) {
			reported.emplace(streamName);
			MC2_LOG(Audio, Warn, "[MOD] streamed audio '{}' not found (looked for data/sound/<name>.wav in the mods and the game); it is not played", streamName);
		}
	}

	objectiveObservationWav(streamName, resourcePath.c_str(), STREAM3CHANNEL, accepted, resourceAccepted);
	return result;
}

//---------------------------------------------------------------------------
long SoundSystem::playBettySample (unsigned long bettySampleId)
{
    const bool queued = mc2::tick::defer(mc2::tick::Queue::Sound, [this, bettySampleId] { playBettySample(bettySampleId); });
    if (!queued) mc2::overlap::assertMainThread("SoundSystem::playBettySample");
	if (!queued && useSound && bettySoundBite.empty() && !isPlayingVoiceOver() &&
		!isChannelPlaying(RADIO_CHANNEL) && !isChannelPlaying(SUPPORT_CHANNEL))
	{

		if (!bettyDataFile || bettySampleId >= numBettySamples)
			return(-1);
			
		long ourChannel = BETTY_CHANNEL;
	
		gosAudio_SetChannelSlider( ourChannel, gosAudio_Panning, 0.0f );
		float vol = 1.0;
		gosAudio_SetChannelSlider( ourChannel, gosAudio_Volume, digitalMasterVolume * vol * bettyVolume );
		gosAudio_SetChannelSlider( RADIO_CHANNEL, gosAudio_Volume, digitalMasterVolume * vol * radioVolume * 0.5f ); 
		lastBettyId = bettySampleId;
		channelInUse[ourChannel] = TRUE;


		long result = bettyDataFile->seekPacket(bettySampleId);
		if (result != NO_ERR)
			return(-1);
			
		long bettySize = bettyDataFile->getPacketSize();
		if (bettySize <= 0 || bettySize > MAX_SOUND_PACKET_BYTES)
		{
			MC2_LOG(Audio, Warn, "sound: betty sample {} has a bad size ({} bytes); it is not played", bettySampleId, bettySize);
			return(-1);
		}
		bettySoundBite.resize(bettySize);
		if (!bettyDataFile->readPacket(bettySampleId,bettySoundBite.data()))
		{
			MC2_LOG(Audio, Warn, "sound: betty sample {} could not be read; it is not played", bettySampleId);
			bettySoundBite.clear();
			return(-1);
		}
		
		if (!createWaveResource(&bettyHandle,bettySoundBite,"betty.pak/" + std::to_string(bettySampleId)))
		{
			bettySoundBite.clear();
			return(-1);
		}
		std::fprintf(stderr, "[AUDIO_CUE] resource=%p path=packet:Betty.pak/%lu caller=SoundSystem::playBettySample\n", static_cast<void*>(bettyHandle), bettySampleId);
		gosAudio_AssignResourceToChannel( ourChannel, bettyHandle );
		gosAudio_SetChannelPlayMode(ourChannel, gosAudio_PlayOnce);
			
		return(BETTY_CHANNEL);
	}

	return(-1);
}

//---------------------------------------------------------------------------
long SoundSystem::playSupportSample (unsigned long supportSampleId, mc2::czstring fileName)
{
    const bool queued = mc2::tick::collecting();
    if (queued) {
        const std::string name = fileName ? fileName : "";
        const bool named = fileName != nullptr;
        mc2::tick::defer(mc2::tick::Queue::Sound, [this, supportSampleId, name, named] { playSupportSample(supportSampleId, named ? name.c_str() : nullptr); });
    }
    if (!queued) mc2::overlap::assertMainThread("SoundSystem::playSupportSample");
	// Named one-shot speech waits in the stream FIFO instead of being dropped while another voice plays.
	if (!queued && useSound && fileName)
	{
		playDigitalStream(fileName);
		return (STREAM3CHANNEL);
	}
	if (!queued && useSound && !supportHandle && !isPlayingVoiceOver() &&
		!isChannelPlaying(RADIO_CHANNEL) && !isChannelPlaying(BETTY_CHANNEL))
	{
		if (supportSampleId >= numSupportSamples)
			return(-1);

		long ourChannel = SUPPORT_CHANNEL;

		{
	
			gosAudio_SetChannelSlider( ourChannel, gosAudio_Panning, 0.0f );
			float vol = 1.0;
			gosAudio_SetChannelSlider( ourChannel, gosAudio_Volume, digitalMasterVolume * vol * bettyVolume );
			lastSupportId = supportSampleId;
			channelInUse[ourChannel] = TRUE;

			if (supportSampleId < supportResources.size() && supportResources[supportSampleId]) {
				supportHandle = supportResources[supportSampleId];
				gosAudio_AssignResourceToChannel(ourChannel, supportHandle);
				gosAudio_SetChannelPlayMode(ourChannel, gosAudio_PlayOnce);
				return SUPPORT_CHANNEL;
			}
			if (!supportDataFile)
				return(-1);
			long result = supportDataFile->seekPacket(supportSampleId);
			if (result != NO_ERR)
				return(-1);
			long supportSize = supportDataFile->getPacketSize();
			if (supportSize <= 0 || supportSize > MAX_SOUND_PACKET_BYTES)
			{
				return -1;      //Sound Bite does NOT exist!!
			}
			supportSoundBite.resize(supportSize);

			if (!supportDataFile->readPacket(supportSampleId,supportSoundBite.data()))
			{
				MC2_LOG(Audio, Warn, "sound: support sample {} could not be read; it is not played", supportSampleId);
				supportSoundBite.clear();
				return -1;
			}
		}
		
		if (!createWaveResource(&supportHandle,supportSoundBite,"support.pak/" + std::to_string(supportSampleId)))
		{
			supportSoundBite.clear();
			return -1;
		}
		std::fprintf(stderr, "[AUDIO_CUE] resource=%p path=packet:support/%lu file=%s caller=SoundSystem::playSupportSample\n", static_cast<void*>(supportHandle), supportSampleId, fileName ? fileName : "support.pak");
		gosAudio_AssignResourceToChannel( ourChannel, supportHandle );
		gosAudio_SetChannelPlayMode(ourChannel, gosAudio_PlayOnce);
			
		return(SUPPORT_CHANNEL);
	}

	return(-1);
}

//---------------------------------------------------------------------------
bool SoundSystem::isPlayingSample (long sampleId)
{
	for (const auto channelSampleIdElem : channelSampleId)
	{
		if (sampleId == channelSampleIdElem)
			return TRUE;
	}

	return FALSE;
}

//---------------------------------------------------------------------------
bool SoundSystem::isChannelPlaying (long channelId)
{
	if ((channelId < 0) || (channelId > MAX_DIGITAL_SAMPLES))
		return(FALSE);
		
	gosAudio_PlayMode sampleStatus = gosAudio_GetChannelPlayMode(channelId);
	if (sampleStatus == gosAudio_PlayOnce || sampleStatus == gosAudio_Loop)
		return(TRUE);

	return FALSE;
}

//---------------------------------------------------------------------------
bool SoundSystem::isPlayingVoiceOver (void)
{
	// VidCom sidecars now use the video PCM hook instead of STREAM3CHANNEL.
	// ABL must wait for them before advancing to the next speech cue.
	if (mc2::platform::IsVideoPcmActive())
		return true;
	if (stream3Handle)
		return true;

	return false;
}

//---------------------------------------------------------------------------
bool SoundSystem::scriptVoiceBusy()
{
	// The script waits for queued speech too. The scheduler must still be able to start it.
	return !pendingStreams.empty() || isPlayingVoiceOver();
}

void SoundSystem::updateDigitalStreams()
{
    if (pendingStreams.empty() || isPlayingVoiceOver() || isChannelPlaying(RADIO_CHANNEL) ||
        isChannelPlaying(BETTY_CHANNEL) || isChannelPlaying(SUPPORT_CHANNEL)) return;
    const auto name = pendingStreams.front();
    pendingStreams.erase(pendingStreams.begin());
    startDigitalStream(name.c_str());
}

bool SoundSystem::isDigitalMusicPlaying (void)
{
	if (musicSlots[0].handle || musicSlots[1].handle)
		return true;

	return false;
}

//---------------------------------------------------------------------------
long SoundSystem::findOpenChannel (long start, long end)
{
	long channel = start;
	
	while (channelInUse[channel] && (channel < end))
		channel++;
		
	if (channel == end)
		return(-1);
		
	return(channel);
}	

//---------------------------------------------------------------------------
long SoundSystem::playDigitalSample (unsigned long sampleId, glm::vec3 pos, bool allowDupes)
{
    const bool queued = mc2::tick::defer(mc2::tick::Queue::Sound, [this, sampleId, pos, allowDupes] { playDigitalSample(sampleId, pos, allowDupes); });
    if (!queued) mc2::overlap::assertMainThread("SoundSystem::playDigitalSample");
	if (!queued && ((useSound && allowDupes) || (!isPlayingSample(sampleId) && !allowDupes)))
	{
		if (sampleId >= numSoundBites)
			return(-1);

		long ourChannel = findOpenChannel(1, SUPPORT_CHANNEL);
		// The critical warning may replace an ordinary effect, but only once it is certain to play.
		const bool replaceForWarning = ourChannel == -1 && sampleId == INCOMING_AIRSTRIKE;
		if (ourChannel != -1 || replaceForWarning)
		{
			float distanceVolume = 1.0f;
			float panVolume = 0.0f;
			if (eye && (pos.z != -9999.0f))
			{
				glm::vec3 distance;
				distance = eye->getPosition() - pos;
				float dist = glm::length(distance);
				if (dist < maxSoundDistance)
					distanceVolume = (maxSoundDistance - dist) / maxSoundDistance;
				else
					return -1;		//Do not play sound.  TOO far away!!

				//Figure out where in stereo field to play.
				OppRotate(distance,-eye->getCameraRotation());

				panVolume = (eye->getUsePerspective() ? distance.x : -distance.x) / (maxSoundDistance * 0.5f);
				panVolume = std::clamp(panVolume, -1.0f, 1.0f);
			}

			float vol = sounds[sampleId].volume * distanceVolume;
			if (vol <= 0.0f)		//No VOlume.  DON't PLAY!
				return -1;
			vol = std::min(vol, 1.0f);
			if (!sounds[sampleId].resourceHandle)
				preloadSoundBite(sampleId);

			if (replaceForWarning)
			{
				if (sounds[sampleId].biteData.empty() || !sounds[sampleId].resourceHandle)
					return -1;
				// Speech and music channels are outside this range.
				for (long ch = 1; ch < SUPPORT_CHANNEL; ++ch)
				{
					if (channelSampleId[ch] != INCOMING_AIRSTRIKE)
					{
						gosAudio_SetChannelPlayMode(ch, gosAudio_Stop);
						fadeDown[ch] = FALSE;
						channelSampleId[ch] = -1;
						channelInUse[ch] = FALSE;
						ourChannel = ch;
						break;
					}
				}
				if (ourChannel == -1)
					return -1;
			}

			gosAudio_SetChannelSlider(ourChannel,gosAudio_Panning, panVolume);
			channelBaseGain[ourChannel] = vol;
			float sampleVolume = digitalMasterVolume * vol * SFXVolume;
			gosAudio_SetChannelSlider(ourChannel,gosAudio_Volume, sampleVolume) ;
			channelSampleId[ourChannel] = sampleId;
			channelInUse[ourChannel] = TRUE;
				
			if (!sounds[sampleId].biteData.empty() && sounds[sampleId].resourceHandle)
			{
				gosAudio_AssignResourceToChannel( ourChannel, sounds[sampleId].resourceHandle );
				// ACCESS-09 UI sounds volume: interface sounds only, applied after the backend's volume mapping and clamp; the default 1.0 skips the call.
				if (const float uiGain = mc2::access::uiSoundGain(sampleId, mc2::options::current().uiSoundVolume); uiGain != 1.0f)
					gosAudio_SetChannelGainScale(ourChannel, uiGain);
				gosAudio_SetChannelPlayMode(ourChannel, gosAudio_PlayOnce);
                MC2_LOG(Audio, Debug, "[AUDIO_SAMPLE] id={} channel={}", sampleId, ourChannel);
			}
			
			return(ourChannel);
		}
	}

	return(-1);
}

//---------------------------------------------------------------------------
void SoundSystem::stopDigitalSample (unsigned long sampleHandleNumber)
{
    if (mc2::tick::defer(mc2::tick::Queue::Sound, [this, sampleHandleNumber] { stopDigitalSample(sampleHandleNumber); })) return;
    mc2::overlap::assertMainThread("SoundSystem::stopDigitalSample");
	if (useSound)
	{
		gosAudio_PlayMode
			sampleStatus = gosAudio_GetChannelPlayMode(sampleHandleNumber);
		if ( sampleStatus == gosAudio_PlayOnce || sampleStatus == gosAudio_Loop )
		{
			fadeDown[sampleHandleNumber] = TRUE;
		}
	}
}

//---------------------------------------------------------------------------
void SoundSystem::stopDigitalMusic (void)
{
    scriptMusic.stop();
    auto stop = [this] {
    mc2::overlap::assertMainThread("SoundSystem::stopDigitalMusic");
	pendingMusicId = -1;
	if (useSound && useMusic)
	{
		for (MusicSlot& slot : musicSlots)
		{
			// Cancel music queued before this frame activated its fade (campaign intro).
			if (slot.handle)
			{
				gosAudio_DestroyResource(&slot.handle);

				slot.handle = nullptr;
				slot.fade.time = 0.0;
				slot.fade.active = FALSE;
			}
		}

		currentMusicId = -1;
	}

    };
    if (!mc2::tick::defer(mc2::tick::Queue::Sound, stop)) stop();
}

//---------------------------------------------------------------------------
void SoundSystem::stopSupportSample (void)
{
    if (mc2::tick::defer(mc2::tick::Queue::Sound, [this] { stopSupportSample(); })) return;
    mc2::overlap::assertMainThread("SoundSystem::stopSupportSample");
	pendingStreams.clear();
	if (stream3Handle)
	{
		gosAudio_DestroyResource(&stream3Handle);
		stream3Handle = nullptr;
		stream3Active = false;
	}
}

//---------------------------------------------------------------------------
void SoundSystem::stopBettySample (void)
{
    if (mc2::tick::defer(mc2::tick::Queue::Sound, [this] { stopBettySample(); })) return;
    mc2::overlap::assertMainThread("SoundSystem::stopBettySample");
	if (bettyHandle)
	{
			gosAudio_SetChannelPlayMode(BETTY_CHANNEL, gosAudio_Stop);
			gosAudio_DestroyResource(&bettyHandle);
			bettySoundBite.clear();
			bettyHandle = nullptr;


	}
}


//---------------------------------------------------------------------------
// Effects and speech already playing take a changed master, effects or speech volume at once.
// The UI gain scale lives beside the slider in the backend, so it stays applied.
void SoundSystem::refreshActiveGains()
{
	for (long i = 1; i < MAX_DIGITAL_SAMPLES; i++)
	{
		if (channelInUse[i] && channelSampleId[i] >= 0 && !fadeDown[i] && channelBaseGain[i] > 0.0f &&
			gosAudio_GetChannelPlayMode(i) != gosAudio_Stop)
			gosAudio_SetChannelSlider(i, gosAudio_Volume, digitalMasterVolume * channelBaseGain[i] * SFXVolume);
	}
	if (stream3Handle)
		gosAudio_SetChannelSlider(STREAM3CHANNEL, gosAudio_Volume, digitalMasterVolume * bettyVolume);
	if (bettyHandle)
		gosAudio_SetChannelSlider(BETTY_CHANNEL, gosAudio_Volume, digitalMasterVolume * bettyVolume);
	if (supportHandle)
		gosAudio_SetChannelSlider(SUPPORT_CHANNEL, gosAudio_Volume, digitalMasterVolume * bettyVolume);
}

//---------------------------------------------------------------------------
void SoundSystem::setDigitalMasterVolume (byte volume)
{
	if (useSound)
	{
		DigitalMasterVolume = volume;
		digitalMasterVolume = static_cast<float>(DigitalMasterVolume) / 256.0f;
		refreshActiveGains();
	}
}

//---------------------------------------------------------------------------
long SoundSystem::getDigitalMasterVolume (void)
{
	if (useSound)
	{
		return DigitalMasterVolume;
	}
	
	return(0);
}	

//---------------------------------------------------------------------------
void SoundSystem::setSFXVolume(unsigned char volume)
{
	if (useSound)
	{
		sfxVolume = volume;
		SFXVolume = static_cast<float>(sfxVolume) / 256.0f;
		refreshActiveGains();
	}
}

//---------------------------------------------------------------------------
unsigned char SoundSystem::getSFXVolume(void)
{
	if (useSound)
	{
		return sfxVolume;
	}
	
	return(0);
}	

//---------------------------------------------------------------------------
void SoundSystem::setRadioVolume(unsigned char volume)
{
	if (useSound)
	{
		RadioVolume = volume;
		radioVolume = static_cast<float>(RadioVolume) / 256.0f;
	}
}

//---------------------------------------------------------------------------
unsigned char SoundSystem::getRadioVolume(void)
{
	if (useSound)
	{
		return RadioVolume;
	}
	
	return(0);
}	

//---------------------------------------------------------------------------
void SoundSystem::setMusicVolume(unsigned char volume)
{
	if (useSound)
	{
		MusicVolume = volume;
		musicVolume = static_cast<float>(MusicVolume) / 256.0f;
		if (useMusic)
		{
			for (int slot = 0; slot < 2; ++slot)
			{
				if (musicSlots[slot].fade.active && musicSlots[slot].handle)
					gosAudio_SetChannelSlider( musicSlotChannel(slot),gosAudio_Volume, (digitalMasterVolume * musicVolume * digitalMusic[musicSlots[slot].id].volume) );
			}
		}
	}
}

//---------------------------------------------------------------------------
unsigned char SoundSystem::getMusicVolume(void)
{
	if (useSound)
	{
		return MusicVolume;
	}
	
	return(0);
}	

//---------------------------------------------------------------------------
void SoundSystem::setBettyVolume(unsigned char volume)
{
	if (useSound)
	{
		BettyVolume = volume;
		bettyVolume = static_cast<float>(BettyVolume) / 256.0f;
		refreshActiveGains();
	}
}

//---------------------------------------------------------------------------
unsigned char SoundSystem::getBettyVolume(void)
{
	if (useSound)
	{
		return BettyVolume;
	}
	
	return(0);
}	

//---------------------------------------------------------------------------
void SoundSystem::stopABLMusic (void)
{
	stopDigitalMusic();
}	

//---------------------------------------------------------------------------
void SoundSystem::playABLSFX (long sfxId)
{
	playDigitalSample(sfxId);
}	

//---------------------------------------------------------------------------
void logScriptVoiceRequest(std::string_view source, std::string_view name)
{
	if (!mc2_diag::tagRequested("SCRIPT_VOICE")) return;
	mc2::fmt::print_err("[SCRIPT_VOICE] t={:.4f} src={} name={} speech_ends={:.4f} pending={}\n", scenarioTime, source, name,
	                    matchScriptVoice.speechEndsAt(), matchScriptVoice.pendingCount());
}

void logScriptVoiceAnswer(bool playing)
{
	static bool last = false;
	if (playing == last) return;
	last = playing;
	if (!mc2_diag::tagRequested("SCRIPT_VOICE")) return;
	mc2::fmt::print_err("[SCRIPT_VOICE] t={:.4f} src=answer playing={}\n", scenarioTime, playing ? 1 : 0);
}

void SoundSystem::playABLDigitalMusic (long musicId)
{
	playDigitalMusic(musicId);

	// The script's view of its request is armed from the file's length on the scenario clock, with audio on or off: what a
	// script sees must never depend on the device (script_music.h). A request the stock code ignores is ignored here too.
	if ((musicId < 0) || (musicId >= numDMS) || (strncmp(digitalMusic[musicId].id.c_str(), "NONE", 4) == 0))
		return;

	FullPathFileName digitalStream;
	digitalStream.init(soundPath, digitalMusic[musicId].id.c_str(), ".wav");
	if (!fileExists(digitalStream))
		return;

	scriptMusic.request(musicId, scenarioTime, musicSeconds(static_cast<const char *>(digitalStream)), digitalMusic[musicId].loop);
}

//---------------------------------------------------------------------------
long SoundSystem::getCurrentMusicId (void)
{
	return scriptMusic.currentId(scenarioTime);
}

//---------------------------------------------------------------------------
void SoundSystem::getScriptMusicState (long &id, double &remaining, bool &loops)
{
	id = scriptMusic.currentId(scenarioTime);
	loops = (id >= 0) && scriptMusic.loops;
	remaining = ((id >= 0) && !loops) ? scriptMusic.endsAt - scenarioTime : 0.0;
	remaining = std::max(remaining, 0.0);
}

//---------------------------------------------------------------------------
void SoundSystem::restoreScriptMusic (long id, double remaining, bool loops)
{
	scriptMusic.request(id, scenarioTime, remaining, loops);
}

//---------------------------------------------------------------------------
// Seconds of audio in a music file from its RIFF header: the fmt and data chunk headers sit in the first few KB.
double SoundSystem::musicSeconds (std::string_view wavPath)
{
	unsigned char header[4096];
	File wav;
	if (wav.open(std::string(wavPath).c_str()) != NO_ERR)
		return 0.0;
	const long want = std::min<long>(static_cast<long>(wav.getLength()), static_cast<long>(sizeof(header)));
	const long got = (want > 0) ? wav.read(header, want) : 0;
	wav.close();
	return (got > 0) ? wavDurationSeconds(std::span<const unsigned char>(header, static_cast<std::size_t>(got))) : 0.0;
}

bool SoundSystem::queryNativeFormat(int* rate, int* channels) const
{
    return mc2::platform::QueryVideoPcmFormat(rate, channels);
}

bool SoundSystem::beginVideoPCMStream(int rate, int channels)
{
    if (!mc2::platform::BeginVideoPcm(rate, channels)) return false;
    // A briefing may start after a hint: stop all other speech before its PCM is pushed.
    for (int channel : {RADIO_CHANNEL, BETTY_CHANNEL, SUPPORT_CHANNEL, STREAM3CHANNEL})
        gosAudio_SetChannelPlayMode(channel, gosAudio_Stop);
    gosAudio_DestroyResource(&stream3Handle);
    stream3Handle = nullptr;
    stream3Active = false;
    return true;
}

void SoundSystem::pushVideoPCMSamples(const int16_t* samples, int frameCount)
{
    mc2::platform::PushVideoPcm(samples, frameCount);
}

void SoundSystem::pauseVideoPCMStream(bool paused)
{
    mc2::platform::PauseVideoPcm(paused);
}

void SoundSystem::endVideoPCMStream()
{
    mc2::platform::EndVideoPcm();
}

int SoundSystem::videoPCMSamplesConsumed() const
{
    return mc2::platform::VideoPcmFramesConsumed();
}
