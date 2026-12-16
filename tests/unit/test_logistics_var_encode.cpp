// tests/unit/test_logistics_var_encode.cpp
//
// SAVE-VAR-STAGED-ENCODE-1216: multiplayer variant .var files are encoded with checked sizing and replaced through the staged writer,
// so a failed or interrupted save keeps the previous .var. Round-trips through lane 120's decodeVarImage.
#include "doctest.h"
#include "atomic_text_write.h"
#include "logistics_var_codec.h"
#include "logistics_var_encode.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <zlib.h>

using namespace mc2::logistics_save;

namespace {
namespace fs = std::filesystem;
struct ScratchDirectory {
    fs::path original = fs::current_path(), directory;
    ScratchDirectory() {
        directory = fs::temp_directory_path() / ("mc2-varenc-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directory(directory);
        fs::current_path(directory);
    }
    ~ScratchDirectory() { mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile; fs::current_path(original); fs::remove_all(directory); }
};
std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int countFiles(const fs::path& dir) { int n = 0; for (const auto& e : fs::directory_iterator(dir)) { (void)e; ++n; } return n; }
const char* failBefore(const fs::path&, std::span<const unsigned char>) { return "file_create"; }
const char* failAfterStaging(const fs::path& path, std::span<const unsigned char>) {
    std::ofstream(path.string() + ".pending.x", std::ios::binary) << "half";
    std::error_code ignored; fs::remove(path.string() + ".pending.x", ignored);
    return "file_replace";
}

std::span<const unsigned char> bytesOf(const std::string& s) { return {reinterpret_cast<const unsigned char*>(s.data()), s.size()}; }

// Independent reference: the old encryptFile pipeline with generous buffers (zlib level 0, LZCompress, 3 native ints).
std::vector<unsigned char> reference(const std::string& text) {
    std::vector<unsigned char> zl(text.size() * 2 + 64), lz(text.size() * 4 + 256);
    unsigned long zlSize = static_cast<unsigned long>(zl.size());
    REQUIRE(compress2(zl.data(), &zlSize, reinterpret_cast<const unsigned char*>(text.data()), static_cast<unsigned long>(text.size()), 0) == Z_OK);
    const size_t lzSize = LZCompress(lz.data(), zl.data(), zlSize);
    std::vector<unsigned char> out(12 + lzSize);
    const int h[3] = {static_cast<int>(lzSize), static_cast<int>(zlSize), static_cast<int>(text.size())};
    std::memcpy(out.data(), h, 12);
    std::memcpy(out.data() + 12, lz.data(), lzSize);
    return out;
}

std::string sampleFit() {
    std::string s = "FITini\r\n[Variant0]\r\n";
    for (int i = 0; i < 60; ++i) s += "l Component" + std::to_string(i) + " = " + std::to_string(i * 7 % 31) + "\r\n";
    return s + "FITend\r\n";
}

// Decodes an encoded image through the production decoder (needs a File: write to disk first).
std::string decodeViaFile(const std::vector<unsigned char>& image) {
    { std::ofstream f("rt.bin", std::ios::binary); f.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size())); }
    File file;
    REQUIRE(file.open("rt.bin") == NO_ERROR);
    auto raw = decodeVarImage(file);
    file.close();
    REQUIRE(raw.has_value());
    return {raw->begin(), raw->end()};
}
}

TEST_CASE("[var_encode] encoded image matches the reference pipeline and round-trips through decodeVarImage") {
    ScratchDirectory scratch;
    for (const std::string& text : {sampleFit(), std::string(12, 'x'), std::string(100, 'q')}) {
        auto image = encodeVarImage(bytesOf(text));
        REQUIRE(image.has_value());
        CHECK(*image == reference(text));
        CHECK(decodeViaFile(*image) == text);
    }
    for (size_t n : {size_t{1}, size_t{2}, size_t{11}}) {   // tiny inputs: checked sizing must still encode and round-trip
        const std::string text(n, 'z');
        auto image = encodeVarImage(bytesOf(text));
        REQUIRE(image.has_value());
        CHECK(decodeViaFile(*image) == text);
    }
}

TEST_CASE("[var_encode] refusals: empty input and sizes the decoder would reject") {
    ScratchDirectory scratch;
    CHECK_FALSE(encodeVarImage({}).has_value());
    const std::string old = "OLD-VAR-BYTES";
    { std::ofstream f("v.var", std::ios::binary); f << old; }
    // Level-0 zlib of a cap-size raw exceeds the cap, so the decoder (lzSize/zlibSize/fileSize <= cap) would refuse it.
    std::vector<unsigned char> big(static_cast<size_t>(kMaxVarImageBytes), 'a');
    CHECK_FALSE(encodeVarImage(big).has_value());
    CHECK(writeVarFileStaged("v.var", big) != nullptr);
    CHECK(slurp("v.var") == old);
    CHECK(writeVarFileStaged("v.var", {}) != nullptr);
    CHECK(slurp("v.var") == old);
    CHECK(countFiles(".") == 1);
    // A large in-range raw still encodes and round-trips.
    std::string mid(200 * 1024, 'm');
    for (size_t i = 0; i < mid.size(); i += 7) mid[i] = static_cast<char>('a' + i % 23);
    auto image = encodeVarImage(bytesOf(mid));
    REQUIRE(image.has_value());
    CHECK(decodeViaFile(*image) == mid);
}

TEST_CASE("[var_encode] staged write replaces whole, and an interrupted write keeps the old .var with no scratch left") {
    ScratchDirectory scratch;
    const std::string text = sampleFit();
    CHECK(writeVarFileStaged("a.var", bytesOf(text)) == nullptr);
    auto expected = reference(text);
    CHECK(slurp("a.var") == std::string(expected.begin(), expected.end()));
    CHECK(countFiles(".") == 1);

    const std::string old = slurp("a.var");
    const std::string next = "FITini\r\nnew\r\nFITend\r\n";
    CHECK(writeVarFileStaged("a.var", bytesOf(next), &failBefore) != nullptr);
    CHECK(slurp("a.var") == old);
    CHECK(writeVarFileStaged("a.var", bytesOf(next), &failAfterStaging) != nullptr);
    CHECK(slurp("a.var") == old);
    CHECK(countFiles(".") == 1);

    // The process-wide seam is honoured when no writer is passed.
    mc2::io::stagedWriter() = &failBefore;
    CHECK(writeVarFileStaged("a.var", bytesOf(text)) != nullptr);
    CHECK(slurp("a.var") == old);
    mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile;

    // Expected preservation: a destination that is a directory cannot be replaced and stays intact; scratch is removed.
    fs::create_directory("blocked.var");
    CHECK(writeVarFileStaged("blocked.var", bytesOf(text)) != nullptr);
    CHECK(fs::is_directory("blocked.var"));
    CHECK(countFiles(".") == 2);
}

TEST_CASE("[var_encode] source pin: the MPlayer save loop uses the staged writer, not in-place create + encryptFile") {
    const fs::path src = fs::path(__FILE__).parent_path().parent_path().parent_path() / "code" / "logisticsdata_modify.cpp";
    const std::string text = slurp(src);
    REQUIRE_FALSE(text.empty());
    CHECK(text.find("writeVarFileStaged") != std::string::npos);
    CHECK(text.find("file.create(mechFile)") == std::string::npos);
    CHECK(text.find("encryptFile(") == std::string::npos);
}
