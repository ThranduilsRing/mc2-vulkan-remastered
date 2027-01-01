// Trigger paths: code/mission_start.h, code/version_table.h, mclib/mission_kind.h, mclib/vfs.cpp (kind::mounted), code/net/session.h.
#include "doctest.h"
#include "mission_start.h"
#include "net/session.h"
#include "version_table.h"
#include <string>
#include <string_view>

using namespace mc2;
using kind::Rule;

namespace {
// The ids the old name tests could meet: stock, the three named ones, a community pack, a pack of a newer importer.
constexpr std::string_view ids[] = {"", "mc1_campaign", "mw4_campaign", "mw4_battles", "compat-core", "mw4v_0101"};
constexpr auto nothingDeclared = [](std::string_view) { return false; };

start::Record full() {
    start::Record r;
    r.mission = {"mc2_06", 0x1234abcd, kind::mw4};
    r.mode = {start::Frame::Career, 2, true};
    r.rules = {2, 0, "DamageScale=150\nAI=2\n", 1};
    r.deployment.multiplierHalves = 4;
    r.deployment.dropWeight = 240;
    r.deployment.seats[0] = {3, {{"atlas-a", "pilot07", {1, 2, 3}, {{110, 2, 5}}, {40, 38}, {7, 6, 2}}}};
    r.deployment.seats[1] = {0, {{"bushwacker-x", "pilot02", {4, 5, 6}, {}, {}, {}}, {"uller-c", "pilot11", {}, {}, {}, {}}}};
    r.deployment.reservePilots = {"pilot03"};
    r.remix.strength = 130; r.remix.planner = 1;
    r.remix.directions = {{2, 5}, {3, 1}};
    r.remix.styles = {{2, 4}};
    r.remix.supportKind = 1; r.remix.supportCount = 3; r.remix.light = 2; r.remix.weather = 1; r.remix.side = 1;
    r.remix.biome = "desert"; r.remix.season = "winter"; r.remix.clauses = 0x0105;
    r.campaign = {{0, -4, 17}, {"mw4_event_a"}};
    return r;
}
std::string hex(const save::Digest& d) {
    std::string out;
    for (auto b : d) { out += "0123456789abcdef"[b >> 4]; out += "0123456789abcdef"[b & 15]; }
    return out;
}
// A section that gained a field in its second version, to show that an older body still reads.
struct Grown {
    std::uint8_t first = 0, later = 7;
    void serialize(save::Archive& a) { a(first); if (a.sectionVersion >= 2) a(later); }
    bool operator==(const Grown&) const = default;
};
}

TEST_CASE("mission kind: every rule answers for old packs exactly as the mod name tests did") {
    for (const auto id : ids) {
        CAPTURE(id);
        const auto k = kind::of(id, nothingDeclared);
        const bool mc1 = id == "mc1_campaign", mw4 = id == "mw4_campaign";
        CHECK(k.has(Rule::ScriptMovesSides) == mw4);                       // ablmc2_objects.cpp:110, ablmc2_roster.cpp:335
        CHECK(k.has(Rule::ScriptGoalMarkers) == mc1);                      // mission.cpp:1686
        CHECK(!k.has(Rule::ReservedSlots) == (id != "mc1_campaign"));      // mission_update.cpp:44, as it was written
        CHECK(k.has(Rule::FieldGuide) == (mw4 || id == "mw4_battles"));    // saveload.cpp:298, 1237; missiongui.cpp:76
        CHECK(k.has(Rule::ContractCampaign) == mw4);                       // logisticsdata_save.cpp, campaign_shell.cpp
        CHECK(k.has(Rule::NamesFromFiles) == mw4);                         // gvehicl.cpp:790, gvehicl_update.cpp:1018
        CHECK(k.has(Rule::MechSalvageOnly) == mc1);                        // campaign_hud.cpp:476
        CHECK(k.has(Rule::ServiceShell) == mc1);                           // campaign_shell.cpp, menu_save.h, userinput.cpp
        CHECK(k.has(Rule::OtherGameCampaign) == (mc1 || mw4));             // campaign_choices.h:29
        CHECK(kind::mounted(id) == k);   // nothing is mounted here: the engine's answer is the legacy one
    }
}

TEST_CASE("mission kind: a pack of a newer importer declares itself and gets the same rules") {
    const auto says = [](std::string_view said) { return [said](std::string_view word) { return word == said; }; };
    CHECK(kind::of("mw4v_0101", nothingDeclared) == kind::Kind{});   // the fault: plain MC2 rules under its own name
    CHECK(kind::of("mw4v_0101", says("kind_mw4")) == kind::legacy("mw4_campaign"));
    CHECK(kind::of("mw1_fields", says("kind_mc1")) == kind::legacy("mc1_campaign"));
    std::uint32_t every = 0;
    for (const auto& word : kind::words) {
        CAPTURE(word.capability);
        CHECK(kind::of("mw3_c1m1", says(word.capability)) == kind::Kind{}.with(word.rule));   // one word, one rule
        every |= static_cast<std::uint32_t>(word.rule);
    }
    CHECK(every == kind::allRules);
    CHECK(kind::of("mc1_campaign", says("rule_field_guide")) == kind::mc1.with(Rule::FieldGuide));   // a declaration only adds
}

TEST_CASE("own files: the old converted packs by id, every other mod only by its own declaration") {
    for (const std::string_view id : {"mc1_campaign", "mw4_campaign", "mw4_mechs", "mw4_vehicles", "mw4_objects", "bt2018_mechs",
             "mw5_mechs", "mw5-vehicles", "mw4_vehicles#scratch", "mw4_battles"})   // mw4_battles: the same converter writes it
        CHECK(kind::ownFiles(id, false));
    for (const std::string_view id : {"", "community", "compat-core", "mw4v_0101", "mw3_c1m1", "mw1_fields"}) {
        CAPTURE(id);
        CHECK_FALSE(kind::ownFiles(id, false));   // unchanged: sent as before
        CHECK(kind::ownFiles(id, true));          // "own_files" in its mod.json: never sent
    }
}

TEST_CASE("version table: the wire number is the last row; 0.2.4 shipped 18") {
    CHECK(versions::wire[0].number == 18);   // the shipped number is a fixture; the current one is read from the table everywhere
    CHECK(versions::last(versions::wire) == net::protocolVersion);
    constexpr versions::Row gap[] = {{18, "", ""}, {20, "", ""}}, twice[] = {{18, "", ""}, {18, "", ""}}, next[] = {{18, "", ""}, {19, "", ""}};
    static_assert(!versions::dense(gap) && !versions::dense(twice) && versions::dense(next) && versions::last(next) == 19);
}

TEST_CASE("start record: a plain mission is one small section; every field survives the way there and back") {
    start::Record plain;
    plain.mission.name = "mc2_01";
    const auto small = start::encode(plain);
    CHECK(small.size() == 4 + 2 + 2 + 4 + (4 + 6 + 4 + 4));   // magic, section head, the mission section; nothing else
    const auto r = full();
    const auto bytes = start::encode(r);
    REQUIRE_FALSE(bytes.empty());
    start::Record back;
    REQUIRE(start::decode(bytes, back).empty());
    CHECK(back == r);
    CHECK(start::encode(back) == bytes);
    CHECK(start::digest(back) == start::digest(r));
    CHECK(start::digest(plain) != start::digest(r));
    // The bytes of version 1 of every section are frozen here: a change that moves them must raise a row and keep reading these.
    CHECK(hex(*start::digest(r)) == "685e9709ea19a2591884e0b9f4b778666dcf28cd265bfe6e8f8a588ac20342fe");
}

TEST_CASE("start record: stock, MC1 and MW4 missions are plain, alone and in their campaigns; only real extras are not") {
    start::Record r;
    r.mission = {"mc2_01", 1, {}};
    CHECK(start::plain(r));
    for (const auto frame : {start::Frame::Campaign, start::Frame::Career})
        for (const auto k : {kind::Kind{}, kind::mc1, kind::mw4}) {
            r.mode.frame = frame; r.mission.kind = k;
            CHECK(start::plain(r));   // an ordinary campaign writes no save block and folds nothing into a hash
        }
    auto match = r; match.mode.seats = 2;
    auto rules = r; rules.rules.text = "AI=2\n";
    auto remix = r; remix.remix.strength = 70;
    auto state = r; state.campaign.values = {1};
    for (const auto& extended : {match, rules, remix, state, full()}) CHECK_FALSE(start::plain(extended));
}

TEST_CASE("start record: a mission name as long as the game allows is a record; one that cannot be written has no digest") {
    start::Record r;
    r.mission.name = std::string(33, 'a');   // over a lobby's limit, well inside Mission::missionFileName[80]
    CHECK(start::digest(r).has_value());
    r.mission.name.assign(start::maxMissionName, 'a');
    start::Record back;
    CHECK(start::decode(start::encode(r), back).empty());
    CHECK(back == r);
    r.mission.name.push_back('a');
    CHECK(start::encode(r).empty());
    CHECK_FALSE(start::digest(r).has_value());   // never the digest of nothing
}

TEST_CASE("start record: one changed field in any section changes the digest and names that section") {
    const auto r = full();
    struct Row { start::Section section; void (*change)(start::Record&); };
    const Row rows[] = {
        {start::Section::Mission, [](start::Record& x) { x.mission.kind = kind::mc1; }},
        {start::Section::Mission, [](start::Record& x) { ++x.mission.seed; }},
        {start::Section::Mode, [](start::Record& x) { x.mode.coop = false; x.deployment = {}; }},
        {start::Section::Rules, [](start::Record& x) { x.rules.unitAi = 0; }},
        {start::Section::Rules, [](start::Record& x) { x.rules.text[12] = '2'; }},
        {start::Section::Deployment, [](start::Record& x) { x.deployment.seats[1].units[0].variant = "bushwacker-y"; }},
        {start::Section::Deployment, [](start::Record& x) { x.deployment.seats[1].units[1].pilot = "pilot12"; }},
        {start::Section::Deployment, [](start::Record& x) { x.deployment.seats[1].units[0].colours[2] = 9; }},
        {start::Section::Deployment, [](start::Record& x) { x.deployment.seats[0].units[0].loadout[0].x = 3; }},
        {start::Section::Deployment, [](start::Record& x) { ++x.deployment.seats[0].givenQuarters; }},
        {start::Section::Deployment, [](start::Record& x) { ++x.deployment.dropWeight; }},
        {start::Section::Remix, [](start::Record& x) { x.remix.styles[0].value = 5; }},
        {start::Section::Remix, [](start::Record& x) { ++x.remix.planner; }},
        {start::Section::Campaign, [](start::Record& x) { x.campaign.values[1] = 4; }},
    };
    for (const auto& row : rows) {
        auto other = r;
        row.change(other);
        REQUIRE(start::digest(other).has_value());
        CHECK(start::digest(other) != start::digest(r));
        REQUIRE(start::firstDifference(r, other).has_value());
        CHECK(*start::firstDifference(r, other) == row.section);
        CHECK_FALSE(start::differs(row.section).empty());
    }
    CHECK_FALSE(start::firstDifference(r, r).has_value());
    CHECK(start::differs(start::Section::Deployment) == "The two games have different lance lists.");
}

TEST_CASE("start record: what cannot be a start has no bytes, and is refused when it arrives") {
    struct Row { std::string_view reason; void (*change)(start::Record&); };
    const Row rows[] = {
        {"mission name", [](start::Record& x) { x.mission.name.clear(); }},
        {"mission name", [](start::Record& x) { x.mission.name = "a/b"; }},
        {"mission name", [](start::Record& x) { x.mission.name = std::string("a\0b", 3); }},
        {"mission kind", [](start::Record& x) { x.mission.kind.rules = 1u << 20; }},
        {"mode", [](start::Record& x) { x.mode.seats = 1; }},
        {"unit ai", [](start::Record& x) { x.rules.unitAi = 2; }},
        {"rules text", [](start::Record& x) { x.rules.text += '\t'; }},
        {"lance lists without co-op", [](start::Record& x) { x.mode.coop = false; }},
        {"multiplier", [](start::Record& x) { x.deployment.multiplierHalves = 6; }},
        {"variant name", [](start::Record& x) { x.deployment.seats[0].units[0].variant.clear(); }},
        {"pilot name", [](start::Record& x) { x.deployment.seats[1].units[1].pilot.clear(); }},
        {"pilot twice", [](start::Record& x) { x.deployment.seats[1].units[0].pilot = "pilot07"; }},
        {"pilot twice", [](start::Record& x) { x.deployment.reservePilots[0] = "pilot11"; }},
        {"mission plan without a career", [](start::Record& x) { x.mode.frame = start::Frame::Campaign; }},
        {"strength", [](start::Record& x) { x.remix.strength = 0; }},
        {"group order", [](start::Record& x) { x.remix.directions[1].group = 2; }},
        {"campaign state without a campaign", [](start::Record& x) { x.mode.frame = start::Frame::Single; x.remix = {}; }},
    };
    CHECK(start::invalid(full()).empty());
    for (const auto& row : rows) {
        auto bad = full();
        row.change(bad);
        CHECK(start::invalid(bad) == row.reason);
        CHECK(start::encode(bad).empty());
        CHECK_FALSE(start::digest(bad).has_value());
    }
    auto five = full(); five.deployment.seats[0].units.resize(5, five.deployment.seats[1].units[1]);
    CHECK(start::encode(five).empty());   // over a bound: the fifth mech (and its pilot twice)
    // Arriving bytes: a record with no mission at all, then the envelope faults.
    start::Record out, untouched;
    save::Archive bare; auto head = start::recordMagic; bare(head);
    CHECK(start::decode(bare.bytes(), out) == "malformed mission start");
    const auto good = start::encode(full());
    auto cut = good; cut.pop_back();
    CHECK(start::decode(cut, out) == "malformed mission start");
    auto longer = good; longer.push_back(0);
    CHECK(start::decode(longer, out) == "malformed mission start");
    auto magic = good; magic[0] ^= 1;
    CHECK(start::decode(magic, out) == "malformed mission start");
    auto newer = good; newer[6] = 2;   // the mission section's version, one above this game's
    CHECK(start::decode(newer, out) == start::newerSection("mission"));
    auto unknown = good; unknown[4] = 9; unknown[5] = 0;   // a first section with an id no row has
    CHECK(start::decode(unknown, out) == start::newerSection("a part this version does not know"));
    CHECK(start::decode(save::Bytes(start::maxRecordBytes + 1), out) == "malformed mission start");
    // A default section written out anyway is a second encoding of the same record: refused.
    save::Archive twice;
    std::uint16_t id = 2, version = 1; save::Bytes body{0, 1, 0};
    twice(head, id, version); twice.sequence(body, 16);
    CHECK(start::decode(twice.bytes(), out) == "malformed mission start");
    CHECK(out == untouched);   // a refused record changes nothing
}

TEST_CASE("start record: a body written by an older version of its section still reads, with the later field at its default") {
    Grown old;
    REQUIRE(start::detail::take(save::Bytes{5}, old, 1));
    CHECK(old == Grown{5, 7});
    Grown now;
    REQUIRE(start::detail::take(save::Bytes{5, 9}, now, 2));
    CHECK(now == Grown{5, 9});
    CHECK_FALSE(start::detail::take(save::Bytes{5, 9}, now, 1));   // the stored version decides, never the reader's newest
}

TEST_CASE("start record: what the load made of it has its own versioned digest") {
    start::Resolved a, b;
    CHECK(a.commander[1] == start::noCommander);
    b.commander = {0, 3};
    CHECK(start::digest(a) != start::digest(b));
    b = a; b.enemies[5] = 1;
    CHECK(start::digest(a) != start::digest(b));
    save::Archive out; out(b);
    auto bytes = out.bytes(); bytes[0] = 2;   // a layout this game does not know
    save::Archive in(bytes); start::Resolved c; in(c);
    CHECK_FALSE(in.good());
}
