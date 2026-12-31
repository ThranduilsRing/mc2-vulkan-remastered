#include "doctest.h"
#include "GameOS/gameos/vk_device_pick.h"

using namespace mc2vk::devpick;

namespace {
std::vector<Cand> twoCards() {
    return { {"AMD Radeon RX 7900 XTX", "aaaa", true, true, 24ull << 30},
             {"AMD Radeon RX 7900 XTX", "bbbb", true, true, 24ull << 30} };
}
}

TEST_CASE("vk device pick: no hint and no saved uuid keeps today's most-VRAM pick") {
    std::vector<Cand> c = { {"iGPU", "i", true, false, 2ull << 30}, {"big", "b", true, true, 16ull << 30}, {"small", "s", true, true, 8ull << 30} };
    const Result r = pick(c, "", "");
    CHECK(r.index == 1);
    CHECK(r.why == Why::Default);
    CHECK_FALSE(r.savedMissed);
}
TEST_CASE("vk device pick: a saved uuid picks that device, also the smaller one") {
    std::vector<Cand> c = { {"big", "b", true, true, 16ull << 30}, {"small", "s", true, true, 8ull << 30} };
    const Result r = pick(c, "", "S");
    CHECK(r.index == 1);
    CHECK(r.why == Why::Saved);
}
TEST_CASE("vk device pick: two identical names, different uuids") {
    CHECK(pick(twoCards(), "", "bbbb").index == 1);
    CHECK(pick(twoCards(), "", "aaaa").index == 0);
    CHECK(pick(twoCards(), "7900", "bbbb").index == 0);   // the harness hint names no uuid: first match wins over the saved one
    CHECK(pick(twoCards(), "7900@bbbb", "aaaa").index == 1);   // the harness hint wins over the saved uuid
}
TEST_CASE("vk device pick: an unknown saved uuid falls back to the default pick and says so") {
    const Result r = pick(twoCards(), "", "zzzz");
    CHECK(r.index == 0);
    CHECK(r.why == Why::Default);
    CHECK(r.savedMissed);
}
TEST_CASE("vk device pick: a harness hint that matches nothing falls through to the saved uuid") {
    const Result r = pick(twoCards(), "nvidia", "bbbb");
    CHECK(r.hintMissed);
    CHECK(r.index == 1);
    CHECK(r.why == Why::Saved);
}
TEST_CASE("vk device pick: a refused device is never picked, not even by hint or saved uuid") {
    std::vector<Cand> c = { {"bad", "x", false, true, 32ull << 30}, {"ok", "y", true, false, 1ull << 30} };
    CHECK(pick(c, "bad", "").index == 1);
    CHECK(pick(c, "", "x").index == 1);
    c[1].accepted = false;
    CHECK(pick(c, "", "").index == -1);
}
TEST_CASE("vk device pick: a layered device loses to a native one, whatever its memory or type") {
    std::vector<Cand> c = { {"Dozen", "d", true, true, 16ull << 30, true}, {"native", "n", true, true, 1ull << 30} };
    CHECK(pick(c, "", "").index == 1);
    c[1].discrete = false;
    CHECK(pick(c, "", "").index == 1);
}
TEST_CASE("vk device pick: a saved layered uuid is ignored while a native device is accepted; the same uuid from both takes the native one") {
    std::vector<Cand> c = { {"Dozen", "d", true, true, 16ull << 30, true}, {"native", "n", true, false, 1ull << 30} };
    const Result r = pick(c, "", "d");
    CHECK(r.index == 1);
    CHECK(r.savedMissed);
    c[1].uuid = "d";
    CHECK(pick(c, "", "d").index == 1);
    CHECK(pick(c, "", "d").why == Why::Saved);
}
TEST_CASE("vk device pick: only a layered device is taken; the harness hint still reaches a layered one") {
    std::vector<Cand> c = { {"Dozen", "d", true, false, 2ull << 30, true}, {"bad", "x", false, true, 1ull << 30} };
    CHECK(pick(c, "", "").index == 0);
    CHECK(pick(c, "", "d").why == Why::Saved);
    c.push_back({"native", "n", true, false, 1ull << 30});
    CHECK(pick(c, "dozen", "").index == 0);
}
