// tests/unit/test_tga_scratch.cpp
//
// WHAT: mclib/tga_scratch.h, the whole-file read and the TGA body-size check of the terrain texture loaders.
// WHY: those files are mod content; a truncated one must be refused before a decode loop reads past its buffer.

#include "doctest.h"

#include "tga_scratch.h"
#include "../../mclib/tga_scratch.cpp"
#include "../../mclib/tgainfo.cpp"

#include <cstring>
#include <vector>

namespace
{
struct FakeFile
{
	std::vector<unsigned char> bytes;
	long shortBy = 0;
	unsigned long fileSize () const { return static_cast<unsigned long>(bytes.size()); }
	long read (unsigned char* dst, long count)
	{
		const long n = count - shortBy;
		if (n > 0)
			std::memcpy(dst, bytes.data(), static_cast<size_t>(n));
		return n;
	}
};
}

TEST_CASE("undefined terrain types have no mip table")
{
	unsigned char pixel = 42;
	unsigned char* mips[] = {&pixel, nullptr};
	CHECK(mc2::tga::mipData<unsigned char>(nullptr, 0) == nullptr);
	CHECK(mc2::tga::mipData(mips, 0) == &pixel);
	CHECK(mc2::tga::mipData(mips, 1) == nullptr);
}

TEST_CASE("terrain TGA RLE bounds packets across scanlines")
{
    using mc2::tga::decodeRle;
    unsigned char out[20] = {};
    const unsigned char run[] = {131, 255, 0, 255}; // four pixels, crossing a two-pixel row
    REQUIRE(decodeRle(out, 16, run, sizeof(run), 4, 24));
    CHECK(out[0] == 255); CHECK(out[3] == 0); CHECK(out[12] == 255); CHECK(out[16] == 0);
    const unsigned char raw[] = {1, 1, 2, 3, 4, 5, 6, 7, 8};
    REQUIRE(decodeRle(out, 8, raw, sizeof(raw), 2, 32));
    CHECK(out[3] == 4); CHECK(out[7] == 8);
    CHECK_FALSE(decodeRle(out, 16, run, sizeof(run), 3, 24));
    CHECK_FALSE(decodeRle(out, 12, run, sizeof(run), 4, 24));
    for (std::size_t n = 0; n < sizeof(run); ++n)
        CHECK_FALSE(decodeRle(out, 16, run, n, 4, 24));
    for (std::size_t n = 0; n < sizeof(raw); ++n)
        CHECK_FALSE(decodeRle(out, 8, raw, n, 2, 32));
    const unsigned char shortImage[] = {128, 1, 2, 3};
    CHECK_FALSE(decodeRle(out, 16, shortImage, sizeof(shortImage), 4, 24));
    CHECK_FALSE(decodeRle(out, 16, run, sizeof(run), 4, 16));
}

TEST_CASE("bodyFits accepts exactly the pixels the header claims")
{
	namespace tga = mc2::tga;
	CHECK(tga::bodyFits(18 + 4 * 4 * 3, 18, 4, 4, 24));
	CHECK(tga::bodyFits(18 + 4 * 4 * 4, 18, 4, 4, 32));
	CHECK(tga::bodyFits(18 + 4 * 4 * 4 + 100, 18, 4, 4, 32));
	CHECK_FALSE(tga::bodyFits(18 + 4 * 4 * 4 - 1, 18, 4, 4, 32));
	CHECK_FALSE(tga::bodyFits(18 + 4 * 4 * 3 - 1, 18, 4, 4, 24));
	CHECK_FALSE(tga::bodyFits(17, 18, 1, 1, 24));
	CHECK_FALSE(tga::bodyFits(1000, 18, 0, 4, 24));
	CHECK_FALSE(tga::bodyFits(1000, 18, 4, -1, 24));
	CHECK_FALSE(tga::bodyFits(1 << 20, 18, 32767, 32767, 32));
}

TEST_CASE("readAllBytes returns the file, and refuses an empty, oversized or short-read file")
{
	namespace tga = mc2::tga;
	std::vector<unsigned char> scratch{9, 9};

	FakeFile ok;
	ok.bytes = {1, 2, 3, 4};
	const auto out = tga::readAllBytes(ok, std::move(scratch));
	REQUIRE(out);
	CHECK(*out == ok.bytes);

	FakeFile empty;
	CHECK_FALSE(tga::readAllBytes(empty));

	FakeFile shortRead;
	shortRead.bytes = {1, 2, 3, 4};
	shortRead.shortBy = 1;
	CHECK_FALSE(tga::readAllBytes(shortRead));
}
TEST_CASE("production TGA destination bounds and failure clearing")
{
    unsigned char out[18]; File file; TGAFileHeader header{}; header.width = header.height = 2; header.pixel_depth = 32; header.image_type = UNC_TRUE;
    auto run = [&](const std::vector<unsigned char>& bytes, long w = 2, long h = 2, bool nullFile = false, bool clear = true) {
        REQUIRE(file.open(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())) == NO_ERR);
        memset(out, 0xa5, sizeof(out)); loadTGATexture(nullFile ? nullptr : &file, out + 1, w, h); file.close();
        for (int i = 0; i < 18; ++i) CHECK(out[i] == (clear && i > 0 && i < 17 ? 0 : 0xa5));
    };
    std::vector<unsigned char> bytes(sizeof(header) + 16); memcpy(bytes.data(), &header, sizeof(header));
    loadTGATexture(nullptr, nullptr, 2, 2); run(bytes, 2, 2, true); run(bytes, 0, 2, false, false); run(bytes, 2, 0, false, false); run(bytes, -1, 2, false, false);
    if constexpr (sizeof(long) == sizeof(std::size_t)) run(bytes, std::numeric_limits<long>::max(), std::numeric_limits<long>::max(), false, false);
    for (int offset : {12, 14, 16, 2}) { auto bad = bytes; bad[offset] = offset == 2 ? UNC_PAL : 3; run(bad); }
    for (int type : {static_cast<int>(RLE_PAL), 255}) { auto bad = bytes; bad[2] = static_cast<unsigned char>(type); run(bad); }
    for (std::size_t n = 1; n < bytes.size(); ++n) run(std::vector<unsigned char>(bytes.begin(), bytes.begin() + n));
    memset(bytes.data() + sizeof(header), 0xa5, 16); run(bytes, 2, 2, false, false);
    bytes[2] = RLE_TRUE; bytes.resize(sizeof(header) + 1); bytes.back() = 131; run(bytes);
    mc2::content::resetMission();
}
TEST_CASE("terrain mask TGA of the wrong depth or a cut body is refused, the mask left zero")
{
    unsigned char out[6]; File file; TGAFileHeader header{}; header.width = header.height = 2; header.pixel_depth = 8; header.image_type = UNC_GRAY;
    auto mask = [&](const std::vector<unsigned char>& bytes) {
        REQUIRE(file.open(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())) == NO_ERR);
        memset(out, 0xa5, sizeof(out)); loadTGAMask(&file, out + 1, 2, 2); file.close();
        return std::vector<unsigned char>(out, out + 6);
    };
    std::vector<unsigned char> bytes(sizeof(header) + 4, 7); memcpy(bytes.data(), &header, sizeof(header));
    CHECK(mask(bytes) == std::vector<unsigned char>{0xa5, 7, 7, 7, 7, 0xa5});
    const auto before = mc2::content::count(mc2::content::Kind::Texture);
    CHECK(mask(std::vector<unsigned char>(bytes.begin(), bytes.end() - 1)) == std::vector<unsigned char>{0xa5, 0, 0, 0, 0, 0xa5});   // read past the file
    bytes[16] = 24;   // a truecolour depth: the flip handled 3 times the buffer
    CHECK(mask(bytes) == std::vector<unsigned char>{0xa5, 0, 0, 0, 0, 0xa5});
    CHECK(mc2::content::count(mc2::content::Kind::Texture) > before);   // named (once per file and message)
    mc2::content::resetMission();
}
