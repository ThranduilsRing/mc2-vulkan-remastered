#include "doctest.h"
#include "canon_variants.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace {
// Rows in the wrong order for madcat ("Prime" before "A"): the loader must reject it.
const char* kUnsorted =
    "CanonVariants 1\n"
    "Count 3\n"
    "madcat|Mad Cat Prime|2000\n"
    "madcat|Mad Cat A|-1\n"
    "owens|Owens A|900\n";
const char* kSorted =
    "CanonVariants 1\n"
    "Count 3\n"
    "madcat|Mad Cat A|-1\n"
    "madcat|Mad Cat Prime|2000\n"
    "owens|Owens A|900\n";

std::optional<mc2canon::CanonTable> parse(const std::string& text) {
    std::istringstream input(text);
    return mc2canon::readCanonTable(input);
}
} // namespace

TEST_CASE("canon_variants: accepts a small table and answers lookups") {
    const auto table = parse(kSorted);
    REQUIRE(table.has_value());
    CHECK(table->rows.size() == 3);
    CHECK(mc2canon::canonForStem(*table, "madcat").size() == 2);
    CHECK(mc2canon::canonForStem(*table, "nope").empty());
    const auto prime = mc2canon::findCanon(*table, "madcat", "MadCat prime");
    REQUIRE(prime.has_value());
    CHECK(prime->bv == 2000);
    CHECK(!mc2canon::findCanon(*table, "owens", "Mad Cat A").has_value());
}

TEST_CASE("canon_variants: findCanon treats Mad Cat and MadCat alike") {
    const auto table = parse(kSorted);
    REQUIRE(table.has_value());
    const auto spaced = mc2canon::findCanon(*table, "madcat", "Mad Cat A");
    const auto joined = mc2canon::findCanon(*table, "madcat", "MadCatA");
    REQUIRE(spaced.has_value());
    REQUIRE(joined.has_value());
    CHECK(spaced->label == joined->label);
    CHECK(mc2canon::findCanon(*table, "madcat", "mad-cat a").has_value());
    CHECK_FALSE(mc2canon::findCanon(*table, "madcat", "---").has_value());
    CHECK(mc2canon::normalizeVariantKey("Mad Cat-2") == "madcat2");
}

TEST_CASE("canon_variants: rejects malformed tables") {
    CHECK_FALSE(parse(kUnsorted).has_value());
    CHECK_FALSE(parse("CanonVariants 1\nCount 2\nmadcat|Mad Cat|1\nmadcat|MadCat|2\n").has_value()); // duplicate key
    CHECK_FALSE(parse("CanonVariants 1\nCount 2\nmadcat|A|1\n").has_value());                     // count too high
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat|A|1\nmadcat|B|1\n").has_value());         // count too low
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat|A|-2\n").has_value());
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat|A \"x\"|1\n").has_value());
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat|A|1\nextra\n").has_value());
    CHECK_FALSE(parse("CanonVariants 2\nCount 0\n").has_value());
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nMadCat|A|1\n").has_value()); // stem not lower-case
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat||1\n").has_value());
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat|A|1x\n").has_value());
    CHECK_FALSE(parse("CanonVariants 1\nCount 1\nmadcat|A|1|2\n").has_value());
    CHECK_FALSE(parse("").has_value());
    CHECK(parse("CanonVariants 1\nCount 0\n").has_value());
}

TEST_CASE("canon_variants: buildEntries drops stock names") {
    const auto table = parse(kSorted);
    REQUIRE(table.has_value());
    const auto entries = mc2canon::buildEntries(*table, "madcat", {"MadCat A", "Other"});
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].label == "Mad Cat Prime");
    CHECK(mc2canon::buildEntries(*table, "madcat", {}).size() == 2);
    CHECK(mc2canon::buildEntries(*table, "nope", {}).empty());
}

// GAMEPLAY-10 data: the checked-in table (tools/canon_variants/sarna_snapshot.py -> make_table.py) parses strictly and
// carries the pinned counts. Regenerating the table must update these two numbers in the same commit.
TEST_CASE("canon_variants: checked-in Sarna table parses with the pinned counts") {
    const auto path = std::filesystem::path(MC2_CANON_SOURCE_ROOT) / "data" / "defs" / "ui" / "canon_variants.txt";
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    const auto table = mc2canon::readCanonTable(input);
    REQUIRE(table.has_value());
    std::set<std::string> stems;
    for (const auto& row : table->rows) stems.insert(row.stem);
    CHECK(table->rows.size() == 866);
    CHECK(stems.size() == 67);
    // Spot checks: an Inner Sphere designation, an Omni prime named like the MC2 stock variant, and a pair stem.
    CHECK(mc2canon::findCanon(*table, "atlas", "AS7-D").has_value());
    CHECK(mc2canon::findCanon(*table, "madcat", "MadCat Prime").has_value());
    CHECK(mc2canon::canonForStem(*table, "bloodasp2").size() == mc2canon::canonForStem(*table, "bloodasp").size());
}

TEST_CASE("canon_variants: listVariants marks inStock for three chassis") {
    const auto table = parse("CanonVariants 1\nCount 5\nanubis|ABS-3L|951\nanubis|ABS-3R|970\n"
                             "atlas|AS7-D|1897\nmadcat|Mad Cat A|-1\nmadcat|Prime|2000\n");
    REQUIRE(table.has_value());
    const auto anubis = mc2canon::listVariants(*table, "anubis", {"abs-3l"});
    REQUIRE(anubis.size() == 2);
    CHECK(anubis[0].inStock);
    CHECK_FALSE(anubis[1].inStock);
    const auto atlas = mc2canon::listVariants(*table, "atlas", {});
    REQUIRE(atlas.size() == 1);
    CHECK_FALSE(atlas[0].inStock);
    const auto cat = mc2canon::listVariants(*table, "madcat", {"MadCat A", "Prime"});
    REQUIRE(cat.size() == 2);
    CHECK(cat[0].inStock);
    CHECK(cat[1].inStock);
    CHECK(mc2canon::listVariants(*table, "nope", {}).empty());
}

TEST_CASE("canon_variants: a canon-only selection never assigns a variant") {
    const auto table = parse("CanonVariants 1\nCount 2\nanubis|ABS-3L|951\nanubis|ABS-3R|-1\n");
    REQUIRE(table.has_value());
    const std::vector<std::string> stock{"ABS-3L"};
    const auto canonOnly = mc2canon::classifySelection(*table, "anubis", "ABS-3R", stock);
    CHECK_FALSE(canonOnly.assignVariant);
    REQUIRE(canonOnly.readout.has_value());
    CHECK(mc2canon::readoutText(*canonOnly.readout) == "Sarna BV unknown");
    const auto stocked = mc2canon::classifySelection(*table, "anubis", "abs 3l", stock);
    CHECK(stocked.assignVariant);
    REQUIRE(stocked.readout.has_value());
    CHECK(mc2canon::readoutText(*stocked.readout) == "Sarna BV 951");
    const auto unknown = mc2canon::classifySelection(*table, "anubis", "My Design", stock);
    CHECK(unknown.assignVariant);
    CHECK_FALSE(unknown.readout.has_value());
}

// GAMEPLAY-10 closeout: the lab's dropdown source (canonForStem / buildEntries) lists exactly the checked-in number of
// canon entries per stock chassis. Counts live in tests/unit/canon_stock_counts.txt (stem|canon_rows|matched|offered).
TEST_CASE("canon_variants: per-stock-chassis canon counts match the checked-in table") {
    const auto root = std::filesystem::path(MC2_CANON_SOURCE_ROOT);
    std::ifstream tableIn(root / "data" / "defs" / "ui" / "canon_variants.txt", std::ios::binary);
    REQUIRE(tableIn.good());
    const auto table = mc2canon::readCanonTable(tableIn);
    REQUIRE(table.has_value());
    std::ifstream expected(root / "tests" / "unit" / "canon_stock_counts.txt");
    REQUIRE(expected.good());
    std::string line;
    int checked = 0;
    while (std::getline(expected, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        std::string stem, a, b, c;
        REQUIRE(std::getline(row, stem, '|'));
        REQUIRE(std::getline(row, a, '|'));
        REQUIRE(std::getline(row, b, '|'));
        REQUIRE(std::getline(row, c));
        const size_t canonRows = std::stoul(a), matched = std::stoul(b), offered = std::stoul(c);
        INFO(stem);
        CHECK(mc2canon::canonForStem(*table, stem).size() == canonRows);
        CHECK(mc2canon::buildEntries(*table, stem, {}).size() == canonRows); // nothing stock: every row is offered
        CHECK(canonRows - matched == offered);
        ++checked;
    }
    CHECK(checked == 64);
}

// OWNER-FB-1220: the Bushwacker dropdown lists stock rows (assign a loadout) and canon-only BSW-* rows (reference
// readout only; the table carries BV, not loadouts). Pin which rows swap so a regression to "stock does nothing" is caught.
TEST_CASE("canon_variants: bushwacker dropdown, stock rows assign and BSW rows are reference only") {
    const auto table = parse(
        "CanonVariants 1\nCount 2\nbushwacker|BSW-L1|1513\nbushwacker|BSW-S2|1293\n");
    REQUIRE(table.has_value());
    const std::vector<std::string> stock{"Bushwacker Prime", "W"};
    const auto entries = mc2canon::buildEntries(*table, "bushwacker", stock);
    REQUIRE(entries.size() == 2);
    for (const char* label : {"Bushwacker Prime", "W", "an unknown design"})
        CHECK(mc2canon::classifySelection(*table, "bushwacker", label, stock).assignVariant);
    for (const auto& e : entries) {
        const auto sel = mc2canon::classifySelection(*table, "bushwacker", e.label, stock);
        CHECK_FALSE(sel.assignVariant);
        CHECK(sel.readout.has_value());
    }
}

// OWNER-FB-1220 r2: the lab dropdown lists only stock rows and saved designs, so every listed row must assign a loadout.
// Three mechs from the checked-in table; the canon-only labels buildEntries yields are exactly the rows the lab no longer lists.
TEST_CASE("canon_variants: every row the lab lists assigns a loadout, canon-only rows are not listed") {
    const auto table = parse(
        "CanonVariants 1\nCount 3\nbushwacker|BSW-L1|1513\nanubis|ABS-3R|1200\nraven|RVN-2X|900\n");
    REQUIRE(table.has_value());
    for (const char* stem : {"bushwacker", "anubis", "raven"}) {
        const std::vector<std::string> listed{"Prime", "W", "My Design"};
        for (const auto& label : listed)
            CHECK(mc2canon::classifySelection(*table, stem, label, listed).assignVariant);
        for (const auto& e : mc2canon::buildEntries(*table, stem, listed))
            CHECK_FALSE(mc2canon::classifySelection(*table, stem, e.label, listed).assignVariant);
    }
}
