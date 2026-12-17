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

// Production pin (RED on base: ReplaceNativeFile was a bare MoveFileExW with no flush): the real replace used by every staged save
// (campaign, quicksave, autosave, final save) goes through durableReplace and flushes the scratch before the move.
namespace {
std::string readRepoFile(const char* relPath) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relPath, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "cannot open " << relPath);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}
std::string functionBody(const std::string& src, const std::string& signature) {
    const size_t at = src.find(signature);
    REQUIRE_MESSAGE(at != std::string::npos, "missing " << signature);
    const size_t open = src.find('{', at);
    int depth = 0;
    for (size_t i = open; i < src.size(); ++i) {
        if (src[i] == '{') ++depth;
        else if (src[i] == '}' && --depth == 0) return src.substr(open, i - open + 1);
    }
    FAIL("unbalanced braces after " << signature);
    return {};
}
}

TEST_CASE("durable replace/win32 ReplaceNativeFile flushes the scratch before MoveFileExW") {
    const std::string body = functionBody(readRepoFile("Platform/win32/System.cpp"), "bool mc2::platform::ReplaceNativeFile(");
    CHECK(body.find("durableReplace(") != std::string::npos);
    const size_t flush = body.find("FlushFileBuffers(");
    const size_t move = body.find("MoveFileExW(");
    REQUIRE(flush != std::string::npos);
    REQUIRE(move != std::string::npos);
    CHECK(flush < move);
}

TEST_CASE("durable replace/posix ReplaceNativeFile fsyncs the scratch before the rename") {
    const std::string body = functionBody(readRepoFile("Platform/posix/System.cpp"), "bool mc2::platform::ReplaceNativeFile(");
    const size_t sync = body.find("fsync(");
    const size_t rename = body.find("rename(");
    REQUIRE(sync != std::string::npos);
    REQUIRE(rename != std::string::npos);
    CHECK(sync < rename);
}
