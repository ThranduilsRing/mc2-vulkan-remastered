#include "doctest.h"
#include "career_archive.h"
#include <map>

namespace {
// Same field operations as the game's FitIniFile; no engine, renderer or filesystem.
struct CareerFile {
    bool present = false;
    std::map<std::string, long> numbers;
    std::map<std::string, std::string> strings;
    long seekBlock(const char*) { return present ? 0 : 1; }
    long writeBlock(const char* k) { present = true; return static_cast<long>(std::string(k).size() + 6); }
    long writeIdLong(std::string_view k, long v) { numbers[std::string(k)] = v; return static_cast<long>(std::format("l {} = {}\r\n", k, v).size()); }
    long readIdLong(std::string_view key, long& v) {
        const std::string k(key);
        if (!numbers.contains(k)) return 1;
        v = numbers[k]; return 0;
    }
    long writeIdString(const char* k, const char* v) { strings[k] = v; return static_cast<long>(std::format("st {} = \"{}\"\r\n", k, v).size()); }
    long readIdString(std::string_view key, char* v, unsigned long n) {
        const std::string k(key);
        if (!strings.contains(k) || strings[k].size() >= n) return 1;
        std::copy(strings[k].begin(), strings[k].end(), v); v[strings[k].size()] = 0; return 0;
    }
};
using namespace mc2::career;
const std::array<MissionSource, 1> catalog{{{"fixture-mod", "fixture_mission", "fixture-sha256",
    "Ember Quay Cooperative", "Reach extraction", 25000, true}}};
}

TEST_CASE("Career: finish settle save accept second contract") {
    State company;
    REQUIRE(company.start("Test Company", 100000));
    company.pilots.push_back({"pilot-a", 0});
    company.mechs.push_back({"mech-a", "pilot-a", 0});
    CatalogGenerator generator(catalog);
    REQUIRE(company.accept(generator.offers(company).at(0)));
    const auto id = company.contract->id;
    CHECK_FALSE(company.settle(id));
    REQUIRE(company.launch(catalog[0]));
    REQUIRE(company.finish(id, {true, 3000}));
    CareerFile file;
    REQUIRE(archive(file, company, false)); // interrupted at debrief
    State restored;
    REQUIRE(archive(file, restored, true));
    REQUIRE(restored.settle(id));
    CHECK(restored.funds == 122000);
    CHECK(restored.day == 1);
    CHECK(restored.reputation == 1);
    CHECK_FALSE(restored.settle(id));
    REQUIRE(archive(file, restored, false));
    State second;
    REQUIRE(archive(file, second, true));
    CHECK(second.pilots.at(0).id == "pilot-a");
    CHECK(second.mechs.at(0).pilot == "pilot-a");
    CHECK_FALSE(second.settle(id));
    REQUIRE(second.accept(generator.offers(second).at(0)));
    CHECK(second.contract->id == id + 1);
    CHECK(second.funds == 122000);
    REQUIRE(second.launch(catalog[0]));
    REQUIRE(second.finish(id + 1, {false, 5000}));
    REQUIRE(second.settle(id + 1));
    CHECK(second.funds == 117000);
    CHECK(second.reputation == 0);
}

TEST_CASE("Career: reject changed content stale events and unqualified preview") {
    State company;
    REQUIRE(company.start("Company", 100000));
    CatalogGenerator generator(catalog);
    const auto offer = generator.offers(company).at(0);
    REQUIRE(company.accept(offer));
    CHECK_FALSE(company.accept(offer));
    auto changed = catalog[0]; changed.fingerprint = "changed";
    CHECK_FALSE(company.launch(changed));
    changed = catalog[0]; changed.approved = false;
    CHECK_FALSE(company.launch(changed));
    REQUIRE(company.launch(catalog[0]));
    CHECK_FALSE(company.finish(999, {true, 0}));
    CHECK_FALSE(company.finish(1, {true, -1}));
    REQUIRE(company.finish(1, {true, 0}));
    CHECK_FALSE(company.finish(1, {false, 999}));
    CHECK(CatalogGenerator(std::span(&reduxPreview, 1)).offers(State{}).empty());
}

TEST_CASE("Career: optional versioned block fails transactionally") {
    State company;
    REQUIRE(company.start("Keep Me", 500));
    CareerFile file;
    REQUIRE(archive(file, company, false));
    file.numbers["Version"] = 2;
    CHECK_FALSE(archive(file, company, true));
    CHECK(company.company == "Keep Me");
    file.numbers["Version"] = 1; file.numbers["PilotCount"] = -1;
    CHECK_FALSE(archive(file, company, true));
    CHECK(company.funds == 500);
    file.numbers["PilotCount"] = 0; file.numbers.erase("Funds");
    CHECK_FALSE(archive(file, company, true));
    CareerFile legacy;
    REQUIRE(archive(legacy, company, true));
    CHECK(company.phase == Phase::inactive);
    CHECK(company.company.empty());
}
