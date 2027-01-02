#include "doctest.h"
#include "mc2_mission_scope.h"
#include <string>
#include <vector>

using namespace mc2::mission_scope;

namespace {
std::vector<std::string> g_order;
std::size_t two() { g_order.push_back("two"); return 2; }
std::size_t zero() { g_order.push_back("zero"); return 0; }
std::size_t five() { g_order.push_back("five"); return 5; }
void resetA() { g_order.push_back("resetA"); }
void resetB() { g_order.push_back("resetB"); }
std::size_t one() { return 1; }
}

TEST_CASE("mission_scope/end names battle rows above zero only") {
    clearRowsForTest();
    CHECK(signIn({"two", Level::Battle, two, nullptr}));
    CHECK(signIn({"zero", Level::Battle, zero, nullptr}));
    CHECK(signIn({"five", Level::Map, five, nullptr}));
    Left out[8];
    const std::size_t n = end(out);
    REQUIRE(n == 1);
    CHECK(std::string(out[0].name) == "two");
    CHECK(out[0].count == 2);
    clearRowsForTest();
}

TEST_CASE("mission_scope/begin raises the generation and resets in sign-in order, end visits in reverse") {
    clearRowsForTest();
    const auto gen = generation();
    signIn({"a", Level::Battle, two, resetA});
    signIn({"b", Level::Battle, two, resetB});
    g_order.clear();
    begin();
    CHECK(generation() == gen + 1);
    REQUIRE(g_order.size() == 2);
    CHECK(g_order[0] == "resetA");
    CHECK(g_order[1] == "resetB");
    g_order.clear();
    Left out[4];
    CHECK(end(out) == 2);
    CHECK(std::string(out[0].name) == "b");
    CHECK(std::string(out[1].name) == "a");
    clearRowsForTest();
}

TEST_CASE("mission_scope/table refuses a 65th row and a repeated name") {
    clearRowsForTest();
    std::vector<std::string> names;
    for (std::size_t i = 0; i < kMaxRows; ++i) names.push_back("row" + std::to_string(i));
    for (const auto& n : names) CHECK(signIn({n.c_str(), Level::Battle, one, nullptr}));
    CHECK_FALSE(signIn({"extra", Level::Battle, one, nullptr}));
    CHECK_FALSE(signIn({names[0].c_str(), Level::Battle, one, nullptr}));
    Left out[kMaxRows + 1];
    CHECK(end(out) == kMaxRows);
    clearRowsForTest();
    CHECK(signIn({"x", Level::Battle, one, nullptr}));
    CHECK_FALSE(signIn({"x", Level::Battle, one, nullptr}));
    clearRowsForTest();
}

TEST_CASE("mission_scope/a short out fills what fits and returns the full number") {
    clearRowsForTest();
    signIn({"a", Level::Battle, two, nullptr});
    signIn({"b", Level::Battle, two, nullptr});
    signIn({"c", Level::Battle, two, nullptr});
    Left out[2] = {};
    CHECK(end(out) == 3);
    CHECK(std::string(out[0].name) == "c");
    CHECK(std::string(out[1].name) == "b");
    clearRowsForTest();
}
