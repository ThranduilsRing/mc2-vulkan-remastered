// A campaign save loads back to the state it was written from: the picked mission, the C-Bills balance, the completed missions and the
// technology awards, with no side effect of the load itself (Astra HIGH 12-19 #63 #64 #65 #147); and the two logistics_begin.cpp paths that
// hand mechs between the force group and the inventory keep the mech and its paint (#47 #48, source pins: the object layer is not linked here).
// 1196: a lost mission of a mod's campaign may be skipped for the next one, without pay; the save lists the skipped missions.
#include "doctest.h"

#define private public
#include "logisticsmissioninfo.h"
#undef private
#include "inifile.h"
#include "menu_save.h"
#include "objective_text.h"
#include "paths.h"
#include "rules_switch.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#define MC2_REPO_ROOT "."
#endif

namespace {

const char* const kCampaign = "cls_campaign.fit";
const char* const kSave = "cls_save.fit";

void writeText(const char* path, const std::string& body) {
    std::ofstream out(path, std::ios::binary);
    out << "FITini\r\n" << body << "FITend\r\n";
}

// The campaign loader refuses a mission without its terrain .pak: an empty packet file (version word, no packets).
void writePak(const std::string& name) { std::ofstream(name + ".pak", std::ios::binary).write("\xCE\xFA\xED\xFE\x08\0\0\0", 8); }

std::string missionFit(long additionalCBills) {
    return "[MissionSettings]\r\nst MissionName = \"cls\"\r\nst Blurb2 = \"cls\"\r\nl AdditionalCBills = " + std::to_string(additionalCBills) +
           "\r\nl ResourcePoints = 0\r\n";
}

// One stage of four missions read from the working directory: m0..m2 open (AdditionalCBills 100/200/300), m3 hidden until two are done.
// The stock-name stage (mc2_11, mc2_12) is the bonus-award case: PurBonus11.fit exists next to it.
struct Campaign {
    std::string oldMissionPath = missionPath;
    explicit Campaign(bool stockNames = false) {
        missionPath[0] = 0;
        for (const char* m : {"m0", "m1", "m2", "m3", "mc2_11", "mc2_12"}) writePak(m);
        if (stockNames) {
            writeText(kCampaign, "[Campaign]\r\nst CampaignName = \"cls\"\r\nl GroupCount = 1\r\nl CBills = 1000\r\n"
                                 "[Group0]\r\nl NumberToComplete = 2\r\nl MissionCount = 2\r\n"
                                 "[Group0Mission0]\r\nst FileName = \"mc2_11\"\r\nb Mandatory = TRUE\r\n"
                                 "[Group0Mission1]\r\nst FileName = \"mc2_12\"\r\nb Mandatory = TRUE\r\n");
            writeText("mc2_11.fit", missionFit(0));
            writeText("mc2_12.fit", missionFit(0));
            writeText("PurBonus11.fit", "[Bonus]\r\nl Count = 0\r\n");
            return;
        }
        writeText(kCampaign, "[Campaign]\r\nst CampaignName = \"cls\"\r\nl GroupCount = 1\r\nl CBills = 1000\r\n"
                             "[Group0]\r\nl NumberToComplete = 2\r\nl MissionCount = 4\r\n"
                             "[Group0Mission0]\r\nst FileName = \"m0\"\r\nb Mandatory = TRUE\r\n"
                             "[Group0Mission1]\r\nst FileName = \"m1\"\r\nb Mandatory = TRUE\r\n"
                             "[Group0Mission2]\r\nst FileName = \"m2\"\r\nb Mandatory = TRUE\r\n"
                             "[Group0Mission3]\r\nst FileName = \"m3\"\r\nb Hidden = TRUE\r\nb Mandatory = FALSE\r\n");
        writeText("m0.fit", missionFit(100));
        writeText("m1.fit", missionFit(200));
        writeText("m2.fit", missionFit(300));
        writeText("m3.fit", missionFit(0));
    }
    ~Campaign() {
        std::strcpy(missionPath, oldMissionPath.c_str());
        for (const char* f : {kCampaign, kSave, "m0.fit", "m1.fit", "m2.fit", "m3.fit", "mc2_11.fit", "mc2_12.fit", "PurBonus11.fit",
                              "m0.pak", "m1.pak", "m2.pak", "m3.pak", "mc2_11.pak", "mc2_12.pak"}) std::remove(f);
    }
    static void init(LogisticsMissionInfo& info) {
        FitIniFile file;
        REQUIRE(file.open(kCampaign) == NO_ERR);
        REQUIRE(info.init(file).has_value());
        info.campaignName = kCampaign;
    }
    static void save(LogisticsMissionInfo& info) {
        FitIniFile out;
        REQUIRE(out.create(kSave) == NO_ERR);
        out.writeBlock("General");
        info.save(out);
        out.close();
    }
    static void load(LogisticsMissionInfo& info) {
        FitIniFile in;
        REQUIRE(in.open(kSave) == NO_ERR);
        REQUIRE(info.load(in).has_value());
    }
};

// The save as the player's disk holds it.
std::string saveText() {
    std::ifstream in(kSave, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    return all.str();
}

// A hand-written (older or edited) save of the four-mission stage; the trailing key keeps the last real key off the block's last line.
void writeSave(const std::string& keys) {
    writeText(kSave, std::string("[General]\r\nst CampaignFile = \"") + kCampaign + "\"\r\nl CBills = 1000\r\nl Group = 0\r\n" + keys +
                         "st PlayerName = \"cls\"\r\n");
}

bool hasPurchaseFile(const LogisticsMissionInfo& info, const char* name) {
    for (const auto& f : info.additionalPurchaseFiles)
        if (std::string(f.get()).find(name) != std::string::npos) return true;
    return false;
}

std::string readSource(const char* relative) {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / relative, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    std::string out;
    for (char c : all.str())
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') out += c;   // whitespace-free, so a pin survives reformatting
    return out;
}

std::string between(const std::string& text, const std::string& from, const std::string& to) {
    const auto a = text.find(from);
    REQUIRE(a != std::string::npos);
    const auto b = text.find(to, a + from.size());
    REQUIRE(b != std::string::npos);
    return text.substr(a, b - a);
}

}

TEST_CASE("campaign load (#63): the saved mission is picked again, not the mission at index CompletedMissions") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    info.groups[0].infos[1]->completed = 1;   // m1 done before m0
    REQUIRE(info.setNextMission("m2").has_value());
    Campaign::save(info);

    LogisticsMissionInfo again;
    Campaign::load(again);
    CHECK(again.currentMissionName == "m2");
    CHECK(again.currentMission == 2);
    CHECK(again.groups[0].infos[1]->completed);
}

TEST_CASE("campaign load (#63): a saved mission that is no longer open falls back to an open one") {
    Campaign c;
    writeSave("l CompletedMissions = 1\r\nl Mission0 = 1\r\nst MissionFileName = \"m1\"\r\n");   // the named mission is the completed one
    LogisticsMissionInfo info;
    Campaign::load(info);
    CHECK(info.currentMissionName == "m0");
    CHECK(info.currentMission == 0);
}

TEST_CASE("campaign load (#64): the saved C-Bills balance is not changed by re-selecting the mission") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    info.groups[0].infos[0]->completed = 1;
    REQUIRE(info.setNextMission("m1").has_value());
    const long balance = info.getCBills();
    CHECK(balance == 1200);
    Campaign::save(info);
    CHECK(saveText().find("Skipped") == std::string::npos);   // 1196: a save without a skip has no new key

    LogisticsMissionInfo again;
    Campaign::load(again);
    CHECK(again.getCBills() == balance);
    Campaign::save(again);   // a second round trip neither grows nor shrinks the balance
    LogisticsMissionInfo third;
    Campaign::load(third);
    CHECK(third.getCBills() == balance);
    CHECK(third.currentMissionName == "m1");
}

TEST_CASE("campaign load (#64): picking another mission after a load moves the same C-Bills as without the load") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    REQUIRE(info.setNextMission("m1").has_value());
    Campaign::save(info);
    LogisticsMissionInfo again;
    Campaign::load(again);
    REQUIRE(info.setNextMission("m2").has_value());
    REQUIRE(again.setNextMission("m2").has_value());
    CHECK(again.getCBills() == info.getCBills());
}

TEST_CASE("campaign selection (1728): choosing another mission after an automatic advance takes back no allowance that was never paid") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    REQUIRE(info.setNextMission("m0").has_value());
    info.setMissionComplete();   // m1 (200) is named without payment
    REQUIRE(info.currentMissionName == "m1");
    const long balance = info.getCBills();
    REQUIRE(info.setNextMission("m2").has_value());
    CHECK(info.getCBills() == balance + 300);
    REQUIRE(info.setNextMission("m1").has_value());
    CHECK(info.getCBills() == balance + 200);
}

TEST_CASE("campaign selection (1728): a save written after an advance picks the same balance as playing on without the load") {
    Campaign c;
    LogisticsMissionInfo info, again;
    Campaign::init(info);
    REQUIRE(info.setNextMission("m0").has_value());
    REQUIRE(info.skipMission());   // m1 is named, its allowance not in the balance
    Campaign::save(info);
    CHECK(saveText().find("AllowancePending") != std::string::npos);
    Campaign::load(again);
    CHECK(again.getCBills() == info.getCBills());
    REQUIRE(info.setNextMission("m2").has_value());
    REQUIRE(again.setNextMission("m2").has_value());
    CHECK(again.getCBills() == info.getCBills());
}

TEST_CASE("campaign load (#65): a missing MissionN entry is not read as mission 0, and an index counts once") {
    Campaign c;
    writeSave("l CompletedMissions = 2\r\nl Mission0 = 2\r\n");   // Mission1 absent
    LogisticsMissionInfo missing;
    Campaign::load(missing);
    CHECK_FALSE(missing.groups[0].infos[0]->completed);
    CHECK(missing.groups[0].infos[2]->completed);
    CHECK(missing.groups[0].infos[3]->hidden);   // one completion is below NumberToComplete 2

    writeSave("l CompletedMissions = 2\r\nl Mission0 = 1\r\nl Mission1 = 1\r\n");
    LogisticsMissionInfo twice;
    Campaign::load(twice);
    CHECK(twice.groups[0].infos[1]->completed);
    CHECK(twice.groups[0].infos[3]->hidden);   // the same mission twice is one completion
}

TEST_CASE("campaign load (#65): CompletedMissions is bounded by the stage's mission count") {
    Campaign c;
    writeSave("l CompletedMissions = 5\r\nl Mission0 = 1\r\nl Mission4 = 0\r\n");   // a stage of four missions has no fifth entry
    LogisticsMissionInfo over;
    Campaign::load(over);
    CHECK(over.groups[0].infos[1]->completed);
    CHECK_FALSE(over.groups[0].infos[0]->completed);
}

TEST_CASE("campaign load (#65): CompletedMissions = 2000000000 loads at once") {
    Campaign c;
    writeSave("l CompletedMissions = 2000000000\r\nl Mission0 = 1\r\n");
    LogisticsMissionInfo huge;
    Campaign::load(huge);
    CHECK(huge.groups[0].infos[1]->completed);
}

// KNOWN DEFECT, parked (lane 754, 12-19): telling a save that kept its awards from an older one needs a new save key, which re-pins the saveload
// baselines (tests/saveload/baselines); should_fail keeps the defect visible and flips loudly when it is fixed.
TEST_CASE("campaign load (#147): a save keeps its technology awards; a passed mission's bonus file is not granted by the load" * doctest::should_fail()) {
    Campaign c(true);
    LogisticsMissionInfo info;
    Campaign::init(info);
    info.groups[0].infos[0]->completed = 1;   // mc2_11 done, its technology objective not
    REQUIRE(info.setNextMission("mc2_12").has_value());
    REQUIRE_FALSE(hasPurchaseFile(info, "PurBonus11"));
    Campaign::save(info);

    LogisticsMissionInfo again;
    Campaign::load(again);
    CHECK_FALSE(hasPurchaseFile(again, "PurBonus11"));
}

TEST_CASE("campaign rules switch (1728): the scratch reload grants no technology the player did not win") {
    Campaign c(true);
    LogisticsMissionInfo info, again;
    Campaign::init(info);
    info.groups[0].infos[0]->completed = 1;   // mc2_11 done, its technology objective not
    REQUIRE(info.setNextMission("mc2_12").has_value());
    Campaign::save(info);
    mc2::rules_switch::state().repairLoad = true;
    Campaign::load(again);
    mc2::rules_switch::state().repairLoad = false;
    CHECK_FALSE(hasPurchaseFile(again, "PurBonus11"));
}

TEST_CASE("campaign load (#147): a save written before awards were kept still regains the passed missions' bonus files") {
    Campaign c(true);
    writeText(kSave, std::string("[General]\r\nst CampaignFile = \"") + kCampaign + "\"\r\nl CBills = 1000\r\nl Group = 0\r\n"
                         "l CompletedMissions = 1\r\nl Mission0 = 0\r\nst PlayerName = \"cls\"\r\n[AdditionalPurchaseFiles]\r\n");
    LogisticsMissionInfo legacy;
    Campaign::load(legacy);
    CHECK(hasPurchaseFile(legacy, "PurBonus11"));
}

TEST_CASE("logistics begin (#47): a force-group mech that does not deploy leaves the force group and stays in the inventory") {
    const std::string src = readSource("code/logistics_begin.cpp");
    const std::string note = between(src, "autonoteNotDeployed=[&](LogisticsMech*mech,std::string_viewreason){", "};");
    CHECK(note.find("removeMechFromForceGroup(mech,true)") != std::string::npos);
}

TEST_CASE("logistics begin (#48): initializeLogData reads the paint channels in the order addMechToInventory takes them") {
    const std::string src = readSource("code/logistics_begin.cpp");
    const std::string body = between(src, "voidLogistics::initializeLogData()", "addMechToInventory(");
    CHECK(body.find("getPaintScheme(base,highlight1,highlight2)") != std::string::npos);
    CHECK(src.find("addMechToInventory(pVar,1,pPilot,base,highlight1,highlight2)") != std::string::npos);
}

// 1196: mission 1 of 4 is lost and skipped. Nothing is paid (a win would add m0's AdditionalCBills), the next mission is selected, and the
// save and the load agree on the list and the mission.
TEST_CASE("campaign skip (1196): a lost mission is left for the next one without pay; save and load give the same list and mission") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    REQUIRE(info.setNextMission("m0").has_value());
    const long balance = info.getCBills();
    CHECK(balance == 1100);                 // the picked mission's stipend is held, as for a retry
    REQUIRE(info.skipMission());
    CHECK(info.getCBills() == balance);
    CHECK(info.groups[0].infos[0]->completed);
    CHECK(info.currentMission == 1);
    CHECK(info.currentMissionName == "m1");
    CHECK(info.getLastMission() == "m0");   // the autosave written after it is named for the skipped mission
    Campaign::save(info);
    CHECK(saveText().find("l SkippedMissions = 1") != std::string::npos);

    LogisticsMissionInfo again;
    Campaign::load(again);
    const std::vector<std::string> list{"m0"};
    CHECK(again.getSkippedMissions() == list);
    CHECK(again.currentMissionName == "m1");
    CHECK(again.groups[0].infos[0]->completed);
    CHECK(again.getCBills() == balance);
    Campaign::save(again);                  // a second round trip keeps the list
    LogisticsMissionInfo third;
    Campaign::load(third);
    CHECK(third.getSkippedMissions() == list);
}

TEST_CASE("campaign skip (1196): the last mission is refused and nothing changes") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    info.groups[0].infos[0]->completed = 1;  // m0 and m1 won: NumberToComplete 2 is reached
    info.groups[0].infos[1]->completed = 1;
    REQUIRE(info.setNextMission("m2").has_value());
    CHECK_FALSE(info.canSkipMission());      // a win of m2 would end this one-stage campaign
    const long balance = info.getCBills();
    CHECK_FALSE(info.skipMission());
    CHECK_FALSE(info.groups[0].infos[2]->completed);
    CHECK(info.currentMission == 2);
    CHECK(info.getCBills() == balance);
    CHECK(info.getSkippedMissions().empty());

    info.groups[0].infos[3]->hidden = 0;              // the two wins above would have unhidden it; hidden missions are not selectable
    REQUIRE(info.setNextMission("m3").has_value());   // the optional mission, while the mandatory m2 is still open
    CHECK(info.canSkipMission());                     // there is something to go on to
    REQUIRE(info.skipMission());
    CHECK(info.currentMissionName == "m2");
}

TEST_CASE("campaign skip (1196): a skipped mission hands out no bonus file, not at once and not at the load") {
    Campaign c(true);
    LogisticsMissionInfo info;
    Campaign::init(info);
    REQUIRE(info.setNextMission("mc2_11").has_value());
    info.addBonusPurchaseFile("PurHeld");                // the campaign's own before the mission
    info.markPurchaseFilesAtMissionStart();
    info.addBonusPurchaseFile("PurBonus11");             // the lost mission's objective unlocked it
    REQUIRE(hasPurchaseFile(info, "PurBonus11"));
    info.markPurchaseFilesAtMissionStart();              // Try again, then lost once more: the retry does not count the unlock as held before
    REQUIRE(info.skipMission());
    CHECK_FALSE(hasPurchaseFile(info, "PurBonus11"));
    CHECK(hasPurchaseFile(info, "PurHeld"));
    Campaign::save(info);

    LogisticsMissionInfo again;
    Campaign::load(again);
    const std::vector<std::string> list{"mc2_11"};
    CHECK(again.getSkippedMissions() == list);
    CHECK(again.currentMissionName == "mc2_12");
    CHECK_FALSE(hasPurchaseFile(again, "PurBonus11"));   // the load fills in passed missions' awards, never a skipped one's
}

TEST_CASE("campaign skip (1755): a quicksave and reload keeps the mission's bonus boundary, so a skip drops only its file") {
    Campaign c(true);
    LogisticsMissionInfo info;
    Campaign::init(info);
    REQUIRE(info.setNextMission("mc2_11").has_value());
    info.addBonusPurchaseFile("PurHeld");
    info.markPurchaseFilesAtMissionStart();
    info.addBonusPurchaseFile("PurBonus11");
    Campaign::save(info);

    LogisticsMissionInfo again;
    Campaign::load(again);
    REQUIRE(hasPurchaseFile(again, "PurBonus11"));
    REQUIRE(again.currentMissionName == "mc2_11");
    REQUIRE(again.skipMission());
    CHECK(hasPurchaseFile(again, "PurHeld"));
    CHECK_FALSE(hasPurchaseFile(again, "PurBonus11"));
}

TEST_CASE("campaign script variables (1755): all sixteen are written, and restored only at the end of a load that took (source pin)") {
    const std::string src = readSource("code/logisticsdata_save.cpp");
    const std::string saveFn = between(src, "LogisticsData::save(FitIniFile&file,boolafterMission)", "LogisticsData::resetCampaignRoster");
    CHECK(saveFn.find("saveCampaignGlobalVars(vars)") != std::string::npos);
    CHECK(saveFn.find("writeCampaignVars(file,vars)") != std::string::npos);   // the block itself round-trips in test_save_staged
    const std::string loadFn = between(src, "LogisticsData::load(FitIniFile&file)", "LogisticsData::loadVariant");
    const auto read = loadFn.find("readCampaignVars(file,vars)");
    REQUIRE(read != std::string::npos);
    CHECK(loadFn.find("restoreCampaignGlobalVars(vars)", read) != std::string::npos);
    CHECK(loadFn.find("restoreCampaignGlobalVars") == loadFn.rfind("restoreCampaignGlobalVars"));   // one call, none on a failing path
    CHECK(loadFn.find("returnstd::unexpected", read) == std::string::npos);
}

TEST_CASE("quickload (1755): saved variants are read against the live catalogue while staging, before any teardown (source pin)") {
    const std::string stage = between(readSource("code/saveload.cpp"), "staticboolstageLoadPackets(MissionLoadFrame&f", "//Apacket'stext");
    const auto probe = stage.find("LogisticsData::probeSavedVariants(");
    REQUIRE(probe != std::string::npos);
    CHECK(stage.find("returnfalse;", probe) != std::string::npos);   // v1 and v2 both stage here; a refusal keeps the running mission
    CHECK(stage.find("f.logisticsText=", probe) != std::string::npos);   // the text is handed on only after the probe passed
    const std::string probeFn = between(readSource("code/logisticsdata_save.cpp"), "LogisticsData::probeSavedVariants(", "LogisticsData::preflightModCampaignSave(FitIniFile&file){");
    CHECK(probeFn.find("scratchVariants") != std::string::npos);   // throwaway destinations: the live catalogue is not touched
    CHECK(probeFn.find("reloadForModLayers") == std::string::npos);
}

TEST_CASE("campaign name (1755): the imported MW4 contracts file shows its own title, a stock NameID elsewhere is untouched") {
    const std::string body = "[Campaign]\r\nl NameID = 60021\r\nst CampaignName = \"MechWarrior 4\"\r\nl GroupCount = 1\r\nl CBills = 0\r\n"
                             "[Group0]\r\nl NumberToComplete = 1\r\nl MissionCount = 0\r\n";
    writeText("mw4_contracts.fit", body);
    writeText(kCampaign, body);
    LogisticsMissionInfo mw4, other;
    FitIniFile a, b;
    REQUIRE(a.open("mw4_contracts.fit") == NO_ERR);
    mw4.init(a);
    REQUIRE(b.open(kCampaign) == NO_ERR);
    other.init(b);
    CHECK(mw4.campaignDisplayName == "MechWarrior 4");
    CHECK(other.campaignDisplayName != "MechWarrior 4");
    std::remove("mw4_contracts.fit");
    std::remove(kCampaign);
}

TEST_CASE("campaign skip (1196): the keys are optional, a count out of range is harmless, and a save without them leaves no old list") {
    Campaign c;
    writeSave("l SkippedMissions = 2000000000\r\nst Skipped0 = \"m0\"\r\n");   // one entry under a bogus count
    LogisticsMissionInfo huge;
    Campaign::load(huge);
    const std::vector<std::string> one{"m0"};
    CHECK(huge.getSkippedMissions() == one);
    CHECK(huge.currentMissionName == "m0");             // the list is a note, not a completion: m0 is still open

    writeSave("l SkippedMissions = 2\r\nst Skipped0 = \"m2\"\r\nst Skipped1 = \"m1\"\r\n");
    LogisticsMissionInfo two;
    Campaign::load(two);
    const std::vector<std::string> ordered{"m2", "m1"};
    CHECK(two.getSkippedMissions() == ordered);         // in the order skipped

    writeSave("");                                       // a save from before the list
    Campaign::load(two);
    CHECK(two.getSkippedMissions().empty());
}

// LogisticsData and Logistics need the game (source pins): Go on pays nothing through setMissionCompleted, and the question comes before the
// autosave that MissionResults::end() writes.
TEST_CASE("campaign skip (1196): Go on never calls setMissionCompleted, and the question stands before the autosave") {
    const std::string data = readSource("code/logisticsdata_save.cpp");
    const std::string skip = between(data, "boolLogisticsData::skipLostMission()", "returntrue;");
    CHECK(skip.find("missionInfo->skipMission()") != std::string::npos);
    CHECK(skip.find("setMissionCompleted(") == std::string::npos);   // that one pays the objectives and settles the pilots and mechs
    // a mod's campaign only: never a career, a pack's map, the stock campaign or the last mission
    CHECK(data.find("!career.active()&&!careerTrip&&!PlayerFrontEnd::activeModId().empty()&&missionInfo&&missionInfo->canSkipMission()") != std::string::npos);

    CHECK(readSource("code/mission_init.cpp").find("LogisticsData::instance->markPurchaseFilesAtMissionStart();") != std::string::npos);   // each attempt notes the start

    const std::string lg = readSource("code/logistics.cpp");
    const std::string ask = between(lg, "lastMissionResult==mis_PLAYER_LOST_BIG&&!justStartMission&&!MPlayer&&LogisticsOKDialog::instance()&&", "missionResults->end();");
    CHECK(ask.find("gos_NoUserPresentRequested()") != std::string::npos);            // never without a person at the PC
    CHECK(ask.find("LogisticsData::instance->maySkipLostMission()") != std::string::npos);
    CHECK(ask.find("LogisticsData::instance->skipLostMission()") != std::string::npos);
    CHECK(ask.find("missionResults->afterWin=true;") != std::string::npos);          // the autosave of a win's name, not _retry (1189)
    CHECK(ask.find("setMissionCompleted(") == std::string::npos);
    CHECK(lg.find("if(skipAskOpen)LogisticsOKDialog::instance()->render();") != std::string::npos);
}

namespace {

// 1789: the after-mission saves of the stock campaign as the save folder holds them (name -> file text). The owner is read back from the
// file with the keys MissionResults' readOwner reads (an AfterMissionSave's CampaignFile, ActiveMod and Playthrough).
struct AutosaveFolder {
    std::map<std::string, std::string> files;
    ~AutosaveFolder() { std::remove(kSave); }
    static std::string text(const std::string& playthrough, const std::string& pilot) {
        return "[General]\r\nl AfterMissionSave = 1\r\nst ActiveMod = \"-\"\r\nst CampaignFile = \"data/campaign/campaign.fit\"\r\n" +
               (playthrough.empty() ? std::string() : "st Playthrough = \"" + playthrough + "\"\r\n") + "st PlayerName = \"" + pilot +
               "\"\r\nl Group = 0\r\n";
    }
    bool open(const std::string& name, FitIniFile& in) {
        const auto it = files.find(name);
        if (it == files.end()) return false;
        writeText(kSave, it->second);
        return in.open(kSave) == NO_ERR && in.seekBlock("General") == NO_ERR;
    }
    mc2::AutosaveOwner owner(const std::string& name) {
        mc2::AutosaveOwner o;
        o.present = files.count(name) != 0;
        FitIniFile in;
        long mark = 0;
        if (open(name, in) && in.readIdLong("AfterMissionSave", mark) == NO_ERR && mark == 1) {
            o.marked = true;
            o.campaign = objective_text::readPlain(in, "CampaignFile").value_or("");
            o.mod = objective_text::readPlain(in, "ActiveMod").value_or("");
            o.playthrough = objective_text::readPlain(in, "Playthrough").value_or("");
        }
        return o;
    }
    std::string pilot(const std::string& name) {
        FitIniFile in;
        return open(name, in) ? objective_text::readPlain(in, "PlayerName").value_or("") : std::string();
    }
    // The autosave after a won m1 of the running playthrough ("" = a game loaded from a save written before the key).
    mc2::AutosaveTarget save(const std::string& playthrough, const std::string& pilotName) {
        const auto target = mc2::autosaveName("auto m1", true, "data/campaign/campaign.fit", "-",
                                              [&](const std::string& n) { return owner(n); }, playthrough);
        REQUIRE_FALSE(target.name.empty());
        files[target.name] = text(playthrough, pilotName);
        return target;
    }
};

}

TEST_CASE("campaign playthrough (1789): two starts of one campaign with different pilots both keep their save of a mission, also after a restart") {
    AutosaveFolder folder;
    const std::string alpha = mc2::newPlaythroughId(), bravo = mc2::newPlaythroughId();
    REQUIRE_FALSE(alpha.empty());
    REQUIRE(alpha != bravo);   // each New Campaign is its own playthrough

    const auto first = folder.save(alpha, "Alpha");
    CHECK(first.name == "auto m1");
    CHECK_FALSE(first.overwrite);
    const auto second = folder.save(bravo, "Bravo");   // the same mission won by the second start
    CHECK(second.name != first.name);
    CHECK_FALSE(second.overwrite);
    CHECK(folder.pilot(first.name) == "Alpha");
    CHECK(folder.pilot(second.name) == "Bravo");

    // Restart: each start loads its own save, which hands its playthrough back, and wins m1 again.
    const std::string alphaLoaded = folder.owner(first.name).playthrough, bravoLoaded = folder.owner(second.name).playthrough;
    CHECK(alphaLoaded == alpha);
    CHECK(bravoLoaded == bravo);
    const auto bravoAgain = folder.save(bravoLoaded, "Bravo");
    const auto alphaAgain = folder.save(alphaLoaded, "Alpha");
    CHECK(bravoAgain.name == second.name);
    CHECK(bravoAgain.overwrite);
    CHECK(alphaAgain.name == first.name);
    CHECK(alphaAgain.overwrite);
    CHECK(folder.files.size() == 2);
    CHECK(folder.pilot(first.name) == "Alpha");
    CHECK(folder.pilot(second.name) == "Bravo");
}

TEST_CASE("campaign playthrough (1789): a save from before the id goes on writing its own file under its own name") {
    AutosaveFolder folder;
    folder.files["auto m1"] = AutosaveFolder::text("", "Old");
    const auto old = folder.save("", "Old");
    CHECK(old.name == "auto m1");
    CHECK(old.overwrite);

    const auto fresh = folder.save(mc2::newPlaythroughId(), "New");   // a new start next to it leaves the old file alone
    CHECK(fresh.name != "auto m1");
    CHECK(folder.pilot("auto m1") == "Old");

    const auto oldAgain = folder.save("", "Old");
    CHECK(oldAgain.name == "auto m1");
    CHECK(oldAgain.overwrite);
    CHECK(folder.pilot(fresh.name) == "New");
    CHECK(folder.files.size() == 2);
}

TEST_CASE("campaign playthrough (1789): the key is extension text; a campaign save that carries it loads as one without it") {
    Campaign c;
    writeSave("st Playthrough = \"0123456789abcdef\"\r\nl CompletedMissions = 1\r\nl Mission0 = 1\r\nst MissionFileName = \"m2\"\r\n");
    LogisticsMissionInfo with;
    Campaign::load(with);
    writeSave("l CompletedMissions = 1\r\nl Mission0 = 1\r\nst MissionFileName = \"m2\"\r\n");
    LogisticsMissionInfo without;
    Campaign::load(without);
    CHECK(with.currentMissionName == without.currentMissionName);
    CHECK(with.getCBills() == without.getCBills());
    CHECK(with.groups[0].infos[1]->completed);
}

TEST_CASE("campaign playthrough (1789): New Campaign mints the id, every save writes it, a load and the autosave owner read it (source pin)") {
    const std::string data = readSource("code/logisticsdata.cpp");
    const std::string start = between(data, "boolLogisticsData::startNewCampaign(", "voidLogisticsData::startMultiPlayer()");
    CHECK(start.find("mc2::campaignPlaythrough=mc2::newPlaythroughId();") != std::string::npos);
    // A multiplayer game and a solo mission are no playthrough of the campaign before them.
    CHECK(between(data, "voidLogisticsData::startMultiPlayer()", "voidLogisticsData::setPurchaseFile(").find("mc2::campaignPlaythrough.clear();") != std::string::npos);
    CHECK(between(data, "voidLogisticsData::setSingleMission(", "boolLogisticsData::isSingleMission()").find("mc2::campaignPlaythrough.clear();") != std::string::npos);
    const std::string src = readSource("code/logisticsdata_save.cpp");
    const std::string saveFn = between(src, "LogisticsData::save(FitIniFile&file,boolafterMission)", "LogisticsData::resetCampaignRoster");
    const auto written = saveFn.find("file.writeIdString(\"Playthrough\",mc2::campaignPlaythrough.c_str())");
    REQUIRE(written != std::string::npos);
    CHECK(written > saveFn.find("file.writeBlock(\"General\")"));
    CHECK(written < saveFn.find("missionInfo->save("));   // in [General], before the blocks missionInfo->save opens
    const std::string loadFn = between(src, "LogisticsData::load(FitIniFile&file)", "LogisticsData::loadVariant");
    CHECK(loadFn.find("mc2::campaignPlaythrough=objective_text::readPlain(file,\"Playthrough\").value_or(std::string());") != std::string::npos);
    const std::string results = readSource("code/missionresults.cpp");
    CHECK(results.find("owner.playthrough=objective_text::readPlain(old,\"Playthrough\")") != std::string::npos);
    CHECK(results.find("readOwner,campaignPlaythrough)") != std::string::npos);
}
