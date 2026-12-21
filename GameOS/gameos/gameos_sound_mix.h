// Pure arithmetic behind the sound API: channel gain, stereo pan, and the video PCM ring.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace gosmix {

// The mixer's track gain at full channel volume is 50/128; the game's volume knob scales it.
constexpr float kTrackGainCeiling = 50.0f / 128.0f;
constexpr float kVolumeSteps = 254.0f;
constexpr float kVolumeUnit = 128.0f;

// A game volume (0..1, out-of-range values are pinned first) as a mixer track gain.
inline float volumeToTrackGain(float knob)
{
    const float pinned = knob < 0.0f ? 0.0f : (knob > 1.0f ? 1.0f : knob);
    const float scaled = std::clamp(pinned * kVolumeSteps / kVolumeUnit, 0.0f, 1.0f);
    return scaled * kTrackGainCeiling;
}

struct StereoPair {
    float left;
    float right;
};

// A pan position in -1..1 (non-finite counts as centre) as per-side gains. The side away from the
// pan keeps its level; the near side fades linearly, quantised to eight bits.
inline StereoPair panToGains(float pan)
{
    const float p = std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
    const float leftLevel = p > 0.0f ? 1.0f - p : 1.0f;
    const float rightLevel = p < 0.0f ? 1.0f + p : 1.0f;
    const auto q = [](float level) { return static_cast<std::uint8_t>(255.0f * level) / 255.0f; };
    return {q(leftLevel), q(rightLevel)};
}

// Two seconds of interleaved 16-bit samples handed from the video thread to the mixer callback.
// One slot stays empty so that head == tail always means "empty".
class PcmRing {
public:
    void configure(int rate, int channels)
    {
        channels_ = channels;
        slots_ = (static_cast<std::size_t>(rate) * 2 + 1) * static_cast<std::size_t>(channels);
        data_.assign(slots_, 0);
        write_ = read_ = 0;
    }

    void clear()
    {
        data_.clear();
    }

    std::size_t capacity() const { return slots_; }

    // Stores as many whole frames of `interleaved` as fit; returns the frames stored.
    int push(std::span<const std::int16_t> interleaved)
    {
        if (interleaved.empty() || slots_ == 0) return 0;
        const std::size_t offered = interleaved.size() / channels_;
        const std::size_t room = (read_ + slots_ - write_ - 1) % slots_;
        const std::size_t whole = std::min(offered, room / channels_);
        for (const std::int16_t sample : interleaved.first(whole * channels_)) {
            data_[write_] = sample;
            write_ = (write_ + 1) % slots_;
        }
        return static_cast<int>(whole);
    }

    // Fills `out`; an empty ring yields zeros. Returns whole frames consumed.
    int pop(std::span<float> out)
    {
        std::size_t taken = 0;
        for (float& slot : out) {
            if (read_ == write_) {
                slot = 0.0f;
                continue;
            }
            slot = static_cast<float>(data_[read_]) / 32768.0f;
            read_ = (read_ + 1) % slots_;
            ++taken;
        }
        return static_cast<int>(channels_ > 0 ? taken / channels_ : taken);
    }

private:
    std::vector<std::int16_t> data_;
    std::size_t slots_ = 0;
    std::size_t write_ = 0;
    std::size_t read_ = 0;
    std::size_t channels_ = 0;
};

}  // namespace gosmix
