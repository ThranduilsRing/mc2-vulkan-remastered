// tests/unit/test_tga_scratch.cpp
//
// WHAT: mclib/tga_scratch.h, the whole-file read and the TGA body-size check of the terrain texture loaders.
// WHY: those files are mod content; a truncated one must be refused before a decode loop reads past its buffer.

#include "doctest.h"

#include "tga_scratch.h"
// Compile the production loader here without changing the shared test source list.
#include "../../mclib/tga_scratch.cpp"
#include "../../mclib/tgainfo.cpp"
#include <array>
#include <algorithm>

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

namespace
{
std::vector<unsigned char> textureBytes(int depth, int type, int descriptor)
{
    TGAFileHeader header{};
    header.width = 2; header.height = 2;
    header.pixel_depth = static_cast<byte>(depth);
    header.image_type = static_cast<byte>(type);
    header.image_descriptor = static_cast<byte>(descriptor);
    std::vector<unsigned char> bytes(sizeof(header));
    std::memcpy(bytes.data(), &header, sizeof(header));
    const unsigned char pixels[16] = {255,0,255,7, 1,2,3,8, 4,5,6,9, 10,11,12,10};
    if (type == RLE_TRUE) bytes.push_back(3); // raw packet, four distinct pixels
    for (int i = 0; i < 4; ++i)
        bytes.insert(bytes.end(), pixels + i * 4, pixels + i * 4 + depth / 8);
    return bytes;
}

std::array<unsigned char, 18> loadTexture(std::vector<unsigned char>& bytes, long width = 2, long height = 2)
{
    struct NamedFile : File { NamedFile() { m_fileName = "tga-regression"; } } file;
    REQUIRE(file.open(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())) == NO_ERR);
    std::array<unsigned char, 18> out;
    out.fill(0xa5);
    loadTGATexture(&file, out.data() + 1, width, height);
    CHECK(out.front() == 0xa5);
    CHECK(out.back() == 0xa5);
    return out;
}
}

TEST_CASE("production TGA failures clear only the caller destination")
{
    for (int depth : {24, 32}) {
        auto bytes = textureBytes(depth, UNC_TRUE, 32);
        for (std::size_t size = 1; size < sizeof(TGAFileHeader); ++size) {
            auto truncated = bytes;
            truncated.resize(size);
            const auto out = loadTexture(truncated);
            CHECK(std::all_of(out.begin() + 1, out.end() - 1, [](unsigned char b) { return b == 0; }));
        }
        for (std::size_t size = sizeof(TGAFileHeader); size < bytes.size(); ++size) {
            auto truncated = bytes;
            truncated.resize(size);
            const auto out = loadTexture(truncated);
            CHECK(std::all_of(out.begin() + 1, out.end() - 1, [](unsigned char b) { return b == 0; }));
        }
        for (int dimension : {12, 14}) { // malformed header width or height, never the clear size
            auto mismatch = bytes;
            mismatch[dimension] = 3;
            const auto out = loadTexture(mismatch);
            CHECK(std::all_of(out.begin() + 1, out.end() - 1, [](unsigned char b) { return b == 0; }));
        }
        auto rle = textureBytes(depth, RLE_TRUE, 32);
        rle.pop_back();
        const auto out = loadTexture(rle);
        CHECK(std::all_of(out.begin() + 1, out.end() - 1, [](unsigned char b) { return b == 0; }));
    }
    auto bytes = textureBytes(32, UNC_TRUE, 32);
    for (long width : {0L, -1L, std::numeric_limits<long>::max()}) {
        const auto out = loadTexture(bytes, width, std::numeric_limits<long>::max());
        CHECK(std::all_of(out.begin(), out.end(), [](unsigned char b) { return b == 0xa5; }));
    }
    mc2::content::resetMission();
}

TEST_CASE("production legal TGA bytes preserve base alpha and descriptor handling")
{
    for (int depth : {24, 32}) for (int type : {UNC_TRUE, RLE_TRUE})
    for (int descriptor : {0, 16, 32, 48}) for (bool repeated : {false, true}) {
        auto bytes = textureBytes(depth, type, descriptor);
        if (repeated && type == RLE_TRUE) {
            bytes.resize(sizeof(TGAFileHeader) + 1 + depth / 8);
            bytes[sizeof(TGAFileHeader)] = 131;
        }
        const auto out = loadTexture(bytes);
        // Base loader: only descriptor 0 flips rows; horizontal origin bits are ignored.
        const unsigned char expected[16] = {255,0,255,7, 1,2,3,8, 4,5,6,9, 10,11,12,10};
        for (int i = 0; i < 4; ++i) {
            const int source = repeated && type == RLE_TRUE ? 0 : (descriptor == 0 ? (i + 2) % 4 : i);
            for (int channel = 0; channel < 4; ++channel) {
                const auto value = channel != 3 || depth == 32 ? expected[source * 4 + channel]
                    : (type == RLE_TRUE && source == 0 ? 0 : 255);
                CHECK(out[1 + i * 4 + channel] == value);
            }
        }
    }
}
