#pragma once

#include <cstdint>

#include "vec.h"

std::uint32_t vec4_to_uint32(const vec4& color);
vec4 uint32_to_vec4(std::uint32_t value);
