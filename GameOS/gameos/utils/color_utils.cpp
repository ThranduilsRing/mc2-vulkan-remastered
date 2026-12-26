#include "color_utils.h"

#include <algorithm>

std::uint32_t vec4_to_uint32(const vec4& color)
{
    auto channel = [](float value) -> std::uint32_t {
        value = std::clamp(value, 0.0f, 1.0f);
        return static_cast<std::uint32_t>(value * 255.0f);
    };

    return channel(color.x)
         | (channel(color.y) << 8)
         | (channel(color.z) << 16)
         | (channel(color.w) << 24);
}

vec4 uint32_to_vec4(std::uint32_t packed)
{
    constexpr float reciprocal = 1.0f / 255.0f;
    return vec4{
        static_cast<float>(packed & 0xFFu) * reciprocal,
        static_cast<float>((packed >> 8) & 0xFFu) * reciprocal,
        static_cast<float>((packed >> 16) & 0xFFu) * reciprocal,
        static_cast<float>((packed >> 24) & 0xFFu) * reciprocal
    };
}
