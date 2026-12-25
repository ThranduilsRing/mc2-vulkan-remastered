// The real SDL_mixer backend: handle lifetime and audible stereo gains, without a game or window.
#include "doctest.h"
#include "gameos.hpp"
#include "gameos_music_cache.h"
#include "../../mclib/file.h"
namespace {
// Count only the opening thread; worker refills must not race with the probe.
struct MusicReadProbe : File {
    static inline thread_local size_t calls = 0;
    long read(MemoryPtr buffer, long length) {
        ++calls;
        return File::read(buffer, length);
    }
};
}
#define File MusicReadProbe
#define MusicStream ProbedMusicStream
#include "../../GameOS/gameos/music_stream.h"
#undef MusicStream
#undef File
using MusicStream = ProbedMusicStream;
#include "../../GameOS/gameos/wav_worker.h"
#include "alloc_probe.h"
#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
extern bool gos_CreateAudio();
extern bool gos_CreateAudioOn(std::string_view preferredDevice);
extern std::vector<std::string> gosAudio_PlaybackDeviceNames();
extern bool gosAudio_DeviceRemoved(SDL_AudioDeviceID id, SDL_AudioDeviceID next);
extern void gosAudio_FocusTick(bool unfocused);
#if defined(_WIN32)
#include <io.h>
#endif
extern void gos_DestroyAudio();
extern MIX_Mixer* gosAudio_GetMixer();
extern MIX_Track* gosAudio_GetTrack(int channel);
extern void gosAudio_WaitForConversions();
namespace {
MIX_Audio* loadRaw(const void* pcm, size_t size) {
    const SDL_AudioSpec spec{SDL_AUDIO_U8, 1, 22050};
    return MIX_LoadRawAudio(nullptr, pcm, size, &spec);
}
std::vector<float> renderAudio(MIX_Audio* audio) {
    SDL_AudioSpec spec{};
    REQUIRE(MIX_GetAudioFormat(audio, &spec));
    spec.format = SDL_AUDIO_F32;
    auto* mixer = MIX_CreateMixer(&spec);
    REQUIRE(mixer != nullptr);
    auto* track = MIX_CreateTrack(mixer);
    REQUIRE(track != nullptr);
    REQUIRE(MIX_SetTrackAudio(track, audio));
    REQUIRE(MIX_PlayTrack(track, 0));
    std::vector<float> pcm(static_cast<size_t>(MIX_GetAudioDuration(audio)) * spec.channels);
    REQUIRE(MIX_Generate(mixer, pcm.data(), static_cast<int>(pcm.size() * sizeof(float))) == static_cast<int>(pcm.size() * sizeof(float)));
    MIX_DestroyMixer(mixer);
    return pcm;
}
struct AudioDevice {
    std::string previous = SDL_getenv("SDL_AUDIO_DRIVER") ? SDL_getenv("SDL_AUDIO_DRIVER") : "";
    AudioDevice() { SDL_setenv_unsafe("SDL_AUDIO_DRIVER", "dummy", 1); }
    ~AudioDevice() { MIX_SetPostMixCallback(gosAudio_GetMixer(), nullptr, nullptr); gos_DestroyAudio(); SDL_setenv_unsafe("SDL_AUDIO_DRIVER", previous.c_str(), 1); }
};
struct Clip {
    HGOSAUDIO handle = nullptr;
    std::array<short, 8192> pcm;
    explicit Clip(int channels = 2) {
        const std::size_t frames = pcm.size() / 2; // mono uses the first half of the buffer
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const auto sample = static_cast<short>(12000 * std::sin(6.283185307179586 * 440 * static_cast<double>(frame) / 22050));
            if (channels == 1) pcm[frame] = sample;
            else pcm[2 * frame] = pcm[2 * frame + 1] = sample;
        }
        gosAudio_Format format{};
        format.wFormatTag = 1; format.nChannels = static_cast<WORD>(channels); format.nSamplesPerSec = 22050;
        format.wBitsPerSample = 16; format.nBlockAlign = static_cast<WORD>(2 * channels);
        format.nAvgBytesPerSec = 22050u * 2u * static_cast<unsigned>(channels);
        const int bytes = static_cast<int>(frames * 2 * static_cast<std::size_t>(channels));
        gosAudio_CreateResource(&handle, gosAudio_UserMemory, nullptr, &format, pcm.data(), bytes);
        // Conversion runs on the WAV worker; tests start playback on converted PCM.
        gosAudio_WaitForConversions();
    }
    ~Clip() { gosAudio_DestroyResource(&handle); }
};
struct Capture {
    std::mutex mutex;
    std::condition_variable ready;
    std::array<short, 8192> pcm{};
    std::size_t count = 0;
    static void SDLCALL mix(void* context, MIX_Mixer*, const SDL_AudioSpec*, float* stream, int samples) {
        auto& self = *static_cast<Capture*>(context);
        std::lock_guard lock(self.mutex);
        const auto count = std::min(self.pcm.size() - self.count, static_cast<std::size_t>(samples));
        for (std::size_t i = 0; i < count; ++i)
            self.pcm[self.count + i] = static_cast<short>(std::clamp(stream[i], -1.0f, 1.0f) * 32767.0f);
        self.count += count;
        if (self.count == self.pcm.size()) self.ready.notify_one();
    }
    bool record() {
        MIX_SetPostMixCallback(gosAudio_GetMixer(), mix, this);
        std::unique_lock lock(mutex);
        const bool complete = ready.wait_for(lock, std::chrono::seconds(3), [&] { return count == pcm.size(); });
        lock.unlock(); MIX_SetPostMixCallback(gosAudio_GetMixer(), nullptr, nullptr);
        return complete;
    }
    double mean(int side) const {
        double sum = 0;
        // Discard the first mixer buffer so the result cannot include a pre-slider buffer.
        for (std::size_t i = 4096 + side; i < pcm.size(); i += 2) sum += std::abs(static_cast<int>(pcm[i]));
        return sum / 2048;
    }
    void save(const char* name) const {
        const char* directory = std::getenv("MC2_AUDIO_TEST_WAV_DIR");
        if (!directory || !*directory) return;
        const auto path = std::string(directory) + "/" + name + ".wav";
        std::FILE* file = std::fopen(path.c_str(), "wb");
        REQUIRE(file != nullptr);
        auto word = [&](unsigned value, int bytes) { for (int i = 0; i < bytes; ++i) std::fputc((value >> (8 * i)) & 255, file); };
        std::fwrite("RIFF", 1, 4, file); word(36 + static_cast<unsigned>(sizeof(pcm)), 4);
        std::fwrite("WAVEfmt ", 1, 8, file); word(16, 4); word(1, 2); word(2, 2);
        word(22050, 4); word(88200, 4); word(4, 2); word(16, 2);
        std::fwrite("data", 1, 4, file); word(static_cast<unsigned>(sizeof(pcm)), 4);
        std::fwrite(pcm.data(), 1, sizeof(pcm), file); std::fclose(file);
    }
};
}
TEST_CASE("AudioBackend/file WAV preserves user-memory PCM") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    Clip original;
    const auto path = std::filesystem::temp_directory_path() / "mc2-file-pcm.wav";
    struct Remove { std::filesystem::path p; ~Remove() { std::filesystem::remove(p); } } cleanup{path};
    const auto name = path.string();
    auto* file = SDL_IOFromFile(name.c_str(), "wb");
    REQUIRE(file != nullptr);
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 36 + sizeof(original.pcm));
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 16);
    SDL_WriteU16LE(file, 1); SDL_WriteU16LE(file, 2); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 88200); SDL_WriteU16LE(file, 4); SDL_WriteU16LE(file, 16);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, sizeof(original.pcm));
    SDL_WriteIO(file, original.pcm.data(), sizeof(original.pcm)); SDL_CloseIO(file);
    HGOSAUDIO loaded = nullptr;
    gosAudio_CreateResource(&loaded, gosAudio_StreamedFile, name.c_str());
    REQUIRE(loaded != nullptr);
    gosAudio_AssignResourceToChannel(0, original.handle);
    gosAudio_AssignResourceToChannel(1, loaded);
    gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
    gosAudio_SetChannelPlayMode(1, gosAudio_Loop);
    // The real worker may finish after play was requested; keep the request alive.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!MIX_GetTrackAudio(gosAudio_GetTrack(1)) && std::chrono::steady_clock::now() < deadline) {
        CHECK(gosAudio_GetChannelPlayMode(1) == gosAudio_Loop);
        std::this_thread::yield();
    }
    auto* expected = MIX_GetTrackAudio(gosAudio_GetTrack(0));
    auto* actual = MIX_GetTrackAudio(gosAudio_GetTrack(1));
    REQUIRE(expected != nullptr); REQUIRE(actual != nullptr);
    REQUIRE(MIX_GetAudioDuration(actual) == MIX_GetAudioDuration(expected));
    CHECK(renderAudio(actual) == renderAudio(expected));
    gosAudio_DestroyResource(&loaded);
}
TEST_CASE("AudioBackend/mono user-memory PCM converts like its stereo duplicate") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    Clip stereo(2), mono(1);
    REQUIRE(stereo.handle != nullptr); REQUIRE(mono.handle != nullptr);
    gosAudio_AssignResourceToChannel(0, stereo.handle);
    gosAudio_AssignResourceToChannel(1, mono.handle);
    gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
    gosAudio_SetChannelPlayMode(1, gosAudio_Loop);
    auto* expected = MIX_GetTrackAudio(gosAudio_GetTrack(0));
    auto* actual = MIX_GetTrackAudio(gosAudio_GetTrack(1));
    REQUIRE(expected != nullptr); REQUIRE(actual != nullptr);
    REQUIRE(MIX_GetAudioDuration(actual) == MIX_GetAudioDuration(expected));
    CHECK(renderAudio(actual) == renderAudio(expected));
}
TEST_CASE("AudioBackend/WAV handover is nonblocking and consumes complete PCM once") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    std::promise<WavChunk> producer;
    WavDelivery delivery{producer.get_future()};
    WavChunk admitted(nullptr, MIX_DestroyAudio);
    CHECK_FALSE(delivery.take(admitted));
    CHECK_FALSE(admitted);
    std::array<Uint8, 4> pcm{};
    std::jthread worker([&] {
        pcm = {1, 2, 3, 4};
        producer.set_value(WavChunk(loadRaw(pcm.data(), pcm.size()), MIX_DestroyAudio));
    });
    delivery.future.wait();
    REQUIRE(delivery.take(admitted));
    CHECK(MIX_GetAudioDuration(admitted.get()) == 4);
    CHECK(renderAudio(admitted.get())[3] == doctest::Approx((4.0f - 128.0f) / 128.0f));
    CHECK_FALSE(delivery.take(admitted));
    worker.join();
}
TEST_CASE("AudioBackend/cancelled WAV delivery never waits for the producer") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    std::promise<WavChunk> producer;
    { WavDelivery cancelled{producer.get_future()}; }
    // Completion after cancellation owns and releases its result with no handle access.
    std::array<Uint8, 4> pcm{1, 2, 3, 4};
    producer.set_value(WavChunk(loadRaw(pcm.data(), pcm.size()), MIX_DestroyAudio));
    WavDelivery failed;
    WavChunk admitted(nullptr, MIX_DestroyAudio);
    CHECK_FALSE(failed.take(admitted));
}
TEST_CASE("AudioBackend/resources are freed unbound and detached from every channel") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    { Clip warm; REQUIRE(warm.handle != nullptr); }
    const ScopedLeakCheck allocations;
    {
        Clip unbound;
        REQUIRE(unbound.handle != nullptr);
        gosAudio_DestroyResource(&unbound.handle);
        CHECK(unbound.handle == nullptr);
        gosAudio_DestroyResource(&unbound.handle);
    }
    CHECK(allocations.delta() == 0);
    {
        Clip shared;
        gosAudio_AssignResourceToChannel(0, shared.handle);
        gosAudio_AssignResourceToChannel(1, shared.handle);
        gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
        gosAudio_SetChannelPlayMode(1, gosAudio_Loop);
        gosAudio_DestroyResource(&shared.handle);
        CHECK(shared.handle == nullptr);
        CHECK(gosAudio_GetChannelPlayMode(0) == gosAudio_Stop);
        CHECK(gosAudio_GetChannelPlayMode(1) == gosAudio_Stop);
        // Starting an emptied channel must not dereference a freed resource.
        gosAudio_SetChannelPlayMode(1, gosAudio_PlayOnce);
        CHECK(gosAudio_GetChannelPlayMode(1) == gosAudio_Stop);
    }
    CHECK(allocations.delta() == 0);
}
TEST_CASE("AudioBackend/a device chosen by name plays on over the default device when it is removed") {
    AudioDevice device;
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const auto names = gosAudio_PlaybackDeviceNames();
    REQUIRE(!names.empty());
    REQUIRE(gos_CreateAudioOn(names[0]));
    {
        Clip clip;
        gosAudio_AssignResourceToChannel(0, clip.handle);
        gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
        { Capture before; REQUIRE(before.record()); CHECK(before.mean(0) > 1000); }
        // SDL reports the unplugged device under the id of our own opening of it. First no other device is left (none has this id).
        constexpr SDL_AudioDeviceID none = 0x7ffffff0;
        SDL_AudioDeviceID ours = 1;
        while (ours < 100000 && !gosAudio_DeviceRemoved(ours, none)) ++ours;
        REQUIRE(ours < 100000);
        const auto until = [](auto done) {
            for (int i = 0; i < 500 && !done(); ++i) SDL_Delay(10);
            return done();
        };
        gosAudio_SetChannelPlayMode(0, gosAudio_Stop);
        gosAudio_SetChannelPlayMode(0, gosAudio_PlayOnce);
        CHECK(gosAudio_GetChannelPlayMode(0) == gosAudio_PlayOnce);
        CHECK(until([] { return gosAudio_GetChannelPlayMode(0) == gosAudio_Stop; }));   // whoever waits for the sound goes on
        // A device appears: the frame tick opens it, and the old id is ours no more.
        for (int i = 0; i < 150; ++i) { gosAudio_FocusTick(false); SDL_Delay(10); }
        CHECK_FALSE(gosAudio_DeviceRemoved(ours, none));
        gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
        Capture after;
        REQUIRE(after.record());
        CHECK(after.mean(0) > 1000);
        CHECK(gosAudio_GetChannelPlayMode(0) == gosAudio_Loop);
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
TEST_CASE("AudioBackend/a channel number below the list is refused, not read or written outside it") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    gosAudio_SetChannelSlider(-1, gosAudio_Volume, 0.5f);   // wrote before slots_[0]
    float volume = 12345.0f;
    gosAudio_GetChannelSlider(-1, gosAudio_Volume, &volume);
    CHECK(volume == 12345.0f);
}

TEST_CASE("AudioBackend/mixed PCM preserves center volume and pans independently") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    Clip clip;
    REQUIRE(clip.handle != nullptr);
    gosAudio_AllocateChannelSliders(0, gosAudio_Volume | gosAudio_Panning);
    gosAudio_AssignResourceToChannel(0, clip.handle);
    const char* names[] = {"left", "center", "right", "right_quiet"};
    const float pans[] = {-1, 0, 1, 1};
    std::array<double, 4> left{}, right{};
    for (int i = 0; i < 4; ++i) {
        gosAudio_SetChannelPlayMode(0, gosAudio_Stop);
        // Game order: set sliders before playback, then reuse the stopped channel.
        gosAudio_SetChannelSlider(0, gosAudio_Panning, pans[i]);
        gosAudio_SetChannelSlider(0, gosAudio_Volume, i == 3 ? 0.25f : 1.0f);
        float cached = 0;
        gosAudio_GetChannelSlider(0, gosAudio_Panning, &cached);
        CHECK(cached == pans[i]);
        gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
        gosAudio_SetChannelPlayMode(0, gosAudio_Stop);
        gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
        Capture capture;
        REQUIRE(capture.record());
        capture.save(names[i]);
        left[i] = capture.mean(0); right[i] = capture.mean(1);
    }
    CHECK(left[0] > 1000); CHECK(right[0] == 0);
    CHECK(left[1] == doctest::Approx(right[1]).epsilon(0.03));
    CHECK(left[0] == doctest::Approx(left[1]).epsilon(0.03));
    CHECK(left[2] == 0); CHECK(right[2] == doctest::Approx(right[1]).epsilon(0.03));
    CHECK(left[3] == 0);
    CHECK(right[3] / right[2] > 0.4); CHECK(right[3] / right[2] < 0.6);
    std::printf("AudioBackend PCM: left=%.0f/%.0f center=%.0f/%.0f right=%.0f/%.0f quiet=%.0f/%.0f\n",
                left[0], right[0], left[1], right[1], left[2], right[2], left[3], right[3]);
}

TEST_CASE("AudioBackend/two music slots stream independently across catalog release") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    const auto path = std::filesystem::temp_directory_path() /
        ("mc2-predecoded-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
    struct RemoveFile {
        std::filesystem::path path;
        ~RemoveFile() { std::error_code error; std::filesystem::remove(path, error); }
    } cleanup{path};
    const auto name = path.string();
    REQUIRE(gosAudio_PreloadMusic(name.c_str())); // Registration does no file IO.
    Clip original;
    SDL_IOStream* file = SDL_IOFromFile(name.c_str(), "wb");
    REQUIRE(file != nullptr);
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 36 + sizeof(original.pcm));
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 16);
    SDL_WriteU16LE(file, 1); SDL_WriteU16LE(file, 2); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 88200); SDL_WriteU16LE(file, 4); SDL_WriteU16LE(file, 16);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, sizeof(original.pcm));
    SDL_WriteIO(file, original.pcm.data(), sizeof(original.pcm)); SDL_CloseIO(file);
    REQUIRE(gosAudio_PreloadMusic(name.c_str()));
    REQUIRE(gosAudio_PreloadMusic(name.c_str()));
    HGOSAUDIO first = nullptr, second = nullptr;
    gosAudio_CreateResource(&first, gosAudio_StreamedFile, name.c_str());
    gosAudio_CreateResource(&second, gosAudio_StreamedFile, name.c_str());
    REQUIRE(first != nullptr); REQUIRE(second != nullptr); CHECK(first != second);
    gosAudio_AssignResourceToChannel(0, first);
    gosAudio_AssignResourceToChannel(1, second);
    gosAudio_SetChannelSlider(1, gosAudio_Volume, 1.0f);
    gosAudio_SetChannelSlider(1, gosAudio_Panning, 0.0f);
    gosAudio_SetChannelPlayMode(1, gosAudio_Loop);
    gosAudio_SetChannelSlider(0, gosAudio_Volume, 1.0f);
    gosAudio_SetChannelSlider(0, gosAudio_Panning, -1.0f);
    gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
    gosAudio_SetChannelSlider(1, gosAudio_Panning, 1.0f);
    Capture both;
    REQUIRE(both.record());
    CHECK(both.mean(0) > 1000);
    CHECK(both.mean(1) > 1000);
    gosAudio_DestroyResource(&first);
    gosAudio_ClearMusicCache();
    CHECK(gosAudio_GetChannelPlayMode(1) == gosAudio_Loop);
    Capture capture;
    REQUIRE(capture.record());
    CHECK(capture.mean(0) < 1);
    CHECK(capture.mean(1) > 1000);
    // GOS resources may be shared by channels too. Starting the same handle
    // again must not destroy a decoder still used by the other callback.
    gosAudio_AssignResourceToChannel(0, second);
    gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
    Capture shared;
    REQUIRE(shared.record());
    CHECK(shared.mean(0) > 1000);
    CHECK(shared.mean(1) > 1000);
    gosAudio_DestroyResource(&second);
    CHECK(gosAudio_GetChannelPlayMode(0) == gosAudio_Stop);
    CHECK(gosAudio_GetChannelPlayMode(1) == gosAudio_Stop);
    REQUIRE(std::filesystem::remove(path));
    HGOSAUDIO missing = nullptr;
    gosAudio_CreateResource(&missing, gosAudio_StreamedFile, name.c_str());
    REQUIRE(missing != nullptr); // Failure is delivered asynchronously too.
    gosAudio_AssignResourceToChannel(0, missing);
    gosAudio_SetChannelPlayMode(0, gosAudio_PlayOnce);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (gosAudio_GetChannelPlayMode(0) != gosAudio_Stop && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    CHECK(gosAudio_GetChannelPlayMode(0) == gosAudio_Stop);
    CHECK(MIX_TrackPlaying(gosAudio_GetTrack(0)) == 0);
    gosAudio_DestroyResource(&missing);
    CHECK(missing == nullptr);
}

TEST_CASE("AudioBackend/stream prebuffers bounded chunks and loops without a gap") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    const auto path = std::filesystem::temp_directory_path() /
        ("mc2-stream-loop-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove(path); } } cleanup{path};
    // Three stereo frames force multiple EOF boundaries inside one mixer buffer.
    const std::array<short, 6> samples{1000,2000,3000,4000,5000,6000};
    SDL_IOStream* file = SDL_IOFromFile(path.string().c_str(), "wb");
    REQUIRE(file != nullptr);
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 36 + sizeof(samples));
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 16);
    SDL_WriteU16LE(file, 1); SDL_WriteU16LE(file, 2); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 88200); SDL_WriteU16LE(file, 4); SDL_WriteU16LE(file, 16);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, sizeof(samples));
    SDL_WriteIO(file, samples.data(), sizeof(samples)); SDL_CloseIO(file);
    auto stream = MusicStream::open(path.string().c_str(), 22050, 2);
    REQUIRE(stream);
    auto other = MusicStream::open(path.string().c_str(), 22050, 2);
    REQUIRE(other);
    std::array<short, 2> frame{};
    REQUIRE(stream->read(std::as_writable_bytes(std::span(frame))) == sizeof(frame));
    CHECK(frame[0] == 1000);
    std::array<short, 6> independent{};
    REQUIRE(other->read(std::as_writable_bytes(std::span(independent))) == sizeof(independent));
    CHECK(independent == samples);
    REQUIRE(stream->read(std::as_writable_bytes(std::span(frame))) == sizeof(frame));
    CHECK(frame[0] == 3000);
    other.reset();
    stream = MusicStream::open(path.string().c_str(), 22050, 2);
    REQUIRE(stream);
    stream->setLoop(true);
    // Exactly the prebuffered cycles: no dependency on scheduling the worker.
    std::array<short, 6 * MusicStream::PrebufferChunks> out{};
    CHECK(stream->read(std::as_writable_bytes(std::span(out))) == sizeof(out));
    for (size_t i = 0; i < out.size(); ++i) CHECK(out[i] == samples[i % samples.size()]);
    CHECK_FALSE(stream->ended());
    stream.reset();
    stream = MusicStream::open(path.string().c_str(), 22050, 2);
    REQUIRE(stream);
    CHECK(stream->read(std::as_writable_bytes(std::span(out))) == sizeof(samples));
    CHECK(stream->ended());
    for (size_t i = samples.size(); i < out.size(); ++i) CHECK(out[i] == 0);
}

TEST_CASE("AudioBackend/catalog beyond old PCM cache never decodes at registration") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    // None of these files exists. A full-decode fallback would fail immediately.
    for (int i = 0; i < 4096; ++i)
        REQUIRE(gosAudio_PreloadMusic("missing-music-" + std::to_string(i) + ".wav"));
    HGOSAUDIO missing = nullptr;
    gosAudio_CreateResource(&missing, gosAudio_StreamedFile, "missing-music-4095.wav");
    CHECK(missing == nullptr);
    gosAudio_ClearMusicCache();
}

TEST_CASE("AudioBackend/music prebuffer does not decode the declared full track") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    const auto path = std::filesystem::temp_directory_path() /
        ("mc2-stream-bounded-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove(path); } } cleanup{path};
    SDL_IOStream* file = SDL_IOFromFile(path.string().c_str(), "wb");
    REQUIRE(file);
    constexpr Uint32 declaredBytes = 1024u * 1024u * 1024u;
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 36 + declaredBytes);
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 16);
    SDL_WriteU16LE(file, 1); SDL_WriteU16LE(file, 2); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 88200); SDL_WriteU16LE(file, 4); SDL_WriteU16LE(file, 16);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, declaredBytes);
    // A sparse one-GiB catalog track: bounded startup only touches the first queue.
    std::array<short, 32768> pcm;
    pcm.fill(2345);
    SDL_WriteIO(file, pcm.data(), sizeof(pcm));
    REQUIRE(SDL_SeekIO(file, 44 + declaredBytes - 1, SDL_IO_SEEK_SET) > 0);
    SDL_WriteIO(file, "\0", 1); SDL_CloseIO(file);
    const ScopedLeakCheck allocations;
    auto stream = MusicStream::open(path.string().c_str(), 22050, 2);
    REQUIRE(stream);
    // The complete PCM would require 1 GiB; all queue and decoder allocations
    // together must stay below 1 MiB, regardless of catalog/track length.
    CHECK(allocations.bytesDelta() < 1024 * 1024);
    std::array<short, MusicStream::ChunkBytes / 2 * MusicStream::PrebufferChunks> out{};
    CHECK(stream->read(std::as_writable_bytes(std::span(out))) == sizeof(out));
    for (short sample : out) CHECK(sample == 2345);
}

TEST_CASE("AudioBackend/music staging stays bounded over a long resampled track") {
    const auto path = std::filesystem::temp_directory_path() /
        ("mc2-stream-staging-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove(path); } } cleanup{path};
    std::vector<short> pcm(22050 * 2 * 2);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = static_cast<short>(8000 * std::sin(0.05 * static_cast<double>(i / 2)));
    const auto bytes = static_cast<Uint32>(pcm.size() * sizeof(short));
    SDL_IOStream* file = SDL_IOFromFile(path.string().c_str(), "wb");
    REQUIRE(file);
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 36 + bytes);
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 16);
    SDL_WriteU16LE(file, 1); SDL_WriteU16LE(file, 2); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 88200); SDL_WriteU16LE(file, 4); SDL_WriteU16LE(file, 16);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, bytes);
    SDL_WriteIO(file, pcm.data(), bytes); SDL_CloseIO(file);
    // 22.05 -> 48 kHz float: decode batches never divide a chunk, the case that grew per track.
    for (const bool floatOut : {true, false}) {
        auto stream = MusicStream::open(path.string().c_str(), 48000, 2, floatOut);
        REQUIRE(stream);
        stream->setLoop(true);
        std::vector<std::byte> chunk(MusicStream::ChunkBytes);
        size_t total = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (total < 96u * MusicStream::ChunkBytes && std::chrono::steady_clock::now() < deadline) {
            const int got = stream->read(chunk);
            total += static_cast<size_t>(got);
            if (got < MusicStream::ChunkBytes) std::this_thread::yield();
        }
        CHECK(total >= 96u * MusicStream::ChunkBytes);
        CHECK(stream->pendingPeakBytes() > 0);
        CHECK(stream->pendingPeakBytes() <= 2u * MusicStream::ChunkBytes);
    }
}

TEST_CASE("AudioBackend/Microsoft ADPCM music decodes and loops as resident PCM") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    const auto path = std::filesystem::temp_directory_path() /
        ("mc2-stream-adpcm-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove(path); } } cleanup{path};
    SDL_IOStream* file = SDL_IOFromFile(path.string().c_str(), "wb");
    REQUIRE(file);
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 82 + 8 * 10003);
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 50);
    SDL_WriteU16LE(file, 2); SDL_WriteU16LE(file, 1); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 44100); SDL_WriteU16LE(file, 8); SDL_WriteU16LE(file, 4);
    SDL_WriteU16LE(file, 32); SDL_WriteU16LE(file, 4); SDL_WriteU16LE(file, 7);
    const std::array<short, 14> coefficients{256,0, 512,-256, 0,0, 192,64, 240,0, 460,-208, 392,-232};
    for (short coefficient : coefficients) SDL_WriteU16LE(file, static_cast<Uint16>(coefficient));
    SDL_WriteIO(file, "fact", 4); SDL_WriteU32LE(file, 4); SDL_WriteU32LE(file, 4 * 10003);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, 8 * 10003);
    const Uint8 predictor = 0, codes = 0;
    for (int block = 0; block < 10003; ++block) {
        SDL_WriteIO(file, &predictor, 1); SDL_WriteU16LE(file, 16);
        const auto sample = static_cast<Uint16>(100 + block % 12000);
        SDL_WriteU16LE(file, sample); SDL_WriteU16LE(file, sample); SDL_WriteIO(file, &codes, 1);
    }
    SDL_CloseIO(file);
    MusicReadProbe::calls = 0;
    auto stream = MusicStream::open(path.string().c_str(), 22050, 2);
    REQUIRE(stream);
    CHECK(MusicReadProbe::calls <= (std::filesystem::file_size(path) + 32767) / 32768);
    stream->setLoop(true);
    drwav reference{};
    REQUIRE(drwav_init_file(&reference, path.string().c_str(), nullptr));
    std::vector<short> expected(static_cast<size_t>(reference.totalPCMFrameCount));
    REQUIRE(drwav_read_pcm_frames_s16(&reference, reference.totalPCMFrameCount, expected.data()) == expected.size());
    drwav_uninit(&reference);
    std::array<short, 2048> out{};
    size_t consumed = 0;
    const size_t goal = expected.size() * 2 * 3;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (consumed < goal && std::chrono::steady_clock::now() < deadline) {
        const int bytes = stream->read(std::as_writable_bytes(std::span(out)));
        for (int i = 0; i < bytes / 2; ++i)
            CHECK(out[i] == expected[((consumed + i) / 2) % expected.size()]);
        consumed += bytes / 2;
        if (!bytes) std::this_thread::yield();
    }
    CHECK(consumed >= goal);
}
namespace {
// A 16-bit 22.05 kHz wave whose samples all differ (k * 37 mod 65536): 44 + 2 * frames * channels bytes.
std::vector<unsigned char> distinctWave(int frames, int channels) {
    std::vector<unsigned char> bytes(44 + 2 * static_cast<size_t>(frames) * static_cast<size_t>(channels));
    const auto put = [&](size_t at, unsigned value, int count) {
        for (int i = 0; i < count; ++i) bytes[at + static_cast<size_t>(i)] = static_cast<unsigned char>(value >> (8 * i));
    };
    std::memcpy(bytes.data(), "RIFF", 4); put(4, static_cast<unsigned>(bytes.size() - 8), 4);
    std::memcpy(bytes.data() + 8, "WAVEfmt ", 8); put(16, 16, 4);
    put(20, 1, 2); put(22, static_cast<unsigned>(channels), 2); put(24, 22050, 4);
    put(28, 44100u * static_cast<unsigned>(channels), 4); put(32, 2u * static_cast<unsigned>(channels), 2); put(34, 16, 2);
    std::memcpy(bytes.data() + 36, "data", 4); put(40, 2u * static_cast<unsigned>(frames) * static_cast<unsigned>(channels), 4);
    for (size_t k = 0; k < static_cast<size_t>(frames) * static_cast<size_t>(channels); ++k)
        put(44 + 2 * k, static_cast<unsigned>(k * 37 % 65536), 2);
    return bytes;
}
std::filesystem::path writeWave(const char* name, const std::vector<unsigned char>& bytes) {
    const auto path = std::filesystem::temp_directory_path() /
        (std::string(name) + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
    SDL_IOStream* file = SDL_IOFromFile(path.string().c_str(), "wb");
    REQUIRE(file != nullptr);
    REQUIRE(SDL_WriteIO(file, bytes.data(), bytes.size()) == bytes.size());
    SDL_CloseIO(file);
    return path;
}
struct RemoveWaves {
    std::vector<std::filesystem::path> paths;
    ~RemoveWaves() { for (const auto& path : paths) std::filesystem::remove(path); }
};
// The decoder's three callbacks on a stream without a decoder: where it is, and seeks from there, inside
// the block and outside it. A template on the stream type so the test can name it.
template <class Stream>
void checkDecoderCallbacks(const std::vector<unsigned char>& bytes) {
    RemoveWaves cleanup;
    cleanup.paths.push_back(writeWave("mc2-stream-callbacks-", bytes));
    const auto& path = cleanup.paths.back();
    auto stream = Stream::openFile(path.string().c_str());
    REQUIRE(stream);
    const auto size = static_cast<drwav_int64>(bytes.size());
    std::vector<unsigned char> got(100);
    drwav_int64 position = -1;
    const auto tell = [&] { Stream::tellCallback(stream.get(), &position); return position; };
    // Reads 100 bytes where the decoder is and holds them against the file at offset.
    const auto read = [&](size_t offset) {
        REQUIRE(Stream::readCallback(stream.get(), got.data(), got.size()) == got.size());
        CHECK(std::equal(got.begin(), got.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset)));
    };
    read(0);
    CHECK(tell() == 100);        // the fill read further; the decoder is where its own reads ended
    REQUIRE(Stream::seekCallback(stream.get(), -100, DRWAV_SEEK_CUR) != 0u);
    CHECK(tell() == 0);
    read(0);                     // the first bytes again, not what the fill read past them
    REQUIRE(Stream::seekCallback(stream.get(), -100, DRWAV_SEEK_END) != 0u);
    CHECK(tell() == size - 100);
    read(bytes.size() - 100);    // the short last block
    CHECK(tell() == size);
    REQUIRE(Stream::readCallback(stream.get(), got.data(), got.size()) == 0);
    CHECK(Stream::seekCallback(stream.get(), 1, DRWAV_SEEK_CUR) == 0u);
    CHECK(Stream::seekCallback(stream.get(), -1, DRWAV_SEEK_SET) == 0u);
    CHECK(tell() == size);       // a refused seek leaves the decoder where it was
    // drwav itself over the same callbacks: back to the first frame while the block holds later bytes.
    drwav wav{};
    REQUIRE(Stream::seekCallback(stream.get(), 0, DRWAV_SEEK_SET) != 0u);
    REQUIRE(drwav_init(&wav, Stream::readCallback, Stream::seekCallback, Stream::tellCallback, stream.get(), nullptr) != 0u);
    std::array<short, 100> first{}, again{};
    REQUIRE(drwav_read_pcm_frames_s16(&wav, first.size(), first.data()) == first.size());
    CHECK(tell() == 244);
    REQUIRE(drwav_seek_to_pcm_frame(&wav, 0) != 0u);
    REQUIRE(drwav_read_pcm_frames_s16(&wav, again.size(), again.data()) == again.size());
    CHECK(again == first);
    drwav_uninit(&wav);
    if (bytes.size() <= 64u * 1024u) return;
    // Past the block's end and back: each seek outside it empties the block; the bytes still come out right.
    REQUIRE(Stream::seekCallback(stream.get(), 0, DRWAV_SEEK_SET) != 0u);
    read(0);
    REQUIRE(Stream::seekCallback(stream.get(), 65500, DRWAV_SEEK_CUR) != 0u);
    CHECK(tell() == 65600);
    read(65600);
    REQUIRE(Stream::seekCallback(stream.get(), -65700, DRWAV_SEEK_CUR) != 0u);
    read(0);
    CHECK(tell() == 100);
    // A request over the block goes straight to the file: all bytes, the position after them, the next read goes on.
    // The block sits at 65,600 first, so the seek to 0 lands outside it and empties it; no block bytes serve the read.
    REQUIRE(Stream::seekCallback(stream.get(), 65600, DRWAV_SEEK_SET) != 0u);
    read(65600);
    REQUIRE(Stream::seekCallback(stream.get(), 0, DRWAV_SEEK_SET) != 0u);
    std::vector<unsigned char> large(65600);
    REQUIRE(Stream::readCallback(stream.get(), large.data(), large.size()) == large.size());
    CHECK(std::equal(large.begin(), large.end(), bytes.begin()));
    CHECK(tell() == 65600);
    read(65600);
    CHECK(tell() == 65700);
}
// drwav decoding the file itself: every sample of one pass, interleaved.
std::vector<short> directSamples(const std::filesystem::path& path) {
    drwav reference{};
    REQUIRE(drwav_init_file(&reference, path.string().c_str(), nullptr));
    std::vector<short> samples(static_cast<size_t>(reference.totalPCMFrameCount) * reference.channels);
    REQUIRE(drwav_read_pcm_frames_s16(&reference, reference.totalPCMFrameCount, samples.data()) == samples.size() / reference.channels);
    drwav_uninit(&reference);
    return samples;
}
// One looping stream with two output channels against its file: every sample it gives must be the file's
// next one (a mono file on both channels).
struct ReferenceLoop {
    std::vector<short> samples;
    int channels = 1;
    size_t consumed = 0;        // output samples checked so far
    size_t goal(int loops) const { return samples.size() / static_cast<size_t>(channels) * 2 * static_cast<size_t>(loops); }
    void step(MusicStream& stream) {
        std::array<short, 2048> out{};
        const int bytes = stream.read(std::as_writable_bytes(std::span(out)));
        const size_t frames = samples.size() / static_cast<size_t>(channels);
        for (int i = 0; i < bytes / 2; ++i) {
            const size_t at = consumed + static_cast<size_t>(i);
            const size_t frame = at / 2 % frames;
            CHECK(out[i] == samples[channels == 1 ? frame : frame * static_cast<size_t>(channels) + at % 2]);
        }
        consumed += static_cast<size_t>(bytes) / 2;
        if (!bytes) std::this_thread::yield();
    }
};
}
TEST_CASE("AudioBackend/music file block tells and seeks from the position the decoder sees") {
    // 300 bytes sit in the first block; 65,836 run into a short second one.
    checkDecoderCallbacks<MusicStream>(distinctWave(128, 1));
    checkDecoderCallbacks<MusicStream>(distinctWave(32896, 1));
}
TEST_CASE("AudioBackend/plain PCM music over several blocks plays the file's samples across three loops") {
    // Longer than the 64 KiB read block and not a multiple of it: refills, a short last block, and a loop
    // seek that lands outside the block. Two streams at once, each on its own block.
    RemoveWaves cleanup;
    cleanup.paths = {writeWave("mc2-stream-pcm-stereo-", distinctWave(20000, 2)),
                     writeWave("mc2-stream-pcm-mono-", distinctWave(40000, 1))};
    const auto& stereo = cleanup.paths[0];
    const auto& mono = cleanup.paths[1];
    MusicReadProbe::calls = 0;
    auto left = MusicStream::open(stereo.string().c_str(), 22050, 2);
    REQUIRE(left);
    CHECK(MusicReadProbe::calls <= (std::filesystem::file_size(stereo) + 32767) / 32768);
    MusicReadProbe::calls = 0;
    auto right = MusicStream::open(mono.string().c_str(), 22050, 2);
    REQUIRE(right);
    CHECK(MusicReadProbe::calls <= (std::filesystem::file_size(mono) + 32767) / 32768);
    left->setLoop(true);
    right->setLoop(true);
    ReferenceLoop first{directSamples(stereo), 2}, second{directSamples(mono), 1};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while ((first.consumed < first.goal(3) || second.consumed < second.goal(3)) &&
           std::chrono::steady_clock::now() < deadline) {
        first.step(*left);
        second.step(*right);
    }
    CHECK(first.consumed >= first.goal(3));
    CHECK(second.consumed >= second.goal(3));
}
#if defined(_WIN32)
TEST_CASE("AudioBackend/start log counts plays but not pause or resume") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    Clip clip;
    gosAudio_AssignResourceToChannel(0, clip.handle);
    const auto path = std::filesystem::temp_directory_path() / ("mc2-audio-start-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".log");
    std::FILE* log = std::fopen(path.string().c_str(), "w+b"); REQUIRE(log != nullptr);
    std::fflush(stderr);
    const int saved = _dup(_fileno(stderr)); REQUIRE(saved >= 0);
    REQUIRE(_dup2(_fileno(log), _fileno(stderr)) == 0);
    gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
    gosAudio_SetChannelPlayMode(0, gosAudio_Pause);
    CHECK(gosAudio_GetChannelPlayMode(0) == gosAudio_Pause);
    gosAudio_SetChannelPlayMode(0, gosAudio_Continue);
    gosAudio_SetChannelPlayMode(0, gosAudio_PlayOnce);
    gosAudio_SetChannelPlayMode(0, gosAudio_Stop);
    gosAudio_AssignResourceToChannel(0, nullptr);
    gosAudio_SetChannelPlayMode(0, gosAudio_PlayOnce);
    std::fflush(stderr);
    const int restored = _dup2(saved, _fileno(stderr)); _close(saved);
    std::rewind(log);
    std::array<char, 4096> text{};
    const auto length = std::fread(text.data(), 1, text.size(), log); std::fclose(log);
    std::filesystem::remove(path);
    REQUIRE(restored == 0);
    const std::string starts(text.data(), length);
    const auto first = starts.find("[AUDIO_START]"); REQUIRE(first != std::string::npos);
    const auto second = starts.find("[AUDIO_START]", first + 1); REQUIRE(second != std::string::npos);
    CHECK(starts.find("[AUDIO_START]", second + 1) == std::string::npos);
    CHECK(starts.find("path=memory channel=0 caller=") != std::string::npos);
}
#endif

// Streamed audio goes through the mod layers like any other data file (docs/howto/add-a-sound.md).
#include "platform_io.h"
#include "platform_windows.h"
#include "file.h"
#include "Gates/gate_name.h"
namespace {
void writeMonoWav(const char* path, short value) {
    const std::array<short, 8> samples{value, value, value, value, value, value, value, value};
    auto* file = SDL_IOFromFile(path, "wb");
    REQUIRE(file != nullptr);
    SDL_WriteIO(file, "RIFF", 4); SDL_WriteU32LE(file, 36 + sizeof(samples));
    SDL_WriteIO(file, "WAVEfmt ", 8); SDL_WriteU32LE(file, 16);
    SDL_WriteU16LE(file, 1); SDL_WriteU16LE(file, 1); SDL_WriteU32LE(file, 22050);
    SDL_WriteU32LE(file, 44100); SDL_WriteU16LE(file, 2); SDL_WriteU16LE(file, 16);
    SDL_WriteIO(file, "data", 4); SDL_WriteU32LE(file, sizeof(samples));
    SDL_WriteIO(file, samples.data(), sizeof(samples)); SDL_CloseIO(file);
}
// First sample the game would stream for a path as SoundSystem builds it, or -1 when the open fails.
int firstStreamedSample(const char* gamePath) {
    auto stream = MusicStream::open(gamePath, 22050, 1);
    if (!stream) return -1;
    std::array<short, 1> frame{};
    REQUIRE(stream->read(std::as_writable_bytes(std::span(frame))) == sizeof(frame));
    return frame[0];
}
}
TEST_CASE("ModAudio/streamed audio resolves stock < mod: override by name, add by name, bad entry, no-mod identical") {
    constexpr const char* modsRoot = "mvh_audio_mods";
    const std::string modData = std::string(modsRoot) + "/snd/data/mvh_audio";
    const char* envMod = mc2::gate::name<"MC2_ACTIVE_MOD">();
    const char* envRebuild = mc2::gate::name<"MC2_REBUILD_MOD_CACHE">();
    // The same relative form SoundSystem builds: soundPath + name + ".wav".
    const char* stock = "data/mvh_audio/stock.wav";
    const char* added = "data/mvh_audio/added.wav";
    const char* bad = "data/mvh_audio/bad.wav";
    std::filesystem::create_directories("data/mvh_audio");
    std::filesystem::create_directories(modData);
    writeMonoWav("data/mvh_audio/stock.wav", 1000);          // stock copy
    writeMonoWav((modData + "/stock.wav").c_str(), 2000);    // mod replaces it by name
    writeMonoWav((modData + "/added.wav").c_str(), 3000);    // mod adds a new sound
    { auto* f = std::fopen((modData + "/bad.wav").c_str(), "wb"); REQUIRE(f); std::fputs("not a wav", f); std::fclose(f); }
    _putenv_s(envRebuild, "1");

    _putenv_s(envMod, "");
    InitModSearchPaths(modsRoot);
    CHECK(firstStreamedSample(stock) == 1000);   // no mod: the stock file, as before
    CHECK(firstStreamedSample(added) == -1);     // the mod's new sound is not visible without the mod
    _putenv_s(envMod, "snd");
    InitModSearchPaths(modsRoot);
    CHECK(firstStreamedSample(stock) == 2000);   // mod wins by name
    CHECK(firstStreamedSample(added) == 3000);   // mod adds
    CHECK(firstStreamedSample(bad) == -1);       // unreadable mod entry fails the open, the game keeps running
    _putenv_s(envMod, "");
    InitModSearchPaths(modsRoot);
    CHECK(firstStreamedSample(stock) == 1000);

    _putenv_s(envRebuild, "");
    std::filesystem::remove_all(modsRoot);
    std::filesystem::remove_all("data/mvh_audio");
}

#ifdef access
#undef access   // <io.h> maps access() to _access; mc2::access is a namespace
#endif
#include "../../mclib/access_audio.h"
// ACCESS-09 post-mix proof: the real mixer, the shipped fold, the shipped gain. Capture records after the fold here.
namespace {
struct FoldCapture : Capture {
    static void SDLCALL mixFold(void* context, MIX_Mixer* mixer, const SDL_AudioSpec* spec, float* stream, int samples) {
        mc2::access::downmixToMono(stream, samples, spec->channels);
        Capture::mix(context, mixer, spec, stream, samples);
    }
    bool recordFolded() {
        MIX_SetPostMixCallback(gosAudio_GetMixer(), mixFold, this);
        std::unique_lock lock(mutex);
        const bool complete = ready.wait_for(lock, std::chrono::seconds(3), [&] { return count == pcm.size(); });
        lock.unlock(); MIX_SetPostMixCallback(gosAudio_GetMixer(), nullptr, nullptr);
        return complete;
    }
};
}

TEST_CASE("AccessAudio/mono fold of a hard-left sound gives identical left and right samples") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    Clip clip;
    gosAudio_AllocateChannelSliders(0, gosAudio_Volume | gosAudio_Panning);
    gosAudio_AssignResourceToChannel(0, clip.handle);
    gosAudio_SetChannelSlider(0, gosAudio_Panning, -1.0f);
    gosAudio_SetChannelSlider(0, gosAudio_Volume, 1.0f);
    gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
    FoldCapture capture;
    REQUIRE(capture.recordFolded());
    int differing = 0, loud = 0;
    for (std::size_t i = 4096; i + 1 < capture.pcm.size(); i += 2) {
        if (capture.pcm[i] != capture.pcm[i + 1]) ++differing;
        if (std::abs(static_cast<int>(capture.pcm[i])) > 500) ++loud;
    }
    CHECK(differing == 0);
    CHECK(loud > 100);   // the sound is audible on the right side too, not silence folded to silence
}

TEST_CASE("AccessAudio/UI gain applies after the mixer clamp: base volume 1 with UI 0.75 and 0.25, weapon unchanged") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    Clip clip;
    gosAudio_AllocateChannelSliders(0, gosAudio_Volume | gosAudio_Panning);
    // base volume 1.0 is saturated at the backend clamp: a gain folded into the slider first would vanish (0.75) or distort (0.25)
    const unsigned long ids[5] = {static_cast<unsigned long>(ER_LASER_FIRE), static_cast<unsigned long>(BUTTON5), static_cast<unsigned long>(BUTTON5), static_cast<unsigned long>(BUTTON5), static_cast<unsigned long>(ER_LASER_FIRE)};
    const float ui[5] = {0.25f, 1.0f, 0.75f, 0.25f, 0.25f};   // weapon at 0.25, UI default, UI 0.75, UI 0.25, then a weapon again (must be restored)
    double level[5]{};
    for (int i = 0; i < 5; ++i) {
        gosAudio_SetChannelPlayMode(0, gosAudio_Stop);
        gosAudio_SetChannelSlider(0, gosAudio_Panning, 0.0f);
        gosAudio_SetChannelSlider(0, gosAudio_Volume, 1.0f);
        gosAudio_AssignResourceToChannel(0, clip.handle);   // resets the channel's gain scale and applies it
        const float gain = mc2::access::uiSoundGain(ids[i], ui[i]);
        if (gain != 1.0f) gosAudio_SetChannelGainScale(0, gain);
        gosAudio_SetChannelPlayMode(0, gosAudio_Loop);
        Capture capture;
        REQUIRE(capture.record());
        level[i] = capture.mean(0);
    }
    REQUIRE(level[0] > 0.0);
    CHECK(level[1] / level[0] == doctest::Approx(1.0).epsilon(0.03));    // weapon at base 1 equals the UI sound at its 1.0 default
    CHECK(level[2] / level[0] == doctest::Approx(0.75).epsilon(0.05));
    CHECK(level[3] / level[0] == doctest::Approx(0.25).epsilon(0.08));
    CHECK(level[4] / level[0] == doctest::Approx(1.0).epsilon(0.03));    // the UI scale did not stay on the next sound
}

TEST_CASE("AccessAudio/channels below the list are refused, not read or written outside it") {
    AudioDevice device;
    REQUIRE(gos_CreateAudio());
    gosAudio_SetChannelSlider(-1, gosAudio_Volume, 0.5f);
    gosAudio_SetChannelSlider(-1, gosAudio_Panning, 0.25f);
    float v = 12345.0f;
    gosAudio_GetChannelSlider(-1, gosAudio_Volume, &v);
    CHECK(v == 12345.0f);
    gosAudio_GetChannelSlider(-1, gosAudio_Panning, &v);
    CHECK(v == 12345.0f);
    v = 7.0f;
    gosAudio_SetChannelSlider(-2, gosAudio_Volume, 0.1f);
    gosAudio_SetChannelSlider(32, gosAudio_Volume, 0.1f);
    gosAudio_GetChannelSlider(-2, gosAudio_Volume, &v);
    CHECK(v == 7.0f);   // rejected: untouched
    gosAudio_SetChannelPlayMode(-1, gosAudio_Loop);
    CHECK(gosAudio_GetChannelPlayMode(-1) == gosAudio_Stop);
    CHECK(gosAudio_GetChannelPlayMode(40) == gosAudio_Stop);
    gosAudio_AllocateChannelSliders(-1, gosAudio_Volume);
    float c = -1.0f;
    gosAudio_GetChannelSlider(0, gosAudio_Volume, &c);
    CHECK(c != 0.5f);   // the rejected write did not land on channel 0
}
