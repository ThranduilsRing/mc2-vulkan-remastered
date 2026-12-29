// tests/unit/test_support_panel_format_cache.cpp
// PERF-03.4: the support-panel cost-string cache must produce the same text as formatting every frame, and format
// only on a miss. Drives the production body (code/controlgui_vehicle_cache.h) against the old per-frame code.
#include "doctest.h"
#include "controlgui_vehicle_cache.h"
#include "mc2format.h"
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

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

TEST_CASE("support page: every price uses the widest price's size and RP keeps clear of the box edge")
{
    const auto path = std::filesystem::path(MC2_REPO_ROOT) / "code" / "controlgui_vehicle.cpp";
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(src.find("const float costScale = maxCostWidth > 0 && minCostBox > 0") != std::string::npos);
    CHECK(src.find("vehicleFont.render( costLabels[i].text, center - drawW / 2, top, drawW, bottom - top, color, 0, 2 );") != std::string::npos);
    CHECK(src.find("vehicleFont.render( costText, left, top, right - left, bottom - top, color, 0, 2 );") == std::string::npos);
    CHECK(src.find("const long right = panel.right - 8;") != std::string::npos);
}
