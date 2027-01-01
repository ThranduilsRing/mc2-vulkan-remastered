// Trigger: code/career_years.h, data/career/years.fit.
#include "doctest.h"
#include "career_years.h"
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>

using namespace mc2::career::years;

namespace {
std::string repoFile(const char* path) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
std::string shipped() { return repoFile("data/career/years.fit"); }
std::string head() { const auto text = shipped(); return text.substr(0, text.find("[Item")); }
// One made-up item after the shipped constants; `stages` are lines such as Limited = "3058-01".
Years made(const char* cls, const std::string& stages) {
    const auto years = readYears(head() + "[Item1]\nst Id = \"x\"\nst Class = \"" + cls + "\"\n" + stages);
    REQUIRE(years.has_value());
    return *years;
}
std::string stage(const char* name, long year, long month = 1) {
    char when[16];
    std::snprintf(when, sizeof when, "%ld-%02ld", year, month);
    return std::string("st ") + name + " = \"" + when + "\"\nst " + name + "Mark = \"rule\"\n";
}
std::string firstSold(long year) { return stage("Experimental", year - 3) + stage("Limited", year) + stage("Full", year + 4); }
long dayOf(long year, long month) { return years_detail::daysFromCivil(year, month, 1) - years_detail::daysFromCivil(defaultStartYear, 1, 1); }
}

TEST_CASE("Career years: day 0 and day 365") {
    CHECK(date(0) == mc2::career::Date{3062, 1, 1});
    CHECK(date(365) == mc2::career::Date{3063, 1, 1});
    CHECK(date(dayOf(3067, 12) + 30) == mc2::career::Date{3067, 12, 31});
    CHECK_FALSE(date(dayOf(3068, 1)).has_value());
}

TEST_CASE("Career years: supply moves a little each month and stays inside 0 to 1") {
    const auto years = readYears(shipped());
    REQUIRE(years.has_value());
    for (const Item& item : years->items) {
        const i64 limit = item.cls == ItemClass::Weapon ? 57 : 82;
        i64 before = years->supply(item.id, dayOf(3062, 1));
        for (long y = 3062; y <= lastYear; ++y) for (long m = 1; m <= 12; ++m) {
            const i64 now = years->supply(item.id, dayOf(y, m));
            CHECK(std::abs(now - before) <= limit);
            CHECK(now >= 0);
            CHECK(now <= one);
            before = now;
        }
    }
    for (const char* cls : {"ammo", "weapon", "equipment", "mech"}) for (long gap : {1, 6, 24, 71}) for (long tail : {12, 60, 600}) {
        const auto sweep = made(cls, stage("Experimental", 3062) + stage("Limited", 3062 + gap / 12, 1 + gap % 12) + stage("Full", 3062 + (2 * gap) / 12, 1 + (2 * gap) % 12) + stage("Out", 3062 + (2 * gap + tail) / 12, 1 + (2 * gap + tail) % 12));
        const i64 limit = std::string(cls) == "weapon" ? 57 : 82;
        i64 before = sweep.supply("x", -1);
        for (long month = 0; month < 72; ++month) {
            const i64 now = sweep.supply("x", dayOf(3062 + month / 12, 1 + month % 12));
            CHECK(std::abs(now - before) <= limit);
            CHECK(now >= 0);
            CHECK(now <= one);
            before = now;
        }
    }
    for (i64 s = 0; s <= one; s += 10) for (i64 place : {100, 500, 700, 1000}) for (i64 want : {700, 1000}) for (i64 known : {500, 1000, 1200}) CHECK(shelf(s, place, want, known) <= one);
}

TEST_CASE("Career years: the values of the design table, within one point") {
    struct Row { const char* name; const char* cls; std::string stages; std::vector<std::pair<long, int>> percent; };
    const Row rows[] = {
        {"weapon 3058", "weapon", firstSold(3058), {{3060, 19}, {3062, 24}, {3063, 62}, {3064, 81}, {3065, 90}, {3066, 95}, {3067, 98}}},
        {"weapon 3060", "weapon", firstSold(3060), {{3060, 3}, {3062, 19}, {3063, 22}, {3064, 24}, {3065, 62}, {3066, 81}, {3067, 90}}},
        {"equipment 3060", "equipment", firstSold(3060), {{3060, 2}, {3062, 16}, {3063, 19}, {3064, 21}, {3065, 50}, {3066, 69}, {3067, 80}}},
        {"mech 3063", "mech", stage("Experimental", 3060) + stage("Limited", 3063) + stage("Full", 3067), {{3062, 2}, {3064, 9}, {3065, 13}, {3066, 17}, {3067, 19}}},
        {"mech out 3060", "mech", stage("Out", 3060), {{3060, 100}, {3062, 53}, {3063, 39}, {3064, 29}, {3065, 22}, {3066, 17}, {3067, 13}}},
    };
    for (const Row& row : rows) {
        const Years years = made(row.cls, row.stages);
        for (const auto& [year, percent] : row.percent) {
            INFO(row.name << " " << year);
            CHECK(std::abs(years.supply("x", dayOf(year, 1)) - percent * 10) <= 10);
        }
    }
    const Years old = made("mech", stage("Out", 3060));
    for (const auto& [year, expected] : {std::pair{3062L, 1071L}, {3067L, 1350L}}) {   // the exported stages.js price at the decayed supply
        const long day = dayOf(year, 1);
        CHECK(std::abs(price(old.supply("x", day), old.outDecay("x", day)) - expected) <= 10);
    }
    CHECK(price(240, 0) == 1866);
    CHECK(carried(100, Rank::Elite) == 271);
    CHECK(carried(100, Rank::Green) == 10);
}

TEST_CASE("Career years: an item without a row is at full supply in every month") {
    const auto years = readYears(shipped());
    REQUIRE(years.has_value());
    for (long y = 3062; y <= lastYear; ++y) for (long m = 1; m <= 12; ++m) CHECK(years->supply("no-such-item", dayOf(y, m)) == one);
    CHECK(Years{}.supply("comp-108", 0) == one);
}

TEST_CASE("Career years: 10,000 draws at supply 0.1") {
    std::mt19937 rng(7);
    int elite = 0, green = 0;
    for (int i = 0; i < 10000; ++i) {
        elite += static_cast<i64>(rng() % one) < carried(100, Rank::Elite);
        green += static_cast<i64>(rng() % one) < carried(100, Rank::Green);
    }
    CHECK(elite >= 2500);
    CHECK(elite <= 2900);
    CHECK(green <= 200);
}

TEST_CASE("Career years: a file with a bad row is refused with the row named") {
    const auto bad = readYears(head() + "[Item1]\nst Id = \"x\"\nst Class = \"weapon\"\nst Limited = \"3058-13\"\n");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().find("[item1] x") != std::string::npos);
    CHECK(readYears(head() + "[Item1]\nst Id = \"x\"\nst Class = \"weapon\"\nst Limited = \"3058-01\"\n").error().find("mark") != std::string::npos);
    CHECK(readYears("FITini\n").error().find("Constants") != std::string::npos);
}

TEST_CASE("Career years: stock chassis match the verified roster") {
    const auto years = readYears(shipped());
    REQUIRE(years.has_value());
    std::istringstream stock(repoFile("tools/unit_converter/tests/fixtures/stock/objects/compbas.csv"));
    std::string line;
    std::getline(stock, line);
    int live = 0;
    while (std::getline(stock, line)) {   // a row is live when it has a type other than undefined or Removed
        const auto a = line.find(','), b = line.find(',', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        const std::string type = line.substr(a + 1, b - a - 1);
        if (type.empty() || type == "undefined" || type.find("emoved") != std::string::npos) continue;
        ++live;
        CHECK(years->find("comp-" + line.substr(0, a)) != nullptr);
    }
    CHECK(live > 0);
    // The chassis are the Mechlopedia's mech groups, and no vehicle of it.
    const auto names = [](const char* path, const char* type) {
        std::vector<std::string> out;
        const std::string text = repoFile(path), key = std::string("type = \"") + type + "\"";
        for (auto at = text.find(key); at != std::string::npos; at = text.find(key, at + 1)) {
            const auto from = text.find("groupKey = \"", at) + 12;
            out.push_back(text.substr(from, text.find('"', from) - from));
        }
        return out;
    };
    for (const auto& group : names("data/defs/text/en_us/Mechlopedia/mechs.fit", "mech")) CHECK((group.ends_with("_duplicate") || years->find("mech-" + group) != nullptr));
    for (const auto& group : names("data/defs/text/en_us/Mechlopedia/vehicles.fit", "vehicle")) CHECK(years->find("mech-" + group) == nullptr);
}
