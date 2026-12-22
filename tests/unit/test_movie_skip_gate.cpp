#include "doctest.h"
#include "../../code/movie_skip_gate.h"
#include <fstream>
#include <iterator>
#include <string>

// OWNERFB-26: a player New Campaign always plays the campaign intro; only a fresh Esc/Space/click skips it.
TEST_CASE("harness video skip needs a harness boot AND the skip gate")
{
    CHECK(harnessSkipsVideos(true, false, true));
    CHECK(harnessSkipsVideos(false, true, true));
    CHECK_FALSE(harnessSkipsVideos(false, false, true));   // a player run that inherited only the skip gate
    CHECK_FALSE(harnessSkipsVideos(true, false, false));
    CHECK_FALSE(harnessSkipsVideos(false, false, false));
}

TEST_CASE("a skip key held into the video does not skip it")
{
    MovieSkipGate g;
    for (int i = 0; i < 20; ++i) CHECK_FALSE(g.update(true));   // ACCEPT click or queued Esc still down
}

TEST_CASE("a fresh press after release skips, but not inside the grace frames")
{
    MovieSkipGate g;
    CHECK_FALSE(g.update(false));      // frame 0: released, armed
    CHECK_FALSE(g.update(true));       // frame 1: inside the grace frames
    CHECK_FALSE(g.update(false));
    CHECK_FALSE(g.update(false));
    CHECK(g.update(true));             // a real press later skips
}

TEST_CASE("reset re-arms for the next video")
{
    MovieSkipGate g;
    for (int i = 0; i < 6; ++i) g.update(false);
    CHECK(g.update(true));
    g.reset();
    CHECK_FALSE(g.update(true));
}

TEST_CASE("every logistics video re-arms the skip gate, the credits after cinema5 too")
{
    // A held Esc that skipped cinema5 must not also skip the credits that follow it: each new movie starts with a reset gate.
    for (const char* rel : {"/code/logistics.cpp", "/code/logistics_begin.cpp"})
    {
        CAPTURE(rel);
        std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
        REQUIRE(in.good());
        const std::string src{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        const std::string make = "bMovie = std::make_unique_for_overwrite<MC2Movie>();";
        int movies = 0;
        for (auto at = src.find(make); at != std::string::npos; at = src.find(make, at + 1), ++movies)
        {
            const auto init = src.find("bMovie->init(", at);
            REQUIRE(init != std::string::npos);
            CHECK(src.substr(at, init - at).find("movieSkip.reset();") != std::string::npos);
        }
        CHECK(movies >= 1);
    }
}
