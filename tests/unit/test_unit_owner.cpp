// Co-op owners (code/unit_owner.h): the guest's commander, the two owner questions, and the owner rows of the state hash.
#include "doctest.h"
#include "../../code/unit_owner.h"
#include "../../code/unit_owner_local.h"
#include "save_archive.h"

#include <vector>

namespace {
using namespace mc2::owner;
// Bit n = a part names commander n. Scanned from the 24 stock mission files: 10, 15, 17, 23 and 24 have allied parts (commander 2).
constexpr std::uint32_t stockMasks[24] = {3, 3, 3, 3, 3, 3, 3, 3, 3, 7, 3, 3, 3, 3, 7, 3, 7, 3, 3, 3, 3, 3, 7, 7};
struct Unit { std::int32_t commander, team, group; bool onGui, awake; };
mc2::save::Bytes hashBytes(const Seats& seats, std::vector<Unit> units) {
    mc2::save::Archive a;
    seatFields(a, seats);
    for (auto& u : units) ownerFields(a, u.commander, u.team, u.group, u.onGui, u.awake);
    REQUIRE(a.good());
    return a.bytes();
}
}  // namespace

TEST_CASE("unit owner: the guest's commander is free of parts and of script identities") {
    for (auto mask : stockMasks) CHECK(guestCommander(mask) == 3);   // never 2: scripts mean the allied lances by it
    CHECK(guestCommander(0x01) == 3);   // only the player has parts: 1 and 2 stay the Clan's and the allies'
    CHECK(guestCommander(0x0f) == 4);   // a mod uses 3
    CHECK(guestCommander(0x2b) == 4);   // gaps: 0, 1, 3 and 5 used
    CHECK(guestCommander(0xff) == none);
    CHECK(guestCommander(0xf9) == none);   // 1 and 2 without parts are still not free
    Seats seats;
    CHECK_FALSE(pairSeats(0xff, seats)); CHECK(seats == Seats{});
    CHECK(pairSeats(0x07, seats)); CHECK(seats.commander[0] == 0); CHECK(seats.commander[1] == 3); CHECK(seats.valid());
}

TEST_CASE("unit owner: the table reaches the guest, and only the guest's id and the ones between are added") {
    const auto check = [](std::uint32_t mask, int authoredLast) {
        Seats seats; REQUIRE(pairSeats(mask, seats));
        const int guest = seats.commander[1];
        CHECK(lastCommander(authoredLast, seats) >= guest);
        CHECK(addedForCoop(guest, authoredLast, seats));
        for (int id = 0; id < commanderCount; ++id)
            CHECK(addedForCoop(id, authoredLast, seats) == (id == guest || (id > authoredLast && id <= guest)));
        for (int id = 0; id <= authoredLast; ++id) CHECK(addedForCoop(id, authoredLast, seats) == (id == guest));
    };
    for (auto mask : stockMasks) check(mask, 2);
    check(0x0f, 3); check(0x2b, 5);
    const Seats solo;
    CHECK(lastCommander(5, solo) == 5);
    for (int id = -1; id < commanderCount; ++id) CHECK_FALSE(addedForCoop(id, 5, solo));
}

TEST_CASE("unit owner: both PCs agree who is a player, and each player unit is mine on exactly one of them") {
    Seats seats; REQUIRE(pairSeats(0x03, seats));
    for (int commander = -2; commander <= commanderCount; ++commander) {
        const int mineCount = (mine(seats, 0, commander) ? 1 : 0) + (mine(seats, 1, commander) ? 1 : 0);
        CHECK(mineCount == (seats.isPlayer(commander) ? 1 : 0));
        CHECK((seats.seatOf(commander) != none) == seats.isPlayer(commander));
    }
    CHECK(seats.isPlayer(0)); CHECK(seats.isPlayer(3)); CHECK_FALSE(seats.isPlayer(1)); CHECK_FALSE(seats.isPlayer(2));
    const Seats solo;   // also today's match, where both players share commander 0
    CHECK(solo.valid()); CHECK(solo.isPlayer(0)); CHECK_FALSE(solo.isPlayer(3)); CHECK_FALSE(solo.isPlayer(none));
    CHECK(mine(solo, 0, 0)); CHECK_FALSE(mine(solo, 1, 0)); CHECK_FALSE(mine(solo, 1, none));
    for (std::int32_t guest : {0, 1, 2, 8, -2}) { Seats bad; bad.commander[1] = guest; CHECK_FALSE(bad.valid()); }
    Seats hostMoved; hostMoved.commander = {3, 4}; CHECK_FALSE(hostMoved.valid());
}

TEST_CASE("unit owner: the state hash sees every owner change at once") {
    Seats seats; REQUIRE(pairSeats(0x03, seats));
    const std::vector<Unit> units{{0, 0, 0, true, true}, {3, 0, 0, true, true}, {1, 1, 4, true, true}};
    const auto baseline = hashBytes(seats, units);
    CHECK(hashBytes(seats, units) == baseline);
    for (std::size_t i = 0; i < units.size(); ++i) {
        auto changed = units; changed[i].commander = 4; CHECK(hashBytes(seats, changed) != baseline);   // handed to somebody else
        changed = units; changed[i].team = 2; CHECK(hashBytes(seats, changed) != baseline);
        changed = units; changed[i].group = 7; CHECK(hashBytes(seats, changed) != baseline);
        changed = units; changed[i].onGui = false; CHECK(hashBytes(seats, changed) != baseline);
        changed = units; changed[i].awake = false; CHECK(hashBytes(seats, changed) != baseline);
    }
    auto swapped = units; std::swap(swapped[0].commander, swapped[1].commander);   // same totals, other owner
    CHECK(hashBytes(seats, swapped) != baseline);
    Seats other = seats; other.commander[1] = 4;
    CHECK(hashBytes(other, units) != baseline);
    CHECK(hashBytes(Seats{}, units) != baseline);   // one PC still thinks it is a shared-commander match
    auto groupBytes = [](std::int32_t point, std::vector<std::int32_t> members) {
        mc2::save::Archive a; groupFields(a, 3, 1, point, members); REQUIRE(a.good()); return a.bytes();
    };
    const auto group = groupBytes(11, {11, 12});
    CHECK(groupBytes(11, {11, 12}) == group);
    CHECK(groupBytes(11, {12, 11}) != group);   // same group number, two members exchanged
    CHECK(groupBytes(12, {11, 12}) != group);   // another point
    CHECK(groupBytes(11, {11}) != group);
    CHECK(groupBytes(0, {11, 12}) != group);    // no point
}

TEST_CASE("unit owner: the split takes the second half of the eligible parts only, after Active, Exists and destroyed") {
    const Seats seats = [] { Seats s; REQUIRE(pairSeats(0x03, s)); return s; }();
    const int guest = seats.commander[1];
    for (int eligibleCount = 1; eligibleCount <= 8; ++eligibleCount) {
        std::vector<StartPart> parts;
        StartPart enemy; enemy.commander = 1; enemy.team = 1;
        StartPart inactive; inactive.active = false;
        StartPart destroyed; destroyed.destroyed = true;
        StartPart gone; gone.exists = false;
        parts.push_back(enemy);
        for (int i = 0; i < eligibleCount; ++i) { parts.push_back({}); parts.push_back(i % 2 ? inactive : destroyed); parts.push_back(gone); }
        const auto authored = parts;
        CHECK(splitStart(parts, guest) == eligibleCount);
        int index = 0;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (!authored[i].eligible()) { CHECK(parts[i].commander == authored[i].commander); continue; }
            CHECK(parts[i].commander == (guestUnit(index, eligibleCount) ? guest : 0));
            ++index;
        }
        int guestCount = 0;
        for (const auto& part : parts) guestCount += part.commander == guest ? 1 : 0;
        CHECK(guestCount == (eligibleCount > 1 ? eligibleCount - eligibleCount / 2 : 0));   // the host keeps the smaller half
    }
}

TEST_CASE("unit owner: a co-op start is refused for a missing commander, an unproven mission or fewer than two units") {
    CHECK(coopRefusal("mc2_01", false, 3, 3) == nullptr);
    CHECK(coopRefusal("mc2_01", false, 1, 3) == oneMech);
    CHECK(coopRefusal("mc2_02", false, 8, 3) == unprovenMission);
    CHECK(coopRefusal("mc2_02", true, 8, 3) == nullptr);
    CHECK(coopRefusal("mc2_14", true, 1, 3) == oneMech);
    CHECK(coopRefusal("mc2_01", false, 3, none) == noFreeCommander);
    for (const auto name : provenMissions) CHECK(coopRefusal(name, false, 2, 3) == nullptr);
}

TEST_CASE("unit owner: the local bar holds this seat's units only") {
    Seats seats; REQUIRE(pairSeats(0x03, seats));
    const int host = seats.commander[0], guest = seats.commander[1];
    for (int commander = -1; commander <= commanderCount; ++commander) {
        CHECK(onLocalBar(seats, true, 0, 0, commander) == (commander == host));
        CHECK(onLocalBar(seats, true, 1, 0, commander) == (commander == guest));   // the guest's PC keeps Commander::home at 0
        CHECK(onLocalBar(seats, false, 0, 5, commander) == (commander == 5));
    }
}

TEST_CASE("unit owner: the roster owner and the mission-wide side follow the commander, not the position in a list") {
    Seats seats; REQUIRE(pairSeats(0x03, seats));
    for (int commander = -1; commander <= commanderCount; ++commander) CHECK(slotOf(seats, commander) == (commander == seats.commander[1] ? 1u : 0u));
    matchSeats() = seats;
    CHECK(humanSide(seats.commander[1], 0, true)); CHECK(humanSide(0, 0, true)); CHECK_FALSE(humanSide(1, 0, true)); CHECK_FALSE(humanSide(2, 0, true));
    CHECK(humanSide(5, 5, false)); CHECK_FALSE(humanSide(seats.commander[1], 0, false));   // solo: the home commander only
    matchSeats() = {};
}
