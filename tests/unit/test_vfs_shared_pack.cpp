// Deploy content sharing (scripts/deploy_payload.py share_mod_content): a byte-identical file held by 2+ mods lives once in
// paks/shared-N.mc2pak and each holder lists the unit in mods/<id>/.release-shared. A mod mounts only the units it lists,
// so the resolved file set per mod is what its own loose tree gave, and the mod's own pack still resolves at its rank.
#include "doctest.h"
#include "pak_zip.h"
#include "vfs.h"
#include "file.h"
#include "paths.h"
#include "Gates/gate_name.h"
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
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

TEST_CASE("vfs/shared mod pack: an all-shared mod has no mod.mc2pak and still resolves its files") {
    Scratch s;
    pack("paks/shared-3.mc2pak", {{"data/art/t0.tga", "t0"}, {"data/art/t1.tga", "t1"}});
    save("mods/a/.release-shared", "shared-3\n");
    fs::create_directories("mods/a/data");
    s.activate("a");
    CHECK(read("data/art/t0.tga") == "t0");
    CHECK(read("data/art/t1.tga") == "t1");
}
