// Campaign menu save sequence: a failure that only shows up at close (footer write / close latch) must not replace the old save (offline).
#include "doctest.h"
#include "../../code/menu_save.h"
#include <filesystem>
#include <fstream>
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
    bool scratchExists() const { return fs::exists(target + ".tmp"); }
};
}

TEST_CASE("menu save: success replaces the target") {
    Fixture fx;
    CHECK(fx.run(false));
    CHECK(slurp(fx.target) == "NEWDATAFOOTER");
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
    CHECK(mc2::autosaveName("Auto m1", true, "data/campaign/campaign.fit", "-", "data/campaign/campaign.fit", "-") == "Auto m1");
    CHECK(mc2::autosaveName("Auto m1", true, "", "", "data/campaign/Other.fit", "-") == "Auto m1");   // no file yet
    CHECK(mc2::autosaveName("Auto m1", true, "campaign.fit", "", "campaign.fit", "-") == "Auto m1");   // an older save without ActiveMod is the running mod
    CHECK(mc2::autosaveName("Auto m1", true, "data/campaign/campaign.fit", "-", "data/campaign/Other.fit", "-") == "Auto m1_other");
    CHECK(mc2::autosaveName("Auto m1", true, "campaign.fit", "-", "campaign.fit", "modx") == "Auto m1_modx_campaign");
    CHECK(mc2::autosaveName("Auto m1", true, "campaign.fit", "modx", "campaign.fit", "mody") == "Auto m1_mody_campaign");   // two mods never share a file
    CHECK(mc2::autosaveName("Auto m1", true, "campaign.fit", "modx", "campaign.fit", "-") == "Auto m1_campaign");
    CHECK(mc2::autosaveName("Auto m1", false, "a/campaign.fit", "-", "a/Other.fit", "-") == "Auto m1_retry_other");
    CHECK(mc2::autosaveName("Auto m1", false, "a/campaign.fit", "-", "a/campaign.fit", "-") == "Auto m1_retry");
}

TEST_CASE("menu save: a typed name loses the characters Windows refuses, before the overwrite question (1189 B1)") {
    const struct { const char* typed; const char* saved; } rows[] = {
        {"24/12", "2412"},
        {"Mission 5: night", "Mission 5 night"},
        {"a\\b*c?d\"e<f>g|h\ti", "abcdefghi"},
        {"Sch\xC3\xB6n", "Sch\xC3\xB6n"},   // UTF-8 stays as it is
        {"foo.fit", "foo"},
        {"bar.FIT", "bar"},
        {"/:*", ""},                          // nothing left: the dialog stays open
    };
    for (const auto& row : rows) CHECK(mc2::saveFileName(row.typed) == row.saved);
}
