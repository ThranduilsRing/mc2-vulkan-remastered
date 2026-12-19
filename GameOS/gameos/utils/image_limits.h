#pragma once
#include <cstddef>

namespace mc2::image {
// Decoded RGBA/RGB/I8 bytes a TGA header expands to (16-bit files decode to RGBA8, four bytes a pixel).
// False for a zero dimension, an unsupported depth, or a decoded image over the 1 GiB cap.
inline bool tgaDecodedBytes(unsigned w, unsigned h, unsigned bpp, size_t& bytes)
{
	if (w == 0 || h == 0) return false;
	if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return false;
	const size_t outPerPixel = bpp == 16 ? 4 : bpp / 8;
	bytes = static_cast<size_t>(w) * h * outPerPixel;
	return bytes <= (size_t{1} << 30);
}
}
