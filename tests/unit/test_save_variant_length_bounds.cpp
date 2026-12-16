// tests/unit/test_save_variant_length_bounds.cpp
//
// SAVE-VARIANT-LENGTH-BOUNDS-1216: the VariantCount gate of a campaign save (code/logisticsdata_save.cpp) and the header lengths of a
// multiplayer .var (code/logisticsdata_modify.cpp), compiled verbatim by the mc2_height_slice step in CMakeLists.txt (regenerated on source
// change). File, FitIniFile, LZCompress / LZDecomp and zlib are the game's; the doubles supply the variant lists, the log sink, malloc / free
// and the two debugger macros. RED: this file run against the two TUs as they were before the change, which is why the caps are restated
// below instead of included.
#include "doctest.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <zlib.h>

#include "file.h"
#include "inifile.h"
#include "lz.h"
#include "logistics_save_version.h"
#include "logisticserrors.h"

#undef MC2_LOG
#undef PAUSE
#undef STOP
#define MC2_LOG(cat, lvl, ...) svlb::logLine(#cat, #lvl, __VA_ARGS__)
#define PAUSE(message) ((void)0)
#define STOP(message) throw ::svlb::StopReached()   // the game's STOP never returns

namespace svlb {

constexpr long kVariantCap = 4096;          // logistics_save_version.h kMaxSavedVariants
constexpr long kVarFileCap = 1024 * 1024;   // logistics_save_version.h kMaxVariantFileBytes

inline std::vector<std::string> logLines;   // every MC2_LOG line of the code under test, formatted

template<class... A>
void logLine(const char*, const char*, std::format_string<A...> f, A&&... a) {
    logLines.push_back(std::format(f, std::forward<A>(a)...));
}

struct StopReached {};

using Bytes = std::vector<unsigned char>;

inline const std::string kVarPath = "svlb_variant.var";   // lowercase: File::open folds the path
inline const std::string kOutPath = "svlb_decoded.fit";

inline Bytes readBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline void writeBytes(const std::string& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// The multiplayer .var codec, exactly as the two free functions stand in code/logisticsdata_modify.cpp.
namespace var_seam {

struct Heap {
    std::vector<long> requests;   // every size asked of malloc, in order, as the signed length the code passed
    std::vector<void*> live;      // what malloc returned and free has not handed back
    std::size_t budget = static_cast<std::size_t>(kVarFileCap);   // over it malloc fails, as a system out of room does
};
inline Heap* heap = nullptr;

inline void* malloc(std::size_t size) {
    heap->requests.push_back(static_cast<long>(size));
    if (size > heap->budget) return nullptr;
    void* const block = std::malloc(size);
    if (block) heap->live.push_back(block);
    return block;
}

inline void free(void* block) {
    if (!block) return;
    if (std::erase(heap->live, block)) std::free(block);
    else FAIL("free of a pointer this heap never returned");
}

inline int uncompress(Bytef* dest, uLongf* destLen, const Bytef* source, uLong sourceLen) {
    CHECK(dest != nullptr);   // zlib writes into dest without a null check of its own
    return dest ? ::uncompress(dest, destLen, source, sourceLen) : Z_MEM_ERROR;
}

#include "var_file_codec.inc"

} // namespace var_seam

struct Decoded {
    bool stopped = false;         // STOP() was reached: the game dies there
    bool written = false;         // an output file came out of it
    Bytes bytes;                  // what that output holds
    std::vector<long> requests;   // every size asked of malloc, in order
    std::size_t liveAtExit = 0;   // buffers malloc returned and the function did not free
    std::vector<std::string> log;
};

inline Decoded decode(const Bytes& image) {
    std::filesystem::remove(kVarPath);
    std::filesystem::remove(kOutPath);
    writeBytes(kVarPath, image);
    var_seam::Heap heap;
    var_seam::heap = &heap;
    logLines.clear();
    Decoded decoded;
    try {
        var_seam::decryptFile(kVarPath.c_str(), kOutPath.c_str());
    } catch (const StopReached&) {
        decoded.stopped = true;
    }
    var_seam::heap = nullptr;
    decoded.requests = heap.requests;
    decoded.liveAtExit = heap.live.size();
    for (void* block : heap.live) std::free(block);   // reported by liveAtExit; not left to the next row
    decoded.log = logLines;
    decoded.written = std::filesystem::exists(kOutPath);
    if (decoded.written) decoded.bytes = readBytes(kOutPath);
    std::filesystem::remove(kVarPath);
    std::filesystem::remove(kOutPath);
    return decoded;
}

// What acceptMechModifications leaves in data/multiplayer: encryptFile over the input path.
inline Bytes writtenByEncryptFile(const Bytes& raw) {
    std::filesystem::remove(kVarPath);
    writeBytes(kVarPath, raw);
    var_seam::Heap heap;
    var_seam::heap = &heap;
    var_seam::encryptFile(kVarPath.c_str(), kVarPath.c_str());
    var_seam::heap = nullptr;
    CHECK(heap.live.empty());
    const Bytes image = readBytes(kVarPath);
    std::filesystem::remove(kVarPath);
    return image;
}

// The campaign save's variant gate, exactly as the three member functions stand in code/logisticsdata_save.cpp.
namespace save_seam {

using VARIANT_LIST = std::vector<long>;   // one entry per variant block the reader accepted
struct LayoutNote { long variant = 0; };

struct LogisticsData {
    static LogisticsData* instance;
    static inline long variantReads = 0;   // readSavedVariant calls, every instance
    VARIANT_LIST variants;
    std::vector<LayoutNote> layoutNotes;
    std::expected<void, long> validateCampaignSave(FitIniFile&) { return {}; }
    void initComponents() {}
    void initVariants() {}
    std::expected<void, long> readSavedVariant(FitIniFile&, VARIANT_LIST& destination, std::vector<LayoutNote>&) {
        destination.push_back(++variantReads);
        return {};
    }
    std::expected<void, long> loadVariant(FitIniFile& file);
    std::expected<void, long> readSavedVariants(FitIniFile& file, VARIANT_LIST& destination, std::vector<LayoutNote>& notes);
    std::expected<void, long> preflightModCampaignSave(FitIniFile& file);
};
inline LogisticsData* LogisticsData::instance = nullptr;

#include "read_saved_variants.inc"

} // namespace save_seam

} // namespace svlb

namespace {

using svlb::Bytes;
using svlb::Decoded;
constexpr std::size_t kHeaderBytes = 12;
constexpr auto npos = std::string::npos;

struct Header { long lz, zlib, file; };

inline Header headerOf(const Bytes& image) {
    REQUIRE(image.size() >= kHeaderBytes);
    const auto get32 = [&](std::size_t at) {
        std::uint32_t bits = 0;
        for (int b = 0; b < 4; ++b) bits |= static_cast<std::uint32_t>(image[at + b]) << (8 * b);
        return static_cast<long>(static_cast<std::int32_t>(bits));
    };
    return {get32(0), get32(4), get32(8)};
}

// A .var as encryptFile lays it out: lzSize, zlibSize, fileSize (4 bytes each), then the LZ payload.
inline Bytes varImage(long lzSize, long zlibSize, long fileSize, const Bytes& payload) {
    Bytes image;
    for (const long value : {lzSize, zlibSize, fileSize}) {
        const auto bits = static_cast<std::uint32_t>(value);
        for (int b = 0; b < 4; ++b) image.push_back(static_cast<unsigned char>(bits >> (8 * b)));
    }
    image.insert(image.end(), payload.begin(), payload.end());
    return image;
}

inline Bytes withHeader(Bytes image, std::size_t at, long value) {
    const auto bits = static_cast<std::uint32_t>(value);
    for (int b = 0; b < 4; ++b) image[at + b] = static_cast<unsigned char>(bits >> (8 * b));
    return image;
}

inline Bytes zlibStage(const Bytes& raw, int level) {
    Bytes out(compressBound(static_cast<uLong>(raw.size())));
    uLongf size = static_cast<uLongf>(out.size());
    REQUIRE(compress2(out.data(), &size, raw.data(), static_cast<uLong>(raw.size()), level) == Z_OK);
    out.resize(size);
    return out;
}

// LZCompress has no bound call; deflate's output for these sizes stays under 2n + 4096.
inline Bytes lzStage(const Bytes& zlibBytes) {
    Bytes out(zlibBytes.size() * 2 + 4096);
    const std::size_t size = LZCompress(out.data(), const_cast<MemoryPtr>(zlibBytes.data()), zlibBytes.size());
    REQUIRE(size > 0);
    out.resize(size);
    return out;
}

inline Bytes imageFor(long fileSize, const Bytes& zlibBytes) {
    const Bytes lz = lzStage(zlibBytes);
    return varImage(static_cast<long>(lz.size()), static_cast<long>(zlibBytes.size()), fileSize, lz);
}

// The largest variant block of the shipped saves (gulag_0_5_1_mc2_10.fit, [Variant9], 4503 bytes) behind the FIT header lines the
// writer puts in front of its first block: what a multiplayer .var holds, give or take.
inline Bytes shippedVariantBlock() {
    const std::string path = std::string(MC2_REPO_ROOT) + "/tests/fixtures/saves/gulag_0_5_1_mc2_10.fit";
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    const std::string text(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    const auto block = text.find("[Variant9]\r\n");
    const auto end = text.find("\r\n[", block + 1);
    const auto first = text.find("[Variant0]");
    REQUIRE(block != npos);
    REQUIRE(end != npos);
    REQUIRE(first != npos);
    const std::string raw = text.substr(0, first) + text.substr(block, end - block) + "\r\n";
    return Bytes(raw.begin(), raw.end());
}

inline void expectRefused(const Decoded& d, const char* why = nullptr) {
    CHECK_FALSE(d.stopped);
    CHECK_FALSE(d.written);
    CHECK(d.liveAtExit == 0);
    REQUIRE(d.log.size() == 1);
    CHECK(d.log.front().find("refused") != npos);
    CHECK(d.log.front().find("nothing was written") != npos);
    if (why) CHECK(d.log.front().find(why) != npos);
}

inline void expectSameBytes(const Decoded& d, const Bytes& expected) {
    CHECK_FALSE(d.stopped);
    CHECK(d.written);
    CHECK(d.bytes == expected);
    CHECK(d.liveAtExit == 0);
    CHECK(d.log.empty());
}

// A campaign save as LogisticsData::save lays it out: the variant blocks, then [Version], then [General] with the count.
inline std::string writeSave(long variantCount, long blocks, bool withCount = true) {
    const std::string path = "svlb_count.fit";
    std::filesystem::remove(path);
    FitIniFile out;
    REQUIRE(out.create(path.c_str()) == NO_ERR);
    for (long i = 0; i < blocks; ++i) {
        out.writeBlock(std::format("Variant{}", i));
        out.writeIdString("VariantName", "v");
    }
    out.writeBlock("Version");
    out.writeIdLong("VersionNumber", 10004);
    out.writeBlock("General");
    if (withCount) out.writeIdLong("VariantCount", variantCount);
    out.close();
    REQUIRE_FALSE(out.writeFailed());
    return path;
}
}

TEST_CASE("save variant bounds: mp .var: a file encryptFile wrote comes back as the same bytes") {
    const Bytes raw = shippedVariantBlock();
    const Bytes image = svlb::writtenByEncryptFile(raw);
    CHECK(image == imageFor(static_cast<long>(raw.size()), zlibStage(raw, 0)));   // the builder below is the writer's layout
    const Header h = headerOf(image);
    CHECK(h.file == static_cast<long>(raw.size()));
    const Decoded d = svlb::decode(image);
    expectSameBytes(d, raw);
    CHECK(d.requests == std::vector<long>({h.file, h.zlib, h.lz}));
}

TEST_CASE("save variant bounds: mp .var: every header length at the cap still decodes to identical bytes") {
    const Bytes raw = shippedVariantBlock();
    const Bytes valid = imageFor(static_cast<long>(raw.size()), zlibStage(raw, 0));
    const Header h = headerOf(valid);
    const Bytes payload(valid.begin() + kHeaderBytes, valid.end());

    SUBCASE("lzSize = cap: the payload is padded up to the cap and LZDecomp stops at the stream end") {
        Bytes padded = payload;
        padded.resize(static_cast<std::size_t>(svlb::kVarFileCap), 0);
        const Decoded d = svlb::decode(varImage(svlb::kVarFileCap, h.zlib, h.file, padded));
        expectSameBytes(d, raw);
        CHECK(d.requests == std::vector<long>({h.file, h.zlib, svlb::kVarFileCap}));
    }
    SUBCASE("zlibSize = cap: the zlib stage is padded up to the cap and uncompress stops at the stream end") {
        Bytes padded = zlibStage(raw, 0);
        padded.resize(static_cast<std::size_t>(svlb::kVarFileCap), 0);
        const Decoded d = svlb::decode(imageFor(h.file, padded));
        expectSameBytes(d, raw);
    }
    SUBCASE("fileSize = cap: a megabyte of zeros through a compressed zlib stage") {
        const Bytes zeros(static_cast<std::size_t>(svlb::kVarFileCap), 0);
        const Decoded d = svlb::decode(imageFor(svlb::kVarFileCap, zlibStage(zeros, 9)));
        expectSameBytes(d, zeros);
    }
}

TEST_CASE("save variant bounds: mp .var: a header length that is zero, negative, over the cap or absurd is refused before any allocation") {
    const Bytes raw = shippedVariantBlock();
    const Bytes valid = svlb::writtenByEncryptFile(raw);
    const Header h = headerOf(valid);
    struct Field { const char* name; std::size_t at; long written; };
    const Field fields[] = {{"lzSize", 0, h.lz}, {"zlibSize", 4, h.zlib}, {"fileSize", 8, h.file}};
    for (const Field& field : fields) {
        CAPTURE(field.name, field.written);
        for (const long value : {0L, -1L, svlb::kVarFileCap + 1, 2147483647L}) {
            CAPTURE(value);
            const Decoded d = svlb::decode(withHeader(valid, field.at, value));
            expectRefused(d, value <= 0 ? "zero or negative" : "over the cap");
            CHECK(d.requests.empty());
            CHECK(d.log.front().find(std::string(field.name) + " = " + std::to_string(value)) != npos);
        }
    }
}

TEST_CASE("save variant bounds: mp .var: a short or corrupt payload is refused and nothing is written for it") {
    const Bytes raw = shippedVariantBlock();
    const Bytes valid = imageFor(static_cast<long>(raw.size()), zlibStage(raw, 0));

    SUBCASE("the payload holds fewer bytes than lzSize") {
        const Bytes cut(valid.begin(), valid.begin() + kHeaderBytes + (valid.size() - kHeaderBytes) / 2);
        const Decoded d = svlb::decode(cut);
        expectRefused(d, "shorter than lzSize");
        CHECK(d.requests.empty());
    }
    SUBCASE("the header itself is cut short") {
        for (const std::size_t size : {std::size_t(0), std::size_t(5), std::size_t(11)}) {
            CAPTURE(size);
            const Decoded d = svlb::decode(Bytes(valid.begin(), valid.begin() + size));
            expectRefused(d);
            CHECK(d.requests.empty());
        }
    }
    SUBCASE("the lengths are consistent but the payload is not a stream") {
        Bytes corrupt = valid;
        std::fill(corrupt.begin() + kHeaderBytes, corrupt.begin() + kHeaderBytes + 4, 0xFF);   // no zlib header: the LZW reader takes it
        std::fill(corrupt.end() - 8, corrupt.end(), 0xFF);
        const Decoded d = svlb::decode(corrupt);
        expectRefused(d, "did not expand");
        CHECK(d.requests.size() == 3);
    }
}

TEST_CASE("save variant bounds: save VariantCount outside 0..cap is refused before a variant block is read") {
    using LogisticsData = svlb::save_seam::LogisticsData;
    struct Row { long count; long blocks; bool withCount; bool ok; bool gate; long reads; };
    const Row rows[] = {
        {0, 0, true, true, false, 0},
        {1, 1, true, true, false, 1},
        {svlb::kVariantCap, svlb::kVariantCap, true, true, false, svlb::kVariantCap},
        {svlb::kVariantCap + 1, svlb::kVariantCap + 1, true, false, true, 0},
        {-1, 2, true, false, true, 0},
        {2147483647L, 3, true, false, true, 0},
        {5, 2, true, false, false, 2},   // claims 5 and holds 2: the missing-block refusal, as before
        {0, 2, false, true, false, 0},   // no VariantCount line reads as 0
    };
    for (const Row& row : rows) {
        CAPTURE(row.count, row.blocks, row.withCount);
        const std::string path = writeSave(row.count, row.blocks, row.withCount);
        FitIniFile in;
        REQUIRE(in.open(path.c_str()) == NO_ERR);
        for (const bool preflight : {false, true}) {
            CAPTURE(preflight);
            LogisticsData data;
            LogisticsData::instance = &data;
            LogisticsData::variantReads = 0;
            svlb::logLines.clear();
            const auto read = preflight ? LogisticsData::preflightModCampaignSave(in)
                                        : data.readSavedVariants(in, data.variants, data.layoutNotes);
            CHECK(read.has_value() == row.ok);
            if (!read) CHECK(read.error() == INVALID_FILE_NAME);
            CHECK(LogisticsData::variantReads == row.reads);
            CHECK(LogisticsData::instance == &data);
            CHECK(svlb::logLines.size() == static_cast<std::size_t>(row.gate ? 1 : 0));
            if (row.gate && !svlb::logLines.empty()) {
                CHECK(svlb::logLines.front().find("VariantCount = " + std::to_string(row.count)) != npos);
                CHECK(svlb::logLines.front().find("refusing the save") != npos);
            }
        }
        in.close();
        std::filesystem::remove(path);
    }
    LogisticsData::instance = nullptr;
}

TEST_CASE("save variant bounds: every shipped save fixture passes the VariantCount gate with all its variant blocks") {
    using LogisticsData = svlb::save_seam::LogisticsData;
    for (const char* name : {"after_mc2_01.fit", "after_mc2_02.fit", "after_mc2_03.fit", "after_mc2_04.fit",
                             "after_mc2_05.fit", "after_mc2_07.fit", "gulag_0_5_1_mc2_10.fit"}) {
        INFO(name);
        const std::string path = std::string(MC2_REPO_ROOT) + "/tests/fixtures/saves/" + name;
        FitIniFile in;
        REQUIRE(in.open(path.c_str()) == NO_ERR);
        long stated = 0;
        REQUIRE(in.seekBlock("General") == NO_ERR);
        REQUIRE(in.readIdLong("VariantCount", stated) == NO_ERR);
        LogisticsData data;
        LogisticsData::variantReads = 0;
        svlb::logLines.clear();
        CHECK(data.readSavedVariants(in, data.variants, data.layoutNotes).has_value());
        CHECK(LogisticsData::variantReads == stated);
        CHECK(svlb::logLines.empty());
        in.close();
    }
}
