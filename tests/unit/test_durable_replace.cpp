// Durable replace: the scratch file is flushed to disk before it is moved over the old save, a failed flush keeps the old save, and
// transient sharing violations are retried a bounded number of times (offline, fake ops).
#include "doctest.h"
#include "../../Platform/DurableReplace.hpp"
#include <fstream>
#include <sstream>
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

// Production pins: the real replace must go through the flush-then-move helper (win32) or fsync the scratch first (posix).
namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary);
    std::stringstream ss; ss << in.rdbuf(); return ss.str();
}
}
TEST_CASE("durable replace/win32 ReplaceNativeFile flushes via durableReplace with WRITE_THROUGH") {
    const std::string src = readSource("Platform/win32/System.cpp");
    const auto at = src.find("bool mc2::platform::ReplaceNativeFile");
    REQUIRE(at != std::string::npos);
    const std::string body = src.substr(at, 1800);
    CHECK(body.find("durableReplace") != std::string::npos);
    CHECK(body.find("FlushFileBuffers") != std::string::npos);
    CHECK(body.find("MOVEFILE_WRITE_THROUGH") != std::string::npos);
}
TEST_CASE("durable replace/posix ReplaceNativeFile fsyncs before rename") {
    const std::string src = readSource("Platform/posix/System.cpp");
    const auto at = src.find("bool mc2::platform::ReplaceNativeFile");
    REQUIRE(at != std::string::npos);
    const std::string body = src.substr(at, 700);
    const auto sync = body.find("fsync"), ren = body.find("rename");
    REQUIRE(sync != std::string::npos);
    CHECK(sync < ren);
}
