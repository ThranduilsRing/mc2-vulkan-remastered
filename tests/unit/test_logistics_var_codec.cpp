// tests/unit/test_logistics_var_codec.cpp
//
// SAVE-VARIANT-LENGTH-BOUNDS: the multiplayer .var decoder validates its three header lengths before they size
// allocations, and a campaign VariantCount outside 0..cap is refused. Byte images are hand-built.
#include "doctest.h"
#include "logistics_save_version.h"
#include "logistics_var_codec.h"
#include "lz.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>

using namespace mc2::logistics_save;

namespace {
void putInt(std::vector<unsigned char>& v, int x) {
    unsigned char b[4];
    std::memcpy(b, &x, 4);
    v.insert(v.end(), b, b + 4);
}

std::vector<unsigned char> image(int lz, int zl, int fs, const std::vector<unsigned char>& payload) {
    std::vector<unsigned char> v;
    putInt(v, lz); putInt(v, zl); putInt(v, fs);
    v.insert(v.end(), payload.begin(), payload.end());
    return v;
}

// Same pipeline as encryptFile: store-level zlib, then LZCompress.
std::vector<unsigned char> encode(const std::string& text) {
    std::vector<unsigned char> raw(text.begin(), text.end());
    std::vector<unsigned char> zl(raw.size() * 2 + 64), lz(raw.size() * 4 + 256);
    unsigned long zlSize = static_cast<unsigned long>(zl.size());
    REQUIRE(compress2(zl.data(), &zlSize, raw.data(), static_cast<unsigned long>(raw.size()), 0) == Z_OK);
    const size_t lzSize = LZCompress(lz.data(), zl.data(), zlSize);
    lz.resize(lzSize);
    return image(static_cast<int>(lzSize), static_cast<int>(zlSize), static_cast<int>(raw.size()), lz);
}

std::expected<std::vector<unsigned char>, long> decode(std::vector<unsigned char> bytes) {
    File f;
    REQUIRE(f.open(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())) == NO_ERR);
    return decodeVarImage(f);
}
}

TEST_CASE("var codec: varLengthsValid rows") {
    const long cap = kMaxVarImageBytes;
    CHECK(varLengthsValid(10, 10, 10, 10));
    CHECK(varLengthsValid(cap, cap, cap, static_cast<unsigned long>(cap)));
    CHECK(!varLengthsValid(cap + 1, 10, 10, 1UL << 30));
    CHECK(!varLengthsValid(10, cap + 1, 10, 100));
    CHECK(!varLengthsValid(10, 10, cap + 1, 100));
    CHECK(!varLengthsValid(0, 10, 10, 100));
    CHECK(!varLengthsValid(10, 0, 10, 100));
    CHECK(!varLengthsValid(10, 10, 0, 100));
    CHECK(!varLengthsValid(-1, 10, 10, 100));
    CHECK(!varLengthsValid(10, 10, -1, 100));
    CHECK(!varLengthsValid(2147483647L, 10, 10, 100));
    CHECK(!varLengthsValid(11, 10, 10, 10));  // lzSize beyond the remaining bytes
}

TEST_CASE("var codec: valid image round-trips to identical bytes") {
    const std::string text = "[Variant0]\nName=Test\nChassis=1\n";
    const auto out = decode(encode(text));
    REQUIRE(out.has_value());
    CHECK(std::string(out->begin(), out->end()) == text);
}

TEST_CASE("var codec: malformed images are refused, not decoded or STOPped") {
    const auto good = encode("[Variant0]\nName=Test\n");
    CHECK(!decode(std::vector<unsigned char>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}).has_value());  // short header
    auto truncated = good;
    truncated.resize(truncated.size() - 4);
    CHECK(!decode(truncated).has_value());                                  // payload shorter than lzSize
    CHECK(!decode(image(2000000000, 16, 16, {1, 2, 3, 4})).has_value());    // oversize lzSize
    CHECK(!decode(image(4, 16, -5, {1, 2, 3, 4})).has_value());             // negative fileSize
    CHECK(!decode(image(4, -1, 16, {1, 2, 3, 4})).has_value());             // negative zlibSize
    CHECK(!decode(image(4, 16, 0, {1, 2, 3, 4})).has_value());              // zero fileSize
    auto wrongSize = good;                                                  // fileSize disagrees with the payload
    int fs = 0;
    std::memcpy(&fs, wrongSize.data() + 8, 4);
    fs += 7;
    std::memcpy(wrongSize.data() + 8, &fs, 4);
    CHECK(!decode(wrongSize).has_value());
    auto garbage = image(8, 16, 16, std::vector<unsigned char>(8, 0xA5));   // decode failure after valid lengths
    CHECK(!decode(garbage).has_value());
}

TEST_CASE("var codec: VariantCount range") {
    const long cap = kMaxSavedVariants;
    CHECK(variantCountValid(0));
    CHECK(variantCountValid(13));
    CHECK(variantCountValid(cap));
    CHECK(!variantCountValid(cap + 1));
    CHECK(!variantCountValid(-1));
    CHECK(!variantCountValid(2147483647L));
}

// Trigger paths: mclib/lz.h, mclib/lzcomp.cpp, mclib/lzdecomp.cpp.
TEST_CASE("LZCompress writes a plain zlib stream that zlib and LZDecomp both read") {
    std::vector<unsigned char> raw(64, 0x41);
    std::vector<unsigned char> packed(compressBound(64));
    const size_t size = LZCompress(packed.data(), raw.data(), raw.size());
    CHECK(size == 12);
    CHECK(packed[0] == 0x78);

    std::vector<unsigned char> byZlib(raw.size()), byGame(raw.size());
    uLongf length = static_cast<uLongf>(byZlib.size());
    REQUIRE(uncompress(byZlib.data(), &length, packed.data(), static_cast<uLong>(size)) == Z_OK);
    CHECK(length == raw.size());
    CHECK(byZlib == raw);
    CHECK(LZDecomp(byGame.data(), packed.data(), size, byGame.size()) == raw.size());
    CHECK(byGame == raw);

    REQUIRE(LZCompress(packed.data(), raw.data(), 0) == 8);   // no bytes at all are still a complete stream
    packed.resize(8);
    CHECK(packed == std::vector<unsigned char>{0x78, 0x9C, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01});
}

// zlib counts in unsigned long. Where size_t is wider (Windows), a longer length must be refused before a buffer is touched.
TEST_CASE("LZCompress and LZDecomp refuse a length zlib cannot count") {
    if constexpr (sizeof(size_t) > sizeof(unsigned long)) {
        const size_t tooLong = static_cast<size_t>(ULONG_MAX) + 1;
        std::vector<unsigned char> raw(64, 0x41), out(64);
        const std::vector<unsigned char> guard(128, 0xA5);
        auto packed = guard;
        CHECK(LZCompress(packed.data(), raw.data(), tooLong) == 0);
        CHECK(packed == guard);

        // Level 0 on purpose: LZDecomp's LZW fallback stops at the first code of such a stream (78 01), while it would decode
        // one that starts 78 9C to garbage and read on through the oversized length.
        uLongf size = static_cast<uLongf>(packed.size());
        REQUIRE(compress2(packed.data(), &size, raw.data(), static_cast<uLong>(raw.size()), 0) == Z_OK);
        REQUIRE(packed[1] == 0x01);
        REQUIRE(LZDecomp(out.data(), packed.data(), size, out.size()) == raw.size());
        CHECK(out == raw);

        std::fill(out.begin(), out.end(), static_cast<unsigned char>(0xA5));
        CHECK(LZDecomp(out.data(), packed.data(), size, tooLong) == 0);
        CHECK(LZDecomp(out.data(), packed.data(), tooLong, out.size()) == 0);
        CHECK(std::all_of(out.begin(), out.end(), [](unsigned char byte) { return byte == 0xA5; }));
    }
}
