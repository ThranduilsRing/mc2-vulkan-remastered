// tests/unit/test_image_font_loaders.cpp
//
// WHAT: Image.cpp BMP/TGA loaders, gos_font.cpp metric arithmetic, and the TGA encoder behind textures::save.
// WHY: Astra HIGH audit 12-19 (#31 #32 #33 #34 #14 #116): valid BMPs decoded wrong, a truncated RLE TGA threw,
//      font metrics overflowed signed int, a saved raw-pixel texture was a headerless file.

#include "doctest.h"

#include "gos_font.h"
#include "utils/Image.h"
#include "utils/image_limits.h"
#include "tga_encode.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
using Bytes = std::vector<unsigned char>;

void put16(Bytes& b, unsigned v) { b.push_back(v & 0xFF); b.push_back((v >> 8) & 0xFF); }
void put32(Bytes& b, unsigned v) { put16(b, v & 0xFFFF); put16(b, v >> 16); }

Bytes bmpHeader(unsigned w, unsigned h, unsigned bits, unsigned offBits, unsigned clrUsed = 0)
{
	Bytes b{'B', 'M'};
	put32(b, 0); put16(b, 0); put16(b, 0); put32(b, offBits);
	put32(b, 40); put32(b, w); put32(b, h); put16(b, 1); put16(b, bits);
	put32(b, 0); put32(b, 0); put32(b, 0); put32(b, 0); put32(b, clrUsed); put32(b, 0);
	return b;
}

std::string writeTemp(const char* name, const Bytes& data)
{
	const auto p = std::filesystem::temp_directory_path() / name;
	FILE* f = std::fopen(p.string().c_str(), "wb");
	REQUIRE(f != nullptr);
	if (!data.empty()) std::fwrite(data.data(), 1, data.size(), f);
	std::fclose(f);
	return p.string();
}

FILE* openTemp(const char* name, const Bytes& data)
{
	return std::fopen(writeTemp(name, data).c_str(), "rb");
}

Bytes tgaHeader(unsigned type, unsigned w, unsigned h, unsigned bpp, unsigned descLen = 0, unsigned attrib = 0)
{
	Bytes b;
	b.push_back(descLen); b.push_back(0); b.push_back(type);
	put16(b, 0); put16(b, 0); b.push_back(0);
	put16(b, 0); put16(b, 0); put16(b, w); put16(b, h);
	b.push_back(bpp); b.push_back(attrib);
	return b;
}
}

TEST_CASE("BMP 8-bit: palette follows the DIB header, pixels come from bfOffBits (#31)")
{
	Bytes b = bmpHeader(1, 1, 8, 54 + 1024);
	for (int i = 0; i < 256; ++i) { b.push_back(i); b.push_back(0); b.push_back(255 - i); b.push_back(0); } // B G R 0
	b.push_back(2); b.push_back(0); b.push_back(0); b.push_back(0);                                         // 1 index + 3 pad
	Image img;
	FILE* f = openTemp("mc2-img-bmp8.bmp", b);
	REQUIRE(f != nullptr);
	REQUIRE(img.loadBMP(f));
	REQUIRE(img.getWidth() == 1);
	CHECK(img.getPixels()[0] == 253);  // R of palette[2]
	CHECK(img.getPixels()[1] == 0);
	CHECK(img.getPixels()[2] == 2);
}

TEST_CASE("BMP 8-bit: an index past biClrUsed is rejected (#31)")
{
	Bytes b = bmpHeader(1, 1, 8, 54 + 8, 2);
	for (int i = 0; i < 2; ++i) { b.push_back(1); b.push_back(2); b.push_back(3); b.push_back(0); }
	b.push_back(5); b.push_back(0); b.push_back(0); b.push_back(0);
	Image img;
	FILE* f = openTemp("mc2-img-bmp8-idx.bmp", b);
	REQUIRE(f != nullptr);
	CHECK_FALSE(img.loadBMP(f));
}

TEST_CASE("BMP 24-bit: rows advance by the four-byte padded stride (#32)")
{
	Bytes b = bmpHeader(1, 2, 24, 54);
	b.insert(b.end(), {10, 20, 30, 0});  // bottom row B G R + pad
	b.insert(b.end(), {40, 50, 60, 0});  // top row
	Image img;
	FILE* f = openTemp("mc2-img-bmp24.bmp", b);
	REQUIRE(f != nullptr);
	REQUIRE(img.loadBMP(f));
	const unsigned char* p = img.getPixels();
	CHECK(p[0] == 60); CHECK(p[1] == 50); CHECK(p[2] == 40);  // top row first
	CHECK(p[3] == 30); CHECK(p[4] == 20); CHECK(p[5] == 10);
}

TEST_CASE("BMP 24-bit: a file missing its last row's padding still loads, a short row does not (#32)")
{
	Bytes b = bmpHeader(1, 2, 24, 54);
	b.insert(b.end(), {10, 20, 30, 0});
	b.insert(b.end(), {40, 50, 60});     // final row, no trailing pad
	Image img;
	FILE* f = openTemp("mc2-img-bmp24-nopad.bmp", b);
	REQUIRE(f != nullptr);
	CHECK(img.loadBMP(f));
	b.pop_back();
	Image img2;
	FILE* f2 = openTemp("mc2-img-bmp24-short.bmp", b);
	REQUIRE(f2 != nullptr);
	CHECK_FALSE(img2.loadBMP(f2));
}

TEST_CASE("RLE TGA with descLen past EOF returns false instead of throwing (#33)")
{
	Bytes b = tgaHeader(10, 1, 1, 24, 255);
	Image img;
	FILE* f = openTemp("mc2-img-tga-rle-trunc.tga", b);
	REQUIRE(f != nullptr);
	bool ok = true;
	CHECK_NOTHROW(ok = img.loadTGA(f));
	CHECK_FALSE(ok);
}

TEST_CASE("TGA decoded size is checked, not the encoded size (#34)")
{
	size_t bytes = 0;
	CHECK(mc2::image::tgaDecodedBytes(256, 256, 16, bytes));
	CHECK(bytes == 256u * 256u * 4u);
	CHECK(mc2::image::tgaDecodedBytes(256, 256, 24, bytes));
	CHECK(bytes == 256u * 256u * 3u);
	CHECK_FALSE(mc2::image::tgaDecodedBytes(32768, 16384, 16, bytes));  // 2 GiB decoded, 1 GiB encoded
	CHECK_FALSE(mc2::image::tgaDecodedBytes(65535, 65535, 8, bytes));
	CHECK_FALSE(mc2::image::tgaDecodedBytes(0, 4, 8, bytes));
	CHECK_FALSE(mc2::image::tgaDecodedBytes(4, 4, 12, bytes));
}

TEST_CASE("16-bit uncompressed TGA decodes to RGBA8 (#34)")
{
	Bytes b = tgaHeader(2, 2, 1, 16, 0, 0x20);
	put16(b, 0xFC00); put16(b, 0x03E0);
	Image img;
	REQUIRE(img.loadTGA(b.data(), b.size()));
	REQUIRE(img.getWidth() == 2);
	CHECK(img.getPixels()[0] == 0xF8);
	CHECK(img.getPixels()[3] == 0xFF);
	CHECK(img.getPixels()[5] == 0xF8);
}

TEST_CASE(".glyph pre-fold: u + minx past INT32_MAX is rejected, not wrapped (#14)")
{
	Bytes b;
	put32(b, 1); put32(b, 0); put32(b, 8); put32(b, 8); put32(b, 9);  // count first advance ascent spacing
	put32(b, 1);           // minx
	put32(b, 9);           // maxx
	put32(b, 0);           // miny
	put32(b, 8);           // maxy
	put32(b, 8);           // advance
	put32(b, 1);           // valid
	put32(b, 0x7FFFFFFF);  // u
	put32(b, 0);           // v
	gosGlyphInfo gi;
	CHECK_FALSE(gos_load_glyphs(writeTemp("mc2-img-overflow.glyph", b).c_str(), gi));
	CHECK(gi.num_glyphs_ == 0);
}

namespace
{
Bytes d3fV1(int32_t nA0)
{
	Bytes b;
	put32(b, 0x46443344u); put32(b, 4); put32(b, 4); put32(b, 4);
	for (int i = 0; i < 256; ++i) put32(b, 0);                  // dwX
	for (int i = 0; i < 256; ++i) put32(b, 0);                  // dwY
	for (int i = 0; i < 256; ++i) put32(b, i == 0 ? 1 : 0);     // widths
	for (int i = 0; i < 256; ++i) put32(b, i == 0 ? static_cast<uint32_t>(nA0) : 0);
	for (int i = 0; i < 256; ++i) put32(b, 0);                  // nC
	b.insert(b.end(), 16, 0xFF);
	return b;
}
}

TEST_CASE(".d3f v1: bearing + width past INT32_MAX is rejected, a sane font loads (#14)")
{
	gosGlyphInfo gi; gosD3FAtlas atlas;
	CHECK(gos_load_d3f(writeTemp("mc2-img-ok.d3f", d3fV1(1)).c_str(), gi, atlas));
	gosGlyphInfo gi2; gosD3FAtlas atlas2;
	CHECK_FALSE(gos_load_d3f(writeTemp("mc2-img-overflow.d3f", d3fV1(0x7FFFFFFF)).c_str(), gi2, atlas2));
}

TEST_CASE("TGA encoder: raw BGRA pixels round-trip through the loader (#116)")
{
	const unsigned char bgra[2 * 2 * 4] = {
		1, 2, 3, 255,   4, 5, 6, 200,
		7, 8, 9, 100,  10, 11, 12, 0};
	const Bytes tga = mc2::tga::encodeBgra(bgra, sizeof(bgra), 2, 2);
	REQUIRE(tga.size() == 18 + sizeof(bgra));
	Image img;
	REQUIRE(img.loadTGA(tga.data(), tga.size()));
	REQUIRE(img.getWidth() == 2);
	REQUIRE(img.getHeight() == 2);
	const unsigned char* p = img.getPixels();   // RGBA, top row first
	CHECK(p[0] == 3); CHECK(p[1] == 2); CHECK(p[2] == 1); CHECK(p[3] == 255);
	CHECK(p[12] == 12); CHECK(p[15] == 0);
}

TEST_CASE("TGA encoder: a size that does not match the dimensions encodes nothing (#116)")
{
	const unsigned char px[4] = {};
	CHECK(mc2::tga::encodeBgra(px, 4, 2, 2).empty());
	CHECK(mc2::tga::encodeBgra(px, 4, 0, 1).empty());
	CHECK(mc2::tga::encodeBgra(nullptr, 4, 1, 1).empty());
}
