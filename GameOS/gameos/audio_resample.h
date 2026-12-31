#pragma once
// Band-limited sample-rate conversion for every audio source, run once at load
// (or on the music worker thread), never inside the mixer callback.
//
// Polyphase Kaiser-windowed sinc, 128 taps at the cutoff-limited input rate:
// ~-90 dB stopband, passband flat to 0.45 of the source rate, unit DC gain per
// phase. SDL's built-in converter is a short linear/low-order filter; the
// 22 kHz game assets alias and image audibly through it.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace mc2audio {

struct ResampleKernel {
    int numerator = 1;    // L: output phases per input sample
    int denominator = 1;  // M: input advance per L output samples
    int taps = 0;         // N
    std::vector<float> table; // [L][N]
};

inline double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 64; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

inline std::shared_ptr<const ResampleKernel> makeKernel(int srcRate, int dstRate) {
    static std::mutex lock;
    static std::map<std::pair<int, int>, std::shared_ptr<const ResampleKernel>> cache;
    std::lock_guard guard(lock);
    auto& slot = cache[{srcRate, dstRate}];
    if (slot) return slot;

    auto k = std::make_shared<ResampleKernel>();
    int g = std::gcd(srcRate, dstRate);
    int L = dstRate / g, M = srcRate / g;
    constexpr int kMaxPhases = 4096; // odd rates: bound the table, pitch error < 1e-4
    if (L > kMaxPhases) {
        M = static_cast<int>(std::lround(static_cast<double>(srcRate) / dstRate * kMaxPhases));
        L = kMaxPhases;
    }
    k->numerator = L;
    k->denominator = M;

    const double scale = std::min(1.0, static_cast<double>(dstRate) / srcRate);
    const double cutoff = 0.4755 * scale;                  // in cycles per input sample
    const int half = static_cast<int>(std::ceil(64.0 / scale));
    k->taps = 2 * half;
    constexpr double beta = 9.5;
    const double i0beta = besselI0(beta);
    k->table.assign(static_cast<size_t>(L) * k->taps, 0.0f);
    constexpr double pi = 3.14159265358979323846;
    for (int p = 0; p < L; ++p) {
        std::vector<double> h(k->taps);
        double sum = 0;
        for (int i = 0; i < k->taps; ++i) {
            const double t = (i - (half - 1)) - static_cast<double>(p) / L;
            const double x = 2.0 * cutoff * t;
            const double sinc = std::fabs(x) < 1e-12 ? 1.0 : std::sin(pi * x) / (pi * x);
            const double r = t / half;
            const double win = std::fabs(r) >= 1.0 ? 0.0 : besselI0(beta * std::sqrt(1.0 - r * r)) / i0beta;
            h[i] = sinc * win;
            sum += h[i];
        }
        const std::span<float> row(k->table.data() + static_cast<size_t>(p) * k->taps, static_cast<size_t>(k->taps));
        for (int i = 0; i < k->taps; ++i) row[i] = static_cast<float>(h[i] / sum);
    }
    slot = k;
    return slot;
}

// Streaming interleaved-float resampler. push() any number of frames, then
// flush() once at the end; one-shot use goes through resampleAll().
class Resampler {
public:
    Resampler(int srcRate, int dstRate, int channels)
        : channels_(channels), identity_(srcRate == dstRate) {
        if (!identity_) {
            kernel_ = makeKernel(srcRate, dstRate);
            reset();
        }
    }
    void reset() {
        if (identity_) return;
        buffer_.assign(static_cast<size_t>(kernel_->taps / 2 - 1) * channels_, 0.0f);
        outIndex_ = 0;
        inputFrames_ = 0;
        base_ = 0;
    }
    // Appends resampled frames to out.
    void push(const float* in, size_t frames, std::vector<float>& out) {
        if (identity_) { out.insert(out.end(), in, in + frames * channels_); return; }
        buffer_.insert(buffer_.end(), in, in + frames * channels_);
        inputFrames_ += frames;
        produce(out, false);
    }
    // Drains the filter tail so the output length is exactly floor(in*dst/src).
    void flush(std::vector<float>& out) {
        if (identity_) return;
        const std::vector<float> zeros(static_cast<size_t>(kernel_->taps) * channels_, 0.0f);
        buffer_.insert(buffer_.end(), zeros.begin(), zeros.end());
        produce(out, true);
    }
private:
    void produce(std::vector<float>& out, bool final) {
        const auto& k = *kernel_;
        const size_t ch = channels_;
        const size_t L = k.numerator, M = k.denominator, N = k.taps;
        // A finished clip emits floor(frames * L / M) frames; streams emit what is complete.
        const size_t limit = final ? inputFrames_ * L / M : SIZE_MAX;
        size_t consumedBase = base_;
        for (;;) {
            if (outIndex_ >= limit) break;
            const size_t pos = outIndex_ * M;
            const size_t i0 = pos / L, phase = pos % L;
            if ((i0 + N - consumedBase) * ch > buffer_.size()) break;
            const float* h = k.table.data() + phase * N; // phase row of the [L][N] table
            const float* x = &buffer_[(i0 - consumedBase) * ch];
            const size_t at = out.size();
            out.resize(at + ch, 0.0f);
            for (size_t c = 0; c < ch; ++c) {
                float acc = 0;
                const float* xc = x + c; // channel c, stride ch
                for (size_t i = 0; i < N; ++i) acc += h[i] * xc[i * ch];
                out[at + c] = acc;
            }
            ++outIndex_;
        }
        // Drop history no later output needs.
        const size_t nextI0 = (outIndex_ * M) / L;
        if (nextI0 > consumedBase) {
            const size_t drop = nextI0 - consumedBase;
            buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(drop * ch));
            base_ = nextI0;
        }
    }
    int channels_;
    bool identity_;
    std::shared_ptr<const ResampleKernel> kernel_;
    std::vector<float> buffer_;
    size_t base_ = 0;       // absolute (zero-prefixed) index of buffer_[0]
    size_t outIndex_ = 0;
    size_t inputFrames_ = 0;
};

inline std::vector<float> resampleAll(const float* in, size_t frames, int channels, int srcRate, int dstRate) {
    Resampler r(srcRate, dstRate, channels);
    std::vector<float> out;
    out.reserve(static_cast<size_t>(static_cast<double>(frames) * dstRate / srcRate + 1) * channels);
    r.push(in, frames, out);
    r.flush(out);
    return out;
}

// WAV 8-bit PCM is unsigned with silence at 128; 16-bit is signed. Exact, no dither.
inline float u8ToFloat(uint8_t v) { return (static_cast<int>(v) - 128) * (1.0f / 128.0f); }
inline float s16ToFloat(int16_t v) { return static_cast<float>(v) * (1.0f / 32768.0f); }
inline int16_t floatToS16(float v) {
    const float s = std::clamp(v, -1.0f, 1.0f) * 32768.0f;
    return static_cast<int16_t>(std::clamp(static_cast<int>(std::lrintf(s)), -32768, 32767));
}

// Stores float samples in the mixer format (float, or S16 with clamping) at an unaligned byte address.
inline void writeSamples(std::span<const float> in, bool floatOut, uint8_t* out) {
    if (floatOut) { std::memcpy(out, in.data(), in.size_bytes()); return; }
    for (size_t i = 0; i < in.size(); ++i) {
        const int16_t v = floatToS16(in[i]);
        std::memcpy(out + 2 * i, &v, sizeof v);
    }
}

// Left/right weights of each source channel when folding 3-8 channels to stereo, in SDL2/WAVE order:
// 3 = FL FR LFE, 4 = FL FR BL BR, 5 = FL FR LFE BL BR, 6 = FL FR FC LFE BL BR,
// 7 = FL FR FC LFE BC SL SR, 8 = FL FR FC LFE BL BR SL SR. Center and surrounds at -3 dB, LFE dropped.
inline void stereoDownmixWeights(int inCh, float* left, float* right, uint32_t mask = 0) {
    constexpr float h = 0.70710678f;
    enum class Kind { FL, FR, FC, LFE, BC, SLEFT, SRIGHT };
    using enum Kind;
    static constexpr Kind layouts[6][8] = {
        {FL, FR, LFE},
        {FL, FR, SLEFT, SRIGHT},
        {FL, FR, LFE, SLEFT, SRIGHT},
        {FL, FR, FC, LFE, SLEFT, SRIGHT},
        {FL, FR, FC, LFE, BC, SLEFT, SRIGHT},
        {FL, FR, FC, LFE, SLEFT, SRIGHT, SLEFT, SRIGHT},
    };
    // WAVEFORMATEXTENSIBLE interleaves speakers in ascending mask-bit order.
    static constexpr Kind speakers[] = {
        FL, FR, FC, LFE, SLEFT, SRIGHT, SLEFT, SRIGHT, BC, SLEFT, SRIGHT,
        BC, SLEFT, FC, SRIGHT, SLEFT, BC, SRIGHT
    };
    if ((mask >> 18) || std::popcount(mask) != inCh) mask = 0;
    float sum = 0, sumRight = 0;
    for (int c = 0; c < inCh; ++c) {
        float l = 0, r = 0;
        const Kind kind = mask ? speakers[std::countr_zero(mask)] : layouts[inCh - 3][c];
        if (mask) mask &= mask - 1;
        switch (kind) {
            case FL: l = 1; break;
            case FR: r = 1; break;
            case FC: l = r = h; break;
            case LFE: break;
            case BC: l = r = 0.5f; break;
            case SLEFT: l = h; break;
            case SRIGHT: r = h; break;
        }
        left[c] = l; right[c] = r; sum += l; sumRight += r;
    }
    // Normalized so a fully correlated source cannot clip.
    sum = std::max(sum, sumRight);
    for (int c = 0; c < inCh; ++c) { left[c] /= sum; right[c] /= sum; }
}

// Maps interleaved float frames between channel counts: mono duplicates, 3-8 channels fold to stereo,
// anything to mono averages; other reductions keep the leading channels.
inline void remapChannels(const float* in, size_t frames, int inCh, int outCh, std::vector<float>& out, uint32_t mask = 0) {
    out.resize(frames * outCh);
    if (inCh > outCh && outCh <= 2 && inCh <= 8) {
        float left[8] = {}, right[8] = {};
        if (inCh == 2) {
            left[0] = left[1] = 0.5f;
        } else {
            stereoDownmixWeights(inCh, left, right, mask);
            // Mono is the mean of the stereo fold, so LFE stays out of it too.
            if (outCh == 1) for (int c = 0; c < inCh; ++c) left[c] = 0.5f * (left[c] + right[c]);
        }
        for (size_t f = 0; f < frames; ++f) {
            const std::span<const float> x(in + f * inCh, static_cast<size_t>(inCh));
            const std::span<float> y(out.data() + f * outCh, static_cast<size_t>(outCh));
            float l = 0, r = 0;
            for (int c = 0; c < inCh; ++c) { l += left[c] * x[c]; r += right[c] * x[c]; }
            y[0] = l;
            if (outCh == 2) y[1] = r;
        }
        return;
    }
    for (size_t f = 0; f < frames; ++f) {
        const std::span<const float> x(in + f * inCh, static_cast<size_t>(inCh));
        const std::span<float> y(out.data() + f * outCh, static_cast<size_t>(outCh));
        for (int c = 0; c < outCh; ++c) y[c] = x[std::min(c, inCh - 1)];
    }
}

} // namespace mc2audio
