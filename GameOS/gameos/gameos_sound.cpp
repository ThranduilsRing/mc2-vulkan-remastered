// Sound API of the game OS layer: sampled resources, 32 mixer channels, streamed music and the video PCM feed.
#include "Platform/VideoAudio.hpp"
#include "Platform/Dialog.hpp"
#include "mc2_czstring.h"
#include "gameos.hpp"
#include "gameos_music_cache.h"
#define DR_WAV_IMPLEMENTATION
#include "music_stream.h"
#include "gos_profiler.h"
#include "wav_worker.h"
#include "diagnostic_trace.h"
#include "gameos_sound_mix.h"
#include <memory>
#include <span>
#include <climits>
#include <utility>
#include <string>
#include <string_view>
#include <unordered_set>
#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>
#include <atomic>
#include <chrono>
#include <vector>
#include <algorithm>
#include <array>
#include <cmath>
#include "../../mclib/access_audio.h"   // ACCESS-09 mono downmix (header-only)
#include "mc2fmt.h"
#include "audio_resample.h"
#include "utils/mc2log.h"
#include "audio_focus_mute.h"
#include "audio_device_pick.h"

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace {

constexpr SDL_InitFlags kOwnedSubsystem = SDL_INIT_AUDIO;   // video, events and gamepad belong to other files
constexpr int kChannelCount = 32;
constexpr int kSilenceCarrierBytes = 4096;
constexpr float kStartTrackGain = 50.0f / 128.0f;

}  // namespace

// One loaded sound: either decoded PCM, a decode still in flight, or a silent carrier for a music stream.
class gosAudio {
public:
    std::unique_ptr<MusicStream> stream;
    std::string musicPath;
    std::string sourcePath;
    size_t admissionId = 0;
    double openMs = 0.0;   // calling-thread time of opening the music stream
    WavDelivery pending;
    WavChunk decoded{nullptr, MIX_DestroyAudio};

    // True once the decoded audio is available (or nothing was pending).
    bool ready()
    {
        return !pending.future.valid() || pending.take(decoded);
    }
};

namespace {

struct DeviceList {
    std::vector<SDL_AudioDeviceID> ids;
    std::vector<std::string> names;
};

DeviceList enumeratePlayback()
{
    DeviceList out;
    int found = 0;
    SDL_AudioDeviceID* raw = SDL_GetAudioPlaybackDevices(&found);
    if (raw) {
        for (int k = 0; k < found; ++k) {
            const char* label = SDL_GetAudioDeviceName(raw[k]);
            out.ids.push_back(raw[k]);
            out.names.emplace_back(label ? label : "");
        }
    }
    SDL_free(raw);
    return out;
}

const void* callerAddress()
{
#if defined(_MSC_VER)
    return _ReturnAddress();
#else
    return __builtin_return_address(0);
#endif
}

// Undoes the two library starts of a successful SoundEngine::init, the mixer first.
void closeAudioLibraries()
{
    MIX_Quit();
    SDL_QuitSubSystem(kOwnedSubsystem);
}

}  // namespace

struct SoundEngine {
public:
    static const int NUM_CHANNELS = kChannelCount;

    // Catalog entries are paths only; only active slots own bounded PCM queues.
    std::unordered_set<std::string> musicPaths;
    std::array<std::unique_ptr<MusicStream>, kChannelCount> channelStreams;
    std::array<bool, kChannelCount> waiting{};
    std::array<gosAudio_PlayMode, kChannelCount> waitingMode{};
    std::array<const void*, kChannelCount> startCaller{};
    std::array<MIX_Track*, kChannelCount> tracks{};
    std::unique_ptr<WavWorker> wavWorker;
    MIX_Mixer* mixer = nullptr;
    // Set only for a device chosen by name. SDL moves streams of the default device to the next one by itself, but leaves a
    // named one silent when it is unplugged; feeding it here lets the game change over without touching mixer or tracks.
    SDL_AudioStream* namedOutput = nullptr;
    Uint64 retryOutputAt = 0;   // not 0: the device is gone and no other one opened yet

    bool openOutput(SDL_AudioDeviceID device)
    {
        SDL_AudioSpec spec{};
        if (!MIX_GetMixerFormat(mixer, &spec)) return false;
        SDL_AudioStream* const next = SDL_OpenAudioDeviceStream(device, &spec,
            [](void* context, SDL_AudioStream* stream, int wanted, int) {
                std::array<std::byte, 8192> block;
                while (wanted > 0) {
                    const int bytes = (std::min)(wanted, static_cast<int>(sizeof(block)));
                    if (MIX_Generate(static_cast<MIX_Mixer*>(context), block.data(), bytes) < 0) return;
                    SDL_PutAudioStreamData(stream, block.data(), bytes);
                    wanted -= bytes;
                }
            }, mixer);
        if (!next) return false;   // the old stream stays: SDL goes on pulling the stream of a removed device, in silence
        closeOutput();             // before the new one, which opens paused, starts: one puller at a time
        namedOutput = next;
        mc2::platform::g_audioOpened.fetch_add(1);
        return SDL_ResumeAudioStreamDevice(next);
    }
    void closeOutput()
    {
        SDL_DestroyAudioStream(namedOutput);   // closes its device too; null is allowed
        namedOutput = nullptr;
    }
    // With no other device the old stream keeps the time, so sounds, voices and films still end, and the frame tick tries again.
    bool deviceRemoved(SDL_AudioDeviceID id, SDL_AudioDeviceID next)
    {
        if (!namedOutput || SDL_GetAudioStreamDevice(namedOutput) != id) return false;
        const bool moved = openOutput(next);
        retryOutputAt = moved ? 0 : SDL_GetTicks() + 1000;
        MC2_LOG(Audio, Warn, "The chosen audio device was removed; {}", moved ? "sound goes on over the default device" : "no other device, silent until one appears");
        return true;
    }
    void retryOutput()
    {
        if (!retryOutputAt || SDL_GetTicks() < retryOutputAt) return;
        const bool back = openOutput(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
        retryOutputAt = back ? 0 : SDL_GetTicks() + 1000;
        if (back) MC2_LOG(Audio, Warn, "An audio device appeared; sound goes on over the default device");
    }

    bool init(int frequency, bool stereo, std::string_view preferredDevice);
    void destroy();

    gosAudio* adopt(gosAudio* res)
    {
        gosASSERT(res);
        res->admissionId = admissionCounter_++;
        resources_.push_back(res);
        return res;
    }

    void release(gosAudio* res)
    {
        delete res;
        resources_.erase(std::remove(resources_.begin(), resources_.end(), res), resources_.end());
    }

    SDL_AudioFormat sampleFormat() const { return SDL_AUDIO_F32; }
    bool floatSamples() const { return outFormat_ == SDL_AUDIO_F32; }
    int channelsOut() const { return outChannels_; }
    int rateOut() const { return outRate_; }

    gosAudio_ChannelInfo* channel(int index)
    {
        gosASSERT(index < NUM_CHANNELS);
        if (index < 0 || index >= NUM_CHANNELS) return nullptr;   // the callers skip a null slot; -1 wrote outside the list
        return &slots_[index];
    }
    gosAudio_ChannelInfo* allChannels() { return slots_; }

    void setBackgroundMute(bool on) { focus_.enabled = on; }
    void focusTick(bool unfocused)
    {
        if (!mixer) return;
        retryOutput();
        const float next = focus_.update(unfocused, MIX_GetMixerGain(mixer));
        if (next >= 0.0f) MIX_SetMixerGain(mixer, next);
    }

private:
    AudioFocusMute focus_;
    std::vector<gosAudio*> resources_;
    size_t admissionCounter_ = 0;
    int outRate_ = 0;
    SDL_AudioFormat outFormat_ = SDL_AUDIO_UNKNOWN;
    int outChannels_ = 0;
    gosAudio_ChannelInfo slots_[kChannelCount];
};

bool SoundEngine::init(int frequency, bool stereo, std::string_view preferredDevice)
{
    if (!SDL_InitSubSystem(kOwnedSubsystem)) {
        STOP(("SDL audio did not start (%s), no sound. Failed to initialize SoundEngine.\n", SDL_GetError()));
    }
    if (!MIX_Init()) {
        SDL_QuitSubSystem(kOwnedSubsystem);
        return false;
    }
    const auto bailOut = [&]() {
        closeOutput();
        if (mixer) { MIX_DestroyMixer(mixer); mixer = nullptr; }
        closeAudioLibraries();
        return false;
    };

    SDL_AudioDeviceID device = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!preferredDevice.empty()) {
        const DeviceList devices = enumeratePlayback();
        if (const auto chosen = audioPickDevice(devices.names, preferredDevice))
            device = devices.ids[*chosen];
        else
            MC2_LOG(Audio, Warn, "Audio device '{}' not found, using the default device", preferredDevice);
    }

    SDL_AudioSpec want{SDL_AUDIO_F32, stereo ? 2 : 1, (std::min)(frequency, 48000)};
    const bool named = device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    mixer = named ? MIX_CreateMixer(&want) : MIX_CreateMixerDevice(device, &want);
    if (!mixer) {
        want.format = SDL_AUDIO_S16;
        mixer = named ? MIX_CreateMixer(&want) : MIX_CreateMixerDevice(device, &want);
    }
    if (!mixer) return bailOut();

    SDL_AudioSpec got{};
    if (!MIX_GetMixerFormat(mixer, &got)) return bailOut();
    mc2::fmt::print_out("Opened audio: {} Hz, {} channels, format {}\n", got.freq, got.channels,
        SDL_GetAudioFormatName(got.format));
    outRate_ = got.freq;
    outFormat_ = SDL_AUDIO_F32;   // track callbacks and worker PCM are float32
    outChannels_ = got.channels;
    if (named && !openOutput(device)) {
        MC2_LOG(Audio, Warn, "Audio device '{}' did not open, using the default device", preferredDevice);
        if (!openOutput(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)) return bailOut();
    }

    for (MIX_Track*& t : tracks) {
        t = MIX_CreateTrack(mixer);
        if (!t) { destroy(); return false; }
        MIX_SetTrackGain(t, kStartTrackGain);
    }
    wavWorker = std::make_unique<WavWorker>();
    std::fill(std::begin(slots_), std::end(slots_), gosAudio_ChannelInfo{});
    for (auto& slot : slots_) slot.ePlayMode = gosAudio_Stop;
    return true;
}

void SoundEngine::destroy()
{
    wavWorker.reset();
    closeOutput();
    for (int n = 0; n < NUM_CHANNELS; ++n) {
        MIX_StopTrack(tracks[n], 0);
        MIX_DestroyTrack(tracks[n]);
        tracks[n] = nullptr;
        channelStreams[n].reset();
    }
    for (gosAudio* res : resources_) delete res;
    resources_.clear();
    musicPaths.clear();

    MIX_DestroyMixer(mixer);
    mixer = nullptr;
    closeAudioLibraries();
}

SoundEngine* g_sound_engine = nullptr;
MIX_Mixer* gosAudio_GetMixer() { return g_sound_engine ? g_sound_engine->mixer : nullptr; }
MIX_Track* gosAudio_GetTrack(int channel) { return g_sound_engine ? g_sound_engine->tracks[channel] : nullptr; }

bool gos_CreateAudioOn(std::string_view preferredDevice)
{
    if (!g_sound_engine) {
        auto fresh = std::make_unique<SoundEngine>();
        if (fresh->init(48000, true, preferredDevice)) g_sound_engine = fresh.release();
    }
    return g_sound_engine != nullptr;
}

bool gos_CreateAudio() { return gos_CreateAudioOn({}); }

// Per-frame: applies the background-mute edge. Default off, so behaviour is unchanged.
void gosAudio_FocusTick(bool unfocused)
{
    if (g_sound_engine) g_sound_engine->focusTick(unfocused);
}

// SDL_EVENT_AUDIO_DEVICE_REMOVED; next = the device to go on with. True when it was the device this game plays on.
bool gosAudio_DeviceRemoved(SDL_AudioDeviceID id, SDL_AudioDeviceID next)
{
    return g_sound_engine && g_sound_engine->deviceRemoved(id, next);
}

void gosAudio_SetBackgroundMute(bool on)
{
    if (g_sound_engine) g_sound_engine->setBackgroundMute(on);
}

// Names of the playback devices the system offers now (the options screen lists them; the saved name is read at startup).
std::vector<std::string> gosAudio_PlaybackDeviceNames()
{
    return enumeratePlayback().names;
}

void gos_DestroyAudio()
{
    if (!g_sound_engine) return;
    auto *engine = g_sound_engine;
    engine->destroy();
    delete engine;
    g_sound_engine = nullptr;
}

// Registers a sound for later playback. Sampled data is copied and converted on the worker; a
// streamed file either opens at once (music catalog) or is decoded on the worker.
void __stdcall gosAudio_CreateResource(HGOSAUDIO* out, enum gosAudio_ResourceType kind, mc2::czstring file,
    gosAudio_Format* fmt, void* data, int size, bool /*only2D*/)
{
    ZoneNamedN(createResourceZone, "Audio.CreateResource", true);
    gosASSERT(out);
    SoundEngine* eng = g_sound_engine;
    if (!eng) { *out = nullptr; return; }   // --headless: no audio engine
    gosASSERT((kind == gosAudio_UserMemory && data && fmt) || (kind == gosAudio_StreamedFile && file));

    const int outRate = eng->rateOut();
    const int outChans = eng->channelsOut();
    const bool useFloat = eng->floatSamples();

    if (kind == gosAudio_StreamedFile) {
        ZoneScopedN("Audio.Stream.LoadFile");
        ZoneText(file, std::min<size_t>(std::strlen(file), 192));

        auto* res = new gosAudio;
        res->sourcePath = file;
        if (eng->musicPaths.contains(file)) {
            std::unique_ptr<MusicStream> opened;
            const auto openBegin = std::chrono::steady_clock::now();
            {
                ZoneScopedN("Audio.Stream.LoadFile.MusicOpen");
                opened = MusicStream::open(file, outRate, outChans, useFloat);
            }
            res->openMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - openBegin).count();
            if (!opened) {
                delete res;
                MC2_LOG(Audio, Warn, "[MOD] streamed audio '{}' could not be opened or is not a readable wave; it is not played", file);
                *out = nullptr;
                return;
            }
            // A silent carrier lets SDL keep per-channel volume, pause and pan.
            const std::vector<uint8_t> quiet(kSilenceCarrierBytes, 0);
            const SDL_AudioSpec carrierSpec{eng->sampleFormat(), outChans, outRate};
            res->decoded.reset(MIX_LoadRawAudio(nullptr, quiet.data(), quiet.size(), &carrierSpec));
            res->stream = std::move(opened);
            res->musicPath = file;
        } else {
            res->pending = eng->wavWorker->request(file, outRate, outChans, useFloat);
        }
        *out = eng->adopt(res);
        return;
    }

    gosASSERT(kind == gosAudio_UserMemory);
    const int srcRate = fmt->nSamplesPerSec;
    const int srcChans = fmt->nChannels;
    const bool eightBit = fmt->wBitsPerSample == 8;   // 8-bit PCM is unsigned, 16-bit is signed
    if (srcChans < 1 || srcRate < 1) { *out = nullptr; return; }
    if (!eng->wavWorker) { *out = nullptr; return; }

    // The game may free its buffer after this call; the copy is the only main-thread work.
    // Decode, band-limited resample and format conversion run on the WAV worker, and the
    // channel waits on the delivery exactly like a file WAV.
    std::vector<uint8_t> copy;
    {
        ZoneScopedN("Audio.Stream.LoadFile.Copy");
        const auto* first = static_cast<const uint8_t*>(data);
        copy.assign(first, first + static_cast<uint32_t>(size));
    }
    auto* res = new gosAudio;
    res->pending = eng->wavWorker->requestPcm(std::move(copy), eightBit, srcChans, srcRate, outRate, outChans, useFloat);
    *out = eng->adopt(res);
}

// Blocks until every queued WAV conversion is admitted-ready; tests use it for deterministic playback.
void gosAudio_WaitForConversions()
{
    if (g_sound_engine && g_sound_engine->wavWorker) g_sound_engine->wavWorker->drain();
}

bool gosAudio_PreloadMusic(std::string_view path)
{
    if (!g_sound_engine || path.empty()) return false;
    g_sound_engine->musicPaths.emplace(path);
    return true;
}

void gosAudio_ClearMusicCache()
{
    // Live streams own their decoders and survive catalog release.
    if (g_sound_engine) g_sound_engine->musicPaths.clear();
}

// Frees a sound; every channel still bound to it is stopped and unbound first.
void __stdcall gosAudio_DestroyResource(HGOSAUDIO* handle)
{
    if (!handle || !*handle) return;
    auto* res = static_cast<gosAudio*>(*handle);
    *handle = nullptr;
    SoundEngine* eng = g_sound_engine;
    if (!eng) return;   // engine shutdown already freed its complete resource list

    for (int n = 0; n < SoundEngine::NUM_CHANNELS; ++n) {
        gosAudio_ChannelInfo& slot = *eng->channel(n);
        if (slot.hAudio != res) continue;
        MIX_StopTrack(eng->tracks[n], 0);
        MIX_SetTrackAudio(eng->tracks[n], nullptr);
        eng->channelStreams[n].reset();
        eng->waiting[n] = false;
        slot.hAudio = nullptr;
        slot.ePlayMode = gosAudio_Stop;
    }
    // Resources may be unbound, or shared by several channels. Free exactly once.
    eng->release(res);
}

void __stdcall gosAudio_AllocateChannelSliders(int channel, DWORD properties)
{
    if (!g_sound_engine) return;   // --headless: no audio engine
    if (channel < 0 || channel >= SoundEngine::NUM_CHANNELS) return;   // refused at both ends of the list
    if (auto* slot = g_sound_engine->channel(channel)) slot->dwProperties = properties;
}

// ACCESS-09: a relative gain applied AFTER the volume mapping and its clamp, so a UI scale of 0.75 attenuates even at slider 1.0.
// Per channel; reset to 1 whenever a resource is assigned, so a UI sound never leaves its scale on the next sound.
static std::array<float, SoundEngine::NUM_CHANNELS> g_channelGainScale = [] { std::array<float, SoundEngine::NUM_CHANNELS> a; a.fill(1.0f); return a; }();
static void applyTrackGain(int channel, const gosAudio_ChannelInfo& slot)
{
    MIX_SetTrackGain(g_sound_engine->tracks[channel], gosmix::volumeToTrackGain(slot.fVolume) * g_channelGainScale[channel]);
}

void __stdcall gosAudio_SetChannelGainScale(int channel, float scale)
{
    if (!g_sound_engine) return;
    auto* slot = g_sound_engine->channel(channel);
    if (!slot) return;
    g_channelGainScale[channel] = std::isfinite(scale) ? std::clamp(scale, 0.0f, 1.0f) : 1.0f;
    applyTrackGain(channel, *slot);
}

// Binds a sound to a channel without starting it.
void __stdcall gosAudio_AssignResourceToChannel(int channel, HGOSAUDIO sound)
{
    if (!g_sound_engine) return;   // --headless: no audio engine
    if (channel < 0 || channel >= SoundEngine::NUM_CHANNELS) return;   // refused at both ends of the list
    auto* slot = g_sound_engine->channel(channel);
    if (!slot) return;
    g_sound_engine->waiting[channel] = false;
    const bool scaled = g_channelGainScale[channel] != 1.0f;
    g_channelGainScale[channel] = 1.0f;
    slot->hAudio = sound;
    if (scaled) applyTrackGain(channel, *slot);   // a UI sound's scale must not quiet the next sound on this channel
}

// ACCESS-09 mono audio: a post-mix callback folds every output frame to the mean of its channels (mclib/access_audio.h downmixToMono).
// Installed only while the option is on, so the default mix never runs through it. Only a change reaches SDL_mixer.
static void SDLCALL monoDownmixCallback(void*, MIX_Mixer*, const SDL_AudioSpec* spec, float* pcm, int samples)
{
    if (spec) mc2::access::downmixToMono(pcm, samples, spec->channels);
}

void __stdcall gosAudio_SetMonoDownmix(bool on)
{
    static bool installed = false;
    MIX_Mixer* mixer = gosAudio_GetMixer();
    if (!mixer || on == installed) return;
    if (MIX_SetPostMixCallback(mixer, on ? monoDownmixCallback : nullptr, nullptr))
        installed = on;
    if (mc2_diag::tagRequested("AUDIO"))   // quiet by default (MC2_DIAG_TAGS=AUDIO prints)
        MC2_LOG(Audio, Info, "[AUDIO] mono downmix {} ({})", on ? "on" : "off", installed == on ? "ok" : SDL_GetError());
}

void __stdcall gosAudio_SetChannelSlider(int channel, enum gosAudio_Properties prop, float v1, float v2, float v3)
{
    ZoneScopedN("Audio.Channel.Slider");
    if (!g_sound_engine) return;   // --headless: no audio engine
    if (channel < 0 || channel >= SoundEngine::NUM_CHANNELS) return;   // refused at both ends of the list
    auto* slot = g_sound_engine->channel(channel);
    if (!slot) return;
    MIX_Track* track = g_sound_engine->tracks[channel];

    if (prop == gosAudio_Common) return;
    if (prop == gosAudio_Volume) {
        slot->fVolume = ::clamp(v1, 0.0f, 1.0f);
        applyTrackGain(channel, *slot);
    } else if (prop == gosAudio_Panning) {
        slot->fPanning = std::isfinite(v1) ? std::clamp(v1, -1.0f, 1.0f) : 0.0f;
        const gosmix::StereoPair sides = gosmix::panToGains(v1);
        const MIX_StereoGains gains{sides.left, sides.right};
        MIX_SetTrackStereo(track, &gains);
    } else if (prop == gosAudio_Frequency) {
        PAUSE(("Frequency changes are not available for an individual channel.\n"));
    } else {
        PAUSE(("Support for this channel slider property is pending.\n"));
    }
}

void __stdcall gosAudio_GetChannelSlider(int channel, enum gosAudio_Properties prop, float* v1, float* v2, float* v3)
{
    if (!g_sound_engine) return;   // --headless: no audio engine
    if (channel < 0 || channel >= SoundEngine::NUM_CHANNELS) return;   // refused at both ends of the list
    auto* slot = g_sound_engine->channel(channel);
    if (!slot) return;
    gosASSERT(v1);

    if (prop == gosAudio_Common) return;
    if (prop == gosAudio_Volume) {
        *v1 = slot->fVolume;
    } else if (prop == gosAudio_Panning) {
        *v1 = slot->fPanning;   // -1 ... +1
    } else if (prop == gosAudio_Frequency) {
        PAUSE(("An individual channel's frequency cannot be changed.\n"));
    } else {
        PAUSE(("This channel slider is unsupported; support is pending.\n"));
    }
}

namespace {

void silenceTrack(SoundEngine& eng, int channel)
{
    MIX_StopTrack(eng.tracks[channel], 0);
    MIX_SetTrackRawCallback(eng.tracks[channel], nullptr, nullptr);
}

// Starts a sampled or streamed sound on a channel. Returns false when the sound is not decoded yet
// (the channel then waits for it).
bool startPlayback(SoundEngine& eng, int channel, gosAudio_ChannelInfo& slot, gosAudio_PlayMode mode)
{
    auto* res = static_cast<gosAudio*>(slot.hAudio);
    if (!res) return true;

    if (!res->ready()) {
        silenceTrack(eng, channel);
        eng.waiting[channel] = true;
        eng.waitingMode[channel] = mode;
        return false;
    }
    eng.waiting[channel] = false;
    if (!res->decoded) { slot.ePlayMode = gosAudio_Stop; return true; }

    silenceTrack(eng, channel);
    auto& live = eng.channelStreams[channel];
    live.reset();
    if (!res->musicPath.empty()) {
        if (res->stream) {
            live = std::move(res->stream);
        } else {
            const auto openBegin = std::chrono::steady_clock::now();
            live = MusicStream::open(res->musicPath.c_str(), eng.rateOut(), eng.channelsOut(), eng.floatSamples());
            res->openMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - openBegin).count();
        }
        if (!live) { slot.ePlayMode = gosAudio_Stop; return true; }
    }
    const bool looping = slot.ePlayMode == gosAudio_Loop;
    if (live) live->setLoop(looping);
    const int repeat = (live || looping) ? -1 : 0;

    MIX_Track* track = eng.tracks[channel];
    MIX_SetTrackAudio(track, res->decoded.get());
    if (live) MIX_SetTrackRawCallback(track,
        [](void* context, MIX_Track*, const SDL_AudioSpec*, float* pcm, int samples) {
            static_cast<MusicStream*>(context)->read(
                {reinterpret_cast<std::byte*>(pcm), static_cast<size_t>(samples) * sizeof(float)});
        },
        live.get());

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, MIX_PROP_PLAY_LOOPS_NUMBER, repeat);
    const bool started = MIX_PlayTrack(track, props);
    SDL_DestroyProperties(props);
    if (started) {
        std::fprintf(stderr, "[AUDIO_START] ticks=%llu id=%zu resource=%p path=%s channel=%d caller=%p open_ms=%.2f\n",
            static_cast<unsigned long long>(SDL_GetTicks()), res->admissionId, static_cast<void*>(res),
            res->sourcePath.empty() ? "memory" : res->sourcePath.c_str(), channel, eng.startCaller[channel], res->openMs);
    }
    gosAudio_SetChannelSlider(channel, gosAudio_Panning, slot.fPanning);
    return true;
}

}  // namespace

// Play, loop, stop, pause or continue a channel.
void __stdcall gosAudio_SetChannelPlayMode(int channel, enum gosAudio_PlayMode mode)
{
    ZoneScopedN("Audio.Channel.PlayMode");
    if (!g_sound_engine) return;   // --headless: no audio engine
    if (channel < 0 || channel >= SoundEngine::NUM_CHANNELS) return;   // refused at both ends of the list
    SoundEngine& eng = *g_sound_engine;
    gosAudio_ChannelInfo* slot = eng.channel(channel);
    if (!slot) return;

    if (mode == gosAudio_Continue && eng.waiting[channel]) mode = eng.waitingMode[channel];
    if (!eng.waiting[channel]) eng.startCaller[channel] = callerAddress();
    slot->ePlayMode = mode;
    if (mode == gosAudio_Stop) eng.waiting[channel] = false;

    if (mode == gosAudio_PlayOnce || mode == gosAudio_Loop) {
        startPlayback(eng, channel, *slot, mode);   // reads the stored mode to decide about looping
    } else if (mode == gosAudio_Pause) {
        MIX_PauseTrack(eng.tracks[channel]);
    } else if (mode == gosAudio_Continue) {
        MIX_ResumeTrack(eng.tracks[channel]);
    } else if (mode == gosAudio_Stop) {
        silenceTrack(eng, channel);   // detaches the mixer callback before its stream is freed
        eng.channelStreams[channel].reset();
    }
}

// Current play mode of a channel; a channel still waiting for its decode retries the start here.
gosAudio_PlayMode __stdcall gosAudio_GetChannelPlayMode(int channel)
{
    ZoneScopedN("Audio.Channel.Query");
    if (!g_sound_engine) return gosAudio_Stop;   // --headless: no audio engine
    if (channel < 0 || channel >= SoundEngine::NUM_CHANNELS) return gosAudio_Stop;   // refused at both ends of the list
    SoundEngine& eng = *g_sound_engine;
    gosAudio_ChannelInfo* slot = eng.channel(channel);
    if (!slot) return gosAudio_PlayOnce;

    if (eng.waiting[channel]) {
        if (slot->ePlayMode == gosAudio_Pause) return gosAudio_Pause;
        const gosAudio_PlayMode asked = slot->ePlayMode;
        gosAudio_SetChannelPlayMode(channel, asked);
        if (eng.waiting[channel]) return asked;
    }
    const auto& live = eng.channelStreams[channel];
    const bool sounding = MIX_TrackPlaying(eng.tracks[channel]) || MIX_TrackPaused(eng.tracks[channel]);
    if (live && live->ended()) return gosAudio_Stop;
    return sounding ? slot->ePlayMode : gosAudio_Stop;
}

//---------------------------------------------------------------------------
// Video PCM feed: the video thread pushes samples, the mixer pulls them through a raw track callback.
//---------------------------------------------------------------------------
namespace {

struct VideoFeed {
    gosmix::PcmRing ring;
    SDL_SpinLock lock = 0;
    SDL_AtomicInt framesPlayed;
    int channels = 0;
    std::atomic<bool> live{false};
    MIX_Track* track = nullptr;
    MIX_Audio* carrier = nullptr;
};
VideoFeed g_feed;

void SDLCALL pullVideoSamples(void*, MIX_Track*, const SDL_AudioSpec*, float* out, int samples)
{
    SDL_LockSpinlock(&g_feed.lock);
    const int frames = g_feed.ring.pop(std::span<float>(out, static_cast<size_t>(samples)));
    SDL_AddAtomicInt(&g_feed.framesPlayed, frames);
    SDL_UnlockSpinlock(&g_feed.lock);
}

bool mixerSpec(SDL_AudioSpec& spec)
{
    MIX_Mixer* m = gosAudio_GetMixer();
    return m && MIX_GetMixerFormat(m, &spec);
}

}  // namespace

namespace mc2::platform {

bool QueryVideoPcmFormat(int* rate, int* channels)
{
    SDL_AudioSpec spec{};
    if (!mixerSpec(spec)) return false;
    if (rate) *rate = spec.freq;
    if (channels) *channels = spec.channels;
    return true;
}

bool BeginVideoPcm(int rate, int channels)
{
    if (g_feed.live) return false;
    SDL_AudioSpec spec{};
    if (!mixerSpec(spec)) return false;
    if (rate != spec.freq || channels != spec.channels) return false;
    spec.format = SDL_AUDIO_F32;

    MIX_Mixer* mixer = gosAudio_GetMixer();
    g_feed.track = MIX_CreateTrack(mixer);
    if (!g_feed.track) return false;
    const std::vector<float> hush(static_cast<size_t>(1024) * channels, 0.0f);
    g_feed.carrier = MIX_LoadRawAudio(mixer, hush.data(), hush.size() * sizeof(float), &spec);
    if (!g_feed.carrier) {
        MIX_DestroyTrack(g_feed.track);
        g_feed.track = nullptr;
        return false;
    }

    g_feed.channels = channels;
    g_feed.ring.configure(rate, channels);
    SDL_SetAtomicInt(&g_feed.framesPlayed, 0);
    MIX_SetTrackAudio(g_feed.track, g_feed.carrier);
    MIX_SetTrackRawCallback(g_feed.track, pullVideoSamples, nullptr);

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, MIX_PROP_PLAY_LOOPS_NUMBER, -1);
    const bool started = MIX_PlayTrack(g_feed.track, props);
    SDL_DestroyProperties(props);
    if (!started) {
        MIX_DestroyTrack(g_feed.track);
        MIX_DestroyAudio(g_feed.carrier);
        g_feed.track = nullptr;
        g_feed.carrier = nullptr;
        return false;
    }
    g_feed.live = true;
    return true;
}

void PushVideoPcm(const int16_t* samples, int frameCount)
{
    if (!g_feed.live || !samples || frameCount <= 0) return;
    SDL_LockSpinlock(&g_feed.lock);
    g_feed.ring.push({samples, static_cast<size_t>(frameCount) * static_cast<size_t>(g_feed.channels)});
    SDL_UnlockSpinlock(&g_feed.lock);
}

void PauseVideoPcm(bool paused)
{
    if (!g_feed.live) return;
    if (paused) MIX_PauseTrack(g_feed.track);
    else MIX_ResumeTrack(g_feed.track);
}

void EndVideoPcm()
{
    if (!g_feed.live) return;
    MIX_StopTrack(g_feed.track, 0);
    MIX_DestroyTrack(g_feed.track);
    MIX_DestroyAudio(g_feed.carrier);
    g_feed.track = nullptr;
    g_feed.carrier = nullptr;
    g_feed.live = false;
    g_feed.ring.clear();
}

bool IsVideoPcmActive()
{
    return g_feed.live.load(std::memory_order_relaxed);
}

int VideoPcmFramesConsumed()
{
    return SDL_GetAtomicInt(&g_feed.framesPlayed);
}

}  // namespace mc2::platform
