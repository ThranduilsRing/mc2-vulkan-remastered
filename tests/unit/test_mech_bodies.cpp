#include "doctest.h"
#include "../../mclib/mech_guest.h"

using namespace mc2::guest;

TEST_CASE("guest frame is the same share of the gesture, never past the last frame")
{
    CHECK(guestFrame(15.0f, 30, 60) == doctest::Approx(30.0f));
    CHECK(guestFrame(29.0f, 30, 10) == doctest::Approx(9.0f));
    CHECK(guestFrame(5.0f, 0, 10) == 0.0f);
    CHECK(guestFrame(5.0f, 30, 0) == 0.0f);
}

TEST_CASE("a gesture the guest lacks is drawn as Stand")
{
    CHECK(guestGesture(7, 0, 2) == 2);
    CHECK(guestGesture(7, 12, 2) == 7);
}

TEST_CASE("body swap switch: part number to body name")
{
    const auto two = parseSwap("1=a,2=b");
    REQUIRE(two.size() == 2);
    CHECK(two[0].first == 1);
    CHECK(two[1].second == "b");
    CHECK(parseSwap("x").empty());
    CHECK(parseSwap("").empty());
    CHECK(parseSwap("1=").empty());
}

TEST_CASE("clean-up removes only states of the caller's kind")
{
    CHECK(prunable(true, true, 601, 600));
    CHECK_FALSE(prunable(true, false, 601, 600));
    CHECK_FALSE(prunable(false, true, 601, 600));
}

TEST_CASE("a stock mech type is no imported simulation user")
{
    SimUsers users;
    int type = 0;
    for (const bool hasObject : {false, true})
        if (countsAsSimUser(hasObject, false)) users.add(&type, 1);
    CHECK_FALSE(users.any());
    CHECK_FALSE(countsAsSimUser(false, true));   // a preview has no object
    CHECK(countsAsSimUser(true, true));
}

TEST_CASE("removing the last simulation user restores batching while a guest keeps the type")
{
    SimUsers users;
    int type = 0;
    users.add(&type, 1);
    CHECK(users.any());
    users.add(&type, -1);   // the guest never adds one, so the type being loaded does not keep batching off
    CHECK_FALSE(users.any());
}
