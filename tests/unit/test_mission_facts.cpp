// Trigger paths: code/mission_facts.h, code/mission_facts.cpp (the one reader of a mission).
#include "doctest.h"
#include "mission_facts.h"
#include <algorithm>
#include <cstring>
#include <string>

using namespace mc2::facts;

namespace {
std::string part(int objectNumber, int team, int commander, int pilot, float x, float y, int squad = 0, const char* alt = "-1", int active = 1, int damage = 0) {
    return "ul ObjectNumber = " + std::to_string(objectNumber) + "\nc TeamID = " + std::to_string(team) + "\nc CommanderID = " + std::to_string(commander) +
           "\nul Pilot = " + std::to_string(pilot) + "\nf PositionX = " + std::to_string(x) + "\nf PositionY = " + std::to_string(y) +
           "\nl Active = " + std::to_string(active) + "\nl Exists = 1\nf Damage = " + std::to_string(damage) + "\nul SquadNum = " + std::to_string(squad) +
           "\nl[" + std::to_string(1 + std::count(alt, alt + std::strlen(alt), ',')) + "] IndicesOfAlternatives = " + alt + "\n\n";
}
// 1 player mech, 2 player vehicle, 3 and 4 enemies at one place, 5 enemy in a squad with 6, 7 dormant enemy.
std::string mission() {
    return "[Parts]\nul NumParts = 7\n[Warrior1]\nst Brain = \"PBrain\"\n[Warrior3]\nst Brain = \"Guard\"\n[Warrior7]\nst Brain = \"PBrain\"\n"
           "[Part1]\n" + part(10, 0, 0, 1, 0, 0) + "[Part2]\n" + part(20, 0, 0, 2, 5, 5) + "[Part3]\n" + part(10, 1, 1, 3, 100, 100) +
           "[Part4]\n" + part(10, 1, 1, 4, 100, 100) + "[Part5]\n" + part(10, 1, 1, 5, 200, 200, 7, "6,-1") + "[Part6]\n" + part(30, 1, 1, 6, 300, 300, 7) +
           "[Part7]\n" + part(10, 1, 1, 7, 400, 400, 0, "-1", 0) +
           "[Commander1Group:0]\nl[3] Mates = 3,4,5\n"
           "[Team0Objectives]\nul NumObjectives = 2\n"
           "[Team0Objective0]\nul NumConditions = 1\n[Team0Objective0Condition0]\nst ConditionSpeciesString = \"DestroySpecificEnemyUnit\"\nf PositionX = 100.0\nf PositionY = 100.0\n"
           "[Team0Objective1]\nul NumConditions = 1\n[Team0Objective1Condition0]\nst ConditionSpeciesString = \"DestroySpecificEnemyUnit\"\nf PositionX = 999.0\nf PositionY = 1.0\n";
}
const Inputs types{{}, [](std::uint32_t n, std::string_view) {
    return n == 20 ? TypeInfo{MoverClass::Vehicle, 10, true} : TypeInfo{MoverClass::Mech, 50, true};
}, {}};
// The same with every script readable and empty: a unit then has no reference a script could hold.
const Inputs typesRead{{}, types.type, [](std::string_view) -> std::optional<std::string> { return std::string(); }};
std::string twoParts(const std::string& first, const std::string& second, const std::string& rest = {}) {
    return "[Parts]\nul NumParts = 2\n[Part1]\n" + first + "[Part2]\n" + second + rest;
}
std::uint16_t bit(Binding b) { return static_cast<std::uint16_t>(b); }
}

TEST_CASE("Mission facts: one unit per part, with type, starter, group slot and drop weight") {
    const auto f = read("t", mission(), types);
    REQUIRE(f.units.size() == 7);
    CHECK(f.units[0].moverClass == MoverClass::Mech);
    CHECK(f.units[1].moverClass == MoverClass::Vehicle);
    CHECK(f.units[0].starter);
    CHECK(f.units[1].starter);
    CHECK_FALSE(f.units[2].starter);
    CHECK(f.dropWeight == 60);
    CHECK(f.commanders == 3);
    CHECK(f.units[3].group == 0);
    CHECK(f.units[3].mate == 1);
    CHECK(f.units[5].group == -1);
    CHECK(f.files == std::vector<std::string>{"t.fit"});
}

TEST_CASE("Mission facts: goals bind by place; two at one place are both fixed, none is reported") {
    const auto f = read("t", mission(), typesRead);
    REQUIRE(f.goals.size() == 2);
    CHECK(f.goals[0].matches == 2);
    CHECK(f.goals[0].unit == 3);
    CHECK(f.goals[1].matches == 0);
    CHECK(f.units[2].verdict == Verdict::Fixed);
    CHECK(f.units[3].verdict == Verdict::Fixed);
    CHECK(f.units[0].verdict == Verdict::Free);
    CHECK(f.units[1].verdict == Verdict::Fixed);   // a vehicle
    bool ambiguous = false, none = false;
    for (const auto& line : f.unknown) { ambiguous |= line.find("ambiguous") != std::string::npos; none |= line.find("finds no unit") != std::string::npos; }
    CHECK(ambiguous);
    CHECK(none);
}

TEST_CASE("Mission facts: squad alternatives and dormant units are fixed; nothing is free where the files do not say") {
    const auto f = read("t", mission(), types);
    CHECK(f.units[4].alternatives == std::vector<std::uint32_t>{30});
    CHECK((f.units[4].bindings & static_cast<std::uint16_t>(Binding::Squad)) != 0);
    CHECK((f.units[5].bindings & static_cast<std::uint16_t>(Binding::Squad)) != 0);
    CHECK((f.units[6].bindings & static_cast<std::uint16_t>(Binding::Dormant)) != 0);
    CHECK((f.units[2].bindings & static_cast<std::uint16_t>(Binding::SpecialBrain)) != 0);
    for (const auto& u : read("t", mission(), {}).units) CHECK(u.verdict == Verdict::Unknown);
}

TEST_CASE("Mission facts: a group a script asks for binds its mates; the digest is the same twice and moves with the files") {
    Inputs in = types;
    in.readFile = [](std::string_view name) -> std::optional<std::string> {
        if (name == "warriors/Guard.abl") return std::string("function main() { x = getObjectStatus(ClanStar0); }");
        return std::nullopt;
    };
    const auto a = read("t", mission(), in), b = read("t", mission(), in);
    CHECK(a.digest == b.digest);
    CHECK(a.scripts.unknown == 2);
    CHECK((a.units[3].bindings & static_cast<std::uint16_t>(Binding::GroupSlot)) != 0);
    CHECK(a.files == std::vector<std::string>{"t.fit", "warriors/Guard.abl"});
    CHECK(a.digest != read("t", mission(), types).digest);
}

TEST_CASE("ownership preserves sentinels and bounds") {
    const auto f = read("t", twoParts(part(10, -1, -1, 1, 0, 0), part(10, 0, 200, 2, 5, 5)), types);
    CHECK(f.units[0].team == kNone);
    CHECK(f.units[0].commander == kNone);
    CHECK_FALSE(f.units[0].starter);
    CHECK(f.units[1].commander == 0);   // 200 is -56 in the byte the loader reads, and below -1 is 0
    CHECK(f.units[1].starter);
    CHECK((f.units[1].bindings & bit(Binding::Unreadable)) != 0);   // outside 0..7: bound, never free
    // The long form keeps the whole value: 200 is the last commander, not 0.
    auto wide = part(10, 0, 200, 2, 5, 5);
    wide.replace(wide.find("c CommanderID"), 1, "l");
    const auto longForm = read("t", twoParts(part(10, 0, 0, 1, 0, 0), wide), typesRead);
    CHECK(longForm.units[1].commander == 7);
    CHECK(longForm.units[1].verdict == Verdict::Fixed);
    CHECK(longForm.units[0].verdict == Verdict::Free);
    CHECK(f.commanders == 1);
    const auto past = read("t", twoParts(part(10, 0, 9, 1, 0, 0), part(10, 0, -5, 2, 5, 5)), types);
    CHECK(past.units[0].commander == 7);
    CHECK(past.units[1].commander == 0);
}

TEST_CASE("FIT array continuations preserve values") {
    const auto f = read("t", twoParts(part(10, 0, 0, 1, 0, 0, 1, "3,\n-1"), part(10, 0, 0, 2, 5, 5, 1),
                                      "[Commander0Group:0]\nl[2] Mates =\n1,\n2\n[Commander0Group:1]\nl[1] Mates = 1,2\n[Part3]\nul ObjectNumber = 77\n"), types);
    CHECK(f.units[1].mate == 1);
    CHECK(f.units[1].group == 0);   // the second group reads only its declared one value
    CHECK(f.units[0].alternatives == std::vector<std::uint32_t>{77});
    // A count that differs from the declared one: every named part is bound and gets no group.
    CHECK((f.units[1].bindings & bit(Binding::Unreadable)) != 0);
    // Hexadecimal values and declarations read as the loader reads them.
    const auto hex = read("t", twoParts(part(10, 0, 0, 1, 0, 0), part(10, 0, 0, 2, 5, 5), "[Commander0Group:0]\nl[0x1] Mates = 0x2\n"), typesRead);
    CHECK(hex.units[1].group == 0);
    CHECK(hex.units[0].group == -1);
    CHECK(hex.units[0].verdict == Verdict::Free);
    const auto cut = read("t", twoParts(part(10, 0, 0, 1, 0, 0), part(10, 0, 0, 2, 5, 5), "[Commander0Group:0]\nl[3] Mates = 1,2\n"), typesRead);
    CHECK(cut.units[0].group == -1);
    CHECK(cut.units[0].verdict == Verdict::Fixed);
    CHECK(cut.units[1].verdict == Verdict::Fixed);
}

TEST_CASE("authored movement protects participants") {
    const auto f = read("t", "[Parts]\nul NumParts = 4\n[Warrior2]\nPrimaryOPORD { type = Escort; target = 3; }\n[Part1]\n" + part(10, 1, 1, 1, 0, 0) +
                                 "ul OrderType = 3\n\n[Part2]\n" + part(10, 1, 1, 2, 5, 5) + "[Part3]\n" + part(10, 1, 1, 3, 9, 9) +
                                 "[Part4]\n" + part(10, 1, 1, 4, 19, 19) + "ul OrderType = 0\nul WaypointCount = 0\n", typesRead);
    CHECK((f.units[0].bindings & bit(Binding::Route)) != 0);
    CHECK((f.units[1].bindings & bit(Binding::Escort)) != 0);
    CHECK((f.units[2].bindings & bit(Binding::Escort)) != 0);
    CHECK(f.units[3].verdict == Verdict::Free);
    // The same body line inside a multi-line block, in both orders.
    for (const char* body : {"type = Escort; target = Warrior3;", "target = Warrior3; type = Escort;", "type = Escort; EscortTarget = 3;"}) {
        const auto g = read("t", std::string("[Parts]\nul NumParts = 4\n[Warrior2]\nPrimaryOPORD {\n") + body + "\n}\n[Part1]\n" + part(10, 1, 1, 1, 0, 0) +
                                     "[Part2]\n" + part(10, 1, 1, 2, 5, 5) + "[Part3]\n" + part(10, 1, 1, 3, 9, 9) + "[Part4]\n" + part(10, 1, 1, 4, 19, 19), typesRead);
        CHECK((g.units[1].bindings & bit(Binding::Escort)) != 0);
        CHECK((g.units[2].bindings & bit(Binding::Escort)) != 0);
        CHECK(g.units[3].verdict == Verdict::Free);
    }
    // A unit named on a line that is not understood is bound.
    const auto odd = read("t", "[Parts]\nul NumParts = 2\n[Warrior1]\nst Follow = Warrior2\n[Part1]\n" + part(10, 1, 1, 1, 0, 0) + "[Part2]\n" + part(10, 1, 1, 2, 5, 5), typesRead);
    CHECK(odd.units[1].verdict == Verdict::Fixed);
}

TEST_CASE("objective bindings agree with engine rules") {
    const std::string goals = "[Team0Objectives]\nul NumObjectives = 1\n[Team0Objective0]\nul NumFailureConditions = 1\n[Team0Objective0FailureCondition0]\n"
                              "st FailureConditionSpeciesString = \"DestroySpecificEnemyUnit\"\nf PositionX = 7.0\nf PositionY = 7.0\n";
    const auto f = read("t", twoParts(part(20, 1, 1, 1, 7, 7), part(10, 1, 1, 2, 7, 7), goals), types);
    REQUIRE(f.goals.size() == 1);
    CHECK(f.goals[0].matches == 2);
    CHECK(f.goals[0].unit == 2);
    // A section past the declared count is stale.
    const auto stale = read("t", twoParts(part(20, 1, 1, 1, 7, 7), part(10, 1, 1, 2, 9, 9), goals + "[Team0Objective0FailureCondition1]\nst FailureConditionSpeciesString = \"DestroySpecificEnemyUnit\"\nf PositionX = 9.0\nf PositionY = 9.0\n"), types);
    CHECK(stale.goals.size() == 1);
}

TEST_CASE("ABL tokens distinguish calls comments and group targets") {
    const auto text = twoParts(part(10, 0, 0, 1, 0, 0), part(10, 0, 0, 2, 5, 5), "[Warrior1]\nst Brain = \"PBrain\"\n[Commander0Group:0]\nl[1] Mates = 1\n[Commander0Group:1]\nl[1] Mates = 2\n");
    Inputs in = types;
    in.readFile = [](std::string_view) -> std::optional<std::string> {
        return std::string("/* getTacOrder(1) */ initOrders; // hide(2)\nx = \"show(3)\"; move(4); // PlayerLance0\nstatus(PlayerLance0 + 1);");
    };
    const auto f = read("t", text, in);
    CHECK(f.scripts.unknown == 3);
    CHECK((f.units[0].bindings & bit(Binding::GroupSlot)) == 0);
    CHECK((f.units[1].bindings & bit(Binding::GroupSlot)) != 0);
    Inputs other = types;
    other.readFile = [](std::string_view) -> std::optional<std::string> { return std::string("x = savedPlayerLance0;"); };
    CHECK((read("t", text, other).units[0].bindings & bit(Binding::GroupSlot)) == 0);
    other.readFile = [](std::string_view) -> std::optional<std::string> { return std::string("status(PlayerLance0 + 1 * 2);"); };
    CHECK((read("t", text, other).units[0].bindings & bit(Binding::GroupSlot)) != 0);   // not a known group: every group of the commander
    for (const char* call : {"status((PlayerLance0 + 1) + 1);", "status(1 + PlayerLance0);"}) {
        other.readFile = [call](std::string_view) -> std::optional<std::string> { return std::string(call); };
        CHECK((read("t", text, other).units[0].bindings & bit(Binding::GroupSlot)) != 0);   // an operand or bracket around it: any group
    }
    other.readFile = [](std::string_view) -> std::optional<std::string> { return std::string("status(PlayerLance0);"); };
    CHECK((read("t", text, other).units[1].bindings & bit(Binding::GroupSlot)) == 0);
    // The ABL headers spell the names PLAYER_LANCE1; any case and any underscores name the same group, a longer identifier none.
    for (const char* call : {"status(PLAYER_LANCE1);", "status(player_lance1);", "status(PlayerLance1);"}) {
        other.readFile = [call](std::string_view) -> std::optional<std::string> { return std::string(call); };
        const auto f2 = read("t", text, other);
        CHECK((f2.units[0].bindings & bit(Binding::GroupSlot)) == 0);
        CHECK((f2.units[1].bindings & bit(Binding::GroupSlot)) != 0);
    }
    other.readFile = [](std::string_view) -> std::optional<std::string> { return std::string("x = my_player_lance0;"); };
    CHECK((read("t", text, other).units[0].bindings & bit(Binding::GroupSlot)) == 0);
}

TEST_CASE("unresolved references prevent free verdicts") {
    const auto text = twoParts(part(10, 0, 0, 1, 0, 0), part(10, 0, 0, 2, 5, 5), "[Warrior1]\nst Brain = \"PBrain\"\n");
    CHECK(read("t", text, types).units[0].verdict == Verdict::Unknown);
    CHECK(read("t", text, typesRead).units[0].verdict == Verdict::Free);
    // An unread brain of someone else may name this unit's group.
    const auto grouped = twoParts(part(10, 0, 0, 1, 0, 0), part(10, 0, 0, 2, 5, 5), "[Warrior1]\nst Brain = \"PBrain\"\n[Warrior2]\nst Brain = \"Guard\"\n[Commander0Group:0]\nl[1] Mates = 1\n");
    Inputs in = types;
    in.readFile = [](std::string_view name) -> std::optional<std::string> { if (name == "warriors/PBrain.abl") return std::string(); return std::nullopt; };
    CHECK(read("t", grouped, in).units[0].verdict == Verdict::Unknown);
    CHECK(read("t", grouped, typesRead).units[0].verdict == Verdict::Free);
}

TEST_CASE("script source closure follows loader paths") {
    const auto text = twoParts(part(10, 0, 0, 1, 0, 0), part(10, 0, 0, 2, 5, 5), "[Warrior1]\nst Brain = \"shared\"\n[Script]\nst ScenarioScript = \"shared\"\n");
    std::vector<std::string> asked;
    Inputs in = types;
    in.readFile = [&asked](std::string_view name) -> std::optional<std::string> { asked.emplace_back(name); return std::string(); };
    const auto f = read("t", text, in);
    CHECK(f.files == std::vector<std::string>{"shared.abl", "t.fit", "warriors/shared.abl"});
    CHECK(asked.size() == 2);
}
