// tests/unit/test_logistics_save_version.cpp
//
// MECHLAB-LOC-1: the compatibility boundary for revised chassis layouts (code/logistics_save_version.h).
#include "doctest.h"
#include "logistics_save_version.h"

#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

using namespace mc2::logistics_save;

namespace {
// Keep the regression runnable against the old three-argument writer too: its
// missing variant bound must fail an assertion, not fail compilation on RED.
template<auto writer = &savedCountsWritable>
bool writableCounts(long pilots, long inventory, long hired, long variants) {
    if constexpr (requires { writer(pilots, inventory, hired, variants); })
        return writer(pilots, inventory, hired, variants);
    else
        return writer(pilots, inventory, hired);
}

struct SavedCell { int id; long x, y; };
struct CellFile {
    std::map<std::string, long> values;
    long readIdLong(const char* key, long& value) {
        const auto found = values.find(key);
        if (found == values.end()) return 1;
        value = found->second;
        return 0;
    }
};
}

TEST_CASE("logistics save version: read saved cells without the newer chassis-layout codec") {
    CellFile file{{{"ComponentCount", 2}, {"Component0", 145}, {"Component0x", 4}, {"Component0y", 5},
                   {"Component1", 13}, {"Component1x", -3}, {"Component1y", -3}}};
    const auto items = readComponentCells<SavedCell>(file);
    REQUIRE(items);
    REQUIRE(items->size() == 2);
    CHECK((*items)[0].id == 145);
    CHECK((*items)[0].x == 4);
    CHECK((*items)[0].y == 5);
    CHECK((*items)[1].id == 13);
    CHECK((*items)[1].x == -3);
    CHECK((*items)[1].y == -3);
    file.values.erase("Component1y");
    CHECK_FALSE(readComponentCells<SavedCell>(file));
    file.values["ComponentCount"] = 55;
    CHECK_FALSE(readComponentCells<SavedCell>(file));
    file.values["ComponentCount"] = -1;
    CHECK_FALSE(readComponentCells<SavedCell>(file));
    file.values["ComponentCount"] = 0;
    REQUIRE(readComponentCells<SavedCell>(file));
    CHECK(readComponentCells<SavedCell>(file)->empty());
    file.values.erase("ComponentCount");
    CHECK_FALSE(readComponentCells<SavedCell>(file));
}

TEST_CASE("logistics save version U8: 10005 only for a revised layout, both readable, older readers refuse 10005") {
    CHECK(saveVersionFor(false) == 10004);
    CHECK(saveVersionFor(true) == 10005);
    CHECK(saveVersionReadable(10004));
    CHECK(saveVersionReadable(10005));
    CHECK(!saveVersionReadable(10003));
    CHECK(!saveVersionReadable(10006));
    const auto oldReader = [](long v) { return v == 10004; };   // every build before this one compares for equality
    CHECK(oldReader(saveVersionFor(false)));
    CHECK(!oldReader(saveVersionFor(true)));
}

TEST_CASE("logistics save version U9: a rev-2 variant block has no Chassis line, rev 1 and stock keep it") {
    CHECK(std::string(variantChassisKey(0)) == "Chassis");
    CHECK(std::string(variantChassisKey(1)) == "Chassis");
    CHECK(std::string(variantChassisKey(2)) == "LayoutChassis");
    CHECK(!layoutRevised(1));
    CHECK(layoutRevised(2));
    const auto block = [](int rev) {   // the lines LogisticsVariant::save writes for the chassis identity
        std::string t = "st " + std::string(variantChassisKey(rev)) + " = \"marauder\"\n";
        if (layoutRevised(rev)) t += "l LayoutRev = " + std::to_string(rev) + "\n";
        t += "st VariantName = \"x\"\n";
        return t;
    };
    const auto hasChassisLine = [](const std::string& t) {   // the FIT line-prefix match an older reader performs
        return t.rfind("st Chassis", 0) == 0 || t.find("\nst Chassis") != std::string::npos;
    };
    CHECK(hasChassisLine(block(1)));
    CHECK(!hasChassisLine(block(2)));
}

TEST_CASE("logistics save counts: clampSavedCount bounds a file count to [0, cap] and flags the rest") {
    const long cap = kMaxSavedCount;
    CHECK(cap == 4096);
    struct Row { long in; long value; bool out; };
    const Row rows[] = {{0, 0, false}, {102, 102, false}, {cap, cap, false}, {cap + 1, cap, true},
                        {2000000000L, cap, true}, {-1, 0, true}, {-2000000000L, 0, true}};
    for (const Row& r : rows) {
        const ClampedCount c = clampSavedCount(r.in);
        CHECK(c.value == r.value);
        CHECK(c.outOfRange == r.out);
    }
    CHECK(clampSavedCount(7, 5).value == 5);
    CHECK(clampSavedCount(5, 5).outOfRange == false);
}

TEST_CASE("logistics save counts: a CellFile-style reader feeds the clamp, absent key leaves 0") {
    CellFile file{{{"PilotCount", 2000000000L}, {"InventoryCount", 11}}};
    long pilots = 0, inventory = 0, missing = 0;
    file.readIdLong("PilotCount", pilots);
    file.readIdLong("InventoryCount", inventory);
    file.readIdLong("NoSuchCount", missing);
    CHECK(clampSavedCount(pilots).value == kMaxSavedCount);
    CHECK(clampSavedCount(inventory).value == 11);
    CHECK_FALSE(clampSavedCount(missing).outOfRange);
}

TEST_CASE("logistics save counts: every shipped fixture count is within the cap") {
    for (const char* name : {"after_mc2_01.fit", "after_mc2_02.fit", "after_mc2_03.fit", "after_mc2_04.fit",
                             "after_mc2_05.fit", "after_mc2_07.fit", "gulag_0_5_1_mc2_10.fit"}) {
        std::ifstream in(std::string(MC2_REPO_ROOT) + "/tests/fixtures/saves/" + name, std::ios::binary);
        REQUIRE(in);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();
        for (const char* key : {"PilotCount", "InventoryCount"}) {
            const auto at = text.find(std::string(" ") + key + " =");
            if (at == std::string::npos) continue;
            const long v = std::strtol(text.c_str() + text.find('=', at) + 1, nullptr, 10);
            INFO(name << " " << key << " = " << v);
            CHECK_FALSE(clampSavedCount(v).outOfRange);
        }
    }
}

TEST_CASE("logistics save version: part and special-area counts are capped, never truncating a valid file") {
    for (const long cap : {kMaxSavedParts, kMaxSavedSpecialAreas}) {
        CHECK(clampSavedCount(cap, cap).value == cap);
        CHECK_FALSE(clampSavedCount(cap, cap).outOfRange);
        CHECK(clampSavedCount(cap + 1, cap).outOfRange);
        CHECK(clampSavedCount(cap + 1, cap).value == cap);
        // 2^32-1 read as an unsigned long into a 32-bit long is -1; on a 64-bit long it is just over the cap
        CHECK(clampSavedCount(static_cast<long>(static_cast<unsigned long>(4294967295u)), cap).outOfRange);
    }
    CHECK(clampSavedCount(96, kMaxSavedParts).value == 96);  // largest shipped mission
}

TEST_CASE("logistics save counts: savedCountsValid refuses each oversized count independently, accepts exactly the cap") {
    const long cap = kMaxSavedCount;
    for (const char* key : {"PilotCount", "InventoryCount", "HiredPilotCount"}) {
        CellFile over{{{"PilotCount", 100}, {"InventoryCount", 100}, {"HiredPilotCount", 1}}};
        over.values[key] = cap + 1;
        const char* offender = nullptr;
        CHECK_FALSE(savedCountsValid(over, &offender));
        CHECK(std::string(offender) == key);
        CellFile negative{{{key, -1}}};
        CHECK_FALSE(savedCountsValid(negative));
        CellFile exact{{{"PilotCount", cap}, {"InventoryCount", cap}, {"HiredPilotCount", cap}}};
        CHECK(savedCountsValid(exact));
    }
    CellFile legacy{{}};   // an old save without the counts reads as 0 and loads
    CHECK(savedCountsValid(legacy));
}

TEST_CASE("logistics save counts: the writer refuses a roster the loader would refuse") {
    const long cap = kMaxSavedCount;
    CHECK(writableCounts(102, 300, 5, 0));
    CHECK(writableCounts(cap, cap, cap, 0));
    CHECK_FALSE(writableCounts(cap + 1, 0, 0, 0));
    CHECK_FALSE(writableCounts(0, cap + 1, 0, 0));
    CHECK_FALSE(writableCounts(0, 0, cap + 1, 0));
}

TEST_CASE("custom variants obey the reader cap on save") {
    using namespace mc2::logistics_save;
    CHECK(writableCounts(0, 0, 0, kMaxSavedVariants));
    CHECK_FALSE(writableCounts(0, 0, 0, kMaxSavedVariants + 1));
}
