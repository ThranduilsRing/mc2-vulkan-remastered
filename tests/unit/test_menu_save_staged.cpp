// Campaign menu save sequence: a failure that only shows up at close (footer write / close latch) must not replace the old save (offline).
#include "doctest.h"
#include "../../code/menu_save.h"
#include "../../code/mods_window.h"
#include "../../code/coop_page.h"
#include "Platform/NativeFile.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace {
namespace fs = std::filesystem;

std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream o; o << f.rdbuf(); return o.str(); }
bool rectOf(const std::string& s, const std::string& key, int r[4]) {
    const size_t at = s.find("key = \"" + key + "\"");
    const size_t rect = at == std::string::npos ? at : s.find("    rect = \"", at);
    return rect != std::string::npos && std::sscanf(s.c_str() + rect + 12, "%d,%d,%d,%d", &r[0], &r[1], &r[2], &r[3]) == 4;
}
std::string readSource(const char* rel) {
    std::ifstream in(fs::path(std::string(MC2_REPO_ROOT) + "/" + rel), std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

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

namespace {
struct SaveDir {
    fs::path dir = fs::temp_directory_path() / ("mc2_continue_save_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    SaveDir() { fs::remove_all(dir); fs::create_directories(dir); }
    ~SaveDir() { std::error_code ec; fs::remove_all(dir, ec); }
    void write(const std::string& n, const std::string& t, int min) { const fs::path p = dir / n; std::ofstream(p, std::ios::binary) << t; fs::last_write_time(p, fs::file_time_type::clock::now() - std::chrono::minutes(min)); }
    void save(const std::string& n, const std::string& c, const std::string& m, long cb, const std::string& mod, int min, long ver = 10004) {
        write(n, "FITini \r\n[Version]\r\nl VersionNumber = " + std::to_string(ver) + "\r\n[General]\r\nst CampaignName = \"" + c + "\"\r\nst MissionName = \"" + m + "\"\r\nl CBills = " + std::to_string(cb) + "\r\nst ActiveMod = \"" + mod + "\"\r\nFITend\r\n", min);
    }
};
}

TEST_CASE("menu continue: newest campaign save the Load list offers (none, one, newest unreadable, newest of a missing mod)") {
    SaveDir d;
    CHECK_FALSE(mc2::newestCampaignSave(d.dir).has_value());
    d.save("One.fit", "Carver V", "Ambush", 150000, "-", 60);
    auto one = mc2::newestCampaignSave(d.dir);
    REQUIRE(one.has_value());
    CHECK((one->name == "One" && one->campaign == "Carver V" && one->mission == "Ambush" && one->cbills == 150000));
    d.write("Broken.fit", "not a save", 10); d.save("Future.fit", "X", "Y", 1, "-", 8, 99999);
    d.write("testgame.ims", "FITini \r\n[Version]\r\nl VersionNumber = 10004\r\n", 5);
    one = mc2::newestCampaignSave(d.dir);
    REQUIRE(one.has_value()); CHECK(one->name == "One");   // newer unreadable files and the .ims quick save never win
    d.save("ModSave.fit", "Exodus", "Dropship", 80000, "not-installed-mod", 1);
    const auto mod = mc2::newestCampaignSave(d.dir);
    REQUIRE(mod.has_value());
    CHECK((mod->name == "ModSave" && mod->activeMod == "not-installed-mod"));
    CHECK(mc2::formatContinueSaveInfo(*mod).find("80,000 C-Bills") != std::string::npos);
    CHECK(mc2::formatContinueSaveInfo(*mod, 40).find("Exodus") != std::string::npos);
    CHECK(mc2::formatContinueSaveInfo(*mod, 40).find("C-Bills") == std::string::npos);
}

TEST_CASE("main menu: CONTINUE and MODS are rows and every layout copy keeps the 12 buttons in the frame") {
    const char* fits[] = { "/data/defs/ui/packages/default/game/mcl_mm.fit", "/data/defs/ui/packages/legacy_imgui/game/mcl_mm.fit", "/data/defs/ui/game/legacy_imgui/game/mcl_mm.fit" };
    const char* rows[] = { "continue_campaign", "start_new_campaign", "load_game", "save_game", "multiplayer", "skirmish", "options", "encyclopedia", "mods", "return_to_game", "editor", "exit" };
    for (const char* rel : fits) {
        const std::string s = slurp(fs::path(std::string(MC2_REPO_ROOT) + rel));
        int prevBottom = 116, prevTop = 0, r[4] = {}, cont[4] = {}, info[4] = {}, next[4] = {};
        for (const char* name : rows) {
            INFO(rel << " / " << name);
            REQUIRE(rectOf(s, std::string("game.mcl_mm.button.") + name, r));
            CHECK((r[0] >= 268 && r[0] + r[2] <= 536 && r[1] >= prevBottom && r[1] + r[3] <= 497));
            if (std::string_view(name) != "continue_campaign" && std::string_view(name) != "start_new_campaign") CHECK(r[1] - prevTop == 30);   // the 30 px slot syncMenuLayout closes gaps by
            prevTop = r[1];
            prevBottom = r[1] + r[3];
            if (std::string_view(name) == "continue_campaign") std::copy_n(r, 4, cont);
            if (std::string_view(name) == "start_new_campaign") std::copy_n(r, 4, next);
        }
        REQUIRE(rectOf(s, "game.mcl_mm.text.continue_info", info));
        CHECK(next[1] - cont[1] == 45);   // CONTINUE's slot (kContinueSlot)
        CHECK((info[0] == cont[0] && info[2] == cont[2] && info[1] >= cont[1] + cont[3] && info[1] + info[3] <= next[1]));
    }
}

TEST_CASE("save dates and money: CONTINUE and LOAD GAME share one form (YYYY-MM-DD HH:MM, 150,000)") {
    std::tm local{};
    local.tm_year = 126; local.tm_mon = 11; local.tm_mday = 29; local.tm_hour = 9; local.tm_min = 9; local.tm_sec = 0;
    local.tm_isdst = -1;
    const std::time_t t = std::mktime(&local);
    REQUIRE(t != static_cast<std::time_t>(-1));
    CHECK(mc2::formatSaveStamp(t) == "2026-12-29 09:09");
    mc2::CampaignSaveInfo info;
    info.campaign = "Carver V"; info.mission = "Ambush"; info.cbills = 150000; info.time = t;
    const std::string line = mc2::formatContinueSaveInfo(info);
    CHECK(line.find("2026-12-29 09:09") != std::string::npos);
    CHECK(line.find("150,000 C-Bills") != std::string::npos);
    CHECK(mc2::groupedNumberIn("C-BILLS : %ld", 150000) == "C-BILLS : 150,000");
    CHECK(mc2::groupedNumberIn("RESOURCE POINTS:  %ld", 1234567) == "RESOURCE POINTS:  1,234,567");
}

TEST_CASE("author line: one line, or two at the comma (never three ragged wrapped lines)") {
    const auto one = mc2::authorLines("Microsoft / FASA Interactive");
    REQUIRE(one.size() == 1);
    CHECK(one[0] == "Author: Microsoft / FASA Interactive");
    const auto unknown = mc2::authorLines("Unknown (credits not supplied)");
    REQUIRE(unknown.size() == 1);
    CHECK(unknown[0] == "Author: Unknown (credits not supplied)");
    const auto two = mc2::authorLines("Magic, Wolfman");
    REQUIRE(two.size() == 2);
    CHECK(two[0] == "Author: Magic,");
    CHECK(two[1] == "Wolfman");
    CHECK(mc2::authorLines("Magic,").size() == 1);
}

TEST_CASE("mods window: OFF is readable and differs from ON; the pack list keeps whole rows") {
    const auto off = mc2::modsmenu::packStateLook(false, false, false);
    const auto on = mc2::modsmenu::packStateLook(false, false, true);
    CHECK(std::string(off.word) == "OFF");
    CHECK(std::string(on.word) == "ON");
    CHECK(off.a == 1.f);
    CHECK((off.r >= 0.7f && off.g >= 0.7f && off.b >= 0.7f));   // readable on black
    CHECK((off.r != on.r || off.g != on.g || off.b != on.b || off.a != on.a));
    CHECK(mc2::modsmenu::packRowsShown(100.f, 30.f, 10) == 3);   // whole rows only: 90 px, never a half row
    CHECK(mc2::modsmenu::packRowsShown(80.f, 30.f, 2) == 2);
    CHECK(mc2::modsmenu::packRowsShown(10.f, 30.f, 5) == 1);
}

TEST_CASE("menu, Mods window and Multiplayer page: the last picture fixes stay in the source") {
    const std::string mainmenu = readSource("code/mainmenu.cpp");
    const size_t panel = mainmenu.find("PlayerFrontEnd::drawMainMenu(");
    REQUIRE(panel != std::string::npos);
    const size_t creditsIf = mainmenu.rfind("if (!introMovie", panel);
    REQUIRE(creditsIf != std::string::npos);
    const size_t creditsEnd = mainmenu.find('\n', creditsIf);
    CHECK(mainmenu.find("!mc2::modsmenu::isOpen()", creditsIf) < creditsEnd);   // credits hidden while Mods is open
    const size_t occlude = mainmenu.find("bool MainMenu::occludesLogisticsScreens() const");
    REQUIRE(occlude != std::string::npos);
    const size_t occludeEnd = mainmenu.find("\nnamespace {", occlude);
    const std::string occludeBody = mainmenu.substr(occlude, occludeEnd - occlude);
    CHECK(occludeBody.find("return true;") != std::string::npos);   // page before never drawn under the menu
    CHECK(occludeBody.find("return bDrawBackground") == std::string::npos);

    const std::string mods = readSource("code/mods_window.cpp");
    CHECK(mods.find("ImGuiWindowFlags_AlwaysAutoResize") != std::string::npos);   // as high as its content
    CHECK(mods.find("ImGui::TextUnformatted(\"Texture pack\");") != std::string::npos);   // label left
    CHECK(mods.find("ImGui::BeginCombo(\"##texture_pack\"") != std::string::npos);   // box right
    CHECK(mods.find("mc2::modsmenu::packRowsShown(") != std::string::npos);
    CHECK(mods.find("mc2::modsmenu::packStateLook(") != std::string::npos);

    const std::string uidefs = readSource("gui/UiDefs.cpp");
    CHECK(uidefs.find("!syncBtn && e.buttonStyle == UiElement::ButtonStyle::Normal && !mouseDown") != std::string::npos);   // MODS row not stuck lit

    const std::string coop = readSource("code/coop_page.cpp");
    CHECK(coop.find("mc2::coop_page::waitingHeading(state.hosting, lobbySearch)") != std::string::npos);   // FIND GAME heading
    CHECK(coop.find("mc2::coop_page::pageTabsShown(hasService, internetRunning, state.offered)") != std::string::npos);   // tabs on FIND GAME
    CHECK(coop.find("##address_rows") != std::string::npos);   // address list whole rows
    CHECK(coop.find("mcButton(\"HOST GAME\", 220 * s)") != std::string::npos);   // HOST / JOIN / FIND as high as BACK
    CHECK(coop.find("mcButton(\"JOIN GAME\", 220 * s)") != std::string::npos);
    CHECK(coop.find("mcButton(\"FIND GAME\", 220 * s)") != std::string::npos);
    CHECK(coop.find("mcButton(\"HOST GAME\", 220 * s, false, true)") == std::string::npos);
    CHECK(std::string(mc2::coop_page::waitingHeading(false, true)) == "FIND GAME");
    CHECK(std::string(mc2::coop_page::waitingHeading(false, false)) == "JOINING");
    CHECK(std::string(mc2::coop_page::waitingHeading(true, true)) == "HOSTING");
    CHECK(mc2::coop_page::pageTabsShown(true, false, false));
    CHECK_FALSE(mc2::coop_page::pageTabsShown(true, false, true));
    CHECK_FALSE(mc2::coop_page::pageTabsShown(false, false, false));

    const std::string load = readSource("code/logisticsdialog.cpp");
    CHECK(load.find("GuiRuntime::FindUiFont( \"agency\", static_cast<int>( size + 0.5f ) )") != std::string::npos);   // LOAD FROM FILE in the page font
    CHECK(load.find("GuiRuntime::FindUiFont(\"agency\", static_cast<int>(h * 0.5f + 0.5f))") != std::string::npos);   // author in the page font
    CHECK(load.find("mc2::authorLines(campaignAuthor)") != std::string::npos);
    CHECK(load.find("mc2::groupedNumberIn( pattern") != std::string::npos);
    CHECK(load.find("mc2::formatSaveStamp( file.getFileMTime() )") != std::string::npos);
}

TEST_CASE("the campaign shell gets the bare save name") {
    CHECK(mc2::saveStem("Day1") == "Day1");
    CHECK(mc2::saveStem("Day1.fit") == "Day1");
    CHECK(mc2::saveStem("Day1.FIT. ") == "Day1");
    CHECK(mc2::saveStem("a/b").empty());
    CHECK(mc2::saveStem(".fit").empty());
}
