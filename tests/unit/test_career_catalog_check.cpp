// Trigger paths: code/career_catalog_check.h, code/career_catalog_check.cpp (the offline check of the career's map catalogue).
#include "doctest.h"
#include "career_catalog_check.h"
#include <string>
#include <utility>

using namespace mc2::career;
using namespace mc2::career::check;
namespace facts = mc2::facts;

namespace {
constexpr int objMech = 10, objVehicle = 20, objOther = 30;
constexpr std::uint32_t mechValue = 100, lowCandidate = 50, highCandidate = 300;

std::string part(int objectNumber, int index) {
    return "ul ObjectNumber = " + std::to_string(objectNumber) + "\nc TeamID = 1\nc CommanderID = 1\nul Pilot = " + std::to_string(index) +
           "\nf PositionX = " + std::to_string(100 * index) + "\nf PositionY = " + std::to_string(100 * index) +
           "\nl Active = 1\nl Exists = 1\nf Damage = 0\nul SquadNum = 0\nl[1] IndicesOfAlternatives = -1\n\n";
}
// Enemy parts in the given numbers, and the settings a listed mission needs.
std::string fixture(int mechs, int vehicles, int others) {
    std::string text = "[MissionSettings]\nst MissionName = \"T\"\nst Blurb2 = \"b\"\nf DropWeightLimit = 120\n"
                       "[PartStart]\nl PlayerPart = 1\n[Team0Objectives]\nul NumObjectives = 1\n[Team0Objective0]\nul Priority = 1\nul NumConditions = 1\n"
                       "[Team0Objective0Condition0]\nst ConditionSpeciesString = \"DestroyAllEnemyUnits\"\n[Parts]\nul NumParts = " +
                       std::to_string(mechs + vehicles + others) + "\n";
    int index = 1;
    for (const auto& [object, count] : {std::pair{objMech, mechs}, std::pair{objVehicle, vehicles}, std::pair{objOther, others}})
        for (int i = 0; i < count; ++i, ++index) text += "[Part" + std::to_string(index) + "]\n" + part(object, index);
    return text;
}
Ask ask() {
    Ask a;
    a.inputs.type = [](std::uint32_t n, std::string_view) {
        return n == objOther ? facts::TypeInfo{facts::MoverClass::Other, 0, true}
             : n == objVehicle ? facts::TypeInfo{facts::MoverClass::Vehicle, 10, true} : facts::TypeInfo{facts::MoverClass::Mech, 50, true};
    };
    a.inputs.readFile = [](std::string_view) -> std::optional<std::string> { return std::string(); };   // every script read, none names a unit
    a.battleValue = [](const facts::Unit& u) -> std::optional<std::uint32_t> {
        if (u.objectNumber == objOther) return std::nullopt;
        return mechValue;
    };
    return a;
}
Candidate candidate(std::uint32_t object, std::uint32_t value) {
    Candidate c;
    c.objectNumber = object;
    c.csv = "c";
    c.battleValue = value;
    c.mounted = true;
    return c;
}
}

TEST_CASE("Career catalogue check: free, fixed and unknown units; an unknown battle value is in no sum") {
    constexpr int mechs = 3, vehicles = 2, others = 1;
    Source s{"", "t01", fixture(mechs, vehicles, others), {}, true};
    const Line l = checkOne(s, ask());
    CHECK(l.listed);
    CHECK(l.free == mechs);
    CHECK(l.fixed == vehicles);
    CHECK(l.unknown == others);
    CHECK(l.unknownBv == others);
    CHECK(l.fixedBv == vehicles * mechValue);
    CHECK(l.eligibleBv == mechs * mechValue);
    CHECK_FALSE(l.lowest);   // a part without a value leaves the range open: it is not filled in
    CHECK(tsvRow(l) == "\tt01\t\t\t\n");

    // With every value known the planner's lowest and highest come from the candidates, in percent of the authored total.
    Ask known = ask();
    known.candidates = {candidate(1, lowCandidate), candidate(2, highCandidate)};
    const Line r = checkOne({"", "t02", fixture(mechs, vehicles, 0), {}, true}, known);
    const std::int64_t total = (mechs + vehicles) * mechValue;
    REQUIRE(r.lowest);
    REQUIRE(r.highest);
    CHECK(*r.lowest == percentOf(vehicles * mechValue + mechs * lowCandidate, total));
    CHECK(*r.highest == percentOf(vehicles * mechValue + mechs * highCandidate, total));
    CHECK(r.lance == "?");   // no lightest mech given for the base game: the column says so
    CHECK(summaryLine(std::vector<Line>{r}).find("of 1 missions") != std::string::npos);
}

TEST_CASE("Career catalogue check: a mission whose file cannot be read is not listed, the run goes on") {
    const std::vector<Source> sources{{"", "gone", std::nullopt, "no such file", true}, {"", "t01", fixture(1, 0, 0), {}, true}};
    const auto lines = checkAll(sources, ask());
    REQUIRE(lines.size() == sources.size());
    CHECK_FALSE(lines[0].listed);
    CHECK(lines[0].why.find("no such file") != std::string::npos);
    CHECK_FALSE(lines[0].read);
    CHECK(lines[1].listed);
    CHECK(lines[1].read);
}
