// Trigger: code/career_terms.h (the four terms of a contract and their points).
#include "doctest.h"
#include "career_terms.h"

using namespace mc2::career;

TEST_CASE("Career terms: no point spent changes nothing") {
    CHECK(payout(37500, Terms{}) == 37500);
    CHECK(repairFee(9000, Terms{}) == 9000);
}
TEST_CASE("Career terms: pay and cover") {
    CHECK(payout(37500, Terms{4, 0, 0, 0}) == 52500);
    CHECK(repairFee(9000, Terms{0, 0, 3, 0}) == 3600);
    CHECK(payout(-5, Terms{1, 0, 0, 0}) == -5);   // toward zero
    CHECK(salvageSteps(Terms{0, 2, 0, 3}) == 2);
    CHECK(supportSteps(Terms{0, 2, 0, 3}) == 3);
}
TEST_CASE("Career terms: the budget and the limit per track") {
    CHECK_FALSE(refusal(Terms{2, 2, 1, 0}, points(1)).empty());
    CHECK(refusal(Terms{2, 2, 1, 0}, points(2)).empty());
    CHECK(refusal(Terms{5, 0, 0, 0}, points(2)) == "At most 4 points on one term.");
    CHECK(refusal(Terms{-1, 2, 0, 0}, points(2)) == "At most 4 points on one term.");
    CHECK(refusal(Terms{2, 2, 1, 0}, 4) == "You have 4 points.");
}
TEST_CASE("Career terms: rows round-trip every legal split, and bad rows are refused") {
    for (const long budget : {points(0), points(2)})
        for (long a = 0; a <= 4; ++a) for (long b = 0; b <= 4; ++b) for (long c = 0; c <= 4; ++c) for (long d = 0; d <= 4; ++d) {
            const Terms t{a, b, c, d};
            if (!refusal(t, budget).empty()) continue;
            const auto back = fromRows(toRows(t));
            REQUIRE(back);
            CHECK((back->pay == a && back->salvage == b && back->cover == c && back->support == d));
        }
    CHECK(fromRows({})->cover == 0);
    CHECK_FALSE(fromRows({{"Pay", "1"}, {"Pay", "1"}}));
    CHECK_FALSE(fromRows({{"Pay", "-1"}}));
    CHECK_FALSE(fromRows({{"Pay", "5"}}));
    CHECK_FALSE(fromRows({{"Pay", "1x"}}));
    CHECK_FALSE(fromRows({{"Pay", ""}}));
}
