// Offline tests for the PURE mod-index cache
// signature kernel (mclib/mod_cache_sig.h): sig-line parse/format round-trip
// and the match rule. The FindFirstFile tree walk + cache read/write live in
// mclib/file.cpp (not built here).

#include "doctest.h"
#include "mod_cache_sig.h"
#include "compat_assets_cache.h"

#include <string>
#include <vector>

TEST_CASE("mod-cache-sig: parse/format round-trip") {
    ModCacheSignature sig;
    sig.fileCount = 42;
    sig.maxMtime  = 133456789012345678ULL;   // FILETIME-scale u64

    sig.treeHash = 17;
    char line[80];
    formatModCacheSigLine(sig, line, sizeof(line));
    CHECK(std::string(line) == "sig 42 133456789012345678 17");

    auto back = parseModCacheSigLine(line);
    REQUIRE(back);
    CHECK(back->fileCount == sig.fileCount);
    CHECK(back->maxMtime == sig.maxMtime);
    CHECK(modCacheSignatureMatches(sig, *back));

    // zero signature (empty mod tree) round-trips too
    ModCacheSignature zero;
    formatModCacheSigLine(zero, line, sizeof(line));
    CHECK(std::string(line) == "sig 0 0 0");
    back = parseModCacheSigLine(line);
    REQUIRE(back);
    CHECK(modCacheSignatureMatches(zero, *back));
}

TEST_CASE("mod-cache-sig: malformed lines are rejected (stale -> rebuild)") {
    CHECK(!parseModCacheSigLine(nullptr));
    CHECK(!parseModCacheSigLine(""));
    CHECK(!parseModCacheSigLine("sig"));            // no payload
    CHECK(!parseModCacheSigLine("sig "));           // empty payload
    CHECK(!parseModCacheSigLine("sig 42"));         // missing mtime
    CHECK(!parseModCacheSigLine("sig 42 "));        // empty mtime
    CHECK(!parseModCacheSigLine("sig x 5"));        // garbage count
    CHECK(!parseModCacheSigLine("sig 42 x"));       // garbage mtime
    CHECK(!parseModCacheSigLine("sig 42 5 extra")); // trailing junk
    CHECK(!parseModCacheSigLine("SIG 42 5"));       // wrong tag case
    CHECK(!parseModCacheSigLine("count 42"));       // v1 line shape
}

TEST_CASE("mod-cache-sig: match rule -- any component change invalidates") {
    ModCacheSignature a;
    a.fileCount = 10;
    a.maxMtime  = 1000;

    ModCacheSignature b = a;
    CHECK(modCacheSignatureMatches(a, b));

    b.fileCount = 11;                 // file added/removed
    CHECK(!modCacheSignatureMatches(a, b));

    b = a; ++b.treeHash;
    CHECK_FALSE(modCacheSignatureMatches(a, b));
    b = a; b.maxMtime = 1001;         // content edit / rename (dir mtime)
    CHECK(!modCacheSignatureMatches(a, b));

    b = a; b.fileCount = 11; b.maxMtime = 1001;
    CHECK(!modCacheSignatureMatches(a, b));
}

// The compat-assets scan result (mclib/compat_assets_cache.h): reused only for the same layers, in the same order, unchanged.
TEST_CASE("compat-assets cache: round-trip for the same layers") {
    const std::vector<CompatAssetsLayer> layers{{"compat-core", {18782, 1796442274411146000ULL}}, {"mco-compat", {900, 7}}};
    CompatAssets assets;
    assets.models = {"data/tgl/atlas.ini", "data/tgl/atlasleftarm.tgl", "data/tgl/atlas_walk.agl"};
    assets.textures = {"atlas01.tga", "atlas02.tga"};
    const auto text = formatCompatAssetsCache(layers, assets);
    const auto back = parseCompatAssetsCache(text, layers);
    REQUIRE(back.has_value());
    CHECK(back->models == assets.models);
    CHECK(back->textures == assets.textures);

    const auto empty = parseCompatAssetsCache(formatCompatAssetsCache(layers, {}), layers);
    REQUIRE(empty.has_value());
    CHECK(empty->models.empty());
    CHECK(empty->textures.empty());
}

TEST_CASE("compat-assets cache: any layer change, reorder or damage means a rescan") {
    const std::vector<CompatAssetsLayer> layers{{"compat-core", {10, 1000}}, {"mco-compat", {5, 900}}};
    CompatAssets assets;
    assets.models = {"data/tgl/atlas.ini"};
    assets.textures = {"atlas01.tga"};
    const auto text = formatCompatAssetsCache(layers, assets);

    auto changed = layers;
    changed[1].sig.maxMtime = 901;   // one file in the second layer edited
    CHECK_FALSE(parseCompatAssetsCache(text, changed));
    changed = layers;
    changed[0].sig.fileCount = 11;   // a file added to the first
    CHECK_FALSE(parseCompatAssetsCache(text, changed));
    CHECK_FALSE(parseCompatAssetsCache(text, {layers[1], layers[0]}));
    CHECK_FALSE(parseCompatAssetsCache(text, {layers[0]}));
    CHECK_FALSE(parseCompatAssetsCache(text, {layers[0], layers[1], {"mc2x-compat", {1, 1}}}));

    CHECK_FALSE(parseCompatAssetsCache("", layers));
    CHECK_FALSE(parseCompatAssetsCache("MC2COMPATASSETS 0\n" + text.substr(text.find('\n') + 1), layers));
    CHECK_FALSE(parseCompatAssetsCache(text.substr(0, text.size() - 5), layers));   // truncated mid-list
    CHECK_FALSE(parseCompatAssetsCache(text + "extra\n", layers));
    auto miscounted = text;
    miscounted.replace(miscounted.find("models 1"), 8, "models 2");
    CHECK_FALSE(parseCompatAssetsCache(miscounted, layers));
}

TEST_CASE("mod-cache-sig: count record must be complete and numeric") {
    CHECK(parseModCacheCountLine("count 12\n") == 12);
    CHECK(parseModCacheCountLine("count 0\r\n") == 0);
    CHECK_FALSE(parseModCacheCountLine("count "));          // torn right after the tag: was atoi("") == 0
    CHECK_FALSE(parseModCacheCountLine("count \n"));
    CHECK_FALSE(parseModCacheCountLine("count 12"));        // no newline: torn mid-number
    CHECK_FALSE(parseModCacheCountLine("count 1x\n"));
    CHECK_FALSE(parseModCacheCountLine("count -1\n"));
    CHECK_FALSE(parseModCacheCountLine("count 99999999999\n"));
}

TEST_CASE("mod-cache-sig: mods root separator fits the buffer") {
    CHECK(modsRootWithSeparator("A:/mods", 260) == "A:/mods/");
    CHECK(modsRootWithSeparator("A:/mods/", 260) == "A:/mods/");
    // MAX_PATH-1 bytes without a separator: '/' lands on the terminator slot and the NUL one past the array.
    CHECK_FALSE(modsRootWithSeparator(std::string(259, 'a'), 260));
    CHECK(modsRootWithSeparator(std::string(258, 'a'), 260).has_value());
}
