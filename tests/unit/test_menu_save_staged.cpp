// Campaign menu save sequence: a failure that only shows up at close (footer write / close latch) must not replace the old save (offline).
#include "doctest.h"
#include "../../code/menu_save.h"
#include "Platform/NativeFile.hpp"
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace {
namespace fs = std::filesystem;

std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream o; o << f.rdbuf(); return o.str(); }

// Stands in for FitIniFile: the footer is written at close, so a failure there is only visible through writeFailed() afterwards.
struct FakeFile {
    std::string path;
    bool failAtClose = false;
    bool failed = false;
    bool open = false;
    std::ofstream out;
    long createWithCase(const char* p) { path = p; out.open(p, std::ios::binary); open = out.is_open(); return open ? 0 : -1; }
    void close() { if (!open) return; out << "FOOTER"; out.close(); open = false; if (failAtClose) failed = true; }
    bool writeFailed() const { return failed; }
};

struct Fixture {
    fs::path dir = fs::temp_directory_path() / "mc2_menu_save_test";
    std::string target;
    int replaceCalls = 0;
    Fixture() {
        fs::remove_all(dir);
        fs::create_directories(dir);
        target = (dir / "campaign.fit").string();
        std::ofstream(target, std::ios::binary) << "PREVIOUS";
    }
    ~Fixture() { std::error_code ec; fs::remove_all(dir, ec); }

    bool run(bool failAtClose, long writeRc = 0) {
        FakeFile file;
        file.failAtClose = failAtClose;
        return mc2::saveLogisticsFile(target, file,
            [&](FakeFile& f) { f.out << "NEWDATA"; return writeRc; },
            [&](const std::string& from, const std::string& to) {
                ++replaceCalls;
                std::error_code ec; fs::rename(from, to, ec); return !ec; },
            [&](const std::string& s) { std::error_code ec; fs::remove(s, ec); });
    }
    bool scratchExists() const {
        for (const auto& file : fs::directory_iterator(dir)) if (file.path().extension() == ".tmp") return true;
        return false;
    }
};
}

TEST_CASE("Campaign save lookup preserves extension spelling and exact stem case") {
    const auto files = mc2::saveLeaves({"Commander.FIT", "Scout.FiT", "other.txt", "Alpha.FIT", "Alpha.fit"});
    CHECK(files.size() == 4);
    CHECK(mc2::saveLeaf(files, "Commander") == "Commander.FIT");
    CHECK(mc2::saveLeaf(files, "Scout") == "Scout.FiT");
    CHECK(mc2::saveLeaf(files, "Alpha") == "Alpha.fit");
    CHECK(mc2::saveLeaf(files, "alpha") == "alpha.fit");
    CHECK(mc2::saveLeaf(files, "New") == "New.fit");
}

TEST_CASE("MC1 checks the actual save even when the list omits it") {
    Fixture fx;
    using enum mc2::SaveDecision;
    const auto second = (fx.dir / "second.fit").string();
    CHECK(mc2::companySaveDecision(fx.target, {}) == ask);
    CHECK(mc2::companySaveDecision(fx.target, fx.target) == replace);
    CHECK(mc2::companySaveDecision(second, fx.target) == create);
    std::ofstream(second) << "ANOTHER";
    CHECK(mc2::companySaveDecision(second, fx.target) == ask);
    CHECK(mc2::companySaveDecision(fx.dir.string(), {}) == failed);
}

TEST_CASE("menu save: success replaces the target") {
    Fixture fx;
    CHECK(fx.run(false));
    CHECK(slurp(fx.target) == "NEWDATAFOOTER");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("menu save: an unlisted file or a file arriving after the probe is protected") {
    Fixture fx;
    const auto path = (fx.dir / mc2::saveFileName("Day.fit..fit. ")).string();
    REQUIRE(mc2::saveExists(path) == false);
    CHECK_FALSE(mc2::saveExists(fx.dir.string()).has_value());
    FakeFile file;
    const auto run = [&](bool confirmed) {
        return mc2::saveLogisticsFile(path, file, [&](FakeFile& f) {
            if (!confirmed) std::ofstream(path) << "LATE";
            f.out << "NEW";
            return 0L;
        }, [&](const auto& from, const auto& to) { return mc2::platform::ReplaceNativeFile(from, to, confirmed); },
        [](const auto& scratch) { fs::remove(scratch); });
    };
    CHECK_FALSE(run(false));
    CHECK(slurp(path) == "LATE");
    CHECK(mc2::saveExists(path) == true);
    CHECK(run(true));
    CHECK(slurp(path) == "NEWFOOTER");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("menu save: writers for one target have separate scratch files") {
    Fixture fx;
    FakeFile first;
    CHECK(mc2::saveLogisticsFile(fx.target, first, [&](FakeFile& f) {
        f.out << "FIRST";
        return 0L;
    }, [&](const auto& from, const auto& to) {
        CHECK_FALSE(fx.run(true));
        CHECK(slurp(from) == "FIRSTFOOTER");
        return mc2::platform::ReplaceNativeFile(from, to);
    }, [](const auto& scratch) { fs::remove(scratch); }));
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("menu save: a write failure keeps the previous save") {
    Fixture fx;
    CHECK_FALSE(fx.run(false, -1));
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("menu save: a failure latched at close keeps the previous save") {
    Fixture fx;
    CHECK_FALSE(fx.run(true));
    CHECK(fx.replaceCalls == 0);
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("save after a mission: a failed replace gives the menu's message and keeps the previous save") {
    Fixture fx;
    FakeFile file;
    std::string notice;
    const bool ok = mc2::saveAfterMission(fx.target, file, [](FakeFile& f) { f.out << "NEWDATA"; return 0L; },
        [&](const std::string&, const std::string&) { ++fx.replaceCalls; return false; },
        [](const std::string& s) { std::error_code ec; fs::remove(s, ec); }, notice);
    CHECK_FALSE(ok);
    CHECK(notice == "The game could not be saved. Any earlier save is unchanged.");
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("save after a mission: a good save leaves the notice empty") {
    Fixture fx;
    FakeFile file;
    std::string notice;
    CHECK(mc2::saveAfterMission(fx.target, file, [](FakeFile& f) { f.out << "NEWDATA"; return 0L; },
        [](const std::string& from, const std::string& to) { std::error_code ec; fs::rename(from, to, ec); return !ec; },
        [](const std::string& s) { std::error_code ec; fs::remove(s, ec); }, notice));
    CHECK(notice.empty());
    CHECK(slurp(fx.target) == "NEWDATAFOOTER");
}

TEST_CASE("autosave name: another campaign keeps the earlier campaign's file (1241)") {
    std::map<std::string, mc2::AutosaveOwner> disk;   // name -> who wrote it
    const auto name = [&](bool won, const char* campaign, const char* mod) {
        return mc2::autosaveName("Auto m1", won, campaign, mod, [&](const std::string& n) { return disk.count(n) ? disk[n] : mc2::AutosaveOwner{}; }).name;
    };
    CHECK(name(true, "data/campaign/campaign.fit", "-") == "Auto m1");   // no file yet
    disk["Auto m1"] = {"data/campaign/campaign.fit", "-", true};
    CHECK(name(true, "campaign.fit", "-") == "Auto m1_campaign");
    disk["Auto m1_campaign"] = {"campaign.fit", "-", true, true};
    CHECK(name(true, "campaign.fit", "-") == "Auto m1_campaign");
    disk["Auto m1"].marked = true;
    CHECK(name(true, "data/campaign/Campaign.fit", "-") == "Auto m1");   // the same campaign keeps its name
    CHECK(name(true, "data/campaign/Other.fit", "-") == "Auto m1_other");
    CHECK(name(true, "campaign.fit", "modx") == "Auto m1_modx_campaign");
    CHECK(name(false, "data/campaign/Other.fit", "-") == "Auto m1_retry");   // a loss has its own file, free here
    disk["Auto m1_modx_campaign"] = {"campaign.fit", "modx", true, true};
    CHECK(name(true, "campaign.fit", "modx") == "Auto m1_modx_campaign");   // its own suffixed file
    CHECK(name(true, "campaign.fit", "mody") == "Auto m1_mody_campaign");   // two mods never share a file
    disk["Auto m1"] = {"campaign.fit", "", true};   // an older save without ActiveMod: owner unknown, never replaced
    CHECK(name(true, "campaign.fit", "-") == "Auto m1_campaign");
    CHECK(name(true, "campaign.fit", "modz") == "Auto m1_modz_campaign");
    disk["Auto m1"] = {"", "", true};   // a file that cannot be read is not replaced either
    CHECK(name(true, "campaign.fit", "-") == "Auto m1_campaign");
    disk["Auto m1_x_stock_campaign"] = {"data/campaign/stock_campaign.fit", "x", true, true};   // a mod "x_stock" lands on the same name: counter
    CHECK(name(true, "campaign.fit", "x_stock") == "Auto m1_x_stock_campaign_2");
}

TEST_CASE("autosave name: two playthroughs of one campaign keep two files, one playthrough replaces its own (1789)") {
    std::map<std::string, mc2::AutosaveOwner> disk;
    const auto pick = [&](const char* playthrough) {
        return mc2::autosaveName("Auto m1", true, "data/campaign/campaign.fit", "-",
            [&](const std::string& n) { return disk.count(n) ? disk[n] : mc2::AutosaveOwner{}; }, playthrough);
    };
    disk["Auto m1"] = {"data/campaign/campaign.fit", "-", true, true, false, "aaaa"};
    const auto other = pick("bbbb");   // a second start of the same campaign
    CHECK(other.name == "Auto m1_campaign");
    CHECK_FALSE(other.overwrite);
    disk[other.name] = {"data/campaign/campaign.fit", "-", true, true, false, "bbbb"};
    const auto again = pick("bbbb");
    CHECK(again.name == "Auto m1_campaign");
    CHECK(again.overwrite);
    const auto first = pick("aaaa");
    CHECK(first.name == "Auto m1");
    CHECK(first.overwrite);
    CHECK(pick("").name == "Auto m1_campaign_2");   // a game from a save without the key owns neither

    disk.clear();
    disk["Auto m1"] = {"data/campaign/campaign.fit", "-", true, true};   // a save from before the key
    const auto old = pick("");
    CHECK(old.name == "Auto m1");   // empty equals empty: replaced as before
    CHECK(old.overwrite);
    CHECK(pick("cccc").name == "Auto m1_campaign");   // a new start leaves it alone
}

TEST_CASE("menu save: a typed name loses the characters Windows refuses, before the overwrite question (1189 B1)") {
    const struct { const char* typed; const char* saved; } rows[] = {
        {"24/12", ""},
        {"Mission 5: night", "Mission 5 night.fit"},
        {"ab*c?d\"e<f>g|h\ti", "abcdefghi.fit"},
        {"Sch\xC3\xB6n", "Sch\xC3\xB6n.fit"},
        {"foo.fit", "foo.fit"},
        {"bar.FIT", "bar.fit"},
        {"..", ""},
        {"/:*", ""},
        {"a:b", "ab.fit"},
        {"..\\x", ""},
        {"...", ""},
        {"name. . ", "name.fit"},
        {"foo .fit", "foo.fit"},
        {"x.fit ", "x.fit"},
        {"x.fit.", "x.fit"},
        {" Day.fit.fit.", "Day.fit"},
        {"Ace.fit..fit", "Ace.fit"},
        {"Ace.fitness", "Ace.fitness.fit"},
        {"Day.fit2.fit", "Day.fit2.fit"},
    };
    for (const auto& row : rows) CHECK(mc2::saveFileName(row.typed) == row.saved);
}

TEST_CASE("variant name: a typed .fit and end blanks never cut a name down to a stock design (1271)") {
    CHECK(mc2::variantName("Enfield Prime T.fit", 24) == "Enfield Prime T");
    CHECK(mc2::variantName("Enfield Prime T.FIT", 14) == "Enfield Prime");   // cut at 14, blank gone: the guard sees the stock name
    CHECK(mc2::variantName(std::string(23, 'a') + "\xC2\xA2", 24) == std::string(23, 'a'));
    CHECK(mc2::variantName(std::string(22, 'a') + "\xC2\xA2!", 24) == std::string(22, 'a') + "\xC2\xA2");
    CHECK(mc2::variantName("  Raven 2 ", 24) == "Raven 2");
    CHECK(mc2::variantName("a/b:c", 24) == "abc");
    CHECK(mc2::variantName(" .fit", 24).empty());
}

TEST_CASE("save money label: a save uses its own game's label (1277)") {
    CHECK(mc2::saveShowsResourcePoints("MechCommander 1", "mc1"));
    CHECK(mc2::saveShowsResourcePoints("", "mc1_campaign"));
    CHECK_FALSE(mc2::saveShowsResourcePoints("MechWarrior 4", "mw4"));
    CHECK_FALSE(mc2::saveShowsResourcePoints("", ""));
    CHECK(mc2::saveLabelMod("mc1_campaign", true, "") == "mc1_campaign");
    CHECK(mc2::saveLabelMod("mw4_campaign", true, "") == "mw4_campaign");
    CHECK(mc2::saveLabelMod("-", true, "x").empty());   // stock save: never the running game
    CHECK(mc2::saveLabelMod("", false, "mc1_campaign") == "mc1_campaign");   // older save without ActiveMod: the mounted mod
    CHECK(mc2::saveLabelMod("", false, "").empty());
    CHECK(mc2::saveShowsResourcePoints("", mc2::saveLabelMod("mc1_campaign", true, "")));
    CHECK_FALSE(mc2::saveShowsResourcePoints("", mc2::saveLabelMod("mw4_campaign", true, "")));
}

TEST_CASE("variant name: a listed name comes back as stored, blank and length included (1271)") {
    const std::vector<std::string> listed{"ABCDEFGHIJKLM", "ABCDEFGHIJKLM ", "A name of more than 24 chars"};
    CHECK(mc2::variantName("ABCDEFGHIJKLM ", 24, listed) == "ABCDEFGHIJKLM ");
    CHECK(mc2::variantName("a name of more than 24 chars", 24, listed) == "A name of more than 24 chars");
    CHECK(mc2::variantName("ABCDEFGHIJKLM  ", 24, listed) == "ABCDEFGHIJKLM");
}

TEST_CASE("the campaign shell gets the bare save name") {
    CHECK(mc2::saveStem("Day1") == "Day1");
    CHECK(mc2::saveStem("Day1.fit") == "Day1");
    CHECK(mc2::saveStem("Day1.FIT. ") == "Day1");
    CHECK(mc2::saveStem("a/b").empty());
    CHECK(mc2::saveStem(".fit").empty());
}
