#pragma once
#include "gos_profiler.h"
#include "../../3rdparty/dr_wav.h"
#include "audio_resample.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>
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

using WavChunk = std::unique_ptr<Mix_Chunk, decltype(&Mix_FreeChunk)>;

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
            }
            task();
        }
    }) {}
    ~WavWorker() {
        { std::lock_guard lock(mutex_); stopping_ = true; tasks_.clear(); }
        ready_.notify_one();
        thread_.join(); // Shutdown only, before closing SDL_mixer.
    }
    // Decodes the file, resamples it once to the mixer rate and returns a chunk in the mixer format.
    WavDelivery request(std::string path, int rate, int channels, bool floatOut) {
        std::packaged_task<WavChunk()> task([path = std::move(path), rate, channels, floatOut] {
            ZoneScopedN("Audio.Wav.Worker");
            ZoneText(path.c_str(), path.size());
            size_t size = 0;
            std::unique_ptr<void, decltype(&SDL_free)> bytes(nullptr, SDL_free);
            { ZoneScopedN("Audio.Stream.LoadFile.Read"); bytes.reset(SDL_LoadFile(path.c_str(), &size)); }
            WavChunk chunk(nullptr, Mix_FreeChunk);
            if (!bytes || size > static_cast<size_t>(INT_MAX)) return chunk;
            ZoneNamedN(decodeZone, "Audio.Stream.LoadFile.Decode", true);
            drwav wav;
            if (!drwav_init_memory(&wav, bytes.get(), size, nullptr)) return chunk;
            struct Uninit { drwav* w; ~Uninit() { drwav_uninit(w); } } uninit{&wav};
            if (wav.channels < 1 || wav.channels > 8 || wav.sampleRate < 1000 || wav.sampleRate > 384000 || !wav.totalPCMFrameCount) return chunk;
            std::vector<float> source(static_cast<size_t>(wav.totalPCMFrameCount) * wav.channels);
            const auto frames = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, source.data());
            if (!frames) return chunk;
            std::vector<float> mapped;
            mc2audio::remapChannels(source.data(), static_cast<size_t>(frames), static_cast<int>(wav.channels), channels, mapped);
            source = {};
            const auto out = mc2audio::resampleAll(mapped.data(), static_cast<size_t>(frames), channels, static_cast<int>(wav.sampleRate), rate);
            const size_t byteCount = out.size() * (floatOut ? sizeof(float) : sizeof(int16_t));
            auto* pcm = static_cast<Uint8*>(SDL_malloc(byteCount ? byteCount : 1));
            if (!pcm) return chunk;
            if (floatOut) std::memcpy(pcm, out.data(), byteCount);
            else for (size_t i = 0; i < out.size(); ++i) reinterpret_cast<int16_t*>(pcm)[i] = mc2audio::floatToS16(out[i]);
            chunk.reset(Mix_QuickLoad_RAW(pcm, static_cast<Uint32>(byteCount)));
            if (!chunk) { SDL_free(pcm); return chunk; }
            chunk->allocated = 1; // Mix_FreeChunk releases the PCM
            return chunk;
        });
        WavDelivery delivery{task.get_future()};
        { std::lock_guard lock(mutex_); tasks_.push_back(std::move(task)); }
        ready_.notify_one();
        return delivery;
    }
private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::packaged_task<WavChunk()>> tasks_;
    bool stopping_ = false;
    std::thread thread_;
};
