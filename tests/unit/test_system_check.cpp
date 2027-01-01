// System check rows and sentences (code/system_check.h): pure, offline, header-only.
#include "doctest.h"
#include "code/system_check.h"

using namespace mc2::syscheck;

namespace {
Facts healthy() {
    Facts f;
    f.cardName = "Test Card";
    f.cardMemoryGB = 8.0;
    f.driverName = "TestDriver";
    f.driverVersion = "1.2.3";
    f.driverMaker = "the card maker";
    f.vulkanVersion = "1.3";
    f.presetName = "High";
    f.presetNeedGB = 4.0;
    f.lowerPreset = "Medium";
    f.memoryGB = 16.0;
    f.freeDiskGB = 50.0;
    return f;
}
int warned(const std::vector<Row>& rs) {
    return static_cast<int>(std::count_if(rs.begin(), rs.end(), [](const Row& x) { return !x.warning.empty(); }));
}
}  // namespace

TEST_CASE("system check: a healthy PC has ten rows and no warning") {
    const auto rs = rows(healthy());
    CHECK(rs.size() == 10);
    CHECK(warned(rs) == 0);
    CHECK(verdict(rs) == "System check: all fine");
}

TEST_CASE("system check: each row warns alone with its sentence") {
    struct Case { size_t row; void (*spoil)(Facts&); const char* sentence; };
    const Case cases[] = {
        {0, [](Facts& f) { f.softwareRenderer = true; },
         "The game runs without your graphics card (Test Card). Install the driver of your card."},
        {2, [](Facts& f) { f.missingFeatures = {"A", "B"}; },
         "Your card or driver lacks A, B. Update the driver. If it is the newest, this card cannot run the game."},
        {3, [](Facts& f) { f.presetNeedGB = 10.0; },
         "High needs about 10 GB of card memory, this card has 8 GB. Choose Medium in OPTIONS, Graphics."},
        {4, [](Facts& f) { f.memoryGB = 4.0; }, "Little memory: close other programs before a long mission."},
        {5, [](Facts& f) { f.freeDiskGB = 1.0; },
         "Less than 2 GB free on the game's disk. Saves, updates and imports need room."},
        {6, [](Facts& f) { f.folderWritable = false; },
         "The game folder cannot be written. Updates, imports and mods will fail. "
         "Move the game out of Program Files, for example to C:\\Games\\MC2."},
        {8, [](Facts& f) { f.firstBadFile = "a.zip"; },
         "a.zip is missing or damaged. Unpack both base zips again, or press UPDATE."},
        {9, [](Facts& f) { f.folderPathLength = 151; },
         "The game's folder path is long or inside OneDrive. Imports and mods can fail. "
         "Move the game, for example to C:\\Games\\MC2."},
    };
    for (const auto& c : cases) {
        Facts f = healthy();
        c.spoil(f);
        const auto rs = rows(f);
        CHECK(warned(rs) == 1);
        CHECK(rs[c.row].warning == c.sentence);
    }
    Facts f = healthy();
    f.folderInSyncOrTemp = true;
    CHECK(rows(f)[9].warning.empty() == false);
}

TEST_CASE("system check: limits are under, not at") {
    Facts f = healthy();
    f.memoryGB = 7.9;
    CHECK(rows(f)[4].warning.empty() == false);
    f.memoryGB = 8.0;
    CHECK(rows(f)[4].warning.empty());
    f.freeDiskGB = 1.9;
    CHECK(rows(f)[5].warning.empty() == false);
    f.freeDiskGB = 2.0;
    CHECK(rows(f)[5].warning.empty());
}

TEST_CASE("system check: known-bad lists start empty and a listed version warns") {
    Facts f = healthy();
    f.protonVersion = "Proton 9";
    CHECK(warned(rows(f)) == 0);
    KnownBad bad{{"TestDriver 1.2.3"}, {"Proton 9"}};
    const auto rs = rows(f, bad);
    CHECK(rs[1].warning.empty() == false);
    CHECK(rs[7].warning.empty() == false);
}

TEST_CASE("system check: the verdict counts warnings") {
    Facts f = healthy();
    f.memoryGB = 4.0;
    CHECK(verdict(rows(f)) == "System check: 1 warning");
    f.freeDiskGB = 1.0;
    CHECK(verdict(rows(f)) == "System check: 2 warnings");
}

TEST_CASE("system check: no lower preset names none and still reads as a sentence") {
    Facts f = healthy();
    f.presetNeedGB = 10.0;
    f.lowerPreset.clear();
    CHECK(rows(f)[3].warning == "High needs about 10 GB of card memory, this card has 8 GB.");
}
