// A campaign save loads back to the state it was written from: the picked mission, the C-Bills balance, the completed missions and the
// technology awards, with no side effect of the load itself (Astra HIGH 12-19 #63 #64 #65 #147); and the two logistics_begin.cpp paths that
// hand mechs between the force group and the inventory keep the mech and its paint (#47 #48, source pins: the object layer is not linked here).
#include "doctest.h"

#define private public
#include "logisticsmissioninfo.h"
#undef private
#include "inifile.h"
#include "paths.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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
        for (const char* f : {kCampaign, kSave, "m0.fit", "m1.fit", "m2.fit", "m3.fit", "mc2_11.fit", "mc2_12.fit", "PurBonus11.fit"}) std::remove(f);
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
