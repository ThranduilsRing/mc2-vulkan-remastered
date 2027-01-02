// Trigger: code/mech_quirks.h, data/career/mech_quirks.fit, the MechQuirks rule of code/game_rules.h.
#include "doctest.h"
#include "mech_quirks.h"
#include "game_rules.h"
#include "inifile.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

using namespace mc2::mech_quirks;

namespace {
std::string repoFile(const std::string& path) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
std::string shipped() { return repoFile("data/career/mech_quirks.fit"); }
const Table& table() {
    static const Table t = readTable(shipped(), [](const std::string& line) { FAIL(line); });
    return t;
}
std::size_t headers(const std::string& text, const std::string& prefix) {
    std::size_t n = 0;
    for (auto at = text.find("\n[" + prefix); at != std::string::npos; at = text.find("\n[" + prefix, at + 1)) ++n;
    return n;
}
// The tracked list of the stock install's files: a chassis is found by the name of its file there.
bool stockHas(const std::string& stem) { return repoFile("tools/mc2data/stock_data.md5").find("  data/objects/" + stem + ".csv") != std::string::npos; }
const EffectDef& def(const Pair& p, bool good) { return table().effects[static_cast<std::size_t>(good ? p.good : p.bad)]; }
std::string rulesFitText(const mc2::rules::GameRules& g) {
    const std::string path = "mech_quirks_rules.fit";
    {
        FitIniFile out;
        REQUIRE(out.create(path.c_str()) == NO_ERR);
        mc2::rules::writeFit(out, g, true);
        out.close();
    }
    std::ifstream in(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    in.close();
    std::remove(path.c_str());
    return text;
}
mc2::rules::GameRules rulesFitRead(const mc2::rules::GameRules& g) {
    const std::string path = "mech_quirks_rules_back.fit";
    {
        FitIniFile out;
        REQUIRE(out.create(path.c_str()) == NO_ERR);
        mc2::rules::writeFit(out, g, true);
        out.close();
    }
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    const mc2::rules::GameRules back = mc2::rules::readFit(in);
    in.close();
    std::remove(path.c_str());
    return back;
}
}  // namespace

TEST_CASE("Mech quirks: the data file has the types and the lines, each found by a stock file name") {
    constexpr std::size_t kTypes = 29, kLines = 7;   // the design's numbers; the file text is counted too, so a dropped section shows
    const std::string text = shipped();
    CHECK(table().chassis.size() == kTypes);
    CHECK(table().chassis.size() == headers(text, "Chassis"));
    CHECK(table().variants.size() == kLines);
    CHECK(table().variants.size() == headers(text, "Variant"));
    for (const ChassisRow& c : table().chassis) CHECK_MESSAGE(stockHas(c.file), c.file);
    for (const VariantRow& v : table().variants) {
        CHECK_MESSAGE(stockHas(v.chassis), v.chassis);
        CHECK(quirksOf(table(), v.chassis + ".csv", v.name).words.find("; ") != std::string::npos);   // the line joins its own chassis
    }
    // A name with a directory and another case finds the same chassis; a line of another chassis finds nothing of its own.
    const ChassisRow& first = table().chassis.front();
    CHECK(quirksOf(table(), "data/objects/" + first.file + ".CSV", "") == quirksOf(table(), first.file, ""));
    CHECK(quirksOf(table(), first.file, table().variants.front().name).words.find("; ") == std::string::npos);
}

TEST_CASE("Mech quirks: every type and line is one good and one bad side, worth the same within half a point") {
    const auto sound = [](const Pair& p) {
        CHECK(p.good != p.bad);
        CHECK(std::abs(def(p, true).worth - def(p, false).worth) <= 5);   // tenths of a percent
    };
    for (const ChassisRow& c : table().chassis) sound(c.pair);
    for (const PastRow& h : table().pasts) for (const Pair& p : h.pairs) sound(p);
    for (const VariantRow& v : table().variants) {
        sound(v.pair);
        for (const ChassisRow& c : table().chassis)
            if (c.file == v.chassis)
                for (int a : {c.pair.good, c.pair.bad}) for (int b : {v.pair.good, v.pair.bad}) CHECK_MESSAGE(a != b, v.name);   // an effect never stands twice
    }
    // Every effect has both sides worded and a size.
    for (const EffectDef& e : table().effects) { CHECK(!e.up.empty()); CHECK(!e.down.empty()); CHECK(e.size > 0); }
}

TEST_CASE("Mech quirks: every allowed mix stays within a few percent of battle value") {
    int mixes = 0, withPast = 0;
    const auto check = [&](const std::string& file, const std::string& variant) {
        const Quirks own = quirksOf(table(), file, variant);
        CHECK(own.battleTenths >= -20);
        CHECK(own.battleTenths <= 23);
        ++mixes;
        for (int h = 0; h < static_cast<int>(table().pasts.size()); ++h)
            for (int p = 0; p < static_cast<int>(table().pasts[static_cast<std::size_t>(h)].pairs.size()); ++p) {
                const Quirks all = quirksOf(table(), file, variant, PastId{h, p});
                if (all == own) continue;   // the pair repeats an effect of the type or line: not an allowed mix
                CHECK(all.battleTenths >= -20);
                CHECK(all.battleTenths <= 23);
                ++withPast;
            }
    };
    for (const ChassisRow& c : table().chassis) {
        check(c.file, "");
        for (const VariantRow& v : table().variants) if (v.chassis == c.file) check(c.file, v.name);
    }
    CHECK(mixes > 0);
    CHECK(withPast > mixes);
    // Each history leaves a free pair for every type and line: one is always found (the machine's number picks among them).
    for (const ChassisRow& c : table().chassis)
        for (int h = 0; h < static_cast<int>(table().pasts.size()); ++h) {
            bool free = false;
            for (int p = 0; p < static_cast<int>(table().pasts[static_cast<std::size_t>(h)].pairs.size()); ++p) free = free || !(quirksOf(table(), c.file, "", PastId{h, p}) == quirksOf(table(), c.file, ""));
            CHECK_MESSAGE(free, c.file);
        }
}

TEST_CASE("Mech quirks: the rule is written only when on and comes back on") {
    mc2::rules::GameRules on;
    on.mechQuirks = true;
    CHECK(mc2::rules::find("MechQuirks").has_value());
    CHECK(rulesFitRead(on).mechQuirks);
    CHECK(rulesFitRead(on) == on);
    CHECK(rulesFitText(on).find("MechQuirks") != std::string::npos);

    const std::string text = mc2::rules::rulesetText(on);
    mc2::rules::GameRules fromText;
    std::vector<std::string> changed, problems;
    mc2::rules::applyModRulesText(fromText, text, changed, problems);
    CHECK(problems.empty());
    CHECK(fromText.mechQuirks);

    mc2::rules::GameRules off = on;
    off.mechQuirks = false;
    CHECK_FALSE(rulesFitRead(off).mechQuirks);
    CHECK(rulesFitText(off).find("MechQuirks") == std::string::npos);
    CHECK(mc2::rules::rulesetText(off).find("MechQuirks") == std::string::npos);
    // Never remembered in options.cfg, and a match plays the defaults whatever the local rules say.
    for (const mc2::rules::CfgEntry& e : mc2::rules::cfgEntries(on)) CHECK(e.key != "GameRulesMechQuirks");
    mc2::rules::GameRules cfg;
    mc2::rules::loadCfgText(cfg, "b GameRulesMechQuirks = TRUE\n");
    CHECK_FALSE(cfg.mechQuirks);
    CHECK_FALSE(mc2::rules::rulesToPublish(true, on).mechQuirks);
}

TEST_CASE("Mech quirks: a broken file gives no quirks and one log line") {
    const std::string good = shipped();
    const std::string noPair = [&] { auto s = good; s.replace(s.find("\"aimB\""), 6, "\"nonsense\""); return s; }();
    for (const std::string& bad : {std::string(), std::string("not a fit file"), good.substr(0, good.find("[Chassis")), noPair}) {
        int lines = 0;
        const Table t = readTable(bad, [&lines](const std::string&) { ++lines; });
        CHECK(lines == 1);
        CHECK(t.chassis.empty());
        CHECK(quirksOf(t, "atlas", "Claymore's Atlas", PastId{0, 0}) == Quirks{});
    }
    int lines = 0;
    readTable(good, [&lines](const std::string&) { ++lines; });
    CHECK(lines == 0);
}

TEST_CASE("Mech quirks: with the rule off nothing changes") {
    for (int value : {0, 1, 499, 1000, 1787, 2163, 1 << 20}) CHECK(corrected(value, Quirks{}) == value);
    CHECK(corrected(1000, quirksOf(table(), "bloodasp", "")) > 1000);   // a real pair does move it
    // The rules of an old campaign (the page's own changes, no MechQuirks) write the block as they did: no key, and the same text off and on-then-off.
    mc2::rules::GameRules old;
    old.heat = mc2::rules::kHeatHarsh;
    old.pilotOnly = true;
    const std::string before = rulesFitText(old);
    const std::string rulesetBefore = mc2::rules::rulesetText(old);
    mc2::rules::GameRules toggled = old;
    toggled.mechQuirks = true;
    toggled.mechQuirks = false;
    CHECK(rulesFitText(toggled) == before);
    CHECK(mc2::rules::rulesetText(toggled) == rulesetBefore);
    CHECK(before.find("MechQuirks") == std::string::npos);
}
