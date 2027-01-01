// Platform/DataPath: the case-insensitive resolver, its per-directory cache, OpenData, and the stock-file check.
#include "doctest.h"
#include "Platform/DataPath.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using mc2::platform::CaseIndex;

namespace {
struct TempTree {
    fs::path root;
    explicit TempTree(const char* tag)
    {
        static int serial = 0;
        root = fs::temp_directory_path() / (std::string("mc2-datapath-") + tag + std::to_string(++serial));
        fs::remove_all(root);
        fs::create_directories(root);
        root = fs::canonical(root);   // on-disk spelling: the index returns it, and a service temp dir differs in case (C:\WINDOWS vs C:\Windows)
    }
    ~TempTree() { std::error_code ec; fs::remove_all(root, ec); }
    void File(const char* rel, const char* text = "x") const
    {
        fs::create_directories((root / rel).parent_path());
        std::ofstream(root / rel, std::ios::binary) << text;
    }
};
} // namespace

TEST_CASE("data_path/index resolves a re-cased path to the on-disk spelling")
{
    TempTree t("recase");
    t.File("Data/Missions/MC2_01.FIT");
    CaseIndex index;
    const fs::path got = index.Resolve((t.root / "data/missions/mc2_01.fit").generic_string());
    CHECK(got.filename().string() == "MC2_01.FIT");
    CHECK(got.parent_path().filename().string() == "Missions");
    CHECK(got.parent_path().parent_path().filename().string() == "Data");
    CHECK(index.Resolve((t.root / "Data\\Missions\\mc2_01.fit").string()) == got.string());
}

TEST_CASE("data_path/index keeps unmatched components and exact matches")
{
    TempTree t("keep");
    t.File("Data/a.txt");
    CaseIndex index;
    const fs::path got = index.Resolve((t.root / "data/NewDir/New.txt").generic_string());
    CHECK(got.parent_path().parent_path().filename().string() == "Data");
    CHECK(got.parent_path().filename().string() == "NewDir");
    CHECK(got.filename().string() == "New.txt");
    CHECK(fs::path(index.Resolve((t.root / "Data/a.txt").generic_string())) == t.root / "Data/a.txt");
}

TEST_CASE("data_path/index lists each directory once, not per lookup")
{
    TempTree t("cache");
    t.File("Data/One.txt");
    t.File("Data/Two.txt");
    CaseIndex index(std::chrono::milliseconds(0)); // no settle window: only a changed directory is re-listed
    index.Resolve((t.root / "data/one.txt").generic_string());
    const std::size_t first = index.Scans();
    for (int i = 0; i < 50; ++i) {
        index.Resolve((t.root / "DATA/ONE.TXT").generic_string());
        index.Resolve((t.root / "data/two.txt").generic_string());
    }
    CHECK(index.Scans() == first);
    // A name that does not exist does not re-list an unchanged directory.
    index.Resolve((t.root / "data/missing.txt").generic_string());
    CHECK(index.Scans() == first);
}

TEST_CASE("data_path/index re-lists a directory after it changes")
{
    TempTree t("change");
    t.File("Data/Old.txt");
    CaseIndex index;
    index.Resolve((t.root / "data/old.txt").generic_string());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    t.File("Data/Later.TXT");
    const fs::path got = index.Resolve((t.root / "data/later.txt").generic_string());
    CHECK(got.filename().string() == "Later.TXT");
}

#ifndef _WIN32
TEST_CASE("data_path/index never guesses between case aliases")
{
    TempTree t("alias");
    t.File("Data/Foo.txt", "upper");
    t.File("Data/foo.txt", "lower");
    CaseIndex index;
    if (fs::exists(t.root / "Data/FOO.TXT")) {
        // a disk that ignores case (macOS default) holds one file, not two: the listing names it, whatever the spelling asked
        const fs::path only = index.Resolve((t.root / "Data/FOO.txt").generic_string());
        CHECK(fs::equivalent(only, t.root / "Data/foo.txt"));
        CHECK(fs::path(only).filename() == "Foo.txt");
        return;
    }
    CHECK(index.Resolve((t.root / "Data/FOO.txt").generic_string()) == (t.root / "Data/FOO.txt").generic_string());
    CHECK(fs::path(index.Resolve((t.root / "data/Foo.txt").generic_string())).filename() == "Foo.txt");
}

TEST_CASE("data_path/index keeps the exact spelling of an alias added after the listing was cached")
{
    TempTree t("alias_late");
    t.File("Data/bar.txt", "lower");
    fs::create_directories(t.root / "Data/sub");
    if (fs::exists(t.root / "Data/BAR.TXT")) return;   // a disk that ignores case cannot hold aliases
    CaseIndex index{std::chrono::milliseconds(0)};
    const auto at = [&](const char* rel) { return (t.root / rel).generic_string(); };
    CHECK(index.Resolve(at("Data/bar.txt")) == at("Data/bar.txt"));   // caches the Data listing with one name
    CHECK(index.Resolve(at("Data/sub/n.txt")) == at("Data/sub/n.txt"));
    t.File("Data/Bar.txt", "upper");                                  // the alias arrives, the cached listing is stale
    fs::create_directories(t.root / "Data/Sub");
    CHECK(index.Resolve(at("Data/Bar.txt")) == at("Data/Bar.txt"));
    CHECK(index.Resolve(at("Data/bar.txt")) == at("Data/bar.txt"));
    CHECK(index.Resolve(at("Data/Sub/n.txt")) == at("Data/Sub/n.txt"));   // a new child goes to the directory asked for
    CHECK(index.Resolve(at("Data/sub/n.txt")) == at("Data/sub/n.txt"));
}
#endif

TEST_CASE("data_path/miss index: absent name, casing, added file and absent folder")
{
    TempTree t("miss");
    t.File("Data/Present.TXT");
    CaseIndex index;
    const fs::path data = t.root / "Data";
    CHECK(index.SurelyAbsent((data / "missing.txt").generic_string()));
    CHECK_FALSE(index.SurelyAbsent((data / "present.txt").generic_string()));
    CHECK_FALSE(index.SurelyAbsent((data / "PRESENT.TXT").generic_string()));
    t.File("Data/Later.txt");
    CHECK_FALSE(index.SurelyAbsent((data / "later.txt").generic_string()));
    CHECK(index.SurelyAbsent((t.root / "New/Folder.txt").generic_string()));
    t.File("New/Folder.txt");
    CHECK_FALSE(index.SurelyAbsent((t.root / "New/folder.txt").generic_string()));
    t.File("Data/Other.txt");
    t.File("Data/Written.txt");
    index.NoteFileAdded((data / "Written.txt").generic_string());
    CHECK_FALSE(index.SurelyAbsent((data / "written.txt").generic_string()));
    CHECK_FALSE(index.SurelyAbsent((data / "other.txt").generic_string()));
    CHECK_FALSE(index.SurelyAbsent((data / "\xC3\x84.tga").generic_string()));
    // A non-ASCII entry (long s folds to S under Wine) makes the whole folder unprovable; settle 0 so the listing is always fresh.
    TempTree u("miss_u8");
    u.File("Data/a.txt");
    { std::ofstream(u.root / fs::u8path("Data/\xC5\xBF.tga"), std::ios::binary) << "x"; }
    CaseIndex fresh{std::chrono::milliseconds(0)};
    CHECK_FALSE(fresh.SurelyAbsent((u.root / "Data/S.tga").generic_string()));
    // A write notification must not hide a file somebody else added before it.
    TempTree w("miss_note");
    w.File("Data/b.txt");
    CaseIndex settled{std::chrono::milliseconds(0)};
    CHECK(settled.SurelyAbsent((w.root / "Data/zz.txt").generic_string()));
    w.File("Data/c.txt");
    w.File("Data/d.txt");
    settled.NoteFileAdded((w.root / "Data/d.txt").generic_string());
    CHECK_FALSE(settled.SurelyAbsent((w.root / "Data/c.txt").generic_string()));
}

TEST_CASE("data_path/OpenData reads a re-cased file and passes write modes through")
{
    TempTree t("open");
    t.File("Data/Info.TXT", "hello");
    const std::string asked = (t.root / "data/info.txt").generic_string();
    std::FILE* f = mc2::platform::OpenData(asked.c_str(), "rb");
    REQUIRE(f != nullptr);
    char buffer[8] = {};
    CHECK(std::fread(buffer, 1, 5, f) == 5);
    std::fclose(f);
    CHECK(std::string(buffer) == "hello");
    std::ifstream stream = mc2::platform::OpenDataStream(asked, std::ios::binary);
    CHECK(stream.is_open());
    CHECK(mc2::platform::OpenData((t.root / "data/none.txt").generic_string().c_str(), "rb") == nullptr);
}

TEST_CASE("data_path/stock check: paks present, FSTs present, or neither")
{
    TempTree t("stock");
    const auto empty = mc2::platform::MissingStockFiles(t.root);
    CHECK(empty.size() == 3); // system.cfg, the stock content, data/tgl/128
    const std::string message = mc2::platform::StockMissingMessage(t.root, empty);
    CHECK(message.find("system.cfg") != std::string::npos);
    CHECK(message.find("stock.mc2pak") != std::string::npos);
    CHECK(message.find("tgl.fst") != std::string::npos);
    CHECK(message.find(t.root.string()) != std::string::npos);
    CHECK(message.find("paks/sound.mc2pak (in mc2-base-pt1.zip)") != std::string::npos); // every absent base archive, with its zip
    CHECK(message.find("paks/loose.mc2pak (in mc2-base-pt1.zip)") != std::string::npos);

    // The release layout: engine config, both paks, no FST at all. Re-cased names must be found too.
    TempTree paks("stockpaks");
    paks.File("SYSTEM.CFG");
    paks.File("Paks/Stock.MC2PAK");
    paks.File("Paks/Loose.MC2PAK");
    const auto noSound = mc2::platform::MissingStockFiles(paks.root); // only the sound archive is absent: still reported
    REQUIRE(noSound.size() == 1);
    CHECK(noSound[0].find("sound.mc2pak") != std::string::npos);
    paks.File("Paks/Sound.MC2PAK");
    CHECK(mc2::platform::MissingStockFiles(paks.root).empty());
    TempTree looseSound("stocklooseSound"); // a packaged install with loose data/sound needs no sound archive
    looseSound.File("system.cfg");
    looseSound.File("paks/stock.mc2pak");
    looseSound.File("paks/loose.mc2pak");
    looseSound.File("Data/Sound/a.wav");
    CHECK(mc2::platform::MissingStockFiles(looseSound.root).empty());

    // A classic install: every FST plus loose tgl textures, no pak.
    TempTree fst("stockfst");
    for (const char* name : {"SYSTEM.CFG", "Mission.FST", "TGL.fst", "Textures.fst", "misc.FST", "Effect.fst", "INSIGNIA.FST"})
        fst.File(name);
    CHECK(mc2::platform::MissingStockFiles(fst.root).size() == 1); // tgl/128 still absent
    fst.File("Data/TGL/128/a.tga");
    CHECK(mc2::platform::MissingStockFiles(fst.root).empty());

    // Five of six FSTs and no pak is still a broken install.
    TempTree partial("stockpartial");
    for (const char* name : {"system.cfg", "mission.fst", "tgl.fst", "textures.fst", "misc.fst", "effect.fst"}) partial.File(name);
    partial.File("data/tgl/128/a.tga");
    CHECK(mc2::platform::MissingStockFiles(partial.root).size() == 1);
}

TEST_CASE("data_path/stock message: an update zip alone or base part 1 alone names the base zips and the folder searched")
{
    TempTree update("stockupdate"); // what mc2-update-*.zip carries: exes, shaders, no stock content
    for (const char* name : {"mc2.exe", "crashpad_handler.exe", "INSTALL.txt", "paks/extras.mc2pak"}) update.File(name);
    TempTree part1("stockpart1"); // base part 1 alone: the engine config, no second part
    part1.File("system.cfg");
    part1.File("paks/stock.mc2pak");
    for (const TempTree* t : {&update, &part1}) {
        const auto missing = mc2::platform::MissingStockFiles(t->root);
        REQUIRE(!missing.empty());
        const std::string message = mc2::platform::StockMissingMessage(t->root, missing);
        CHECK(message.find("mc2-base-pt1.zip") != std::string::npos);
        CHECK(message.find("mc2-base-pt2.zip") != std::string::npos);
        CHECK(message.find("Folder searched") != std::string::npos);
        CHECK(message.find("Start in") != std::string::npos);
        CHECK(message.find(t->root.string()) != std::string::npos);
    }
    CHECK(mc2::platform::MissingStockFiles(update.root).size() == 3);
    CHECK(mc2::platform::MissingStockFiles(part1.root).size() == 2); // data/tgl/128 or loose.mc2pak, and sound.mc2pak: the part-2 content
}
