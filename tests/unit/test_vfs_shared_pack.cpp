// Deploy content sharing (scripts/deploy_payload.py share_mod_content): a byte-identical file held by 2+ mods lives once in
// paks/shared-N.mc2pak and each holder lists the unit in mods/<id>/.release-shared. A mod mounts only the units it lists,
// so the resolved file set per mod is what its own loose tree gave, and the mod's own pack still resolves at its rank.
#include "doctest.h"
#include "pak_zip.h"
#include "fast_hash.h"
#include "vfs.h"
#include "file.h"
#include "paths.h"
#include "Gates/gate_name.h"
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <tuple>
#include <vector>
#ifdef _WIN32
#include <process.h>
#define SHARED_TEST_PID _getpid()
#else
#include <unistd.h>
#define SHARED_TEST_PID getpid()
#endif

namespace fs = std::filesystem;
namespace {
using Bytes = std::vector<uint8_t>;

void save(const fs::path& p, const std::string& text) {
    if (!p.parent_path().empty()) fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary); REQUIRE(f.good());
    f << text;
}

void pack(const char* file, std::initializer_list<std::pair<const char*, const char*>> members) {
    std::string error;
    mc2::vfs::PakWriter writer(file, {{"unit", "0000000000000000", 0, 0}});
    for (const auto& [key, text] : members) REQUIRE(writer.add(key, "unit", Bytes(text, text + std::strlen(text)), &error));
    REQUIRE(writer.finish(&error));
}

bool readable(const char* k) { File f; return f.open(k) == NO_ERR; }
std::string read(const char* k) {
    File f; REQUIRE(f.open(k) == NO_ERR);
    std::string out(f.fileSize(), '\0');
    CHECK(f.read(reinterpret_cast<MemoryPtr>(out.data()), static_cast<long>(out.size())) == static_cast<long>(out.size()));
    return out;
}

struct Scratch {
    fs::path old = fs::current_path();
    fs::path root = fs::temp_directory_path() / ("mc2shared-unit-" + std::to_string(SHARED_TEST_PID) + "-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { fs::create_directories(root / "paks"); fs::current_path(root); }
    ~Scratch() {
        _putenv_s(mc2::gate::name<"MC2_ACTIVE_MOD">(), "");
        _putenv_s(mc2::gate::name<"MC2_MOD_DEPS">(), "");
        InitModSearchPaths("mods");
        fs::current_path(old);
        mc2::vfs::rebuild();
        std::error_code ec; fs::remove_all(root, ec);
    }
    void activate(const char* mod) {
        _putenv_s(mc2::gate::name<"MC2_ACTIVE_MOD">(), mod);
        InitModSearchPaths("mods");
        mc2::vfs::rebuild();
    }
};
}

TEST_CASE("vfs/shared mod pack: a mod mounts only the units it lists, beside its own mod.mc2pak") {
    Scratch s;
    // common.tga (a, b), abc.tga (a, b, c): one unit per exact holder set; clash.tga differs per mod and stays in mod.mc2pak.
    pack("paks/shared-1.mc2pak", {{"data/art/common.tga", "common"}});
    pack("paks/shared-2.mc2pak", {{"data/art/abc.tga", "abc"}});
    save("mods/a/.release-shared", "shared-1\nshared-2\n");
    save("mods/b/.release-shared", "shared-1\nshared-2\n");
    save("mods/c/.release-shared", "shared-2\n");
    for (const char* id : {"a", "b", "c"}) fs::create_directories(fs::path("mods") / id / "data");
    pack("mods/a/mod.mc2pak", {{"data/art/clash.tga", "A"}, {"data/art/only_a.tga", "only-a"}});
    pack("mods/b/mod.mc2pak", {{"data/art/clash.tga", "B"}});
    pack("mods/c/mod.mc2pak", {{"data/art/clash.tga", "C"}});

    s.activate("a");
    CHECK(read("data/art/common.tga") == "common");
    CHECK(read("data/art/abc.tga") == "abc");
    CHECK(read("data/art/clash.tga") == "A");
    CHECK(read("data/art/only_a.tga") == "only-a");
    s.activate("b");
    CHECK(read("data/art/common.tga") == "common");
    CHECK(read("data/art/clash.tga") == "B");
    CHECK(!readable("data/art/only_a.tga"));
    s.activate("c");
    CHECK(read("data/art/abc.tga") == "abc");
    CHECK(read("data/art/clash.tga") == "C");
    CHECK(!readable("data/art/common.tga"));  // c never held common.tga: shared-1 is not mounted for it
}

TEST_CASE("sound bank sources follow the readable archive across a mod switch") {
    Scratch s;
    for (const char* id : {"a", "b", "c"}) fs::create_directories(fs::path("mods") / id / "data");
    pack("mods/a/mod.mc2pak", {{"data/sound/sound.snd", "A"}, {"data/sound/betty.pak", "A"}});
    pack("mods/b/mod.mc2pak", {{"data/sound/sound.snd", "B"}});   // the same member name in another archive
    auto where = [](const char* key) {
        std::string archive, member;
        const bool present = mc2::vfs::probeSource(key, archive, member);
        return std::make_tuple(present, archive, member);
    };
    s.activate("a");
    const auto a = where("data/sound/sound.snd");
    CHECK(std::get<0>(a));
    CHECK(std::get<2>(a) == "data/sound/sound.snd");
    CHECK(where("data/sound/sound.snd") == a);   // unchanged source: equal
    CHECK(std::get<0>(where("data/sound/betty.pak")));
    s.activate("b");
    const auto b = where("data/sound/sound.snd");
    CHECK(std::get<0>(b));
    CHECK(b != a);                               // same member, another archive
    CHECK(!std::get<0>(where("data/sound/betty.pak")));   // a genuine miss is its own value
    s.activate("a");
    CHECK(where("data/sound/sound.snd") == a);   // the reverse switch
}

TEST_CASE("sound bank sources: a damaged packed member is a miss on first encounter, before any read rejected it") {
    Scratch s;
    fs::create_directories("mods/a/data");
    std::string payload(3000, '\0');
    unsigned x = 12345;
    for (char& c : payload) { x = x * 1664525u + 1013904223u; c = static_cast<char>(1 + (x >> 24) % 250); }   // no NUL: pack() takes C strings   // incompressible: stored as is
    pack("mods/a/mod.mc2pak", {{"data/sound/sound.snd", payload.c_str()}});
    std::string bytes;
    { std::ifstream in("mods/a/mod.mc2pak", std::ios::binary); bytes.assign(std::istreambuf_iterator<char>(in), {}); }
    const auto at = bytes.find(payload.substr(100, 32));
    REQUIRE(at != std::string::npos);
    bytes[at + 5] ^= 0x5a;
    save("mods/a/mod.mc2pak", bytes);
    s.activate("a");
    std::string archive, member;
    CHECK(!mc2::vfs::probeSource("data/sound/sound.snd", archive, member));
}

TEST_CASE("vfs/shared mod pack: an all-shared mod has no mod.mc2pak and still resolves its files") {
    Scratch s;
    pack("paks/shared-3.mc2pak", {{"data/art/t0.tga", "t0"}, {"data/art/t1.tga", "t1"}});
    save("mods/a/.release-shared", "shared-3\n");
    fs::create_directories("mods/a/data");
    s.activate("a");
    CHECK(read("data/art/t0.tga") == "t0");
    CHECK(read("data/art/t1.tga") == "t1");
}

TEST_CASE("vfs/content digest: a corrupt packed member is digested from the bytes actually served, not memoised under the pack") {
    Scratch s;
    const std::string payload = "PACKED-MEMBER-PAYLOAD-0123456789-0123456789-0123456789";
    pack("mods/a/mod.mc2pak", {{"data/art/dig.tga", payload.c_str()}});
    {
        uint64_t at = 0;
        {
            mc2::vfs::PakZip zip("mods/a/mod.mc2pak");
            REQUIRE(zip.valid());
            const auto* e = zip.find("data/art/dig.tga");
            REQUIRE(e != nullptr);
            at = e->offset + 30 + e->nameLen + 8;   // inside the member's stored/compressed data, past its local header
        }
        std::fstream f("mods/a/mod.mc2pak", std::ios::in | std::ios::out | std::ios::binary);
        REQUIRE(f.good());
        f.seekg(static_cast<std::streamoff>(at)); const int old = f.get();
        f.clear(); f.seekp(static_cast<std::streamoff>(at)); f.put(static_cast<char>(old ^ 0x5A));
    }
    save("data/art/dig.tga", "FALLBACK-A");
    s.activate("a");
    auto digestOf = [](const std::string& b) { return mc2::content::fastHash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(b.data()), b.size())); };
    // No read first: a read flags the member corrupt and the resolver then skips the pack, hiding the stale memo.
    CHECK(mc2::vfs::contentDigest("data/art/dig.tga") == digestOf("FALLBACK-A"));
    save("data/art/dig.tga", "FALLBACK-B-longer");   // the pack is unchanged: its stamp cannot be the cache key for these bytes
    mc2::vfs::flushContentDigests();                  // persist the memo, then reopen the pack: a new session (corrupt flag gone, memo kept)
    mc2::vfs::rebuild();
    CHECK(mc2::vfs::contentDigest("data/art/dig.tga") == digestOf("FALLBACK-B-longer"));
    CHECK(read("data/art/dig.tga") == "FALLBACK-B-longer");
}

TEST_CASE("vfs/mod index cache: the reader finds the cache of a non-ASCII mod folder and leaves it replaceable") {
    Scratch s;
    const std::string id = "m\xC3\xA4\xC3\xB6";   // UTF-8: the writer and the reader must address the same native file
    fs::create_directories(fs::u8path("mods/" + id + "/data/art"));
    save(fs::u8path("mods/" + id + "/data/art/t0.tga"), "t0");
    s.activate(id.c_str());
    const fs::path cache = fs::u8path("mods/" + id + "/.modindex-cache");
    REQUIRE(fs::exists(cache));

    // An entry only the file holds: resolving it proves the next load took the cache instead of walking the tree.
    std::string text;
    { std::ifstream in(cache, std::ios::binary); text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }
    const size_t countAt = text.find("\ncount ");
    REQUIRE(countAt != std::string::npos);
    const size_t rowsAt = text.find('\n', countAt + 1) + 1;
    const size_t firstTab = text.find('\t', rowsAt);
    const size_t secondTab = text.find('\t', firstTab + 1);
    const std::string path = text.substr(firstTab + 1, secondTab - firstTab - 1);
    const int count = std::atoi(text.c_str() + countAt + 7);
    text.replace(countAt + 7, text.find('\n', countAt + 1) - countAt - 7, std::to_string(count + 1));
    text += "data/art/cached_only.tga\t" + path + "\t" + id + "\n";
    { std::ofstream out(cache, std::ios::binary | std::ios::trunc); out << text; }

    std::ifstream held(cache, std::ios::binary);   // another reader is open while the cache is loaded
    s.activate(id.c_str());
    CHECK(read("data/art/cached_only.tga") == "t0");
}
