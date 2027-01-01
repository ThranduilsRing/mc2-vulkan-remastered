// The F12 picture file name and the waiting room's connection words.
#include "doctest.h"

#include "player_screenshot.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <latch>
#include <memory>
#include <new>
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

TEST_CASE("exclusive_create_collision_retries") {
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

TEST_CASE("utf8_destination_with_legacy_windows_code_page") {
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

TEST_CASE("writer: a job under way is finished after the wait") {
    Writer w;
    std::latch go(1);
    std::atomic<bool> finished{false};
    REQUIRE(w.start([&] { go.wait(); finished = true; }));
    CHECK(w.running());
    go.count_down();
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(finished);
    CHECK_FALSE(w.running());
}

TEST_CASE("writer: a hanging job lets the wait return at its limit, and its end touches nothing freed") {
    std::latch go(1), ended(1);
    const auto seen = std::make_shared<std::atomic<int>>(0);
    {
        Writer w;
        REQUIRE(w.start([&go, &ended, seen] { go.wait(); ++*seen; ended.count_down(); }));
        CHECK_FALSE(w.waitFor(std::chrono::milliseconds(1)));
        const auto t0 = std::chrono::steady_clock::now();
        CHECK_FALSE(w.waitFor(std::chrono::milliseconds(10000)));   // the second wait returns at once
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5));
    }   // the writer is gone while the job still hangs
    go.count_down();
    ended.wait();
    CHECK(*seen == 1);
}

TEST_CASE("writer: a wait without a job returns at once") {
    Writer w;
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5));
}

TEST_CASE("png_job_exception_releases_busy") {
    Writer w;
    std::atomic<int> reports{0};
    REQUIRE(w.start([] { throw std::bad_alloc(); }, [&] { ++reports; }));
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(reports == 1);
    REQUIRE(w.start([&] { ++reports; }, [&] { reports += 100; }));   // a job that ends well never calls the failure report
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(reports == 2);
}

TEST_CASE("writer: a job may start while the thread of the one before it still ends, and none is lost") {
    Writer w;
    std::latch firstDone(1), firstEnd(1), secondGo(1);
    std::atomic<int> finished{0};
    REQUIRE(w.start([&] { ++finished; firstDone.count_down(); firstEnd.wait(); }));   // from firstDone the caller's busy flag is clear
    firstDone.wait();
    REQUIRE(w.start([&] { secondGo.wait(); ++finished; }));   // the first thread is still held: both run at once
    CHECK(w.running());
    firstEnd.count_down();
    secondGo.count_down();
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(finished == 2);
}

TEST_CASE("writer: two jobs one after the other both finish") {
    Writer w;
    std::atomic<int> finished{0};
    REQUIRE(w.start([&] { ++finished; }));
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    REQUIRE(w.start([&] { ++finished; }));
    CHECK(w.waitFor(std::chrono::milliseconds(10000)));
    CHECK(finished == 2);
}
