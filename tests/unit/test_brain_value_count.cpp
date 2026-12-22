#include "doctest.h"
#include "brain_value_count.h"

TEST_CASE("brain value count: only 0..cap is accepted") {
    CHECK_FALSE(brainValueCountOk(-1, 1024));
    CHECK(brainValueCountOk(0, 1024));
    CHECK(brainValueCountOk(1, 1024));
    CHECK(brainValueCountOk(1024, 1024));
    CHECK_FALSE(brainValueCountOk(1025, 1024));
    CHECK_FALSE(brainValueCountOk(2147483647L, 1024));
}
