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
#include "career_home.h"
#include "objective_text.h"
#include "paths.h"
#include "package_chassis.h"
#include "rules_switch.h"
#include "save_delete_target.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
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

// A save with a [General] Playthrough key (written since 12-30) was written by a game that had already repaired the list: it is complete as it stands.
TEST_CASE("campaign load (#147): a save keeps its technology awards; a passed mission's bonus file is not granted by the load") {
    Campaign c(true);
    LogisticsMissionInfo info;
    Campaign::init(info);
    info.groups[0].infos[0]->completed = 1;   // mc2_11 done, its technology objective not
    REQUIRE(info.setNextMission("mc2_12").has_value());
    REQUIRE_FALSE(hasPurchaseFile(info, "PurBonus11"));
    {
        FitIniFile out;   // as LogisticsData::save writes it: Playthrough in [General] before the campaign info
        REQUIRE(out.create(kSave) == NO_ERR);
        out.writeBlock("General");
        out.writeIdString("Playthrough", "0123456789abcdef");
        info.save(out);
        out.close();
    }
    CHECK(saveText().find("Playthrough") != std::string::npos);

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
    a.close();
    b.close();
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
    CHECK(lg.find("if(skipAskOpen||closeAsk!=CloseAsk::None)LogisticsOKDialog::instance()->render();") != std::string::npos);
}

namespace {

// 1789: after-mission saves of the stock campaign as the save folder holds them (name -> file text); the owner is read back from the
// text with the keys MissionResults' readOwner reads.
struct AutosaveFolder {
    std::map<std::string, std::string> files;
    ~AutosaveFolder() { std::remove(kSave); }
    mc2::AutosaveOwner owner(const std::string& name) {
        mc2::AutosaveOwner o;
        o.present = files.count(name) != 0;
        FitIniFile in;
        long mark = 0;
        if (o.present) writeText(kSave, files[name]);
        if (o.present && in.open(kSave) == NO_ERR && in.seekBlock("General") == NO_ERR && in.readIdLong("AfterMissionSave", mark) == NO_ERR && mark == 1) {
            o.marked = true;
            o.campaign = objective_text::readPlain(in, "CampaignFile").value_or("");
            o.mod = objective_text::readPlain(in, "ActiveMod").value_or("");
            o.playthrough = objective_text::readPlain(in, "Playthrough").value_or("");
        }
        return o;
    }
    // The autosave after a won m1 of the running playthrough; the file text names the pilot.
    mc2::AutosaveTarget save(const std::string& playthrough, const std::string& pilot) {
        const auto target = mc2::autosaveName("auto m1", true, "data/campaign/campaign.fit", "-",
                                              [&](const std::string& n) { return owner(n); }, playthrough);
        REQUIRE_FALSE(target.name.empty());
        files[target.name] = "[General]\r\nl AfterMissionSave = 1\r\nst ActiveMod = \"-\"\r\nst CampaignFile = \"data/campaign/campaign.fit\"\r\n" +
                             (playthrough.empty() ? std::string() : "st Playthrough = \"" + playthrough + "\"\r\n") + "st PlayerName = \"" + pilot + "\"\r\n";
        return target;
    }
};

}

TEST_CASE("campaign playthrough (1789): two starts of one campaign both keep their save of a mission, also after a restart; an old save keeps its file") {
    AutosaveFolder folder;
    const std::string alpha = mc2::newPlaythroughId(), bravo = mc2::newPlaythroughId();
    REQUIRE(alpha != bravo);
    const auto first = folder.save(alpha, "Alpha"), second = folder.save(bravo, "Bravo");
    CHECK(first.name == "auto m1");
    CHECK(second.name != first.name);
    CHECK_FALSE(second.overwrite);
    // Restart: each start loads its own save, which hands its playthrough back, and wins m1 again.
    CHECK(folder.owner(first.name).playthrough == alpha);
    const auto bravoAgain = folder.save(folder.owner(second.name).playthrough, "Bravo2");
    const auto alphaAgain = folder.save(folder.owner(first.name).playthrough, "Alpha2");
    CHECK((bravoAgain.name == second.name && bravoAgain.overwrite));
    CHECK((alphaAgain.name == first.name && alphaAgain.overwrite));
    CHECK(folder.files.size() == 2);

    AutosaveFolder old;
    old.save("", "Old");
    const auto again = old.save("", "Old2");
    CHECK_FALSE(again.overwrite);
    CHECK(again.name != "auto m1");
    CHECK(old.files["auto m1"].find("\"Old\"") != std::string::npos);
    CHECK(old.save(alpha, "New").name != "auto m1");
}

TEST_CASE("career: only a company's own file keeps its save slot; no free slot means no quicksave") {
    const auto dir = std::filesystem::temp_directory_path() / "mc2_slot_owner";
    std::filesystem::create_directories(dir);
    const auto own = (dir / "company.fit").string(), copy = (dir / "copy.fit").string();
    for (const auto& f : {own, copy}) std::ofstream(f) << "same text";
    CHECK(mc2::career::ownsSaveSlot(own.c_str(), own));
    CHECK_FALSE(mc2::career::ownsSaveSlot(copy.c_str(), own));                          // a copy of the file gets its own slot
    CHECK_FALSE(mc2::career::ownsSaveSlot(copy.c_str(), (dir / "gone.fit").string()));
    CHECK_FALSE(mc2::career::ownsSaveSlot(own.c_str(), ""));
    CHECK_FALSE(mc2::career::ownsSaveSlot(nullptr, own));
    CHECK(mc2::career::quickSaveAllowed(false, ""));
    CHECK(mc2::career::quickSaveAllowed(true, "company"));
    CHECK_FALSE(mc2::career::quickSaveAllowed(true, ""));
    std::filesystem::remove_all(dir);
}

TEST_CASE("1960: a mission part is found by its CSVFile name before its number") {
    std::vector<mc2pkg::PackageChassis> chassis(2);
    chassis[0].stem = "bt2018_marauder"; chassis[0].objTypeNum = 1300;
    chassis[1].stem = "mw5_hunchback"; chassis[1].objTypeNum = -1;   // no number handed out: not fielded by name
    CHECK(mc2pkg::partObjNumber(chassis, "BT2018_Marauder", 45) == 1300);
    CHECK(mc2pkg::partObjNumber(chassis, "Werewolf", 45) == 45);
    CHECK(mc2pkg::partObjNumber(chassis, "", 45) == 45);
    CHECK(mc2pkg::partObjNumber(chassis, "mw5_hunchback", 45) == 45);
    const std::string src = readSource("code/mission_init_parts.cpp");
    CHECK(between(src, "readIdString(\"CSVFile\"", "readIdULong(\"VariantNumber\"").find("partObjNumber(packageChassisAll()") != std::string::npos);
}

TEST_CASE("1960: a surviving mech goes back by the exact variant of the deployed snapshot, the name lookup is the fallback") {
    const std::string src = readSource("code/logisticsdata_save.cpp");
    const std::string body = between(src, "constchar*pilotKey=", "if(pVariant){addMechToInventory");
    const auto snapshot = body.find("deployedMechSnapshot"), byName = body.find("getVariant(vname)");
    REQUIRE(snapshot != std::string::npos);
    REQUIRE(byName != std::string::npos);
    CHECK(snapshot < byName);
    CHECK(body.find("snap.pilotFile") != std::string::npos);   // the same name alone would take a destroyed or captured mech's snapshot
}

TEST_CASE("2239: repair refusal preserves the full 64-bit price") {
    const std::string inv = readSource("code/logisticsdata_inventory.cpp");
    const std::string all = between(inv, "longlongLogisticsData::repairAll()", "LogisticsData::sellMech(");
    CHECK(all.find("returntotal;") != std::string::npos);   // the price the check used, with no clamp
    CHECK(all.find("min<") == std::string::npos);
    CHECK(readSource("code/logisticsdata.h").find("longlongrepairAll();") != std::string::npos);
    CHECK(readSource("code/campaign_shell.cpp").find("constlonglongtotal=ld->repairAll()") != std::string::npos);
}

// 2281: a second campaign starts like the first. One campaign is played and loaded into an object, then another campaign is started in
// the SAME object (as LogisticsData::startNewCampaign does with its missionInfo); the save writer's text must be the text of the second
// campaign started in a fresh object. Campaign A is the four-mission stage, campaign B the stock-name stage; both are read from kCampaign.
// Not covered here, each needs LogisticsData or the shell (not linked in the unit tier): the rules handed to startNewCampaign (a25df22c80),
// hired pilots of resetCampaignRoster (ec8b614b04), the shop catalog rebuild (8604bdf3eb; catalogNeedsRebuild has its own cases),
// campaign script variables (resetCampaignGlobalVars), the career and extra blocks.
namespace {
enum class Stage { A, B };

std::unique_ptr<Campaign> stageFiles(Stage which) { return std::make_unique<Campaign>(which == Stage::B); }

// A played campaign: rules with Purchase All and another AI, a skipped mission and a bought drop weight; written by the system's writer
// and read back by its loader, so the object holds what a loaded save holds.
void playAndLoad(LogisticsMissionInfo& info) {
    LogisticsMissionInfo played;
    Campaign::init(played);
    mc2::rules::GameRules r;
    r.mods = "@purchase-all";
    r.ai = 1;
    played.setRules(r);
    REQUIRE(played.setNextMission("m0").has_value());
    REQUIRE(played.skipMission());
    played.dropWeight.count = 2;
    played.dropWeight.spent = 40;
    played.dropWeight.mission = "m1";
    // playerName is left out on purpose: clear() keeps it, and the player's name belongs to the player, not the campaign (harmless, 2281).
    Campaign::save(played);
    Campaign::load(info);
}

// A campaign start as startNewCampaign does it: the file read into the object, its first open mission chosen.
void start(LogisticsMissionInfo& info, Stage which) {
    Campaign::init(info);
    REQUIRE(info.setNextMission(which == Stage::B ? "mc2_11" : "m0").has_value());
}

// The save of the object, plus what the save does not carry and a new campaign still must not inherit.
std::string observed(LogisticsMissionInfo& info) {
    Campaign::save(info);
    return saveText() + "|keepsLast=" + std::to_string(info.keepsLastUnit()) + "|hadAi=" + std::to_string(info.rulesHadAi());
}

std::string startedAlone(Stage which) {
    auto files = stageFiles(which);
    LogisticsMissionInfo fresh;
    start(fresh, which);
    return observed(fresh);
}

std::string startedAfter(Stage first, Stage second) {
    LogisticsMissionInfo info;
    {
        auto files = stageFiles(first);
        if (first == Stage::A) playAndLoad(info);
        else {
            start(info, Stage::B);
            Campaign::save(info);
            Campaign::load(info);
        }
    }
    auto files = stageFiles(second);
    start(info, second);
    return observed(info);
}
}

TEST_CASE("second campaign (2281): a campaign started after a played one saves as the same campaign started alone, both orders and A, A") {
    const std::string aloneA = startedAlone(Stage::A);
    const std::string aloneB = startedAlone(Stage::B);
    REQUIRE(aloneA != aloneB);
    CHECK(startedAfter(Stage::A, Stage::B) == aloneB);
    CHECK(startedAfter(Stage::B, Stage::A) == aloneA);
    CHECK(startedAfter(Stage::A, Stage::A) == aloneA);
}

TEST_CASE("second campaign (2281): the played campaign does leave state in its object, so the comparison is not empty") {
    LogisticsMissionInfo info;
    std::string played;
    {
        auto files = stageFiles(Stage::A);
        playAndLoad(info);
        played = observed(info);
    }
    CHECK(played != startedAlone(Stage::A));
    CHECK(played.find("@purchase-all") != std::string::npos);
    CHECK(played.find("l SkippedMissions = 1") != std::string::npos);
}

TEST_CASE("imported campaigns (2239): KeepLastUnit and ArchiveWhenFinished are read, default off, PackageLab keeps the last unit; sell, archive and repair all follow them") {
    Campaign c;
    LogisticsMissionInfo plain;
    Campaign::init(plain);
    CHECK_FALSE(plain.keepsLastUnit());
    CHECK_FALSE(plain.linear().archiveWhenFinished);
    writeText(kCampaign, "[Linear]\r\nb KeepLastUnit = TRUE\r\nb ArchiveWhenFinished = TRUE\r\n[Campaign]\r\nst CampaignName = \"cls\"\r\nl GroupCount = 1\r\nl CBills = 1000\r\n"
                         "[Group0]\r\nl NumberToComplete = 1\r\nl MissionCount = 1\r\n[Group0Mission0]\r\nst FileName = \"m0\"\r\nb Mandatory = TRUE\r\n");
    LogisticsMissionInfo keyed;
    Campaign::init(keyed);
    CHECK(keyed.keepsLastUnit());
    CHECK(keyed.linear().archiveWhenFinished);
    // the rule sits in sellMech itself (both screens), the archive key beside the mod id, and repair all prices first
    CHECK(between(readSource("code/logisticsdata_inventory.cpp"), "LogisticsData::sellMech(", "Newestfirst").find("keepsLastUnit()&&instance->getInventory().size()<=1") != std::string::npos);   // the units the player sees, not hidden foot infantry
    CHECK(readSource("code/logisticsdata_save.cpp").find("probe.linear().archiveWhenFinished||") != std::string::npos);
    // the purchase screen's cancel sells every loose unit and restores them: it must not meet the rule (else a copy is added for free)
    CHECK(between(readSource("code/mechpurchasescreen.cpp"), "MechPurchaseScreen::end()", "prevInventoryElem.getColors").find("sellMech((*iter),false)") != std::string::npos);
    const std::string all = between(readSource("code/logisticsdata_inventory.cpp"), "LogisticsData::repairAll()", "LogisticsData::sellMech(");
    REQUIRE(all.find("total>getCBills()") != std::string::npos);
    REQUIRE(all.find("repair(*m)") != std::string::npos);
    CHECK(all.find("total>getCBills()") < all.find("repair(*m)"));
    CHECK(all.find("longlongtotal=0") != std::string::npos);   // many units at the top rates overflow a 32-bit sum
    // the pay a contract page shows is the pay endMission credits, on every page
    CHECK(readSource("code/campaign_shell.cpp").find("constintshown=mc2::rules::payoutScaled(o->ResourcePoints(),result?mc2::rules::current().cbillMultiplier:LogisticsData::instance->rules().cbillMultiplier);") != std::string::npos);   // before the mission: the campaign's rules, which its start publishes
}

TEST_CASE("2280: a save picks the exact name before one that differs in case, and the delete leaves the other file alone") {
    // Linux and Mac can hold "Day1.fit" and "day1.fit" side by side: a folder here is a list of file names.
    const std::vector<std::string> saves = {"Day1", "day1"};
    for (const char* typed : {"Day1", "day1"}) {
        const auto picked = mc2::save_delete::resolve(typed, saves);
        REQUIRE(picked.has_value());
        CHECK(*picked == typed);
    }
    CHECK(*mc2::save_delete::resolve("day1", {"Day1", "day1"}) == "day1");   // the stored order does not decide
    CHECK(*mc2::save_delete::resolve("day1", {"day1", "Day1"}) == "day1");
    CHECK(*mc2::save_delete::resolve("DAY1", {"Day1", "day1"}) == "Day1");   // no exact name: the first that differs only in case

    std::vector<std::string> folder = {"data/saves/Day1.fit", "data/saves/day1.fit"};
    const auto removed = mc2::save_delete::resolve("Day1", saves);
    REQUIRE(removed.has_value());
    const std::string path = mc2::save_delete::removalPath("data/saves/", *removed);
    folder.erase(std::remove(folder.begin(), folder.end(), path), folder.end());
    REQUIRE(folder.size() == 1);
    CHECK(folder[0] == "data/saves/day1.fit");
}
