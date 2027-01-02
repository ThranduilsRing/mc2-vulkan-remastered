// Trigger: code/career_zones.h (which systems are at war in a month, and the three offers of a zone).
#include "doctest.h"
#include "career_zones.h"
#include "difficulty_estimate.h"
#include <fstream>
#include <iterator>
#include <set>

using namespace mc2::career;

namespace {
std::string repoFile(const char* path) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
struct Fixture {
    Sector home;
    SectorClock clock;
    std::vector<CareerMap> maps;
    std::vector<MissionBv> bv;
    Fixture() {
        home = readSector(repoFile("data/career/sector/home.fit")).value();
        clock = readClock(repoFile("data/career/clock.fit")).value();
        for (std::size_t i = 0; i < mc2::difficulty::kMissions.size(); ++i) {
            const std::string name = std::string("mc2_") + (i + 1 < 10 ? "0" : "") + std::to_string(i + 1);
            maps.push_back({name, name, i % 3 == 0 ? 20.0 : 25.0 + 5.0 * static_cast<double>(i), 30000, {}});
            bv.push_back({name, mc2::difficulty::kMissions[i].bv});
        }
    }
    ZoneInputs inputs(long seed, long month, const std::vector<std::string>& won, double lightest) const {
        ZoneInputs in;
        in.seed = seed; in.month = month; in.nextId = 5; in.day = month * clock.monthDays;
        in.won = won; in.maps = maps; in.bv = bv; in.lightestOwned = lightest;
        return in;
    }
};
std::string datedSector(const char* tagsOfSecond) {
    const auto side = [](int sys, int n, const char* power, int share, const char* from, const char* to) {
        return "[System" + std::to_string(sys) + "Side" + std::to_string(n) + "]\nst Power = \"" + power + "\"\nl Share = " + std::to_string(share) +
               "\nst From = \"" + from + "\"\nst To = \"" + to + "\"\n";
    };
    return std::string("FITini\n[System1]\nst Id = \"a\"\nl X = 0\nl Y = 0\n[System2]\nst Id = \"b\"\nl X = 1\nl Y = 0\nst Tags = \"") + tagsOfSecond + "\"\n" +
           side(1, 1, "Red", 100, "3062", "3063") + side(1, 3, "Red", 60, "3063", "3065") + side(1, 2, "Blue", 40, "3063", "3065") + side(2, 1, "Red", 50, "3062", "3065") + side(2, 2, "Blue", 50, "3062", "3065");
}
}   // namespace

TEST_CASE("Career zones: two or three zones and three offers each in the strength of their level") {
    const Fixture f;
    for (long seed = 1; seed <= 200; ++seed)
        for (long month = 0; month < 24; ++month) {
            const auto z = zones(f.home, f.clock, seed, month);
            REQUIRE(z.has_value());
            CHECK(z->size() >= 2);
            CHECK(z->size() <= 3);
            for (const auto& zone : *z) {
                const auto board = offers(zone, f.inputs(seed, month, {}, 30));
                CHECK(board.offers.size() == offersPerBoard);
                for (const auto& o : board.offers) { CHECK(o.strength >= 70); CHECK(o.strength <= 150); }
            }
        }
}

TEST_CASE("Career zones: the same seed and month give the same offers, in whatever order the inputs come") {
    const Fixture f;
    Fixture g;
    std::reverse(g.maps.begin(), g.maps.end());
    std::reverse(g.bv.begin(), g.bv.end());
    for (long seed = 1; seed <= 20; ++seed) {
        const auto z = zones(f.home, f.clock, seed, 7).value();
        REQUIRE(z == zones(f.home, f.clock, seed, 7).value());
        for (const auto& zone : z) {
            const auto a = offers(zone, f.inputs(seed, 7, {}, 30)), b = offers(zone, g.inputs(seed, 7, {}, 30));
            REQUIRE(a.offers.size() == b.offers.size());
            for (std::size_t i = 0; i < a.offers.size(); ++i) {
                CHECK(a.offers[i].key == b.offers[i].key);
                CHECK(a.offers[i].strength == b.offers[i].strength);
                CHECK(a.offers[i].contract.source.payout == b.offers[i].contract.source.payout);
                CHECK(a.offers[i].contract.source.employer == b.offers[i].contract.source.employer);
            }
        }
    }
}

TEST_CASE("Career zones: the set of zones changes and a zone lasts two to four months") {
    const Fixture f;
    for (long seed = 1; seed <= 50; ++seed) {
        std::vector<std::set<std::string>> sets;
        for (long month = 0; month < 12; ++month) {
            std::set<std::string> s;
            for (const auto& z : zones(f.home, f.clock, seed, month).value()) s.insert(z.system);
            sets.push_back(std::move(s));
        }
        long changes = 0;
        for (std::size_t m = 1; m < sets.size(); ++m) changes += sets[m] != sets[m - 1];
        CHECK(changes >= 2);
        // Runs that start and end inside the window: the first and the last are cut by it.
        for (const auto& sys : f.home.systems) {
            long run = 0;
            bool started = false;
            for (std::size_t m = 0; m < sets.size(); ++m) {
                const bool in = sets[m].count(sys.id) != 0;
                if (in) ++run;
                else {
                    if (started && run > 0) { CHECK(run >= 2); CHECK(run <= 4); }
                    started = true; run = 0;
                }
            }
        }
    }
}

TEST_CASE("Career zones: the first offer is a map the company's own lance can fly") {
    const Fixture f;
    for (long seed = 1; seed <= 30; ++seed)
        for (const auto& zone : zones(f.home, f.clock, seed, 3).value()) {
            const auto board = offers(zone, f.inputs(seed, 3, {}, 30));
            REQUIRE(!board.offers.empty());
            const auto first = std::find_if(f.maps.begin(), f.maps.end(), [&](const CareerMap& m) { return m.mission == board.offers[0].contract.source.mission; });
            REQUIRE(first != f.maps.end());
            CHECK(first->dropLimit >= 30);
        }
}

TEST_CASE("Career zones: a won map comes after the unwon ones; a map without a strength row only when nothing else is left") {
    const Fixture f;
    const auto zone = zones(f.home, f.clock, 9, 2).value().front();
    std::vector<std::string> won;
    for (std::size_t i = 0; i + 2 < f.maps.size(); ++i) won.push_back(f.maps[i].mission);
    const auto board = offers(zone, f.inputs(9, 2, won, 0));
    std::set<std::string> got;
    for (const auto& o : board.offers) got.insert(o.contract.source.mission);
    CHECK(got.count(f.maps[f.maps.size() - 1].mission) == 1);
    CHECK(got.count(f.maps[f.maps.size() - 2].mission) == 1);

    Fixture g;
    const std::string unknown = g.maps.front().mission;
    g.bv.erase(g.bv.begin());
    for (long month = 0; month < 12; ++month)
        for (const auto& o : offers(zone, g.inputs(9, month, {}, 0)).offers) CHECK(o.contract.source.mission != unknown);
    Fixture h;
    h.maps.resize(1); h.bv.clear();
    const auto alone = offers(zone, h.inputs(9, 2, {}, 0));
    REQUIRE(alone.offers.size() == 1);
    CHECK(alone.offers[0].strength == 100);
    CHECK(alone.offers[0].asAuthored);
    CHECK(!alone.shortage.empty());
}

TEST_CASE("Career zones: a won zone is settled one level up, a lost one one down, inside 1 to 6") {
    struct Row { long level; bool won; long expect; };
    for (const Row r : {Row{3, true, 4}, Row{6, true, 6}, Row{1, false, 1}, Row{4, false, 3}}) CHECK(settledLevel(r.level, r.won) == r.expect);
}

TEST_CASE("Career zones: a sector with Side rows is at war where two sides stand; no_war never; one system is refused") {
    const Fixture f;
    const auto both = readSector(datedSector("")).value();
    const auto dated = zones(both, f.clock, 1, 0).value();   // a month of the year the clock starts in, before the second row of system 1
    CHECK(dated.size() == 1);
    const long year = 12 * (3063 - f.clock.startYear);
    const auto later = zones(both, f.clock, 1, year + 1);
    REQUIRE(later.has_value());
    for (const auto& z : *later) { CHECK(!z.sideA.empty()); CHECK(!z.sideB.empty()); }
    const auto calm = zones(readSector(datedSector("no_war")).value(), f.clock, 1, year + 1);
    REQUIRE(calm.has_value());
    for (const auto& z : *calm) CHECK(z.system != "b");

    const auto single = readSector("FITini\n[System1]\nst Id = \"a\"\nl X = 0\nl Y = 0\n").value();
    const auto refused = zones(single, f.clock, 1, 0);
    CHECK(!refused.has_value());
    CHECK(!refused.error().empty());
}

TEST_CASE("Career zones: a pack's map is not the own lance and does not take the strength of a base map of the same name") {
    Fixture f;
    const auto zone = zones(f.home, f.clock, 4, 1).value().front();
    // Only the pack's maps, one of them named like a base map that has a row: the first slot stays empty and says why.
    std::vector<CareerMap> packs{{f.maps[0].mission, "p1", 300, 30000, "packA"}, {"other_1", "p2", 300, 30000, "packA"}, {"other_2", "p3", 300, 30000, "packB"}};
    f.maps = packs;
    const auto board = offers(zone, f.inputs(4, 1, {}, 30));
    CHECK(!board.shortage.empty());
    CHECK(board.offers.size() == 2);
    for (const auto& o : board.offers) CHECK(o.strength == 100);   // no row names these: unknown, as authored
    CHECK(board.offers.size() == 2);
}
