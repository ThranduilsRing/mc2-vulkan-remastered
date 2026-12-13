// EDITOR-PLAYTEST-1213 / 043-C4: playtesting a mission whose stem matches a stock mission must
// leave the stock file byte-identical (after the playtest ends) and never lose it mid-run.

#include "doctest.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "../../editor/PlaytestBridge.h"

namespace fs = std::filesystem;

namespace
{
std::string Slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
void Put(const fs::path& p, const std::string& s)
{
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << s;
}
struct TmpDir
{
    fs::path root;
    TmpDir()
    {
        root = fs::temp_directory_path() / "mc2_playtest_bridge_test";
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~TmpDir() { std::error_code ec; fs::remove_all(root, ec); }
};
}

TEST_CASE("playtest bridge: stock mission with the same stem survives byte-identical")
{
    TmpDir t;
    const std::string stock("STOCK\0PAK\xff", 10), mod("MOD-PAK-DIFFERENT");
    fs::path dst = t.root / "install/data/missions/mission01.pak";
    fs::path src = t.root / "mod/data/missions/mission01.pak";
    Put(dst, stock);
    Put(src, mod);

    std::vector<PlaytestBridge::Record> rec;
    std::string err;
    REQUIRE(PlaytestBridge::BridgeFile(src, dst, rec, err));
    CHECK(Slurp(dst) == mod);                       // game sees the playtest mission
    CHECK(Slurp(PlaytestBridge::BackupPathFor(dst)) == stock);   // stock kept aside

    PlaytestBridge::Restore(rec);
    CHECK(Slurp(dst) == stock);                     // byte-identical after the playtest
    CHECK_FALSE(fs::exists(PlaytestBridge::BackupPathFor(dst)));
    CHECK(rec.empty());
}

TEST_CASE("playtest bridge: a file it created is removed again")
{
    TmpDir t;
    fs::path dst = t.root / "install/data/missions/newmission.fit";
    fs::path src = t.root / "mod/newmission.fit";
    Put(src, "abc");
    fs::create_directories(dst.parent_path());
    std::vector<PlaytestBridge::Record> rec;
    std::string err;
    REQUIRE(PlaytestBridge::BridgeFile(src, dst, rec, err));
    CHECK(Slurp(dst) == "abc");
    PlaytestBridge::Restore(rec);
    CHECK_FALSE(fs::exists(dst));
}

TEST_CASE("playtest bridge: identical dst and same-file src are untouched")
{
    TmpDir t;
    fs::path dst = t.root / "m/x.pak";
    Put(dst, "same");
    std::vector<PlaytestBridge::Record> rec;
    std::string err;
    REQUIRE(PlaytestBridge::BridgeFile(dst, dst, rec, err));   // mission opened from the install
    Put(t.root / "o/x.pak", "same");
    REQUIRE(PlaytestBridge::BridgeFile(t.root / "o/x.pak", dst, rec, err));
    CHECK(rec.empty());
    CHECK(Slurp(dst) == "same");
}

TEST_CASE("playtest bridge: stale backup from a crashed run is recovered before the next bridge")
{
    TmpDir t;
    fs::path dst = t.root / "install/missions/m.pak";
    fs::path src = t.root / "mod/m.pak";
    Put(src, "MOD2");
    Put(dst, "LEFTOVER-PLAYTEST-COPY");
    Put(PlaytestBridge::BackupPathFor(dst), "STOCK");   // editor died mid-playtest

    std::vector<PlaytestBridge::Record> rec;
    std::string err;
    REQUIRE(PlaytestBridge::BridgeFile(src, dst, rec, err));
    PlaytestBridge::Restore(rec);
    CHECK(Slurp(dst) == "STOCK");                       // the real stock file, not the stale copy
}
