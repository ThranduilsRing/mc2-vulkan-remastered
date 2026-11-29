// Drop weight: the price curve, the over-limit gate, and the purchased-weight save/load round trip.
#include "doctest.h"

#include "dropweight_rules.h"

TEST_CASE("drop weight purchase visibility follows the always-active lance warning") {
    CHECK(dropweight::purchaseAvailable(false));
    CHECK_FALSE(dropweight::purchaseAvailable(true));
}

TEST_CASE("drop weight price grows log-style per purchase") {
    CHECK(dropweight::priceForNext(0) == 5000);  // owner 11-28: the first +5 t is about 5k
    CHECK(dropweight::priceForNext(-3) == 5000);
    long prev = 0;
    for (int n = 0; n < 40; ++n) {
        const long p = dropweight::priceForNext(n);
        CHECK(p > prev);
        CHECK(p % 100 == 0);
        prev = p;
    }
    // base * (1 + k * ln(1 + n)): n = 9 -> 5000 * (1 + 0.75 * ln 10) = 13,634 -> 13,600 after rounding
    CHECK(dropweight::priceForNext(9) == 13600);
    // log growth: the step shrinks as n grows
    CHECK(dropweight::priceForNext(20) - dropweight::priceForNext(19) < dropweight::priceForNext(2) - dropweight::priceForNext(1));
}

TEST_CASE("over-limit gate: strictly above the limit only") {
    CHECK_FALSE(dropweight::overLimit(190, 190));
    CHECK_FALSE(dropweight::overLimit(185, 190));
    CHECK(dropweight::overLimit(191, 190));
    // a purchase lifts the limit by 5 t and clears a 5 t overage
    CHECK_FALSE(dropweight::overLimit(195, 190 + dropweight::kTonsPerPurchase));
}

TEST_CASE("drop weight ledger: bought weight applies to one mission and resets for the next") {
    dropweight::Ledger l;
    CHECK(l.countFor("m0101") == 0);
    CHECK(l.add("m0101", dropweight::priceForNext(0)) == 0);
    CHECK(l.add("m0101", dropweight::priceForNext(1)) == 0);
    CHECK(l.countFor("m0101") == 2);
    CHECK(l.spentFor("m0101") == 5000 + dropweight::priceForNext(1));
    // the next mission's logistics opens at 0 and a fresh purchase starts a new ledger at the first price
    CHECK(l.countFor("m0102") == 0);
    CHECK(l.spentFor("m0102") == 0);
    CHECK(dropweight::priceForNext(l.countFor("m0102")) == 5000);
    // a purchase for the next mission refunds the ledger left from the last one (nothing is stranded)
    CHECK(l.add("m0102", 5000) == 5000 + dropweight::priceForNext(1));
    CHECK(l.countFor("m0102") == 1);
    CHECK(l.countFor("m0101") == 0);
}

TEST_CASE("drop weight price sums: today's curve clamps a loaded ledger, the 25k curve refunds an old save") {
    CHECK(dropweight::priceSum(0) == 0);
    CHECK(dropweight::priceSum(3) == dropweight::priceForNext(0) + dropweight::priceForNext(1) + dropweight::priceForNext(2));
    CHECK(dropweight::legacyPriceSum(1) == 25000);
    CHECK(dropweight::legacyPriceSum(2) == 25000 + 38000);   // 25000 * (1 + 0.75 ln 2) = 37,997 -> 38,000
}

TEST_CASE("drop weight refund returns everything spent this mission and empties the ledger") {
    dropweight::Ledger l;
    CHECK(l.add("m0101", 5000) == 0);
    CHECK(l.add("m0101", 8800) == 0);
    CHECK(l.refund("m0102") == 0);	// nothing bought for another mission
    CHECK(l.countFor("m0101") == 2);
    CHECK(l.refund("m0101") == 13800);
    CHECK(l.countFor("m0101") == 0);
    CHECK(l.refund("m0101") == 0);
    // buy-all then refund-all is price-neutral
    long cbills = 100000;
    int n = 0;
    for (int i = 0; i < 6; ++i) { const long p = dropweight::priceForNext(n++); cbills -= p; cbills += l.add("m0101", p); }
    cbills += l.refund("m0101");
    CHECK(cbills == 100000);
}

TEST_CASE("drop weight refund is refused while the lance exceeds the base limit") {
    CHECK_FALSE(dropweight::canRefund(0, 100, 190));	// nothing bought
    CHECK(dropweight::canRefund(2, 190, 190));		// fits the base limit after the refund
    CHECK_FALSE(dropweight::canRefund(2, 195, 190));	// would be over the base limit
}
