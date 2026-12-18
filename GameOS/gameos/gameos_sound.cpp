#include "Platform/VideoAudio.hpp"
#include "mc2_czstring.h"
#include "gameos.hpp"
#include "gameos_music_cache.h"
#define DR_WAV_IMPLEMENTATION
#include "music_stream.h"
#include "gos_profiler.h"
#include "wav_worker.h"
#include "diagnostic_trace.h"
#include <memory>
#include <climits>
#include <utility>
#include <string>
#include <string_view>
#include <unordered_set>
#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>
#include <atomic>
#include <vector>
#include <algorithm>
#include <cmath>
#include "utils/vec.h"
#include "mc2fmt.h"
#include "audio_resample.h"
#include "utils/mc2log.h"
#include "audio_focus_mute.h"
#include "audio_device_pick.h"

#if defined(_MSC_VER)
#include <intrin.h>
#endif
static const DWORD INVALID_AUDIO_ID = -1;
static const DWORD MAX_VOLUME = 254;

class gosAudio {

    public:

        static gosAudio* makeAudio(SDL_AudioFormat fmt, int channels, int freq, std::shared_ptr<uint8_t[]> pdata, uint32_t size) {
            gosAudio* audio = new gosAudio(fmt, channels, freq, std::move(pdata), size);
            if (size) {
                const SDL_AudioSpec spec{fmt, channels, freq};
                audio->decoded.reset(MIX_LoadRawAudio(nullptr, audio->pdata_.get(), size, &spec));
            }
            return audio;
        }

        static void destroyAudio(gosAudio* paudio) {
            delete paudio;
        }

    private:

        gosAudio(SDL_AudioFormat fmt, int channels, int freq, std::shared_ptr<uint8_t[]> pdata, uint32_t size):
            fmt_(fmt),
            channels_(channels),
            freq_(freq),
            pdata_(std::move(pdata)),
            len_(size)
            {
            }

        ~gosAudio() {
            pdata_.reset();
        }

        SDL_AudioFormat fmt_;
        int channels_;
        int freq_;
        std::shared_ptr<uint8_t[]> pdata_;
        uint32_t len_;

    public:
        const std::shared_ptr<uint8_t[]>& data() const { return pdata_; }
        std::unique_ptr<MusicStream> stream;
        std::string musicPath;
        std::string sourcePath;
        size_t admissionId = 0;
        WavDelivery pending;
        WavChunk decoded{nullptr, MIX_DestroyAudio};
        bool admit() {
            if (!pending.future.valid()) return true;
            if (!pending.take(decoded)) return false;
            return true;
        }

};

class SoundEngine {

    public:
        // Catalog entries are paths only; only active slots own bounded PCM queues.
        std::unordered_set<std::string> musicPaths;
        std::array<std::unique_ptr<MusicStream>, 32> channelStreams;
        std::array<bool, 32> waiting{};
        std::array<gosAudio_PlayMode, 32> waitingMode{};
        std::unique_ptr<WavWorker> wavWorker;
        SoundEngine():frequency_(0), format_(SDL_AUDIO_UNKNOWN), channels_(0), chunksize_(0), is_initialized_(false) {}
        std::array<const void*, 32> startCaller{};
        bool init(int frequency, bool b_fmt_16_bit, bool b_fmt_signed, bool b_stereo, std::string_view preferredDevice = {});
        void destroy();

        size_t addAudio(gosAudio* audio) {
            gosASSERT(audio);
            audio->admissionId = nextAdmissionId_++;
            audioList_.push_back(audio);
            return audioList_.size()-1;
        }

        gosAudio* getAudio(DWORD audio_id) {
            // TODO: return default audio
            if(audio_id == INVALID_AUDIO_ID) {
                return nullptr;
            }
            gosASSERT(audioList_.size() > audio_id);
            gosASSERT(audioList_[audio_id] != 0);
            return audioList_[audio_id];
        }

        void deleteAudio(gosAudio* audio) {
            gosAudio::destroyAudio(audio);
            std::vector<gosAudio*>::iterator it = std::remove(audioList_.begin(), audioList_.end(), audio);
            audioList_.erase(it, audioList_.end());
        }

        SDL_AudioFormat getFormat() const { return format_; }
        bool isFloat() const { return format_ == SDL_AUDIO_F32; }
        int getNumChannels() const { return channels_; }
        int getFrequency() const { return frequency_; }

        gosAudio_ChannelInfo* getChannelsInfo() { return channel_info_; }
        const gosAudio_ChannelInfo* getChannelsInfo() const { return channel_info_; }

        gosAudio_ChannelInfo* getChannel(int i) {
            gosASSERT(i<NUM_CHANNELS); return &channel_info_[i];
        }
        const gosAudio_ChannelInfo* getChannel(int i) const {
            gosASSERT(i<NUM_CHANNELS); return &channel_info_[i];
        }

        bool needsConversion(int format, int channels, int freq) const {
            return format != format_ || channels != channels_ || freq != frequency_;
        }

        void setBackgroundMute(bool on) { focusMute_.enabled = on; }
        void focusTick(bool unfocused) {
            if (!mixer) return;
            const float g = focusMute_.update(unfocused, MIX_GetMixerGain(mixer));
            if (g >= 0.0f) MIX_SetMixerGain(mixer, g);
        }

        MIX_Mixer* mixer = nullptr;
        std::array<MIX_Track*, 32> tracks{};
        static const int NUM_CHANNELS = 32;
    private:
        AudioFocusMute focusMute_;
        std::vector<gosAudio*> audioList_;
        size_t nextAdmissionId_ = 0;
        int frequency_; // Hz
        SDL_AudioFormat format_; // see SDL_audio.h
        int channels_; // mono/stereo
        int chunksize_;

        bool is_initialized_;

        gosAudio_ChannelInfo channel_info_[NUM_CHANNELS];

};


static void listPlaybackDevices(std::vector<SDL_AudioDeviceID>& ids, std::vector<std::string>& names) {
    int count = 0;
    SDL_AudioDeviceID* devs = SDL_GetAudioPlaybackDevices(&count);
    for (int i = 0; devs && i < count; ++i) {
        const char* n = SDL_GetAudioDeviceName(devs[i]);
        ids.push_back(devs[i]);
        names.push_back(n ? n : "");
    }
    SDL_free(devs);
}

bool SoundEngine::init(int frequency, bool b_fmt_16_bit, bool b_fmt_signed, bool b_stereo, std::string_view preferredDevice) {

    if(!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        STOP(("Failed to initialize SoundEngine: MSDL_InitSubSystem: %s\n", SDL_GetError()));
    }

    if (!MIX_Init()) { SDL_QuitSubSystem(SDL_INIT_AUDIO); return false; }
    SDL_AudioSpec requested{SDL_AUDIO_F32, b_stereo ? 2 : 1, (std::min)(frequency, 48000)};
    SDL_AudioDeviceID deviceId = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!preferredDevice.empty()) {
        std::vector<SDL_AudioDeviceID> ids;
        std::vector<std::string> names;
        listPlaybackDevices(ids, names);
        const auto pick = audioPickDevice(names, preferredDevice);
        if (pick) deviceId = ids[*pick];
        else MC2_LOG(Audio, Warn, "Audio device '{}' not found, using the default device", preferredDevice);
    }
    mixer = MIX_CreateMixerDevice(deviceId, &requested);
    if (!mixer) {
        requested.format = SDL_AUDIO_S16;
        mixer = MIX_CreateMixerDevice(deviceId, &requested);
    }
    if (!mixer) { MIX_Quit(); SDL_QuitSubSystem(SDL_INIT_AUDIO); return false; }
    SDL_AudioSpec actual{};
    if (!MIX_GetMixerFormat(mixer, &actual)) { MIX_DestroyMixer(mixer); mixer = nullptr; MIX_Quit(); SDL_QuitSubSystem(SDL_INIT_AUDIO); return false; }
    mc2::fmt::print_out("Opened audio: {} Hz, {} channels, format {}\n", actual.freq, actual.channels, SDL_GetAudioFormatName(actual.format));
    frequency_ = actual.freq;
    format_ = SDL_AUDIO_F32; // track callbacks and worker PCM are float32
    channels_ = actual.channels;
    for (auto& track : tracks) {
        track = MIX_CreateTrack(mixer);
        if (!track) { destroy(); return false; }
        MIX_SetTrackGain(track, 50.0f / 128.0f);
    }
    wavWorker = std::make_unique<WavWorker>();
    memset(&channel_info_, 0, sizeof(channel_info_));
    for(auto & i : channel_info_) {
        i.ePlayMode = gosAudio_Stop;
        //Mix_Volume(i, 127);
    }

    return true;
}

void SoundEngine::destroy() {

    wavWorker.reset();

    for(int i=0; i<NUM_CHANNELS;++i) {
        MIX_StopTrack(tracks[i], 0);
        MIX_DestroyTrack(tracks[i]);
        tracks[i] = nullptr;
        channelStreams[i].reset();
    }

    std::vector<gosAudio*>::iterator it = audioList_.begin();
    for(;it!=audioList_.end();++it) {
            gosAudio::destroyAudio(*it);
    }
    audioList_.clear();
    musicPaths.clear();

    MIX_DestroyMixer(mixer);
    mixer = nullptr;
    MIX_Quit();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);

    is_initialized_ = false;
}

SoundEngine* g_sound_engine = nullptr;
MIX_Mixer* gosAudio_GetMixer() { return g_sound_engine ? g_sound_engine->mixer : nullptr; }
MIX_Track* gosAudio_GetTrack(int channel) { return g_sound_engine ? g_sound_engine->tracks[channel] : nullptr; }

////////////////////////////////////////////////////////////////////////////////
// possibly pass parameters
bool gos_CreateAudioOn(std::string_view preferredDevice) {
    if(!g_sound_engine) {
        auto engine = std::make_unique<SoundEngine>();
        if (!engine->init(48000, true, true, true, preferredDevice))
            return false;
        g_sound_engine = engine.release();
    }
    return true;
}

bool gos_CreateAudio() { return gos_CreateAudioOn({}); }

// Per-frame: applies the background-mute edge. Default off, so behaviour is unchanged.
void gosAudio_FocusTick(bool unfocused) {
    if (g_sound_engine) g_sound_engine->focusTick(unfocused);
}
void gosAudio_SetBackgroundMute(bool on) { if (g_sound_engine) g_sound_engine->setBackgroundMute(on); }
// Names of the playback devices the system offers now (the options screen lists them; the saved name is read at startup).
std::vector<std::string> gosAudio_PlaybackDeviceNames() {
    std::vector<SDL_AudioDeviceID> ids;
    std::vector<std::string> names;
    listPlaybackDevices(ids, names);
    return names;
}

////////////////////////////////////////////////////////////////////////////////
void gos_DestroyAudio() {
    if(g_sound_engine) {
        g_sound_engine->destroy();
        delete g_sound_engine;
        g_sound_engine = nullptr;
    }
}

//////////////////////////////////////////////////////////////////////////////////
// Creates a resource to be played later
//
void __stdcall gosAudio_CreateResource( HGOSAUDIO* hgosaudio, enum gosAudio_ResourceType res_type, mc2::czstring file_name, gosAudio_Format* ga_wf, void* data, int size, bool only2D)
{
    ZoneNamedN(createResourceZone, "Audio.CreateResource", true);
    gosASSERT(hgosaudio);
    if(!g_sound_engine) { *hgosaudio = nullptr; return; }   // --headless: no audio engine
    gosASSERT((res_type == gosAudio_UserMemory && data && ga_wf) || (res_type == gosAudio_StreamedFile && file_name));

	//WORD  wFormatTag;				// Waveform-audio format type. 1=PCM, 2=Microsoft ADPCM.
	//WORD  nChannels; 				// 1=Mono, 2=Stereo.
    //DWORD nSamplesPerSec;			// Sample rate, 11025Hz, 22050Hz or 44100Hz.
	//DWORD nAvgBytesPerSec;          // Normally, nBlockAlign * nSamplesPerSec
	//WORD  nBlockAlign; 				// Normally, wBitsPerSample / 8 * nChannels
    //WORD  wBitsPerSample;			// Bits per sample for the wFormatTag format type. If wFormatTag is 1 (PCM), then wBitsPerSample should be equal to 8 or 16.
	//WORD  cbSize;					// Size, in bytes, of extra format information appended to the end of the WAVEFORMATEX structure. For PCM's, this should be set to 0. For ADPCM, this should be set to 32.

    uint8_t* databuf = nullptr;
    uint32_t src_datasize = 0;

    SDL_AudioFormat src_fmt = SDL_AUDIO_UNKNOWN;
    int src_channels = 0;
    int src_freq = 0;

    const SDL_AudioFormat dst_fmt = g_sound_engine->getFormat();
    const int dst_channels = g_sound_engine->getNumChannels();
    const int dst_freq = g_sound_engine->getFrequency();

    if(res_type == gosAudio_StreamedFile) {
        ZoneScopedN("Audio.Stream.LoadFile");
        ZoneText(file_name, std::min<size_t>(std::strlen(file_name), 192));

        if (g_sound_engine->musicPaths.contains(file_name)) {
            std::unique_ptr<MusicStream> stream;
            { ZoneScopedN("Audio.Stream.LoadFile.MusicOpen"); stream = MusicStream::open(file_name, dst_freq, dst_channels, g_sound_engine->isFloat()); }
            if (!stream) {
                MC2_LOG(Audio, Warn, "[MOD] streamed audio '{}' could not be opened or is not a readable wave; it is not played", file_name);
                *hgosaudio = nullptr; return;
            }
            // A silent carrier lets SDL keep per-channel volume, pause and pan.
            auto silence = std::make_shared<uint8_t[]>(4096);
            auto* audio = gosAudio::makeAudio(dst_fmt, dst_channels, dst_freq, std::move(silence), 4096);
            audio->stream = std::move(stream);
            audio->musicPath = file_name;
            audio->sourcePath = file_name;
            g_sound_engine->addAudio(audio);
            *hgosaudio = audio;
            return;
        }

        auto* audio = gosAudio::makeAudio(dst_fmt, dst_channels, dst_freq, {}, 0);
        audio->sourcePath = file_name;
        audio->pending = g_sound_engine->wavWorker->request(file_name, dst_freq, dst_channels, g_sound_engine->isFloat());
        g_sound_engine->addAudio(audio);
        *hgosaudio = audio;
        return;

    } else {
        gosASSERT(res_type == gosAudio_UserMemory);
        src_freq = ga_wf->nSamplesPerSec;
        // WAV spec: 8-bit PCM is UNSIGNED (silence=128), 16-bit PCM is signed.
        src_fmt = ga_wf->wBitsPerSample==8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE;
        src_channels = ga_wf->nChannels;
        databuf = static_cast<uint8_t*>(data);
        src_datasize = size;
    }

    if (src_channels < 1 || src_freq < 1 || (src_fmt != SDL_AUDIO_U8 && src_fmt != SDL_AUDIO_S16LE)) { *hgosaudio = nullptr; return; }
    if (!g_sound_engine->wavWorker) { *hgosaudio = nullptr; return; }
    const bool eightBit = src_fmt == SDL_AUDIO_U8;
    // The game may free its buffer after this call; the copy is the only main-thread work.
    // Decode, band-limited resample and format conversion run on the WAV worker, and the
    // channel waits on the delivery exactly like a file WAV.
    std::vector<uint8_t> bytes;
    { ZoneScopedN("Audio.Stream.LoadFile.Copy"); bytes.assign(databuf, databuf + src_datasize); }
    gosAudio* paudio = gosAudio::makeAudio(dst_fmt, dst_channels, dst_freq, {}, 0);
    paudio->pending = g_sound_engine->wavWorker->requestPcm(std::move(bytes), eightBit, src_channels, src_freq,
        dst_freq, dst_channels, g_sound_engine->isFloat());
    g_sound_engine->addAudio(paudio);
    *hgosaudio = paudio;
}

// Blocks until every queued WAV conversion is admitted-ready; tests use it for deterministic playback.
void gosAudio_WaitForConversions() {
    if (g_sound_engine && g_sound_engine->wavWorker) g_sound_engine->wavWorker->drain();
}

bool gosAudio_PreloadMusic(std::string_view path) {
    if (!g_sound_engine || path.empty()) return false;
    g_sound_engine->musicPaths.emplace(path);
    return true;
}

void gosAudio_ClearMusicCache() {
    if (!g_sound_engine) return;
    // Live streams own their decoders and survive catalog release.
    g_sound_engine->musicPaths.clear();
}

//////////////////////////////////////////////////////////////////////////////////
// Destroy a resource; any sounds currently playing using the ResourceID will be
//  stopped.
//  Any memory the SoundAPI associated with the resource will be freed.
//
void __stdcall gosAudio_DestroyResource(HGOSAUDIO* handle)
{
    if (!handle || !*handle) return;
    auto* audio = static_cast<gosAudio*>(*handle);
    *handle = nullptr;
    // Engine shutdown already freed its complete resource list.
    if (!g_sound_engine) return;
    auto* channels = g_sound_engine->getChannelsInfo();
    for (int i = 0; i < SoundEngine::NUM_CHANNELS; ++i) {
        if (channels[i].hAudio == audio) {
            MIX_StopTrack(g_sound_engine->tracks[i], 0);
            MIX_SetTrackAudio(g_sound_engine->tracks[i], nullptr);
            g_sound_engine->channelStreams[i].reset();
            channels[i].hAudio = nullptr;
            channels[i].ePlayMode = gosAudio_Stop;
            g_sound_engine->waiting[i] = false;
        }
    }
    // Resources may be unbound, or shared by several channels. Free exactly once.
    g_sound_engine->deleteAudio(audio);
}

//////////////////////////////////////////////////////////////////////////////////
// This prepares the channel for a specific type of sound playback. Optimally,
// allocate only the properties that will need modification. Use a bitwise'd group
// of gosAudio_Properties to set what is needed.
//
void __stdcall gosAudio_AllocateChannelSliders( int Channel, DWORD properties)
{
    if(!g_sound_engine) return;   // --headless: no audio engine
    gosASSERT(g_sound_engine->NUM_CHANNELS > Channel);
    gosAudio_ChannelInfo* ci = g_sound_engine->getChannel(Channel);
    if(!ci)
        return;

    ci->dwProperties = properties;
    // do some real work here?
}

//////////////////////////////////////////////////////////////////////////////////
// Prepare a channel to play a resource of any type.
//
void __stdcall gosAudio_AssignResourceToChannel( int Channel, HGOSAUDIO hgosaudio)
{
    if(!g_sound_engine) return;   // --headless: no audio engine
    gosASSERT(g_sound_engine->NUM_CHANNELS > Channel);
    gosAudio_ChannelInfo* ci = g_sound_engine->getChannel(Channel);
    if(!ci)
        return;

    // this should only assign resource to channel but not play it
    gosAudio* audio = static_cast<gosAudio*>(hgosaudio);
    g_sound_engine->waiting[Channel] = false;
    ci->hAudio = audio;
}

//////////////////////////////////////////////////////////////////////////////////
// Get and Set functions only operate if a channel has the property enabled
//  Channel number -1 used in SetVolume and SetPanning will alter the windows master
//  volume and balance
void __stdcall gosAudio_SetChannelSlider( int Channel, enum gosAudio_Properties prop, float value1, float value2, float value3)
{
    ZoneScopedN("Audio.Channel.Slider");
    if(!g_sound_engine) return;   // --headless: no audio engine
    gosASSERT(g_sound_engine->NUM_CHANNELS > Channel);
    gosAudio_ChannelInfo* ci = g_sound_engine->getChannel(Channel);
    if(!ci)
        return;

    switch(prop) {
        case gosAudio_Common: break; //?
        case gosAudio_Volume:
        {
            ci->fVolume = saturate(value1);
            MIX_SetTrackGain(g_sound_engine->tracks[Channel],
                std::clamp(ci->fVolume * MAX_VOLUME / 128.0f, 0.0f, 1.0f) * (50.0f / 128.0f));
            //printf("Mix_Volume(%d, %d)\n", Channel, (DWORD)(ci->fVolume*MAX_VOLUME));
            break;
        }
        case gosAudio_Panning:
        {
            const float pan = std::isfinite(value1) ? std::clamp(value1, -1.0f, 1.0f) : 0.0f;
            ci->fPanning = pan;
            // SDL panning attenuates stereo sides independently of Mix_Volume.
            // Center leaves both sides at full gain; either extreme silences only its opposite side.
            const auto left = static_cast<Uint8>(255.0f * (pan > 0.0f ? 1.0f - pan : 1.0f));
            const auto right = static_cast<Uint8>(255.0f * (pan < 0.0f ? 1.0f + pan : 1.0f));
            const MIX_StereoGains gains{left / 255.0f, right / 255.0f};
            MIX_SetTrackStereo(g_sound_engine->tracks[Channel], &gains);
            break;
        }
        case gosAudio_Frequency:
        {
            PAUSE(("Cannot change frequency on a specific channel\n"));
            break;
        }
        default:
            PAUSE(("Slider not supported yet\n"));
    }
}

void __stdcall gosAudio_GetChannelSlider( int Channel, enum gosAudio_Properties prop, float* value1, float* value2, float* value3)
{
    if(!g_sound_engine) return;   // --headless: no audio engine
    gosASSERT(g_sound_engine->NUM_CHANNELS > Channel);
    gosAudio_ChannelInfo* ci = g_sound_engine->getChannel(Channel);
    if(!ci)
        return;

    gosASSERT(value1);

    switch(prop) {
        case gosAudio_Common: break; //?
        case gosAudio_Volume: *value1 = ci->fVolume; break;
        case gosAudio_Panning: *value1 = ci->fPanning; break; // -1 ... +1
        case gosAudio_Frequency:
        {
            PAUSE(("Cannot change frequency on a specific channel\n"));
            break;
        }
        default:
            PAUSE(("Slider not supported yet\n"));
    }
}

//////////////////////////////////////////////////////////////////////////////////
// Play, Loop, Stop, Pause, or Continue a particular channel
//
void __stdcall gosAudio_SetChannelPlayMode( int Channel, enum gosAudio_PlayMode ga_pm )
{
    ZoneScopedN("Audio.Channel.PlayMode");
    if(!g_sound_engine) return;   // --headless: no audio engine
    gosASSERT(g_sound_engine->NUM_CHANNELS > Channel);
    gosAudio_ChannelInfo* ci = g_sound_engine->getChannel(Channel);
    if(!ci)
        return;

    if (ga_pm == gosAudio_Continue && g_sound_engine->waiting[Channel])
        ga_pm = g_sound_engine->waitingMode[Channel];
#if defined(_MSC_VER)
    const void* caller = _ReturnAddress();
#else
    const void* caller = __builtin_return_address(0);
#endif
    if (!g_sound_engine->waiting[Channel]) g_sound_engine->startCaller[Channel] = caller;
    ci->ePlayMode = ga_pm;
    if (ga_pm == gosAudio_Stop) g_sound_engine->waiting[Channel] = false;

    switch(ga_pm) {
        case gosAudio_PlayOnce:
        case gosAudio_Loop:
        {
            gosAudio* audio = static_cast<gosAudio*>(ci->hAudio);
            if(audio) {
                if (!audio->admit()) {
                    MIX_StopTrack(g_sound_engine->tracks[Channel], 0);
                MIX_SetTrackRawCallback(g_sound_engine->tracks[Channel], nullptr, nullptr);
                    g_sound_engine->waiting[Channel] = true;
                    g_sound_engine->waitingMode[Channel] = ga_pm;
                    break;
                }
                g_sound_engine->waiting[Channel] = false;
                if (!audio->decoded) { ci->ePlayMode = gosAudio_Stop; break; }
                MIX_StopTrack(g_sound_engine->tracks[Channel], 0);
                MIX_SetTrackRawCallback(g_sound_engine->tracks[Channel], nullptr, nullptr);
                auto& stream = g_sound_engine->channelStreams[Channel];
                stream.reset();
                if (!audio->musicPath.empty()) {
                    stream = audio->stream ? std::move(audio->stream) :
                        MusicStream::open(audio->musicPath.c_str(),
                            g_sound_engine->getFrequency(), g_sound_engine->getNumChannels(), g_sound_engine->isFloat());
                    if (!stream) { ci->ePlayMode = gosAudio_Stop; break; }
                }
                int loops = stream || ci->ePlayMode == gosAudio_Loop ? -1 : 0;
                if (stream) stream->setLoop(ci->ePlayMode == gosAudio_Loop);
                auto* track = g_sound_engine->tracks[Channel];
                MIX_SetTrackAudio(track, audio->decoded.get());
                if (stream) MIX_SetTrackRawCallback(track,
                    [](void* context, MIX_Track*, const SDL_AudioSpec*, float* pcm, int samples) {
                        static_cast<MusicStream*>(context)->read({reinterpret_cast<std::byte*>(pcm), static_cast<size_t>(samples) * sizeof(float)});
                    }, stream.get());
                const SDL_PropertiesID options = SDL_CreateProperties();
                SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, loops);
                const bool played = MIX_PlayTrack(track, options);
                SDL_DestroyProperties(options);
                if (played)
                    std::fprintf(stderr, "[AUDIO_START] ticks=%llu id=%zu resource=%p path=%s channel=%d caller=%p\n",
                        static_cast<unsigned long long>(SDL_GetTicks()), audio->admissionId, static_cast<void*>(audio),
                        audio->sourcePath.empty() ? "memory" : audio->sourcePath.c_str(), Channel,
                        g_sound_engine->startCaller[Channel]);
                gosAudio_SetChannelSlider(Channel, gosAudio_Panning, ci->fPanning);
            }
            break;
        }
        case gosAudio_Pause:
        {
            MIX_PauseTrack(g_sound_engine->tracks[Channel]);
            break;
        }
        case gosAudio_Continue:
        {
            MIX_ResumeTrack(g_sound_engine->tracks[Channel]);
            break;
        }
        case gosAudio_Stop:
        {
            MIX_StopTrack(g_sound_engine->tracks[Channel], 0);
                MIX_SetTrackRawCallback(g_sound_engine->tracks[Channel], nullptr, nullptr);
            g_sound_engine->channelStreams[Channel].reset();
            break;
        }
    }
}
//////////////////////////////////////////////////////////////////////////////////
// Determine the current play mode of a channel
//
gosAudio_PlayMode __stdcall gosAudio_GetChannelPlayMode( int Channel )
{
    ZoneScopedN("Audio.Channel.Query");
    if(!g_sound_engine) return gosAudio_Stop;   // --headless: no audio engine
    gosASSERT(g_sound_engine->NUM_CHANNELS > Channel);
    gosAudio_ChannelInfo* ci = g_sound_engine->getChannel(Channel);
    if(!ci) {
        return gosAudio_PlayOnce;
    }
    if (g_sound_engine->waiting[Channel]) {
        if (ci->ePlayMode == gosAudio_Pause) return gosAudio_Pause;
        const auto requested = ci->ePlayMode;
        gosAudio_SetChannelPlayMode(Channel, requested);
        if (g_sound_engine->waiting[Channel]) return requested;
    }
    int playing = MIX_TrackPlaying(g_sound_engine->tracks[Channel]) || MIX_TrackPaused(g_sound_engine->tracks[Channel]);
    const auto& stream = g_sound_engine->channelStreams[Channel];
    if (stream && stream->ended()) return gosAudio_Stop;
    return playing ? ci->ePlayMode : gosAudio_Stop;
}


//---------------------------------------------------------------------------
// Video PCM push adapter — file-scope state + mixer callback
//---------------------------------------------------------------------------
namespace {
    struct VideoAudioState {
        std::vector<int16_t>  ring;
        size_t                cap = 0;
        SDL_SpinLock          lock = 0;
        size_t                head = 0;   // producer index
        size_t                tail = 0;   // consumer index
        SDL_AtomicInt          consumedFrames;
        int                   rate = 0;
        int                   channels = 0;
        std::atomic<bool>     active{false};
        MIX_Track* track = nullptr;
        MIX_Audio* silence = nullptr;
    };
    VideoAudioState g_va;

    void SDLCALL videoMixHook(void*, MIX_Track*, const SDL_AudioSpec*, float* stream, int samples)
    {
        float* outF = stream;
        const int outSamples = samples;
        SDL_LockSpinlock(&g_va.lock);
        int consumedSamples = 0;
        for (int i = 0; i < outSamples; ++i) {
            if (g_va.tail == g_va.head) {
                outF[i] = 0.0f;   // underrun = silence
            } else {
                outF[i] = g_va.ring[g_va.tail] * (1.0f / 32768.0f);
                ++consumedSamples;
                g_va.tail = (g_va.tail + 1) % g_va.cap;
            }
        }
        int framesWritten = (g_va.channels > 0)
                             ? (consumedSamples / g_va.channels)
                             : consumedSamples;
        SDL_AddAtomicInt(&g_va.consumedFrames, framesWritten);
        SDL_UnlockSpinlock(&g_va.lock);
    }
} // namespace

namespace mc2::platform {
//---------------------------------------------------------------------------
// Video PCM adapter methods
//---------------------------------------------------------------------------
bool QueryVideoPcmFormat(int* rate, int* channels)
{
    SDL_AudioSpec spec{};
    if (!gosAudio_GetMixer() || !MIX_GetMixerFormat(gosAudio_GetMixer(), &spec)) return false;
    if (rate) *rate = spec.freq;
    if (channels) *channels = spec.channels;
    return true;
}

bool BeginVideoPcm(int rate, int channels)
{
    if (g_va.active) return false;
    SDL_AudioSpec spec{};
    if (!gosAudio_GetMixer() || !MIX_GetMixerFormat(gosAudio_GetMixer(), &spec)) return false;
    if (rate != spec.freq || channels != spec.channels) return false;
    spec.format = SDL_AUDIO_F32;
    g_va.track = MIX_CreateTrack(gosAudio_GetMixer());
    if (!g_va.track) return false;
    const std::vector<float> silence(1024 * channels, 0.0f);
    g_va.silence = MIX_LoadRawAudio(gosAudio_GetMixer(), silence.data(), silence.size() * sizeof(float), &spec);
    if (!g_va.silence) { MIX_DestroyTrack(g_va.track); g_va.track = nullptr; return false; }
    g_va.rate = rate; g_va.channels = channels;
    g_va.cap  = (static_cast<size_t>(rate) * 2 + 1) * channels;  // 2 s ring buffer
    g_va.ring.assign(g_va.cap, 0);
    g_va.head = g_va.tail = 0;
    SDL_SetAtomicInt(&g_va.consumedFrames, 0);
    MIX_SetTrackAudio(g_va.track, g_va.silence);
    MIX_SetTrackRawCallback(g_va.track, videoMixHook, nullptr);
    const auto options = SDL_CreateProperties();
    SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, -1);
    const bool playing = MIX_PlayTrack(g_va.track, options);
    SDL_DestroyProperties(options);
    if (!playing) {
        MIX_DestroyTrack(g_va.track); MIX_DestroyAudio(g_va.silence);
        g_va.track = nullptr; g_va.silence = nullptr;
        return false;
    }
    g_va.active = true;
    return true;
}

void PushVideoPcm(const int16_t* samples, int frameCount)
{
    if (!g_va.active || !samples || frameCount <= 0) return;
    SDL_LockSpinlock(&g_va.lock);
    const size_t freeSamples = (g_va.tail + g_va.cap - g_va.head - 1) % g_va.cap;
    int interleaved = static_cast<int>(std::min<size_t>(frameCount, freeSamples / g_va.channels)) * g_va.channels;
    for (int i = 0; i < interleaved; ++i) {
        size_t next = (g_va.head + 1) % g_va.cap;
        g_va.ring[g_va.head] = samples[i];
        g_va.head = next;
    }
    SDL_UnlockSpinlock(&g_va.lock);
}

void PauseVideoPcm(bool paused) {
    if (g_va.active) {
        if (paused) MIX_PauseTrack(g_va.track); else MIX_ResumeTrack(g_va.track);
    }
}

void EndVideoPcm()
{
    if (!g_va.active) return;
    MIX_StopTrack(g_va.track, 0);
    MIX_DestroyTrack(g_va.track);
    MIX_DestroyAudio(g_va.silence);
    g_va.track = nullptr; g_va.silence = nullptr;
    g_va.active = false;
    g_va.ring.clear();
}

bool IsVideoPcmActive()
{
    return g_va.active.load(std::memory_order_relaxed);
}

int VideoPcmFramesConsumed()
{
    return SDL_GetAtomicInt((&g_va.consumedFrames));
}
}
