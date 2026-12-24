// Trigger: code/script_fight.h (1173: getunitdamage, the per-unit fight settings, their SFIT save section and state hash).
#include "doctest.h"
#include "script_fight.h"
#include "save_sections.h"

#include <algorithm>

using namespace mc2::scriptfight;

TEST_CASE("getunitdamage: a mech that lost armour reads its loss; the stock getobjectdamage rule stays for buildings") {
    // 100 armour + 50 structure, 30 armour gone: 30 points, 20 %. The stock getobjectdamage answers 0 for every mover.
    const auto hit = moverDamage(70.0f, 100.0f, 50.0f, 50.0f, false);
    CHECK(hit.points == 30);
    CHECK(hit.percent == 20);
    const auto fresh = moverDamage(100.0f, 100.0f, 50.0f, 50.0f, false);
    CHECK(fresh.points == 0);
    CHECK(fresh.percent == 0);
    CHECK(moverDamage(0.0f, 100.0f, 10.0f, 50.0f, true).percent == 100);   // destroyed reads 100 whatever is left
    CHECK(moverDamage(0.0f, 0.0f, 0.0f, 0.0f, false).percent == 0);        // no armour at all: no division
    // buildings and turrets: floor(damage / level * 100), and no damage level reads 100 % (the stock rule)
    CHECK(objectDamage(25.0f, 100.0f).percent == 25);
    CHECK(objectDamage(25.0f, 100.0f).points == 25);
    CHECK(objectDamage(0.0f, 0.0f).percent == 100);
}

TEST_CASE("setunitattackrate: 100 takes every shot and keeps the credit at 0; a lower rate spreads its shots evenly") {
    std::int32_t credit = 0;
    for (int i = 0; i < 50; ++i) CHECK(takeShot(100, credit));
    CHECK(credit == 0);
    int taken = 0;
    for (int i = 0; i < 100; ++i) taken += takeShot(30, credit) ? 1 : 0;
    CHECK(taken == 30);
    credit = 0;
    CHECK_FALSE(takeShot(50, credit));
    CHECK(takeShot(50, credit));
    CHECK_FALSE(takeShot(50, credit));
    CHECK(takeShot(50, credit));
    credit = 0;
    for (int i = 0; i < 20; ++i) CHECK_FALSE(takeShot(0, credit));
    CHECK(clampRate(250) == 100);
    CHECK(clampRate(-5) == 0);
    CHECK(clampGunnery(140) == 100);
}

TEST_CASE("fight settings: the default is the stock fight and steers no target") {
    Settings s;
    CHECK(s.isDefault());
    CHECK_FALSE(s.steersTarget());
    s.autoTarget = false;
    CHECK(s.steersTarget());
    s = {};
    s.preferredWID = 12;
    CHECK(s.steersTarget());
    s = {};
    s.preferredClass = 0;   // a class id 0 is a real preference
    CHECK(s.steersTarget());
    s = {};
    s.attackRate = 40;      // a rate alone changes the shots, not the target
    CHECK_FALSE(s.steersTarget());
    CHECK_FALSE(s.isDefault());
}

TEST_CASE("fight settings: host only in multiplayer; sensor visibility single player only") {
    CHECK(allowed(false, false));
    CHECK(allowed(true, true));
    CHECK_FALSE(allowed(true, false));
    CHECK(sensorAllowed(false));
    CHECK_FALSE(sensorAllowed(true));
}

TEST_CASE("SFIT: default pilots save nothing; a round trip keeps every field; bad payloads leave the output untouched") {
    std::vector<Entry> none{{3, {}}, {9, {}}};
    CHECK(encodeSection(none).empty());

    Settings a;
    a.attackRate = 40;
    a.shotCredit = 80;
    Settings b;
    b.autoTarget = false;
    b.faceOnly = true;
    b.preferredWID = 77;
    b.preferredClass = 2;
    b.sensorHidden = true;
    std::vector<Entry> set{{2, a}, {5, {}}, {11, b}};
    const auto bytes = encodeSection(set);
    REQUIRE_FALSE(bytes.empty());
    std::vector<Entry> back;
    REQUIRE(decodeSection(kSectionVersion, bytes, 64, back));
    REQUIRE(back.size() == 2);
    CHECK(back[0] == Entry{2, a});
    CHECK(back[1] == Entry{11, b});

    const std::vector<Entry> sentinel{{1, a}};
    auto out = sentinel;
    CHECK_FALSE(decodeSection(kSectionVersion + 1, bytes, 64, out));   // a newer layout
    CHECK(out == sentinel);
    CHECK_FALSE(decodeSection(kSectionVersion, bytes, 8, out));        // index 11 outside the warrior list
    CHECK(out == sentinel);
    auto truncated = bytes;
    truncated.pop_back();
    CHECK_FALSE(decodeSection(kSectionVersion, truncated, 64, out));
    CHECK(out == sentinel);
    Settings badRate;
    badRate.attackRate = 101;
    // encodeSection writes what it is given; the reader refuses a rate above 100
    CHECK_FALSE(decodeSection(kSectionVersion, encodeSection(std::vector<Entry>{{4, badRate}}), 64, out));
    CHECK(out == sentinel);
    // indices must ascend (the writer walks the warrior list in order)
    CHECK_FALSE(decodeSection(kSectionVersion, encodeSection(std::vector<Entry>{{9, a}, {4, b}}), 64, out));
    CHECK(out == sentinel);
}

TEST_CASE("SFIT is a known optional section, so a load keeps it") {
    using namespace mc2::save;
    CHECK(std::any_of(knownSections.begin(), knownSections.end(), [](const KnownSection& k) {
        return k.tag == tagScriptFight && k.maxVersion == kSectionVersion;
    }));
}

TEST_CASE("combat state hash: a default unit adds no byte, a changed one does") {
    mc2::save::Archive stock;
    hashFields(stock, Settings{});
    CHECK(stock.bytes().empty());
    mc2::save::Archive changed;
    Settings s;
    s.attackRate = 10;
    hashFields(changed, s);
    CHECK_FALSE(changed.bytes().empty());
    mc2::save::Archive hidden;
    Settings h;
    h.sensorHidden = true;
    hashFields(hidden, h);
    CHECK(hidden.bytes() != changed.bytes());
}
