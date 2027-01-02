#pragma once
// Truth picture: N sub-pixel offsets of one pixel and the running mean of the frames drawn with them. No Vulkan.
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace RenderCore::truth {

// Radical inverse in (0,1); a copy of the temporal helper so this header stands alone.
inline float radical(uint32_t index, uint32_t base) {
    float f = 1.0f, r = 0.0f;
    for (; index > 0; index /= base) { f /= static_cast<float>(base); r += f * static_cast<float>(index % base); }
    return r;
}

// The k-th of n offsets in pixels, each component in (-0.5, 0.5). Halton(2,3) points come in mirrored pairs, so the mean of the set is
// the pixel centre (an odd n ends with the centre itself) and every prefix of even length is balanced too.
inline void offset(uint32_t k, uint32_t n, float out[2]) {
    out[0] = out[1] = 0.0f;
    if (n == 0 || k >= n || ((n & 1u) && k == n - 1u)) return;
    const float sign = (k & 1u) ? -1.0f : 1.0f;
    out[0] = sign * (radical(k / 2u + 1u, 2) - 0.5f);
    out[1] = sign * (radical(k / 2u + 1u, 3) - 0.5f);
}

// One unsigned small float: 5 exponent bits (bias 15) over `mantBits` mantissa bits. Exponent 0 is a subnormal (mant * 2^-14 / 2^mantBits, zero included),
// exponent 31 is infinity (mantissa 0) or NaN. glm::unpackF2x11_1x10 gets the subnormals, the non-finite values and zero wrong, so the scene readbacks
// (truth readback and vk_scene_readback) decode with this.
inline float unpackUFloat(uint32_t bits, int mantBits) {
    const uint32_t mant = bits & ((1u << mantBits) - 1u);
    const uint32_t exp = bits >> mantBits;
    if (exp == 0) return std::ldexp(static_cast<float>(mant), -14 - mantBits);
    if (exp == 31) return mant ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
    return std::ldexp(static_cast<float>(mant | (1u << mantBits)), static_cast<int>(exp) - 15 - mantBits);
}

// VK_FORMAT_B10G11R11_UFLOAT_PACK32: R in bits 0-10, G in 11-21 (each 6 mantissa bits), B in 22-31 (5 mantissa bits).
inline void unpackR11G11B10(uint32_t word, float out[3]) {
    out[0] = unpackUFloat(word & 0x7FFu, 6);
    out[1] = unpackUFloat((word >> 11) & 0x7FFu, 6);
    out[2] = unpackUFloat(word >> 22, 5);
}

// Sum of float RGB frames; mean() divides once at the end.
class Mean {
public:
    void add(const float* rgb, size_t floats) {
        if (sum_.empty()) sum_.assign(floats, 0.0f);
        if (floats != sum_.size()) return;
        for (size_t i = 0; i < floats; ++i) sum_[i] += rgb[i];
        ++count_;
    }
    uint32_t count() const { return count_; }
    std::vector<float> mean() const {
        std::vector<float> out(sum_);
        const float inv = count_ ? 1.0f / static_cast<float>(count_) : 0.0f;
        for (float& v : out) v *= inv;
        return out;
    }
private:
    std::vector<float> sum_;
    uint32_t count_ = 0;
};

// The offset every scene pass applies while a truth sample is being drawn (temporal::sceneJitterPixels reads it), and the frame it is for.
struct Pin { float x = 0.0f, y = 0.0f; uint32_t frame = 0; bool on = false; };
inline std::atomic<Pin>& pin() {
    static std::atomic<Pin> p{Pin{}};
    return p;
}

// What present filled in: the scene-colour readback of every pinned frame lands in `mean` (linear RGB, pre tone map, row 0 at the top).
struct Session {
    Mean mean;
    uint32_t w = 0, h = 0;
    uint32_t refused = 0;      // pinned frames whose readback did not belong to the pin (wrong frame, size change, copy failure)
    double longestSubmitMs = 0;
};
inline Session& session() {
    static Session s;
    return s;
}

}  // namespace RenderCore::truth
