// Purchased drop weight survives campaign save and load for its own mission, and is refunded (never stranded) when that mission is left.
#include "doctest.h"

#define private public
#include "logisticsmissioninfo.h"
#undef private
#include "dropweight_rules.h"
#include "inifile.h"
#include "paths.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace {

const char* const kCampaign = "dw_campaign.fit";
const char* const kSave = "dw_save.fit";

void writeText(const char* path, const std::string& body) {
    std::ofstream out(path, std::ios::binary);
    out << "FITini\r\n" << body << "FITend\r\n";
}

// A one-stage campaign of two open missions, dwA and dwB, read from the working directory.
struct Campaign {
    std::string oldMissionPath = missionPath;
    Campaign() {
        missionPath[0] = 0;
        writeText(kCampaign, "[Campaign]\r\nst CampaignName = \"dw\"\r\nl GroupCount = 1\r\nl CBills = 1000\r\n"
                             "[Group0]\r\nl NumberToComplete = 2\r\nl MissionCount = 2\r\n"
                             "[Group0Mission0]\r\nst FileName = \"dwA\"\r\n[Group0Mission1]\r\nst FileName = \"dwB\"\r\n");
        for (const char* m : {"dwA.fit", "dwB.fit"}) writeText(m, "[MissionSettings]\r\nst MissionName = \"dw\"\r\nst Blurb2 = \"dw\"\r\nl AdditionalCBills = 0\r\n");
        for (const char* m : {"dwA.pak", "dwB.pak"}) std::ofstream(m, std::ios::binary).write("\xCE\xFA\xED\xFE\x08\0\0\0", 8);   // empty terrain packet file
    }
    ~Campaign() {
        std::strcpy(missionPath, oldMissionPath.c_str());
        for (const char* f : {kCampaign, kSave, "dwA.fit", "dwB.fit", "dwA.pak", "dwB.pak"}) std::remove(f);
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

void buy(LogisticsMissionInfo& info, int n) {
    for (int i = 0; i < n; ++i) {
        const long price = dropweight::priceForNext(info.getDropWeightPurchases());
        info.decrementCBills(static_cast<int>(price));
        info.addDropWeightPurchase(price);
    }
}

}

TEST_CASE("drop weight: switching to another mission refunds what was bought for the one left") {
    Campaign c;
    LogisticsMissionInfo info;
    Campaign::init(info);
    REQUIRE(info.setNextMission("dwA").has_value());
    buy(info, 2);
    CHECK(info.getCBills() == 1000 - dropweight::priceSum(2));
    REQUIRE(info.setNextMission("dwA").has_value());   // re-picking the same mission keeps the purchases
    CHECK(info.getDropWeightPurchases() == 2);
    REQUIRE(info.setNextMission("dwB").has_value());
    CHECK(info.getCBills() == 1000);
    CHECK(info.getDropWeightPurchases() == 0);
}

TEST_CASE("drop weight: a save re-selects the mission it was bought for; a completed mission's purchases are refunded") {
    Campaign c;
    {
        LogisticsMissionInfo info;
        Campaign::init(info);
        REQUIRE(info.setNextMission("dwB").has_value());   // not the first open mission, which load would pick by default
        buy(info, 3);
        Campaign::save(info);
        LogisticsMissionInfo again;
        Campaign::load(again);
        CHECK(again.currentMissionName == "dwB");
        CHECK(again.getDropWeightPurchases() == 3);
        CHECK(again.dropWeight.spent == dropweight::priceSum(3));
        CHECK(again.getCBills() == 1000 - dropweight::priceSum(3));
    }
    {
        LogisticsMissionInfo info;
        Campaign::init(info);
        REQUIRE(info.setNextMission("dwA").has_value());
        buy(info, 1);
        info.groups[0].infos[0]->completed = 1;
        Campaign::save(info);
        LogisticsMissionInfo again;
        Campaign::load(again);
        CHECK(again.currentMissionName == "dwB");
        CHECK(again.getDropWeightPurchases() == 0);
        CHECK(again.getCBills() == 1000);
    }
    {   // no purchases: the keys are not written and a load reads 0
        LogisticsMissionInfo info;
        Campaign::init(info);
        REQUIRE(info.setNextMission("dwA").has_value());
        Campaign::save(info);
        LogisticsMissionInfo again;
        Campaign::load(again);
        CHECK(again.getDropWeightPurchases() == 0);
        CHECK(again.getCBills() == 1000);
    }
}

TEST_CASE("drop weight: a pre-11-29 save is refunded at the old prices; a loaded refund is clamped to the price curve") {
    Campaign c;
    const std::string head = std::string("[General]\r\nst CampaignFile = \"") + kCampaign + "\"\r\nl CBills = 1000\r\nl Group = 0\r\nl CompletedMissions = 0\r\n";
    writeText(kSave, head + "l DropWeightPurchases = 2\r\n");
    LogisticsMissionInfo old;
    Campaign::load(old);
    CHECK(old.getDropWeightPurchases() == 0);
    CHECK(old.getCBills() == 1000 + dropweight::legacyPriceSum(2));

    writeText(kSave, head + "l DropWeightPurchases = 1\r\nl DropWeightSpent = 999999\r\nst DropWeightMission = \"dwA\"\r\n");
    LogisticsMissionInfo edited;
    Campaign::load(edited);
    CHECK(edited.getDropWeightPurchases() == 1);
    CHECK(edited.dropWeight.spent == dropweight::priceForNext(0));
    CHECK(edited.getCBills() == 1000);
}
