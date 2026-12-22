#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace mc2::tga {
// 32-bit uncompressed TGA (top-left origin, 8 alpha bits) from tightly packed BGRA pixels.
// Empty when the pixel run does not match width*height*4 or a dimension does not fit the header.
inline std::vector<unsigned char> encodeBgra(std::span<const unsigned char> px, unsigned width, unsigned height)
{
	if (px.empty() || width == 0 || height == 0 || width > 0xFFFF || height > 0xFFFF) return {};
	if (px.size() != static_cast<size_t>(width) * height * 4) return {};
	std::vector<unsigned char> out(18);
	out[2] = 2;
	out[12] = static_cast<unsigned char>(width & 0xFF);  out[13] = static_cast<unsigned char>(width >> 8);
	out[14] = static_cast<unsigned char>(height & 0xFF); out[15] = static_cast<unsigned char>(height >> 8);
	out[16] = 32;
	out[17] = 0x28;
	out.insert(out.end(), px.begin(), px.end());
	return out;
}
}
