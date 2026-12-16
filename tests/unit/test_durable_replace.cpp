// Durable replace: the scratch file is flushed to disk before it is moved over the old save, a failed flush keeps the old save, and
// transient sharing violations are retried a bounded number of times (offline, fake ops).
#include "doctest.h"
#include "../../code/durable_replace.h"
#include <string>
#include <string_view>
#include <vector>

namespace {
struct Ops {
    std::vector<std::string> calls;
    bool flushOk = true;
    int moveFailures = 0;
    unsigned moveError = mc2::kErrorSharingViolation;
    int sleeps = 0;

    bool run() {
        return mc2::durableReplace("a.tmp", "a.fit",
            [&](std::string_view) { calls.push_back("flush"); return flushOk; },
            [&](std::string_view, std::string_view, unsigned& err) {
                calls.push_back("move");
                if (moveFailures > 0) { --moveFailures; err = moveError; return false; }
                return true; },
            [&]() { ++sleeps; });
    }
};
}

TEST_CASE("durable replace/flush runs before the move") {
    Ops o;
    CHECK(o.run());
    REQUIRE(o.calls.size() == 2);
    CHECK(o.calls[0] == "flush");
    CHECK(o.calls[1] == "move");
}

TEST_CASE("durable replace/failed flush never moves over the old save") {
    Ops o; o.flushOk = false;
    CHECK_FALSE(o.run());
    CHECK(o.calls == std::vector<std::string>{"flush"});
}

TEST_CASE("durable replace/sharing violation is retried, then succeeds") {
    Ops o; o.moveFailures = 2;
    CHECK(o.run());
    CHECK(o.sleeps == 2);
    CHECK(o.calls.size() == 4); // flush once, move three times
}

TEST_CASE("durable replace/retry is bounded") {
    Ops o; o.moveFailures = 100; o.moveError = mc2::kErrorAccessDenied;
    CHECK_FALSE(o.run());
    CHECK(o.sleeps == mc2::kReplaceAttempts - 1);
}

TEST_CASE("durable replace/other errors fail at once") {
    Ops o; o.moveFailures = 100; o.moveError = 2; // file not found
    CHECK_FALSE(o.run());
    CHECK(o.sleeps == 0);
}
