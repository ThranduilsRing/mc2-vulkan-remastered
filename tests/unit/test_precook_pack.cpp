// Pre-cooked content packs (mclib/content_ir.cpp): the pack is read before any digest or cook, and a stale, foreign or damaged
// pack is a miss that falls back to cooking, never a wrong load. Scratch files only; the working directory is restored.
#include "doctest.h"

#include "content_ir.h"
#include "fast_hash.h"
#include "vfs.h"
#include "file.h"
#include "../../3rdparty/zstd/zstd_prefix.h"
#include "../../3rdparty/zstd/zstd.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace mc2::content;

namespace {
struct Scratch {
    fs::path old = fs::current_path();
    fs::path dir = fs::temp_directory_path() / "mc2_precook_test";
    Scratch() { fs::remove_all(dir); fs::create_directories(dir / "mods/pk/data"); fs::current_path(dir); precookForgetPacksForTest(); }
    ~Scratch() { setPrecookEmitDir(""); precookForgetPacksForTest(); fs::current_path(old); std::error_code ec; fs::remove_all(dir, ec); }
};

void writeText(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary | std::ios::trunc) << text; }

void le(std::vector<uint8_t>& out, uint64_t v, unsigned n) { for (unsigned i = 0; i < n; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i))); }

struct PackItem { uint64_t key; std::vector<uint8_t> blob; uint64_t sourceSize = 0, sourceDigest = 0; int64_t sourceMtime = 0; uint64_t rawSizeClaim = 0; };   // rawSizeClaim != 0 writes a lie into the entry

std::vector<uint8_t> zstdFrame(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out(ZSTD_compressBound(raw.size()));
    out.resize(ZSTD_compress(out.data(), out.size(), raw.data(), raw.size(), 3));
    return out;
}

// The v2 layout: 56-byte entries, one zstd frame per blob (codec 1).
std::vector<uint8_t> packBytes(std::vector<PackItem> items, uint32_t version = 2, uint32_t cooker = cookerVersion, uint32_t codec = 1,
                               const std::vector<std::string>& names = {}) {
    std::vector<uint8_t> out{'M', 'C', '2', 'P', 'C', 'K', '0', '1'};
    le(out, version, 4); le(out, cooker, 4); le(out, sizeof(TG_TypeVertex), 4); le(out, sizeof(TG_TypeTriangle), 4);
    le(out, items.size(), 4); le(out, codec, 4);
    std::vector<std::vector<uint8_t>> stored;
    for (const auto& i : items) stored.push_back(zstdFrame(i.blob));
    uint64_t offset = 32 + 56 * items.size();
    for (size_t n = 0; n < items.size(); ++n) {
        const auto& i = items[n];
        le(out, i.key, 8); le(out, offset, 8); le(out, stored[n].size(), 8); le(out, i.rawSizeClaim ? i.rawSizeClaim : i.blob.size(), 8); le(out, i.sourceSize, 8);
        le(out, static_cast<uint64_t>(i.sourceMtime), 8); le(out, i.sourceDigest, 8);
        offset += stored[n].size();
    }
    for (const auto& s : stored) out.insert(out.end(), s.begin(), s.end());
    if (!names.empty()) {   // names trailer: zstd frame of "\n"-joined keys, then {u64 offset, u64 stored, "MC2PNAM1"}
        std::string joined;
        for (const auto& n : names) joined += n + "\n";
        const auto frame = zstdFrame(std::vector<uint8_t>(joined.begin(), joined.end()));
        const uint64_t at = out.size();
        out.insert(out.end(), frame.begin(), frame.end());
        le(out, at, 8); le(out, frame.size(), 8);
        for (const char c : {'M', 'C', '2', 'P', 'N', 'A', 'M', '1'}) out.push_back(static_cast<uint8_t>(c));
    }
    return out;
}

int64_t mtimeOf(const fs::path& p) { return static_cast<int64_t>(fs::last_write_time(p).time_since_epoch().count()); }

void writeBytes(const fs::path& p, const std::vector<uint8_t>& b) {
    std::ofstream(p, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

Asset sample() {
    Asset a;
    a.parameters = "axis:2";
    a.materials.push_back({"tex", false});
    Node n;
    n.name = "body";
    n.vertices.resize(3);
    for (int i = 0; i < 3; ++i) { n.vertices[i].position = glm::vec3(float(i), 1.0f, 2.0f); n.vertices[i].normal = glm::vec3(0, 1, 0); n.vertices[i].aRGBLight = 0xff00ff00u; }
    n.triangles.resize(1);
    n.triangles[0].Vertices[0] = 0; n.triangles[0].Vertices[1] = 1; n.triangles[0].Vertices[2] = 2;
    a.nodes.push_back(std::move(n));
    return a;
}

struct Emitted { std::string pack, rel, key; uint64_t size = 0, digest = 0; int64_t mtime = 0; std::vector<uint8_t> blob;
                PackItem item() const { return {std::stoull(key, nullptr, 16), blob, size, digest, mtime}; } };
Emitted emitOne(const fs::path& emitDir) {
    std::ifstream tsv(emitDir / "index.tsv");
    Emitted e;
    std::string line;
    REQUIRE(std::getline(tsv, line));
    std::istringstream row(line);
    std::string size, digest, mtime;
    std::getline(row, e.pack, '\t'); std::getline(row, e.rel, '\t'); std::getline(row, e.key, '\t'); std::getline(row, size, '\t'); std::getline(row, digest, '\t');
    std::getline(row, mtime, '\t');
    e.size = std::stoull(size); e.digest = std::stoull(digest); e.mtime = std::stoll(mtime);
    std::ifstream bin(emitDir / (e.key + ".bin"), std::ios::binary);
    e.blob.assign(std::istreambuf_iterator<char>(bin), {});
    return e;
}
}  // namespace

TEST_CASE("precook: an emitted blob packed into mods/<id>/precooked.mc2pc loads without a cook and is rejected when stale") {
    Scratch s;
    const std::string source = "mods/pk/data/x.tgl";
    writeText(source, "abc");
    setPrecookEmitDir((s.dir / "emit").string());
    Asset original = sample();
    REQUIRE(cook(original, source));
    setPrecookEmitDir("");
    const auto e = emitOne(s.dir / "emit");
    CHECK(e.pack == "mods/pk/precooked.mc2pc");
    CHECK(e.rel == "data/x.tgl");
    CHECK(e.size == 3);
    REQUIRE(!e.blob.empty());
    CHECK(e.mtime == mtimeOf(source));
    writeBytes(e.pack, packBytes({e.item()}));

    SUBCASE("another mod with the same relative source and settings cannot overwrite this blob") {
        fs::create_directories("mods/other/data");
        writeText("mods/other/data/x.tgl", "xyz");
        auto other = sample();
        other.nodes[0].vertices[2].position.x += 1;
        setPrecookEmitDir((s.dir / "emit").string());
        REQUIRE(cook(other, "mods/other/data/x.tgl"));
        setPrecookEmitDir("");
        CHECK(emitOne(s.dir / "emit").blob == e.blob);
    }
    SUBCASE("hit: decoded asset equals the cooked one and cook() skips it") {
        Asset loaded;
        loaded.parameters = "axis:2";
        REQUIRE(loadCached(loaded, source));
        CHECK(loaded.precooked);
        REQUIRE(loaded.nodes.size() == 1);
        CHECK(loaded.nodes[0].vertices.size() == 3);
        CHECK(loaded.nodes[0].vertices[2].position == original.nodes[0].vertices[2].position);
        CHECK(loaded.materials[0].textureName == "tex");
        CHECK(cook(loaded, source));
    }
    SUBCASE("other cook parameters are a miss") {
        Asset other;
        other.parameters = "axis:3";
        CHECK_FALSE(loadCached(other, source));
    }
    SUBCASE("the source changed size since packing: miss") {
        writeText(source, "abcd");
        Asset loaded;
        loaded.parameters = "axis:2";
        CHECK_FALSE(loadCached(loaded, source));
    }
    SUBCASE("a same-size edit with a new mtime is a miss (the packed digest no longer matches)") {
        writeText(source, "abd");
        fs::last_write_time(source, fs::last_write_time(source) + std::chrono::seconds(2));
        Asset loaded;
        loaded.parameters = "axis:2";
        CHECK_FALSE(loadCached(loaded, source));
    }
    SUBCASE("the same bytes with a new mtime (re-extracted install) still hit, by digest") {
        writeText(source, "abc");
        fs::last_write_time(source, fs::last_write_time(source) + std::chrono::seconds(2));
        Asset loaded;
        loaded.parameters = "axis:2";
        REQUIRE(loadCached(loaded, source));
        CHECK(loaded.precooked);
    }
    SUBCASE("a pack from another cooker version is ignored whole") {
        writeBytes(e.pack, packBytes({e.item()}, 2, cookerVersion + 1));
        precookForgetPacksForTest();
        Asset loaded;
        loaded.parameters = "axis:2";
        // The user cache cook() filled above may still serve it (the fallback): the pack must never be the source.
        if (loadCached(loaded, source)) CHECK_FALSE(loaded.precooked);
    }
    SUBCASE("an old uncompressed v1 pack, or a codec this build does not know, is ignored whole") {
        writeBytes(e.pack, packBytes({e.item()}, 1));
        precookForgetPacksForTest();
        Asset loaded;
        loaded.parameters = "axis:2";
        // The user cache cook() filled above may still serve it (the fallback): the pack must never be the source.
        if (loadCached(loaded, source)) CHECK_FALSE(loaded.precooked);
        writeBytes(e.pack, packBytes({e.item()}, 2, cookerVersion, 9));
        precookForgetPacksForTest();
        Asset other;
        other.parameters = "axis:2";
        if (loadCached(other, source)) CHECK_FALSE(other.precooked);
    }
    SUBCASE("a damaged compressed frame falls back") {
        auto bytes = packBytes({e.item()});
        bytes[bytes.size() - 5] ^= 0x55;
        writeBytes(e.pack, bytes);
        precookForgetPacksForTest();
        Asset loaded;
        loaded.parameters = "axis:2";
        if (loadCached(loaded, source)) CHECK_FALSE(loaded.precooked);
    }
    SUBCASE("a damaged blob fails its own hash and falls back") {
        auto damaged = e.blob;
        damaged[damaged.size() / 2] ^= 0x55;
        auto item = e.item();
        item.blob = damaged;
        writeBytes(e.pack, packBytes({item}));
        precookForgetPacksForTest();
        Asset loaded;
        loaded.parameters = "axis:2";
        // The user cache cook() filled above still serves it: the point is the pack never yields the damaged payload.
        if (loadCached(loaded, source)) CHECK_FALSE(loaded.precooked);
    }
    SUBCASE("emit mode never hits, so a rebuild cooks everything") {
        setPrecookEmitDir((s.dir / "emit2").string());
        Asset loaded;
        loaded.parameters = "axis:2";
        CHECK_FALSE(loadCached(loaded, source));
    }
}

TEST_CASE("precook: pack file validation") {
    Scratch s;
    const std::vector<uint8_t> blob{1, 2, 3, 4, 5, 6, 7, 8};
    SUBCASE("lookup by key; the size check applies only when both sizes are known") {
        const std::string rel = "data/x.tgl";
        const uint64_t key = fastHash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(rel.data()), rel.size()), precookParamHash(sample()));
        writeBytes("p.mc2pc", packBytes({{key, blob, 10, 0, 5}}));
        const auto hit = precookRead("p.mc2pc", rel, precookParamHash(sample()), {10, 5, ""});
        REQUIRE(hit.has_value());
        CHECK(*hit == blob);
        CHECK(precookRead("p.mc2pc", rel, precookParamHash(sample()), {}).has_value());
        CHECK_FALSE(precookRead("p.mc2pc", rel, precookParamHash(sample()), {11, 5, ""}).has_value());
        CHECK_FALSE(precookRead("p.mc2pc", "data/y.tgl", precookParamHash(sample()), {10, 5, ""}).has_value());
    }
    // The queries below use the entry's REAL key, so only a whole-pack rejection can turn the hit into a miss.
    const std::string rel = "data/x.tgl";
    const uint64_t realKey = fastHash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(rel.data()), rel.size()), precookParamHash(sample()));
    SUBCASE("unsorted index rejects the pack") {
        writeBytes("p.mc2pc", packBytes({{realKey - 1, blob}, {realKey, blob}}));
        REQUIRE(precookRead("p.mc2pc", rel, precookParamHash(sample()), {}).has_value());   // the same entries sorted: a hit
        precookForgetPacksForTest();
        writeBytes("p.mc2pc", packBytes({{realKey, blob}, {realKey - 1, blob}}));
        CHECK_FALSE(precookRead("p.mc2pc", rel, precookParamHash(sample()), {}).has_value());
    }
    SUBCASE("truncated pack rejects") {
        auto bytes = packBytes({{realKey, blob}});
        writeBytes("p.mc2pc", bytes);
        REQUIRE(precookRead("p.mc2pc", rel, precookParamHash(sample()), {}).has_value());   // intact: a hit
        precookForgetPacksForTest();
        bytes.resize(bytes.size() - 4);
        writeBytes("p.mc2pc", bytes);
        CHECK_FALSE(precookRead("p.mc2pc", rel, precookParamHash(sample()), {}).has_value());
    }
    SUBCASE("an entry whose rawSize disagrees with its zstd frame is a miss, not an allocation of the claimed size") {
        writeBytes("p.mc2pc", packBytes({{realKey, blob, 0, 0, 0, (1ull << 30)}}));
        CHECK_FALSE(precookRead("p.mc2pc", rel, precookParamHash(sample()), {}).has_value());
    }
    SUBCASE("missing pack is a miss") {
        CHECK_FALSE(precookRead("nope.mc2pc", "data/x.tgl", 1, {}).has_value());
    }
}

TEST_CASE("precook: a pack that lists its sources serves them with the raw source absent (PRECOOK-02)") {
    Scratch s;
    const std::string source = "mods/pk/data/x.glb";
    writeText(source, "abc");
    setPrecookEmitDir((s.dir / "emit").string());
    Asset original = sample();
    REQUIRE(cook(original, source));
    setPrecookEmitDir("");
    const auto e = emitOne(s.dir / "emit");
    writeBytes(e.pack, packBytes({e.item()}, 2, cookerVersion, 1, {e.rel}));

    SUBCASE("source present: still stamped and served") {
        Asset loaded;
        loaded.parameters = "axis:2";
        REQUIRE(loadCached(loaded, source));
        CHECK(loaded.precooked);
    }
    SUBCASE("source deleted: probe says it exists, load comes from the pack") {
        fs::remove(source);
        CHECK(precookHasSource(source));
        CHECK(precookHasSource("mods\\pk\\data\\X.GLB"));
        CHECK_FALSE(precookHasSource("mods/pk/data/other.glb"));
        CHECK_FALSE(precookHasSource("mods/nopack/data/x.glb"));
        CHECK(fileExists(source.c_str()));   // the probe every importer caller makes (msl_load) answers from the pack
        CHECK_FALSE(fileExists("mods/pk/data/other.glb"));
        Asset loaded;
        loaded.parameters = "axis:2";
        REQUIRE(loadCached(loaded, source));
        CHECK(loaded.precooked);
        CHECK(loaded.nodes[0].vertices.size() == 3);
        Asset other;
        other.parameters = "axis:3";
        CHECK_FALSE(loadCached(other, source));
    }
    SUBCASE("a raw mod source that was edited after packing is still a miss (stale protection is kept)") {
        writeText(source, "abcd");
        Asset loaded;
        loaded.parameters = "axis:2";
        CHECK_FALSE(loadCached(loaded, source));
    }
    SUBCASE("a pack without a names trailer lists nothing") {
        writeBytes(e.pack, packBytes({e.item()}));
        precookForgetPacksForTest();
        fs::remove(source);
        CHECK_FALSE(precookHasSource(source));
    }
}

TEST_CASE("precook: base-pack source-free load and probe") {
    Scratch s;
    fs::create_directories("data/tgl");
    const std::string source = "data/tgl/b.glb";
    writeText(source, "xyz");
    mc2::vfs::invalidate();   // the loose mount must see the file the cook emits under
    setPrecookEmitDir((s.dir / "emit").string());
    Asset original = sample();
    original.parameters = "axis:2";
    REQUIRE(cook(original, source));
    setPrecookEmitDir("");
    const auto e = emitOne(s.dir / "emit");
    REQUIRE(e.pack == "precooked.mc2pc");
    writeBytes("precooked.mc2pc", packBytes({e.item()}, 2, cookerVersion, 1, {e.rel}));
    fs::remove(source);
    mc2::vfs::invalidate();
    CHECK(precookHasSource(source));
    Asset loaded;
    loaded.parameters = "axis:2";
    REQUIRE(loadCached(loaded, source));
    CHECK(loaded.precooked);
}
