#pragma once
#include "gos_profiler.h"
#include "../../3rdparty/dr_wav.h"
#include "audio_resample.h"
#include "../../mclib/file.h"
#include "utils/mc2log.h"
#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <condition_variable>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using WavChunk = std::unique_ptr<MIX_Audio, decltype(&MIX_DestroyAudio)>;

// packaged_task futures never wait on destruction. Dropping a resource cancels
// its delivery; the task owns the path and frees any abandoned PCM itself.
struct WavDelivery {
    std::future<WavChunk> future;
    bool take(WavChunk& destination) {
        if (!future.valid() || future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return false;
        destination = future.get(); // Synchronizes with completion of the entire decode.
        return true;
    }
};

class WavWorker {
public:
    WavWorker() : thread_([this] {
        for (;;) {
            std::packaged_task<WavChunk()> task;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                if (stopping_) return;
                task = std::move(tasks_.front());
                tasks_.pop_front();
                busy_ = true;
            }
            task();
            task = {};
            { std::lock_guard lock(mutex_); busy_ = false; }
            idle_.notify_all();
        }
    }) {}
    ~WavWorker() {
        { std::lock_guard lock(mutex_); stopping_ = true; tasks_.clear(); }
        ready_.notify_one();
        thread_.join(); // Shutdown only, before closing SDL_mixer.
    }
    // Decodes the file, resamples it once to the mixer rate and returns a chunk in the mixer format.
    WavDelivery request(std::string path, int rate, int channels, bool floatOut) {
        // Resolve against the caller's active campaign before handing the open file to the worker.
        auto file = std::make_unique<File>();
        if (file->open(path.c_str(), READ, 0) != NO_ERR) file.reset();
        std::packaged_task<WavChunk()> task([path = std::move(path), file = std::move(file), rate, channels, floatOut] {
            ZoneScopedN("Audio.Wav.Worker");
            ZoneText(path.c_str(), path.size());
            WavChunk chunk(nullptr, MIX_DestroyAudio);
            auto fail = [&](std::string_view why) { MC2_LOG(Audio, Warn, "[MOD] streamed audio '{}': {}; it is not played", path, why); return std::move(chunk); };
            if (!file) return fail("file not found");
            if (file->getLength() > INT_MAX) return fail("file is too large");
            std::vector<unsigned char> bytes;
            {
                ZoneScopedN("Audio.Stream.LoadFile.Read");
                bytes.resize(file->getLength());
                if (file->read(bytes.data(), static_cast<long>(bytes.size())) != static_cast<long>(bytes.size())) return fail("read failed");
            }
            ZoneNamedN(decodeZone, "Audio.Stream.LoadFile.Decode", true);
            drwav wav;
            if (!drwav_init_memory(&wav, bytes.data(), bytes.size(), nullptr)) return fail("not a readable wave file");
            struct Uninit { drwav* w; ~Uninit() { drwav_uninit(w); } } uninit{&wav};
            if (wav.channels < 1 || wav.channels > 8 || wav.sampleRate < 1000 || wav.sampleRate > 384000 || !wav.totalPCMFrameCount) return chunk;
            // The header's claim sizes the buffer: "unknown length" written as 0x7FFFFFFF asked for 8-16 GB and threw on the main thread.
            if (wav.totalPCMFrameCount > bytes.size() * 2) return fail("length is larger than the file");   // ADPCM: at most 2 samples a byte
            std::vector<float> source(static_cast<size_t>(wav.totalPCMFrameCount) * wav.channels);
            const auto frames = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, source.data());
            if (!frames) return chunk;
            return convert(std::move(source), static_cast<size_t>(frames), static_cast<int>(wav.channels), static_cast<int>(wav.sampleRate), rate, channels, floatOut, wav.fmt.channelMask);
        });
        return submit(std::move(task));
    }
    // Converts game-owned PCM (8-bit unsigned or 16-bit signed) off the main thread.
    WavDelivery requestPcm(std::vector<uint8_t> bytes, bool eightBit, int srcChannels, int srcRate, int rate, int channels, bool floatOut) {
        std::packaged_task<WavChunk()> task([bytes = std::move(bytes), eightBit, srcChannels, srcRate, rate, channels, floatOut]() mutable {
            ZoneScopedN("Audio.Wav.Worker.Memory");
            const auto raw = std::move(bytes); // freed before the result is published
            const size_t frames = raw.size() / (static_cast<size_t>(srcChannels) * (eightBit ? 1 : 2));
            std::vector<float> source(frames * srcChannels);
            if (eightBit) for (size_t i = 0; i < source.size(); ++i) source[i] = mc2audio::u8ToFloat(raw[i]);
            else for (size_t i = 0; i < source.size(); ++i) {
                int16_t v; std::memcpy(&v, raw.data() + 2 * i, 2);
                source[i] = mc2audio::s16ToFloat(v);
            }
            return convert(std::move(source), frames, srcChannels, srcRate, rate, channels, floatOut);
        });
        return submit(std::move(task));
    }
    // Returns once every submitted conversion has finished and released its inputs.
    void drain() {
        std::unique_lock lock(mutex_);
        idle_.wait(lock, [this] { return tasks_.empty() && !busy_; });
    }
private:
    // Resamples at the smaller channel count (mono clips filter one channel, not two), then
    // maps channels; both steps are linear per frame, so the order leaves the samples unchanged.
    static WavChunk convert(std::vector<float> source, size_t frames, int srcChannels, int srcRate, int rate, int channels, bool floatOut, uint32_t mask = 0) {
        WavChunk chunk(nullptr, MIX_DestroyAudio);
        std::vector<float> out;
        if (srcChannels > channels) {
            std::vector<float> mapped;
            mc2audio::remapChannels(source.data(), frames, srcChannels, channels, mapped, mask);
            source = {};
            out = mc2audio::resampleAll(mapped.data(), frames, channels, srcRate, rate);
        } else {
            const auto resampled = mc2audio::resampleAll(source.data(), frames, srcChannels, srcRate, rate);
            source = {};
            mc2audio::remapChannels(resampled.data(), resampled.size() / srcChannels, srcChannels, channels, out);
        }
        const size_t byteCount = out.size() * (floatOut ? sizeof(float) : sizeof(int16_t));
        auto* pcm = static_cast<Uint8*>(SDL_malloc(byteCount ? byteCount : 1));
        if (!pcm) return chunk;
        mc2audio::writeSamples(out, floatOut, pcm);
        const SDL_AudioSpec spec{floatOut ? SDL_AUDIO_F32 : SDL_AUDIO_S16, channels, rate};
        chunk.reset(MIX_LoadRawAudioNoCopy(nullptr, pcm, byteCount, &spec, true));
        if (!chunk) SDL_free(pcm);
        return chunk;
    }
    WavDelivery submit(std::packaged_task<WavChunk()> task) {
        WavDelivery delivery{task.get_future()};
        { std::lock_guard lock(mutex_); tasks_.push_back(std::move(task)); }
        ready_.notify_one();
        return delivery;
    }
    std::mutex mutex_;
    std::condition_variable ready_, idle_;
    std::deque<std::packaged_task<WavChunk()>> tasks_;
    bool stopping_ = false, busy_ = false;
    std::thread thread_;
};
