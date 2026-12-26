#include "color_utils.h"

uint32_t vec4_to_uint32(const vec4& v) {

    uint32_t x = static_cast<uint32_t>(clamp(v.x, 0.0f, 1.0f) * 255.0f);
    uint32_t y = static_cast<uint32_t>(clamp(v.y, 0.0f, 1.0f) * 255.0f);
    uint32_t z = static_cast<uint32_t>(clamp(v.z, 0.0f, 1.0f) * 255.0f);
    uint32_t w = static_cast<uint32_t>(clamp(v.w, 0.0f, 1.0f) * 255.0f);

    uint32_t result = (w << 24) | (z << 16) | (y << 8) | x;
    return result;
}

vec4 uint32_to_vec4(uint32_t v) {

	float x = static_cast<float>(v & 0xff);
	float y = static_cast<float>((v>>8) & 0xff);
	float z = static_cast<float>((v>>16) & 0xff);
	float w = static_cast<float>((v>>24) & 0xff);

	return vec4(x * (1.0f / 255.0f), y * (1.0f / 255.0f), z * (1.0f / 255.0f), w * (1.0f / 255.0f));
}
