// tests/unit/test_support_panel_format_cache.cpp
// PERF-03.4: the support-panel cost-string cache must produce the same text as formatting every frame, and format
// only on a miss. Drives the production body (code/controlgui_vehicle_cache.h) against the old per-frame code.
#include "doctest.h"
#include "controlgui_vehicle_cache.h"
#include "mc2format.h"
#include <cstring>
#include <cstdint>

namespace {
// Verbatim shape of the old per-frame code.
void referenceFormat(char (&buf)[256], long cost)
{
    mc2::fmt::to_buf(buf, "{:d}", mc2::fmt::as_i32(cost));
}
}

TEST_CASE("support panel cost cache: equals per-frame formatting across cost changes")
{
    mc2gui::CostTextCache<8> cache;
    int formats = 0;
    const long seq[] = {0, 5, 5, 5, 9, 10, 99, 100, 999, 1000, 99999, 0, 0, 7, 7, -3, -3, 2147483647L, 5, 0, 5};
    for (long cost : seq)
        for (size_t slot : {0u, 3u, 7u})
        {
            char scratch[256], ref[256];
            referenceFormat(ref, cost);
            char* got = cache.get(slot, cost, scratch, [&](char* dst) {
                ++formats;
                mc2::fmt::to_buf_n(dst, mc2gui::CostTextCache<8>::kTextCap, "{:d}", mc2::fmt::as_i32(cost));
            });
            CHECK(std::strcmp(got, ref) == 0);
        }
    CHECK(formats > 0);
}

TEST_CASE("support panel cost cache: hit formats nothing, miss formats once, slots independent")
{
    mc2gui::CostTextCache<4> cache;
    int formats = 0;
    char scratch[256];
    auto fmtFn = [&](long cost) { return [&formats, cost](char* dst) { ++formats; mc2::fmt::to_buf_n(dst, 32, "{:d}", mc2::fmt::as_i32(cost)); }; };
    cache.get(1, 42, scratch, fmtFn(42));
    CHECK(formats == 1);
    for (int i = 0; i < 100; ++i) cache.get(1, 42, scratch, fmtFn(42));
    CHECK(formats == 1);
    cache.get(2, 42, scratch, fmtFn(42));   // another slot: own miss
    CHECK(formats == 2);
    cache.get(1, 43, scratch, fmtFn(43));   // change
    CHECK(formats == 3);
    cache.get(1, 42, scratch, fmtFn(42));   // back to an earlier value: recomputed, correct
    CHECK(formats == 4);
    CHECK(std::strcmp(cache.get(1, 42, scratch, fmtFn(42)), "42") == 0);
    // out-of-range slot never caches, still correct
    int before = formats;
    CHECK(std::strcmp(cache.get(9, 7, scratch, fmtFn(7)), "7") == 0);
    cache.get(9, 7, scratch, fmtFn(7));
    CHECK(formats == before + 2);
}

TEST_CASE("support names: readable when the fitted name stays 9 px high")
{
    CHECK(mc2gui::supportNameReadable(40, 40, 9));
    CHECK(mc2gui::supportNameReadable(40, 45, 11));
    CHECK_FALSE(mc2gui::supportNameReadable(40, 80, 11));
}

TEST_CASE("support panel: the resource points are painted visibly, in one piece and inside the panel") {
    unsigned colour = 0;
    int paints = 0;
    std::string shown;
    long x = 0;
    const auto draw = [&](long points) {
        mc2gui::drawPointsLine("RESOURCE POINTS:  %ld", points, 8, 6, 157,
            [&](const char* text) { colour = 0; return static_cast<long>(std::strlen(text)) * 8; },   // the real font's width() resets the colour too
            [&](const char* text, long at) { colour = 0xff5c96c2u; shown = text; x = at; ++paints; });
    };
    draw(22000);
    CHECK(colour == 0xff5c96c2u);   // 0.2.2 and 0.2.3 measured again after setting the colour: the line was invisible
    CHECK(paints == 1);
    CHECK(shown == "RESOURCE POINTS:22000");
    CHECK(x == 6);
    mc2gui::drawPointsLine("RP %ld", 50, 8, 6, 157, [](const char* text) { return static_cast<long>(std::strlen(text)) * 8; },
        [&](const char* text, long at) { shown = text; x = at; });
    CHECK(shown == "RP 50");
    CHECK(x == 8);
}
