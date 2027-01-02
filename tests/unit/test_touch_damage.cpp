#include "doctest.h"
#include "../../code/touch_damage.h"

TEST_CASE("touch destroys only what one shot can carry") {
    constexpr float limit = 255.0f;
    CHECK(mc2::terrobj::touchDestroys(0.0f, limit));
    CHECK(mc2::terrobj::touchDestroys(20.0f, limit));
    CHECK(mc2::terrobj::touchDestroys(255.0f, limit));
    CHECK_FALSE(mc2::terrobj::touchDestroys(255.5f, limit));
    CHECK_FALSE(mc2::terrobj::touchDestroys(1000000.0f, limit));
    CHECK_FALSE(mc2::terrobj::touchDestroys(-1.0f, limit));
}
