#include "doctest.h"
#include "icon_registry.h"
#include "unit_icon_map.h"
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "../../3rdparty/stb/stb_image.h"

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
        const unit_icon_map::Source src{icon.pixels.data(), kW, kH};
        const auto map = unit_icon_map::build(before.data(), w, w, h, kColors, &src);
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

// MECHICON-DAMAGE sweep: every icon picture the repo ships (hud front and back in every size, the named pictures, the mc2x sheet),
// drawn at every size the HUD uses, must take a damage colour on every pixel of every part it has. The fault came back three times,
// each time cured for one picture source only.
namespace {
struct Counts { int files = 0, withParts = 0, paletteless = 0, partsChecked = 0, bad = 0; };

bool loadPng(const std::filesystem::path& file, unit_icons::Icon& icon) {
    int w = 0, h = 0, n = 0;
    unsigned char* rgba = stbi_load(file.string().c_str(), &w, &h, &n, 4);
    if (!rgba) return false;
    icon.width = w; icon.height = h;
    icon.pixels.resize(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < icon.pixels.size(); ++i)
        icon.pixels[i] = static_cast<uint32_t>(rgba[i * 4 + 3]) << 24 | static_cast<uint32_t>(rgba[i * 4]) << 16 | static_cast<uint32_t>(rgba[i * 4 + 1]) << 8 | rgba[i * 4 + 2];
    stbi_image_free(rgba);
    return true;
}

bool blueish(uint32_t px) { return static_cast<int>(px & 0xff) > static_cast<int>((px >> 16) & 0xff) + 20; }

// One source picture at one size: a failure line, or empty.
std::string checkIcon(const unit_icons::Icon& icon, int w, int h, int& partsChecked) {
    const unit_icon_map::Source src{icon.pixels.data(), icon.width, icon.height};
    const auto full = unit_icon_map::build(icon.pixels.data(), icon.width, icon.width, icon.height, kColors);
    std::vector<uint32_t> scaled(static_cast<size_t>(w) * h, 0);
    unit_icons::resampleIcon(icon, scaled.data(), w, w, h);
    const auto map = unit_icon_map::build(scaled.data(), w, w, h, kColors, &src);
    for (int part = 0; part < 8; ++part) {
        if (std::find(full.part.begin(), full.part.end(), part) == full.part.end()) continue;
        ++partsChecked;
        if (std::find(map.part.begin(), map.part.end(), part) == map.part.end()) return std::format("part {} has no pixel at {}x{}", part, w, h);
        for (int state : {1, 2, 3}) {
            auto painted = scaled;
            unit_icon_map::paintPart(map, painted.data(), w, part, state, kColors);
            for (size_t i = 0; i < painted.size(); ++i) {
                if (map.part[i] == part && (painted[i] == scaled[i] || blueish(painted[i])))
                    return std::format("part {} state {} keeps an undamaged pixel at {}x{} ({},{})", part, state, w, h, i % w, i / w);
                if (map.part[i] != part && painted[i] != scaled[i]) return std::format("part {} state {} changed a pixel of another part at {}x{}", part, state, w, h);
            }
        }
    }
    return {};
}
}  // namespace

TEST_CASE("mechicon_damage/every_shipped_icon_takes_damage_on_every_pixel_of_every_part_at_every_size") {
    const std::filesystem::path root = std::filesystem::path(MC2_REPO_ROOT);
    std::map<std::string, Counts> perSource;
    const std::pair<const char*, const char*> sources[] = {{"hud/front", "data/art/mechicons/hud/front"}, {"hud/back", "data/art/mechicons/hud/back"},
        {"named", "data/art/mechicons"}, {"mc2x sheet", "tools/mc2x_import/shims/cveg/data/art/gui"}};
    std::string firstFailure;
    for (const auto& [label, dir] : sources) {
        Counts& c = perSource[label];
        const auto path = root / dir;
        if (!std::filesystem::exists(path)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            if (entry.path().extension() != ".png") continue;
            unit_icons::Icon icon;
            if (!loadPng(entry.path(), icon)) { ++c.bad; continue; }
            ++c.files;
            const auto full = unit_icon_map::build(icon.pixels.data(), icon.width, icon.width, icon.height, kColors);
            if (full.whole) {
                // Art outside the sheet's palette: no parts, so the whole figure is painted by its own brightness.
                ++c.paletteless;
                for (int state : {1, 2, 3}) {
                    auto painted = icon.pixels;
                    unit_icon_map::paintPart(full, painted.data(), icon.width, 0, state, kColors);
                    for (size_t i = 0; i < painted.size(); ++i)
                        if (full.part[i] == 0 && (painted[i] == icon.pixels[i] || blueish(painted[i]))) { ++c.bad; break; }
                }
                std::printf("[mechicon_damage] no palette (whole figure painted): %s\n", entry.path().filename().string().c_str());
                continue;
            }
            ++c.withParts;
            for (const auto [w, h] : {std::pair{13, 18}, {25, 30}, {32, 38}, {40, 48}, {48, 58}, {64, 76}}) {
                const auto fail = checkIcon(icon, w, h, c.partsChecked);
                if (!fail.empty()) { ++c.bad; if (firstFailure.empty()) firstFailure = entry.path().filename().string() + ": " + fail; std::printf("[mechicon_damage] %s: %s\n", entry.path().filename().string().c_str(), fail.c_str()); }
            }
        }
    }
    for (const auto& [label, c] : perSource)
        std::printf("[mechicon_damage] %-10s pictures=%d with parts=%d no palette=%d parts checked=%d failures=%d\n", label.c_str(), c.files, c.withParts, c.paletteless, c.partsChecked, c.bad);
    CHECK(perSource["hud/front"].withParts > 100);
    CHECK(perSource["hud/back"].withParts > 100);
    for (const auto& [label, c] : perSource) { CAPTURE(label); CAPTURE(firstFailure); CHECK(c.bad == 0); }
}

TEST_CASE("mechicon_damage/a_strip_that_paints_the_rear_torso_as_parts_4_5_6_takes_damage_and_a_paletteless_picture_is_painted_whole") {
    // a rear view the way the MW4 strips draw it: parts 4, 5 and 6 side by side, no part 7
    std::vector<uint32_t> rear(18 * 8, 0);
    for (int y = 1; y < 7; ++y)
        for (int x = 1; x < 17; ++x) rear[y * 18 + x] = kColors[0][(x - 1) % 3] + (static_cast<uint32_t>(4 + (x - 1) / 6) << 16);
    const auto map = unit_icon_map::build(rear.data(), 18, 18, 8, kColors);
    CHECK_FALSE(map.whole);
    for (int part : {4, 5, 6}) {
        auto painted = rear;
        unit_icon_map::paintPart(map, painted.data(), 18, part, 2, kColors);
        int changed = 0, mine = 0;
        for (size_t i = 0; i < rear.size(); ++i) { mine += map.part[i] == part; changed += painted[i] != rear[i]; }
        CHECK(mine > 0);
        CHECK(changed == mine);
    }
    // a picture of a mod with no part colour: every opaque non-outline pixel is part 0, painted by brightness (darker stays darker)
    std::vector<uint32_t> art(8 * 8, 0xff6080a0u);
    art[0] = 0xff304050u;
    const auto whole = unit_icon_map::build(art.data(), 8, 8, 8, kColors);
    REQUIRE(whole.whole);
    CHECK(unit_icon_map::luma(unit_icon_map::paint(whole, 0, 3, kColors)) < unit_icon_map::luma(unit_icon_map::paint(whole, 1, 3, kColors)));
    CHECK(unit_icon_map::paint(whole, 1, 1, kColors) != art[1]);
}
