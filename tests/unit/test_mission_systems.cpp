#include "doctest.h"
#include "mission_systems.h"
#include "script_reveal.h"
#include "unit_stance.h"

#include <string>
#include <vector>

namespace {
using namespace mc2::systems;
using mc2::save::Bytes;
using mc2::save::SectionContainer;

std::vector<std::string> g_calls;

Bytes saveA() { return {1, 2, 3}; }
Bytes saveEmpty() { return {}; }
void freshA() { g_calls.push_back("freshA"); }
void freshB() { g_calls.push_back("freshB"); }
bool restoreFail(std::span<const std::uint8_t>, std::uint32_t) { g_calls.push_back("restoreA"); return false; }
bool restoreOk(std::span<const std::uint8_t>, std::uint32_t) { g_calls.push_back("restoreB"); return true; }

constexpr std::uint32_t kTagA = mc2::save::fourcc('T', 'S', 'T', 'A');
constexpr std::uint32_t kTagB = mc2::save::fourcc('T', 'S', 'T', 'B');
constexpr MissionSystem rowA{"a", kTagA, 3, saveA, freshA, restoreFail, "a_section"};
constexpr MissionSystem rowB{"b", kTagB, 1, saveEmpty, freshB, restoreOk, "b_section"};
constexpr const MissionSystem* fake[] = {&rowA, &rowB};

Bytes encode(const SectionContainer& c) {
    Bytes out;
    REQUIRE(mc2::save::encodeSections(c, out));
    return out;
}
}  // namespace

TEST_CASE("mission systems: writeBlocks equals the hand-written add and skips a row without bytes") {
    SectionContainer viaRows, byHand;
    writeBlocks(viaRows, fake);
    byHand.add(kTagA, 3, false, {1, 2, 3});
    CHECK(encode(viaRows) == encode(byHand));
    CHECK(viaRows.find(kTagB) == nullptr);
}

TEST_CASE("mission systems: readBlocks runs fresh for every row in order, rejects once by name and goes on") {
    SectionContainer none, both;
    g_calls.clear();
    std::vector<std::string> rejected;
    readBlocks(none, fake, [&](std::string_view r) { rejected.emplace_back(r); });
    CHECK(g_calls == std::vector<std::string>{"freshA", "freshB"});
    CHECK(rejected.empty());

    both.add(kTagA, 3, false, {9});
    both.add(kTagB, 1, false, {9});
    g_calls.clear();
    readBlocks(both, fake, [&](std::string_view r) { rejected.emplace_back(r); });
    CHECK(g_calls == std::vector<std::string>{"freshA", "restoreA", "freshB", "restoreB"});
    CHECK(rejected == std::vector<std::string>{"a_section"});
}

TEST_CASE("mission systems: the real rows are stance then probe_cells with the versions their systems write") {
    const auto rows = all();
    REQUIRE(rows.size() >= 2);
    CHECK(std::string(rows[0]->name) == "stance");
    CHECK(std::string(rows[1]->name) == "probe_cells");
    CHECK(rows[0]->tag == mc2::save::tagStance);
    CHECK(rows[0]->version == mc2::stance::kSectionVersion);
    CHECK(rows[1]->tag == mc2::save::tagProbeCells);
    CHECK(rows[1]->version == script_reveal::ProbeCells::kSectionVersion);
    CHECK(std::string(rows[0]->rejectName) == "stance_section");
    CHECK(std::string(rows[1]->rejectName) == "probe_cells_section");
}

TEST_CASE("mission systems: the container reader knows a tag that stands only in a row") {
    using namespace mc2::save;
    for (const auto& k : knownSections) {
        CHECK(k.tag != tagStance);
        CHECK(k.tag != tagProbeCells);
    }
    SectionContainer c;
    c.add(tagProbeCells, 1, false, {0, 0, 0, 0});
    c.add(tagStance, 1, false, {0, 0, 0, 0});
    SectionContainer back;
    REQUIRE(decodeSections(encode(c), back));
    CHECK(back.find(tagStance) != nullptr);
    CHECK(back.find(tagProbeCells) != nullptr);

    SectionContainer unknown;  // an optional tag in no row is skipped
    unknown.add(fourcc('N', 'O', 'P', 'E'), 1, false, {1});
    SectionContainer skipped;
    REQUIRE(decodeSections(encode(unknown), skipped));
    CHECK(skipped.sections.empty());

    SectionContainer newer;  // a row tag with a newer version than the row says is refused
    newer.add(tagStance, all()[0]->version + 1, false, {0, 0, 0, 0});
    SectionContainer refused;
    CHECK_FALSE(decodeSections(encode(newer), refused));
}

TEST_CASE("mission systems: the real rows restore what they save and reset on a missing block") {
    mc2::stance::table().fill(mc2::stance::UnitStance::Default);
    mc2::stance::table()[7] = mc2::stance::UnitStance::Aggressive;
    SectionContainer c;
    writeBlocks(c, all());
    REQUIRE(c.find(mc2::save::tagStance) != nullptr);
    mc2::stance::table()[7] = mc2::stance::UnitStance::Default;
    readBlocks(c, all(), [](std::string_view) { FAIL("unexpected reject"); });
    CHECK(mc2::stance::table()[7] == mc2::stance::UnitStance::Aggressive);
    readBlocks(SectionContainer{}, all(), [](std::string_view) { FAIL("unexpected reject"); });
    CHECK(mc2::stance::table()[7] == mc2::stance::UnitStance::Default);
}
