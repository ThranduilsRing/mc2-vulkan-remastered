// The F12 picture file name and the waiting room's connection words.
#include "doctest.h"

#include "player_screenshot.h"

#include <cctype>
#include <string>

using namespace mc2::player_screenshot;

TEST_CASE("player screenshot: two pictures in one second get different names, no forbidden signs") {
    Namer n;
    const Stamp t{2027, 1, 1, 11, 35, 1};
    const std::string a = n.next(t), b = n.next(t), c = n.next({2027, 1, 1, 11, 35, 2});
    CHECK(a == "mc2-2027-01-01-113501.png");
    CHECK(b == "mc2-2027-01-01-113501-2.png");
    CHECK(c == "mc2-2027-01-01-113502.png");
    for (const char ch : a + b + c)
        CHECK((std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '.'));
}

TEST_CASE("player screenshot: a name already on disk is never used") {
    Namer n;
    const Stamp t{2027, 10, 31, 1, 30, 0};
    const auto taken = [](const std::string& name) { return name == "mc2-2027-10-31-013000.png" || name == "mc2-2027-10-31-013000-2.png"; };
    CHECK(n.next(t, taken) == "mc2-2027-10-31-013000-3.png");
}

TEST_CASE("player screenshot: the next name when one is taken at the last moment") {
    CHECK(nthName("dir/mc2-2027-01-01-113501.png", 1) == "dir/mc2-2027-01-01-113501.png");
    CHECK(nthName("dir/mc2-2027-01-01-113501.png", 2) == "dir/mc2-2027-01-01-113501-2.png");
    CHECK(nthName("dir/mc2-2027-01-01-113501-2.png", 3) == "dir/mc2-2027-01-01-113501-2-3.png");
}

TEST_CASE("player screenshot: a name taken after the check moves on to the next name, a real failure stops") {
    int calls = 0;
    const auto clash = [&](const std::string& name) {
        ++calls;
        return name == "p.png" || name == "p-2.png" ? Claim::exists : Claim::created;   // the first two were taken at the last moment
    };
    CHECK(claimName("p.png", clash) == "p-3.png");
    CHECK(calls == 3);
    CHECK(claimName("p.png", [](const std::string&) { return Claim::failed; }).empty());
    CHECK(claimName("p.png", [](const std::string&) { return Claim::exists; }).empty());   // 20 names taken: gives up
}

TEST_CASE("player screenshot: a non-ASCII folder survives the trip through the path type") {
    const std::string folder = "C:/Users/J\xC3\xBCrgen/screenshots/mc2-1.png";   // UTF-8 u-umlaut
    CHECK(utf8Of(pathFromUtf8(folder)) == folder);
}

TEST_CASE("player screenshot: the connection line and its word") {
    CHECK(connectionLine(0).empty());
    CHECK(connectionLine(42) == "Connection: 42 ms (good)");
    CHECK(std::string(connectionWord(100)) == "good");
    CHECK(std::string(connectionWord(101)) == "fair");
    CHECK(std::string(connectionWord(200)) == "fair");
    CHECK(std::string(connectionWord(201)) == "slow");
}
