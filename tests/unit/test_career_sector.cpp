// Trigger: code/career_sector.h (the sector as a file), data/career/sector/home.fit, data/career/clock.fit.
#include "doctest.h"
#include "career_sector.h"
#include "career_travel.h"
#include <fstream>
#include <iterator>

using namespace mc2::career;

namespace {
std::string repoFile(const char* path) {   // as test_career_story.cpp opens data/career/story/carver5.fit
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
const std::string system1 = "FITini\n[System1]\nst Id = \"a\"\n";
std::string holder(int n, const char* power, const char* from, const char* to) {
    return "[System1Holder" + std::to_string(n) + "]\nst Power = \"" + power + "\"\nst From = \"" + from + "\"\nst To = \"" + to + "\"\n";
}
std::string side(int n, long share, const char* aim) {
    return "[System1Side" + std::to_string(n) + "]\nst Power = \"p" + std::to_string(n) + "\"\nst Aim = \"" + aim + "\"\nl Share = " + std::to_string(share) + "\n";
}
long dayOf(const SectorClock& c, long y, long m, long d) { return ((y - c.startYear) * 12 + m - 1) * c.monthDays + d - 1; }
const char* holderAt(const std::string& text, long y, long m, long d) {
    const auto sector = readSector(text);
    REQUIRE(sector.has_value());
    const auto clock = readClock(repoFile("data/career/clock.fit"));
    REQUIRE(clock.has_value());
    const HolderRow* row = holderOn(sector->systems.front(), dayOf(*clock, y, m, d), *clock);
    return row ? row->power.c_str() : "";
}
}

TEST_CASE("Career sector: home.fit holds the four systems and six routes of the game") {
    const auto home = readSector(repoFile("data/career/sector/home.fit"));
    REQUIRE(home.has_value());
    REQUIRE(home->systems.size() == sector.size());
    for (std::size_t i = 0; i < sector.size(); ++i) {
        CHECK(home->systems[i].id == sector[i].id);
        CHECK(home->systems[i].name == sector[i].name);
        CHECK(home->systems[i].text == sector[i].description);
    }
    REQUIRE(home->routes.size() == routes.size());
    for (std::size_t i = 0; i < routes.size(); ++i) {
        CHECK(home->routes[i].from == routes[i].from);
        CHECK(home->routes[i].to == routes[i].to);
        CHECK(home->routes[i].days == routes[i].days);
        CHECK(home->routes[i].cost == routes[i].cost);
    }
}

TEST_CASE("Career sector: a bare year hands a system over on 1 January; a named day wins") {
    const std::string yearly = system1 + holder(1, "A", "3050", "3057") + holder(2, "B", "3057", "3067");
    CHECK(std::string(holderAt(yearly, 3056, 12, 30)) == "A");
    CHECK(std::string(holderAt(yearly, 3057, 1, 1)) == "B");
    const std::string december = system1 + holder(1, "A", "3050", "3057-12-01") + holder(2, "B", "3057-12-01", "3067");
    CHECK(std::string(holderAt(december, 3057, 11, 30)) == "A");
    CHECK(std::string(holderAt(december, 3057, 12, 1)) == "B");
}

TEST_CASE("Career sector: a broken sector is refused with a sentence naming the block") {
    const std::string twoSystems = system1 + "[System2]\nst Id = \"b\"\n";
    const auto refused = [](const std::string& text, const char* block) {
        const auto r = readSector(text);
        CHECK_FALSE(r.has_value());
        CHECK((r.has_value() ? std::string() : r.error()).find(block) != std::string::npos);
    };
    refused(twoSystems + "[System3]\nst Id = \"a\"\n", "[System3]");
    refused(twoSystems + "[Route1]\nst From = \"a\"\nst To = \"zz\"\nl Days = 1\nl Cost = 1\n", "[Route1]");
    refused(twoSystems + "[Route1]\nst From = \"a\"\nst To = \"b\"\nl Days = 0\nl Cost = 1\n", "[Route1]");
    refused(twoSystems + "[Route1]\nst From = \"a\"\nst To = \"b\"\nl Days = 1\nl Cost = 0\n", "[Route1]");
    std::string many = "FITini\n";
    for (int i = 1; i <= 65; ++i) many += "[System" + std::to_string(i) + "]\nst Id = \"s" + std::to_string(i) + "\"\n";
    refused(many, "[System65]");
    refused(system1 + side(1, 60, "grow") + side(2, 30, "grow"), "add up to 100");
    refused(system1 + side(1, 50, "hold") + side(2, 50, "hold"), "Aim = hold");
    CHECK(readSector(system1 + side(1, 60, "hold") + side(2, 40, "grow")).has_value());
}

TEST_CASE("Career sector: clock.fit gives the jump numbers of the big sector") {
    const auto clock = readClock(repoFile("data/career/clock.fit"));
    REQUIRE(clock.has_value());
    CHECK(travel(*clock, 1).days == 20);
    CHECK(travel(*clock, 1).fare == 20000);
    CHECK(travel(*clock, 2).days == 28);
    CHECK(travel(*clock, 2).fare == 28000);
}
