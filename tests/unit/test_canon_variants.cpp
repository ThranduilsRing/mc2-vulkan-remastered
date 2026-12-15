#include "doctest.h"
#include "canon_variants.h"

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
