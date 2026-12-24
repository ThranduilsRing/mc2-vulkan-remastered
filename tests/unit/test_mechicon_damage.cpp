#include "doctest.h"
#include "icon_registry.h"
#include "unit_icon_map.h"

// MECHICON-DAMAGE: a damaged part colours its whole body on a stock, an enlarged and a shrunk icon (code/unit_icon_map.h).
namespace {
constexpr uint32_t argb(uint32_t r, uint32_t g, uint32_t b) { return 0xff000000u | r << 16 | g << 8 | b; }
const uint32_t kColors[4][3] = {{argb(194, 229, 255), argb(92, 150, 194), argb(0, 83, 146)},
                                {argb(248, 241, 193), argb(248, 206, 31), argb(139, 114, 0)},
                                {argb(248, 193, 193), argb(248, 31, 31), argb(139, 0, 0)},
                                {argb(94, 101, 101), argb(56, 64, 64), argb(26, 33, 33)}};
constexpr int kW = 20, kH = 28;   // 4 parts, 6 rows each, grey outline at both sides

unit_icons::Icon sheetIcon() {
    unit_icons::Icon icon;
    icon.width = kW; icon.height = kH;
    icon.pixels.assign(kW * kH, 0);
    for (int y = 2; y < 26; ++y)
        for (int x = 0; x < kW; ++x) {
            const int part = (y - 2) / 6;
            uint32_t px = argb(0x50, 0x50, 0x50);
            if (x > 0 && x < kW - 1) {
                px = kColors[0][(x - 1) / 6];
                px += static_cast<uint32_t>(part) << 16;
            }
            icon.pixels[y * kW + x] = px;
        }
    return icon;
}

// {changed, counted} over the pixels sitting well inside `part`'s band, away from its neighbours and the outline.
std::pair<int, int> changedInside(const std::vector<uint32_t>& before, const std::vector<uint32_t>& after, int w, int h, int part) {
    int changed = 0, counted = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float sy = (y + 0.5f) * kH / h - 2, sx = (x + 0.5f) * kW / w;
            const float inBand = sy - part * 6;
            if (inBand < 1.f || inBand > 5.f || sx < 1.5f || sx > kW - 1.5f) continue;
            ++counted;
            changed += before[y * w + x] != after[y * w + x];
        }
    return {changed, counted};
}
}  // namespace

TEST_CASE("mechicon_damage/a_damaged_part_changes_whole_on_stock_enlarged_and_shrunk_icons") {
    const auto icon = sheetIcon();
    for (const auto [w, h] : {std::pair{kW, kH}, {30, 42}, {13, 18}}) {
        std::vector<uint32_t> before(w * h, 0);
        unit_icons::resampleIcon(icon, before.data(), w, w, h);
        const auto map = unit_icon_map::build(before.data(), w, w, h, kColors);
        auto after = before;
        unit_icon_map::paintPart(map, after.data(), w, 1, 1, kColors);
        const auto [changed, counted] = changedInside(before, after, w, h, 1);
        CAPTURE(w);
        REQUIRE(counted > 0);
        CHECK(changed * 100 >= counted * 95);
        for (int other : {0, 2, 3}) {
            const auto [c, n] = changedInside(before, after, w, h, other);
            CHECK(c == 0);
        }
        // state 0 is the picture as blitted
        unit_icon_map::paintPart(map, after.data(), w, 1, 0, kColors);
        CHECK(after == before);
    }
}

TEST_CASE("mechicon_damage/an_exact_pixel_takes_the_state_shade_with_its_part_number_and_the_old_rule_misses_a_shrunk_icon") {
    const auto icon = sheetIcon();
    std::vector<uint32_t> stock(kW * kH, 0);
    unit_icons::resampleIcon(icon, stock.data(), kW, kW, kH);
    const auto map = unit_icon_map::build(stock.data(), kW, kW, kH, kColors);
    auto after = stock;
    unit_icon_map::paintPart(map, after.data(), kW, 2, 3, kColors);
    CHECK(after[(2 + 12 + 1) * kW + 1] == ((kColors[3][0] & 0xff00ffff) | ((((kColors[3][0] >> 16) & 0xff) + 2) << 16)));
    // the former rule (exact shade + part number only) painted a fraction of a shrunk icon
    std::vector<uint32_t> small(13 * 18, 0);
    unit_icons::resampleIcon(icon, small.data(), 13, 13, 18);
    int exact = 0, opaque = 0;
    for (uint32_t px : small) {
        if (!(px >> 24)) continue;
        ++opaque;
        for (int c = 0; c < 3; ++c) exact += (px & 0xff00ffff) == (kColors[0][c] & 0xff00ffff) && ((px >> 16 & 0xff) - (kColors[0][c] >> 16 & 0xff)) == 1u;
    }
    CHECK(exact * 100 < opaque * 95);
}
