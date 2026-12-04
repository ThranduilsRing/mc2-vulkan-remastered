#pragma once
#include "mc2_czstring.h"
#include "../../3rdparty/dr_wav.h"
#include "audio_resample.h"
#include "../../mclib/file.h"
#include <SDL3/SDL.h>
#include <array>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <semaphore>
#include <span>
#include <thread>
#include <vector>

// Each active music slot owns a decoder and a fixed queue. The mixer only copies
// ready PCM; disk IO and conversion never run on the audio callback.
class MusicStream {
public:
    MusicStream() = default;
    static constexpr int ChunkBytes = 16384;
    static constexpr int QueueChunks = 8;
    static constexpr int PrebufferChunks = 4;
    static std::unique_ptr<MusicStream> open(mc2::czstring path, int rate, int channels, bool floatOut = false) {
        auto result = std::make_unique<MusicStream>();
        if (result->file_.open(path, READ, 0) != NO_ERR ||
            !drwav_init(&result->wav_,
                [](void* data, void* buffer, size_t count) -> size_t {
                    auto& file = *static_cast<File*>(data);
                    const auto available = file.getLength() - file.getLogicalPosition();
                    return std::max(0L, file.read(static_cast<MemoryPtr>(buffer),
                                                  static_cast<long>(std::min<size_t>(count, available))));
                },
                [](void* data, int offset, drwav_seek_origin origin) -> drwav_bool32 {
                    auto& file = *static_cast<File*>(data);
                    const auto base = origin == DRWAV_SEEK_SET ? 0L :
                                      origin == DRWAV_SEEK_CUR ? file.getLogicalPosition() : file.getLength();
                    const auto target = static_cast<int64_t>(base) + offset;
                    return target >= 0 && target <= file.getLength() &&
                           file.seek(static_cast<long>(target)) == NO_ERR;
                },
                [](void* data, drwav_int64* position) -> drwav_bool32 {
                    *position = static_cast<File*>(data)->getLogicalPosition();
                    return true;
                }, &result->file_, nullptr)) return {};
        result->opened_ = true;
        if (result->wav_.channels < 1 || result->wav_.channels > 8 ||
            result->wav_.sampleRate < 1000 || result->wav_.sampleRate > 384000 ||
            !result->wav_.totalPCMFrameCount) return {};
        result->outChannels_ = channels;
        result->floatOut_ = floatOut;
        result->resampler_ = std::make_unique<mc2audio::Resampler>(static_cast<int>(result->wav_.sampleRate), rate, channels);
        // One decode batch resamples to at most ~0.9 chunk, so the unconsumed tail plus one
        // batch always fits in two chunks and pending_ never reallocates for the whole track.
        const double outFrameBytes = static_cast<double>(channels) * (floatOut ? sizeof(float) : sizeof(int16_t));
        result->batchFrames_ = std::clamp(static_cast<int>(0.9 * ChunkBytes / outFrameBytes * result->wav_.sampleRate / rate), 1, 2048);
        result->pending_.reserve(2 * ChunkBytes);
        for (int i = 0; i < PrebufferChunks; ++i) {
            result->free_.acquire();
            if (!result->produce()) return {};
        }
        result->worker_ = std::thread([self = result.get()] {
            // Refill has an audio deadline. Lowering this below the game's
            // normal threads can starve both queues during CPU-heavy loads.
            SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_NORMAL);
            while (true) {
                self->free_.acquire();
                if (self->stop_.load()) break;
                if (!self->produce()) { self->failed_ = true; break; }
            }
        });
        return result;
    }
    ~MusicStream() {
        stop_ = true;
        free_.release();
        if (worker_.joinable()) worker_.join();
        if (opened_) drwav_uninit(&wav_);
    }
    void setLoop(bool loop) { loop_ = loop; }
    bool ended() const { return ended_.load(); }
    // Largest capacity the decode staging buffer reached (bounded, not track length).
    size_t pendingPeakBytes() const { return pendingPeak_.load(std::memory_order_relaxed); }
    // Returns bytes copied. A short read is silence on underrun, never a decode.
    int read(std::span<std::byte> destination) {
        auto* out = reinterpret_cast<Uint8*>(destination.data());
        const auto length = static_cast<int>(destination.size());
        std::memset(out, 0, length);
        int copied = 0;
        while (copied < length && !ended_) {
            const auto r = read_.load(std::memory_order_relaxed);
            if (r == write_.load(std::memory_order_acquire)) {
                if (failed_) ended_ = true;
                break;
            }
            const auto& chunk = queue_[r % QueueChunks];
            const int limit = !loop_ && chunk.endOffset >= 0 ? chunk.endOffset : chunk.size;
            const int count = std::min(length - copied, limit - offset_);
            std::memcpy(out + copied, chunk.pcm.data() + offset_, count);
            copied += count; offset_ += count;
            if (!loop_ && offset_ == chunk.endOffset) { ended_ = true; break; }
            if (offset_ == chunk.size) {
                offset_ = 0;
                read_.store(r + 1, std::memory_order_release);
                free_.release();
            }
        }
        return copied;
    }
private:
    struct Chunk { std::array<Uint8, ChunkBytes> pcm{}; int size = 0; int endOffset = -1; };
    void appendOutput() {
        const size_t at = pending_.size();
        pending_.resize(at + scratch_.size() * (floatOut_ ? sizeof(float) : sizeof(int16_t)));
        mc2audio::writeSamples(scratch_, floatOut_, pending_.data() + at);
        scratch_.clear();
        if (pending_.capacity() > pendingPeak_.load(std::memory_order_relaxed))
            pendingPeak_.store(pending_.capacity(), std::memory_order_relaxed);
    }
    bool produce() {
        const auto w = write_.load(std::memory_order_relaxed);
        auto& chunk = queue_[w % QueueChunks];
        chunk.size = 0;
        chunk.endOffset = -1;
        while (chunk.size < ChunkBytes) {
            const int remaining = ChunkBytes - chunk.size;
            while (static_cast<int>(pending_.size()) < remaining && !eof_) {
                const auto frames = drwav_read_pcm_frames_f32(&wav_, static_cast<drwav_uint64>(batchFrames_), pcm_.data());
                if (frames) {
                    mc2audio::remapChannels(pcm_.data(), static_cast<size_t>(frames), static_cast<int>(wav_.channels), outChannels_, mapped_);
                    resampler_->push(mapped_.data(), static_cast<size_t>(frames), scratch_);
                } else {
                    eof_ = true;
                    resampler_->flush(scratch_);
                }
                appendOutput();
            }
            const int count = std::min(remaining, static_cast<int>(pending_.size()));
            std::memcpy(chunk.pcm.data() + chunk.size, pending_.data(), count);
            // Drop the consumed prefix; the tail is under one decode batch.
            pending_.erase(pending_.begin(), pending_.begin() + count);
            chunk.size += count;
            cycleBytes_ += count;
            if (eof_ && pending_.empty()) {
                if (!cycleBytes_) return false;
                if (firstCycle_) { chunk.endOffset = chunk.size; firstCycle_ = false; }
                resampler_->reset();
                if (!drwav_seek_to_pcm_frame(&wav_, 0)) return false;
                cycleBytes_ = 0;
                eof_ = false;
            }
        }
        write_.store(w + 1, std::memory_order_release);
        return true;
    }
    drwav wav_{};
    std::unique_ptr<mc2audio::Resampler> resampler_;
    std::vector<Uint8> pending_;
    int batchFrames_ = 2048;
    std::atomic<size_t> pendingPeak_{0};
    std::vector<float> mapped_, scratch_;
    std::array<float, 2048 * 8> pcm_{};
    int outChannels_ = 2;
    bool floatOut_ = false;
    File file_;
    bool opened_ = false, eof_ = false, firstCycle_ = true;
    size_t cycleBytes_ = 0;
    std::array<Chunk, QueueChunks> queue_;
    std::counting_semaphore<QueueChunks + 1> free_{QueueChunks};
    std::atomic<size_t> read_{0}, write_{0};
    std::atomic<bool> stop_{false}, loop_{false}, ended_{false}, failed_{false};
    int offset_ = 0;
    std::thread worker_;
};
