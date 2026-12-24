// UI-CHROME-SPLIT-1: manifest round-trip, load-time sheet re-pack, nine-slice geometry, and the checked-in
// data/art/ui manifest (every widget file present, sized to its rect).
#include "doctest.h"

#include "ui_chrome_sheets.h"
#include "texture_decode.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef MC2_REPO_ROOT
#error "MC2_REPO_ROOT must be defined by tests/unit/CMakeLists.txt"
#endif

using namespace mc2::ui_chrome;

TEST_CASE("ui_chrome button frame retains stock paint wells and animation tint") {
    // Trigger paths: ui_chrome_sheets.{cpp,h}, gui/UiDefs_draw.cpp.
    Pixels p{3, 96, 4, std::vector<uint8_t>(3 * 96 * 4, 255)};
    for (int y = 0; y < 96; ++y) {
        const size_t i = static_cast<size_t>(y) * 12;
        p.data[i] = 173; p.data[i + 1] = 149; p.data[i + 2] = 125;
        p.data[i + 4] = p.data[i + 5] = p.data[i + 6] = 0;
    }
    const auto authored = p.data;
    REQUIRE(clearMenuMatte("data/art/gui/mcl_mm_12.png", p));
    CHECK(p.data == authored);
    for (uint32_t tint : {0xfff26f00u, 0xffffffffu, 0xffffb481u, 0xff6b6b6bu})
        CHECK(menuElementColor(tint, true) == tint);
    CHECK(menuElementColor(0xfff26f00u, false) == menuYellow(0xfff26f00u));
    CHECK(menuElementColor(0xffdc0000u, false) == 0xffdc0000u);
    CHECK(readableTextColor(0xff005392u) == 0xff3a8fd9u);
    CHECK(readableTextColor(0x80005392u) == 0x803a8fd9u);
    CHECK(readableTextColor(0xff5c96c2u) == 0xff5c96c2u);
    CHECK(readablePressedTextColor(0xff5c96c2u, 0xff005392u) == 0xffffffffu);
    CHECK(readablePressedTextColor(0xff5c96c2u, 0xff5c96c2u) == 0xff5c96c2u);
}

TEST_CASE("ui_chrome inset excludes whole images and content sprites") {
    const auto inset = [](std::string_view path, bool pixel = false, bool legacy = false, bool nine = false,
                          float u = .25f, float v = .25f, float r = .75f, float b = .75f) {
        return insetChromeCrop(path, pixel, legacy, nine, u, v, r, b);
    };
    CHECK(inset("data/art/gui/mcl_mm_2.png"));
    CHECK(inset("data/art/gui/mcl_splashscreen_frame_2.png"));
    CHECK(inset("data/art/gui/MCUI_Universal1.tga"));
    CHECK(inset("data/art/ui/panel.png", false, false, true));
    CHECK_FALSE(inset("data/art/gui/mcl_mm_2.png", false, false, false, 0, 0, 1, 1));
    CHECK_FALSE(inset("data/art/gui/mcl_mm_2.png", true));
    CHECK_FALSE(inset("data/art/gui/mcl_mm_2.png", false, true));
    CHECK_FALSE(inset("data/art/gui/mcui_jumpjets.png"));
    CHECK_FALSE(inset("data/art/gui/mcui_high7.png"));
    CHECK_FALSE(inset("data/art/portraits/pilot.png"));
}

namespace {
Sheet makeSheet(bool rgba) {
    Sheet s;
    s.key = "demo";
    s.w = 8;
    s.h = 6;
    s.rgba = rgba;
    Widget a; a.name = "a"; a.x = 0; a.y = 0; a.w = 4; a.h = 3;
    Widget b; b.name = "b"; b.x = 4; b.y = 3; b.w = 4; b.h = 3; b.hasNine = true; b.nine = {1, 1, 1, 1};
    s.widgets = {a, b};
    return s;
}
Pixels solid(int w, int h, int ch, uint8_t v) {
    Pixels p; p.w = w; p.h = h; p.channels = ch; p.data.assign(size_t(w) * h * ch, v);
    return p;
}
}  // namespace

TEST_CASE("ui_chrome shipped credits contain no machine paths") {
    // Trigger path: release/notices/CREDITS.txt (displayed verbatim by PlayerFrontEnd).
    std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "release" / "notices" / "CREDITS.txt");
    REQUIRE(input.good());
    std::string line;
    while (std::getline(input, line)) {
        INFO(line);
        CHECK(line.find("mc2-opengl") == std::string::npos);
        // Owner 11-15: credits are MC2 base game + MC2 modding only; libraries live in THIRD_PARTY_NOTICES.txt.
        CHECK(line.find("3rdparty/") == std::string::npos);
        for (size_t i = 1; i + 1 < line.size(); ++i)
            CHECK_FALSE(((i == 1 || line[i-2] == ' ' || line[i-2] == '(') &&
                                          line[i] == ':' && (line[i+1] == '/' || line[i+1] == '\\') &&
                                          ((line[i-1] >= 'A' && line[i-1] <= 'Z') ||
                                           (line[i-1] >= 'a' && line[i-1] <= 'z'))));
    }
}

TEST_CASE("ui_chrome credits bay follows the menu frame at 1080p and 4K") {
    for (float scale : {1.0f, 2.0f}) {
        const auto r = menuCreditsBay(1920 * scale, 1080 * scale);
        CHECK(r[0] == doctest::Approx(1449.6f * scale));
        CHECK(r[1] == doctest::Approx(525.6f * scale));
        CHECK(r[2] == doctest::Approx(403.2f * scale));
        CHECK(r[3] == doctest::Approx(446.4f * scale));
        CHECK(r[0] + r[2] < 1920 * scale);
        CHECK(r[1] + r[3] < 1080 * scale);
    }
}

// Stripe paint is dark but not matte (value 4+): a 7x7 block of 8 around (x, y).
static void stripe(Pixels& p, int x, int y) {
    for (int dy = -3; dy <= 3; ++dy) for (int dx = -3; dx <= 3; ++dx)
        for (int c = 0; c < 3; ++c) p.data[((y + dy) * 256 + x + dx) * 3 + c] = 8;
}

TEST_CASE("ui_chrome menu openings preserve cable and hazard paint") {
    Pixels p = solid(256, 256, 3, 0);
    stripe(p, 80, 210); stripe(p, 40, 40);
    const size_t cable = (140 * 256 + 170) * 3;
    p.data[cable] = 64;
    REQUIRE(clearMenuMatte("data/art/gui/mcl_mm_1.png", p));
    CHECK(p.data[(140 * 256 + 160) * 4 + 3] == 0);
    CHECK(p.data[(140 * 256 + 170) * 4 + 3] == 255);
    CHECK(p.data[(210 * 256 + 80) * 4 + 3] == 255);
    CHECK(p.data[(40 * 256 + 40) * 4 + 3] == 255);
    CHECK(p.data[(40 * 256 + 140) * 4 + 3] == 0);
    p = solid(256, 256, 3, 0);
    REQUIRE(clearMenuMatte("mcl_mm_2.png", p));
    CHECK(p.data[(40 * 256 + 40) * 4 + 3] == 0);
    CHECK(p.data[(140 * 256 + 40) * 4 + 3] == 0);
    p = solid(256, 256, 3, 0);
    stripe(p, 140, 50); stripe(p, 40, 245); stripe(p, 80, 220);
    REQUIRE(clearMenuMatte("mcl_mm_3.png", p));
    CHECK(p.data[(100 * 256 + 20) * 4 + 3] == 0);
    CHECK(p.data[(50 * 256 + 140) * 4 + 3] == 255);
    CHECK(p.data[(220 * 256 + 10) * 4 + 3] == 0);
    CHECK(p.data[(245 * 256 + 40) * 4 + 3] == 255);
    CHECK(p.data[(210 * 256 + 110) * 4 + 3] == 0);
    CHECK(p.data[(220 * 256 + 80) * 4 + 3] == 255);
    CHECK(p.data[(40 * 256 + 180) * 4 + 3] == 0);
    CHECK(p.data[(50 * 256 + 20) * 4 + 3] == 0);   // pure-black matte joined to the sheet edge is empty
    p = solid(256, 256, 3, 0);
    stripe(p, 100, 100);
    REQUIRE(clearMenuMatte("MCL_SM_2.png", p));    // save/load list frame uses the same matte pass
    CHECK(p.data[(20 * 256 + 20) * 4 + 3] == 0);
    CHECK(p.data[(100 * 256 + 100) * 4 + 3] == 255);
    CHECK_FALSE(clearMenuMatte("other.png", p));
}

TEST_CASE("ui_chrome keeps authored gold gradient and red markers") {
    // Trigger paths: mclib/ui_chrome_sheets.{cpp,h}; source paint is never hue-normalized.
    Pixels p{3, 1, 4, {255, 210, 40, 255, 255, 120, 20, 128, 220, 0, 0, 255}};
    const auto authored = p.data;
    REQUIRE(clearMenuMatte("mcl_mm_2.png", p));
    CHECK(p.data == authored);
    for (const auto path : {"mcl_splashscreen_frame_1.png", "mcl_splashscreen_frame_2.png"}) {
        p = solid(3, 1, 4, 0);
        p.data[3] = p.data[7] = p.data[11] = 255;
        p.data[4] = 64;
        REQUIRE(clearMenuMatte(path, p));
        CHECK(p.data[3] == 0);
        CHECK(p.data[7] == 255);
        CHECK(p.data[11] == 0);
    }
}

TEST_CASE("ui_chrome manifest round trip") {
    Manifest m;
    m.sheets["demo"] = makeSheet(false);
    const std::string json = manifestToJson(m);
    Manifest back;
    std::string err;
    REQUIRE(parseManifest(json, back, &err));
    const auto found = back.find("demo");
    REQUIRE(found.has_value());
    const Sheet* s = &found->get();
    CHECK(s->w == 8);
    CHECK(s->h == 6);
    CHECK_FALSE(s->rgba);
    REQUIRE(s->widgets.size() == 2);
    CHECK(s->widgets[1].name == "b");
    CHECK(s->widgets[1].x == 4);
    CHECK(s->widgets[1].hasNine);
    CHECK(s->widgets[1].nine[2] == 1);
    CHECK_FALSE(s->widgets[0].hasNine);
}

TEST_CASE("ui_chrome manifest rejects malformed input") {
    Manifest m;
    CHECK_FALSE(parseManifest("not json", m));
    CHECK_FALSE(parseManifest(R"({"version":2,"sheets":{}})", m));
    CHECK_FALSE(parseManifest(R"({"version":1,"sheets":{"s":{"size":[4,4],"widgets":{"w":{"rect":[2,2,4,4]}}}}})", m));
    CHECK(m.sheets.empty());
}

TEST_CASE("ui_chrome composeSheet pastes widgets at their rects, uncovered texels stay keyed") {
    const Sheet s = makeSheet(false);
    auto load = [](const Sheet&, const Widget& w, Pixels& px) { px = solid(w.w, w.h, 3, w.name == "a" ? 10 : 20); return true; };
    Pixels out;
    REQUIRE(composeSheet(s, load, out));
    REQUIRE(out.w == 8);
    REQUIRE(out.channels == 3);
    auto at = [&](int x, int y, int c) { return out.data[(size_t(y) * 8 + x) * 3 + c]; };
    CHECK(at(0, 0, 0) == 10);
    CHECK(at(3, 2, 1) == 10);
    CHECK(at(4, 3, 2) == 20);
    CHECK(at(7, 5, 0) == 20);
    CHECK(at(7, 0, 0) == 255);   // uncovered: magenta key
    CHECK(at(7, 0, 1) == 0);
    CHECK(at(7, 0, 2) == 255);
}

TEST_CASE("ui_chrome composeSheet pastes the padded ring: authored neighbours, clamped at the sheet edge") {
    Sheet s = makeSheet(false);
    s.pad = 1;
    // widget "a" (0,0,4,3) -> file covers x [0,5) y [0,4); widget "b" (4,3,4,3) -> x [3,8) y [2,6)
    auto load = [&](const Sheet& sh, const Widget& w, Pixels& px) {
        const PaddedRect pr = paddedRect(sh, w);
        px = solid(pr.x1 - pr.x0, pr.y1 - pr.y0, 3, w.name == "a" ? 10 : 20);
        return true;
    };
    Pixels out;
    REQUIRE(composeSheet(s, load, out));
    auto at = [&](int x, int y) { return out.data[(size_t(y) * 8 + x) * 3]; };
    CHECK(at(4, 0) == 10);    // right ring of "a"
    CHECK(at(0, 3) == 10);    // bottom ring of "a"
    CHECK(at(3, 2) == 20);    // top-left ring of "b" (written after "a" in widget order)
    CHECK(at(7, 0) == 255);   // beyond every ring: key
    // a file sized to the bare rect no longer fits a padded sheet
    CHECK_FALSE(composeSheet(s, [](const Sheet&, const Widget& w, Pixels& px) { px = solid(w.w, w.h, 3, 1); return true; }, out));
    // pad round-trips through the manifest
    Manifest m;
    m.sheets.emplace(s.key, s);
    Manifest back;
    REQUIRE(parseManifest(manifestToJson(m), back));
    CHECK(back.sheets.at("demo").pad == 1);
}

TEST_CASE("ui_chrome scaled sheet: rects stay 1x, widget files and the composed sheet are scale times larger") {
    Sheet s = makeSheet(true);
    s.pad = 1;
    s.scale = 4;
    auto load = [&](const Sheet& sh, const Widget& w, Pixels& px) {
        const PaddedRect pr = paddedRect(sh, w);
        px = solid((pr.x1 - pr.x0) * sh.scale, (pr.y1 - pr.y0) * sh.scale, 4, w.name == "a" ? 10 : 20);
        return true;
    };
    Pixels out;
    REQUIRE(composeSheet(s, load, out));
    CHECK(out.w == 32);
    CHECK(out.h == 24);
    auto at = [&](int x, int y) { return out.data[(size_t(y) * 32 + x) * 4]; };
    CHECK(at(0, 0) == 10);
    CHECK(at(19, 3) == 10);    // right ring of "a" (x [0,5) y [0,4) at 4x), above the ring of "b"
    CHECK(at(12, 8) == 20);    // first texel of the padded ring of "b": x [3,8) y [2,6) at 4x
    CHECK(at(31, 23) == 20);
    CHECK(at(31, 0) == 0);     // uncovered RGBA texel stays transparent
    // a 1x-sized widget file no longer fits a scaled sheet
    CHECK_FALSE(composeSheet(s, [](const Sheet& sh, const Widget& w, Pixels& px) {
        const PaddedRect pr = paddedRect(sh, w);
        px = solid(pr.x1 - pr.x0, pr.y1 - pr.y0, 4, 1);
        return true;
    }, out));
    Manifest m;
    m.sheets.emplace(s.key, s);
    Manifest back;
    REQUIRE(parseManifest(manifestToJson(m), back));
    CHECK(back.sheets.at("demo").scale == 4);
    CHECK_FALSE(parseManifest(R"({"version":1,"sheets":{"s":{"size":[4,4],"scale":0}}})", back));
}

TEST_CASE("ui_chrome composeSheet fails whole when a widget is missing or the wrong size") {
    const Sheet s = makeSheet(true);
    Pixels out;
    CHECK_FALSE(composeSheet(s, [](const Sheet&, const Widget&, Pixels&) { return false; }, out));
    CHECK(out.data.empty());
    CHECK_FALSE(composeSheet(s, [](const Sheet&, const Widget&, Pixels& px) { px = solid(2, 2, 4, 1); return true; }, out));
}

TEST_CASE("ui_chrome stored PNG decodes to the same pixels") {
    Pixels p = solid(70, 40, 3, 0);   // > 65535 bytes of raw data: several stored blocks
    for (size_t i = 0; i < p.data.size(); ++i) p.data[i] = uint8_t((i * 7 + 3) & 0xff);
    const auto png = encodePngStored(p);
    REQUIRE(!png.empty());
    auto dec = mc2tex::decodeMemory(png.data(), png.size(), "test.png", gos_Texture_Alpha, 0);
    REQUIRE(dec.has_value());
    CHECK(dec->width == 70);
    CHECK(dec->height == 40);
    // the platform decoder may widen RGB to RGBA (alpha 255); the colour channels must be exact
    const int dch = dec->layout == mc2tex::PixelLayout::RGB8 ? 3 : 4;
    bool same = dec->pixels.size() == size_t(70) * 40 * dch;
    for (size_t i = 0; same && i < size_t(70) * 40; ++i)
        for (int c = 0; c < 3; ++c) same = same && dec->pixels[i * dch + c] == p.data[i * 3 + c];
    CHECK(same);
    Pixels q = solid(5, 4, 4, 0);
    for (size_t i = 0; i < q.data.size(); ++i) q.data[i] = uint8_t(i * 13 + 1);
    const auto png4 = encodePngStored(q);
    auto dec4 = mc2tex::decodeMemory(png4.data(), png4.size(), "test4.png", gos_Texture_Alpha, 0);
    REQUIRE(dec4.has_value());
    CHECK(dec4->pixels == q.data);
}

TEST_CASE("ui_chrome sheetKeyFromPath") {
    CHECK(sheetKeyFromPath("data/art/gui/mcui_universal1.tga") == "mcui_universal1");
    CHECK(sheetKeyFromPath("DATA\\ART\\GUI\\MCL_MB_4.PNG") == "mcl_mb_4");
    CHECK(sheetKeyFromPath("data/art/mechicons/x.png").empty());
    CHECK(sheetKeyFromPath("data/art/gui/sub/x.tga").empty());
}

TEST_CASE("ui_chrome nine-slice geometry") {
    std::array<Quad, 9> q;
    REQUIRE(nineSliceQuads(32, 24, {4, 3, 5, 6}, 10.f, 20.f, 100.f, 50.f, q));
    // corners keep their texel size
    CHECK(q[0].dx1 - q[0].dx0 == 4.f);
    CHECK(q[0].dy1 - q[0].dy0 == 3.f);
    CHECK(q[2].dx1 - q[2].dx0 == 5.f);
    CHECK(q[8].dy1 - q[8].dy0 == 6.f);
    // outer bounds are the destination rect
    CHECK(q[0].dx0 == 10.f);
    CHECK(q[0].dy0 == 20.f);
    CHECK(q[8].dx1 == 110.f);
    CHECK(q[8].dy1 == 70.f);
    // centre stretches both ways and samples the middle of the source
    CHECK(q[4].dx0 == 14.f);
    CHECK(q[4].dx1 == 105.f);
    CHECK(q[4].sx0 == 4.f);
    CHECK(q[4].sx1 == 27.f);
    CHECK(q[4].sy0 == 3.f);
    CHECK(q[4].sy1 == 18.f);
    // top edge stretches in x only; left edge in y only
    CHECK(q[1].dy1 - q[1].dy0 == 3.f);
    CHECK(q[3].dx1 - q[3].dx0 == 4.f);
    // tiling: neighbouring quads share edges, source covers the whole image
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 2; ++col) {
            CHECK(q[row * 3 + col].dx1 == q[row * 3 + col + 1].dx0);
            CHECK(q[row * 3 + col].sx1 == q[row * 3 + col + 1].sx0);
        }
    CHECK(q[8].sx1 == 32.f);
    CHECK(q[8].sy1 == 24.f);
    // page scale: corners grow with the page, the source rects do not
    REQUIRE(nineSliceQuads(32, 24, {4, 3, 5, 6}, 0.f, 0.f, 200.f, 100.f, q, 2.f, 3.f));
    CHECK(q[0].dx1 == 8.f);
    CHECK(q[0].dy1 == 9.f);
    CHECK(q[8].dx0 == 190.f);
    CHECK(q[8].dy0 == 82.f);
    CHECK(q[0].sx1 == 4.f);
    // degenerate inputs
    CHECK_FALSE(nineSliceQuads(32, 24, {20, 3, 12, 6}, 0, 0, 100, 50, q));   // no centre
    CHECK_FALSE(nineSliceQuads(32, 24, {4, 3, 5, 6}, 0, 0, 8, 50, q));       // destination narrower than corners
}

namespace {
bool pngSize(const std::filesystem::path& p, int& w, int& h) {
    std::ifstream f(p, std::ios::binary);
    unsigned char b[24] = {};
    if (!f.read(reinterpret_cast<char*>(b), 24)) return false;
    if (b[0] != 0x89 || b[1] != 'P') return false;
    w = (b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19];
    h = (b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23];
    return true;
}
}  // namespace

TEST_CASE("ui_chrome checked-in data/art/ui manifest: every widget file exists at its rect size") {
    const std::filesystem::path root = std::filesystem::path(MC2_REPO_ROOT) / "data" / "art" / "ui";
    std::ifstream in(root / "manifest.json", std::ios::binary);
    REQUIRE(in.good());
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Manifest m;
    std::string err;
    REQUIRE_MESSAGE(parseManifest(json, m, &err), err);
    CHECK(m.sheets.size() > 50);
    size_t widgets = 0;
    for (const auto& [key, s] : m.sheets)
        for (const auto& w : s.widgets) {
            ++widgets;
            int pw = 0, ph = 0;
            const auto f = root / key / (w.name + ".png");
            INFO(f.string());
            REQUIRE(pngSize(f, pw, ph));
            const PaddedRect pr = paddedRect(s, w);
            CHECK(pw == (pr.x1 - pr.x0) * s.scale);
            CHECK(ph == (pr.y1 - pr.y0) * s.scale);
        }
    CHECK(widgets > 1000);
}

TEST_CASE("ui_chrome credits parse into collapsible groups") {
    // Trigger path: PlayerFrontEnd drawCommunityCredits (owner 12-03: grouped by original game, MCO, MC2X, contributors).
    const auto doc = mc2::ui_chrome::parseCredits(
        "MECHCOMMANDER 2 VULKAN - CREDITS\r\n\r\nNote line.\n\n== MechCommander 2 - original game ==\n\nMitch Gitelman - Producer\n\n"
        "== MC2X ==\n\nWolfman - MC2X core\n\nFree forever.\n");
    CHECK(doc.preamble == "MECHCOMMANDER 2 VULKAN - CREDITS\n\nNote line.\n");
    REQUIRE(doc.sections.size() == 2);
    CHECK(doc.sections[0].title == "MechCommander 2 - original game");
    CHECK(doc.sections[0].body == "Mitch Gitelman - Producer\n");
    CHECK(doc.sections[1].title == "MC2X");
    CHECK(doc.sections[1].body == "Wolfman - MC2X core\n");
}

TEST_CASE("ui_chrome shipped credits are grouped without source ids") {
    std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "release" / "notices" / "CREDITS.txt", std::ios::binary);
    REQUIRE(input.good());
    const auto doc = mc2::ui_chrome::parseCredits(std::string(std::istreambuf_iterator<char>(input), {}));
    std::vector<std::string> titles;
    for (const auto& s : doc.sections) {
        INFO(s.title);
        CHECK(!s.body.empty());
        CHECK(s.body.find("[S0") == std::string::npos);  // owner 12-03: no source ids in the menu
        CHECK(s.body.find("[S1") == std::string::npos);
        titles.push_back(s.title);
    }
    const std::vector<std::string> expected{"MechCommander 2 - original game", "MechCommander 2 Vulkan - this project",
        "MechCommander Omnitech (MCO)", "MC2X", "Contributors to MCO and MC2X", "Special thanks"};
    CHECK(titles == expected);
}

TEST_CASE("ui_chrome hires: the menu matte coordinates scale with a 4x sheet") {
    // The same layout as the 1x case above, painted at 4x: the openings and the preserved stripe paint land on the scaled spots.
    constexpr int K = 4, N = 256 * K;
    auto block = [&](Pixels& p, int cx, int cy) {   // stripe paint (value 8), 7 px at 1x
        for (int dy = -3 * K; dy <= 3 * K; ++dy) for (int dx = -3 * K; dx <= 3 * K; ++dx)
            for (int c = 0; c < 3; ++c) p.data[(size_t(cy + dy) * N + cx + dx) * 3 + c] = 8;
    };
    auto alpha = [&](const Pixels& p, int x, int y) { return p.data[(size_t(y * K) * N + x * K) * 4 + 3]; };
    Pixels p = solid(N, N, 3, 0);
    block(p, 80 * K, 210 * K); block(p, 40 * K, 40 * K);
    p.data[(size_t(140 * K) * N + 170 * K) * 3] = 64;
    REQUIRE(clearMenuMatte("data/art/gui/mcl_mm_1.png", p));
    CHECK(alpha(p, 160, 140) == 0);      // cable void opens
    CHECK(alpha(p, 170, 140) == 255);    // cable paint stays
    CHECK(alpha(p, 80, 210) == 255);     // hazard-stripe paint stays
    CHECK(alpha(p, 40, 40) == 255);
    CHECK(alpha(p, 140, 40) == 0);       // title plate matte opens
    p = solid(N, N, 3, 0);
    block(p, 140 * K, 50 * K); block(p, 40 * K, 245 * K);
    REQUIRE(clearMenuMatte("mcl_mm_3.png", p));
    CHECK(alpha(p, 20, 100) == 0);
    CHECK(alpha(p, 140, 50) == 255);
    CHECK(alpha(p, 40, 245) == 255);
    // a 1x sheet keeps its authored behaviour (scale 1)
    Pixels one = solid(256, 256, 3, 0);
    REQUIRE(clearMenuMatte("mcl_mm_2.png", one));
    CHECK(one.data[(40 * 256 + 40) * 4 + 3] == 0);
}

TEST_CASE("ui_chrome hires alpha: source-solid black stays opaque, translucent plate still opens, edge is unpremultiplied") {
    constexpr int K = 4, N = 256 * K;
    // RGBA sheet as the hires widget set composes it: colour premultiplied over black, alpha = the source art's alpha.
    auto sheet = [&](uint8_t a) { Pixels p = solid(N, N, 4, 0); for (size_t i = 3; i < p.data.size(); i += 4) p.data[i] = a; return p; };
    auto at = [&](const Pixels& p, int x, int y, int c) { return p.data[(size_t(y * K) * N + x * K) * 4 + c]; };
    // Black hazard-stripe texels (value 0, alpha 255) joined to the transparent exterior must not be keyed out.
    Pixels p = sheet(0);
    for (int y = 30 * K; y < 70 * K; ++y) for (int x = 120 * K; x < 160 * K; ++x) p.data[(size_t(y) * N + x) * 4 + 3] = 255;
    REQUIRE(clearMenuMatte("mcl_mm_3.png", p));
    CHECK(at(p, 140, 50, 3) == 255);     // solid black stripe stays opaque
    CHECK(at(p, 100, 50, 3) == 0);       // exterior (authored alpha 0) stays empty
    // The authored-translucent title plate (alpha ~0.85, value 0) is still the opening the value key makes.
    p = sheet(214);
    REQUIRE(clearMenuMatte("mcl_mm_2.png", p));
    CHECK(at(p, 40, 40, 3) == 0);
    // Silhouette edge: alpha 128 over premultiplied colour 64 comes out as straight colour 127 at alpha 128.
    p = sheet(255);
    for (int c = 0; c < 3; ++c) p.data[(size_t(50 * K) * N + 140 * K) * 4 + c] = 64;
    p.data[(size_t(50 * K) * N + 140 * K) * 4 + 3] = 128;
    REQUIRE(clearMenuMatte("mcl_mm_3.png", p));
    CHECK(at(p, 140, 50, 3) == 128);
    CHECK(at(p, 140, 50, 0) >= 120);
    CHECK(at(p, 140, 50, 0) <= 130);
    // 1x sheets keep the old value key (no authored-alpha path below scale 2).
    Pixels one = solid(256, 256, 4, 0);
    for (size_t i = 3; i < one.data.size(); i += 4) one.data[i] = 255;
    REQUIRE(clearMenuMatte("mcl_mm_2.png", one));
    CHECK(one.data[(40 * 256 + 40) * 4 + 3] == 0);
}

TEST_CASE("ui_chrome hires: manifest field round-trips and is validated; the 4x widget set composes at scale 4") {
    Sheet s = makeSheet(true);
    s.pad = 1;
    s.hires = 4;
    Manifest m;
    m.sheets.emplace(s.key, s);
    Manifest back;
    REQUIRE(parseManifest(manifestToJson(m), back));
    CHECK(back.sheets.at("demo").hires == 4);
    CHECK(back.sheets.at("demo").scale == 1);
    CHECK_FALSE(parseManifest(R"({"version":1,"sheets":{"s":{"size":[4,4],"hires":9}}})", back));
    // The loader composes a copy with scale = hires: 4x widget files land at 4x rects/UVs; the 1x set still composes on the original.
    Sheet hi = s;
    hi.scale = hi.hires;
    hi.hiresSet = true;
    Pixels out;
    REQUIRE(composeSheet(hi, [](const Sheet& sh, const Widget& w, Pixels& px) {
        const PaddedRect pr = paddedRect(sh, w);
        px = solid((pr.x1 - pr.x0) * sh.scale, (pr.y1 - pr.y0) * sh.scale, 4, w.name == "a" ? 10 : 20);
        return true;
    }, out));
    CHECK(out.w == s.w * 4);
    CHECK(out.h == s.h * 4);
    // fallback: a missing hires file fails the hires compose whole, and the 1x set composes
    CHECK_FALSE(composeSheet(hi, [](const Sheet&, const Widget& w, Pixels&) { return w.name != "b"; }, out));
    CHECK(out.w == 0);
    REQUIRE(composeSheet(s, [](const Sheet& sh, const Widget& w, Pixels& px) {
        const PaddedRect pr = paddedRect(sh, w);
        px = solid(pr.x1 - pr.x0, pr.y1 - pr.y0, 4, 7);
        return true;
    }, out));
    CHECK(out.w == s.w);
}


TEST_CASE("ui_chrome malformed fields discard the whole manifest") {
    const std::vector<std::string> badSheets = {
        R"({"size":"x"})", R"({"size":["x",4]})",
        R"({"size":[4,4],"mode":7})", R"({"size":[4,4],"pad":"x"})",
        R"({"size":[4,4],"scale":"x"})", R"({"size":[4,4],"hires":"x"})",
        R"({"size":[4,4],"widgets":{"w":{"rect":["x",0,1,1]}}})",
        R"({"size":[4,4],"widgets":{"w":{"rect":[0,0,4,4],"nine":["x",0,0,0]}}})",
        R"({"size":[4,4],"widgets":{"w":{"rect":[2147483647,0,1,1]}}})",
        R"({"size":[4,4],"widgets":{"w":{"rect":[0,2147483647,1,1]}}})",
        R"({"size":[8192,8192],"hires":8})",
        R"({"size":[8192,8192],"scale":8})"
    };
    for (const auto& sheet : badSheets) {
        INFO(sheet);
        Manifest m;
        m.sheets["previous"] = makeSheet(false);
        std::string err;
        const auto json = std::string(R"({"version":1,"sheets":{"a":{"size":[4,4]},"b":)") + sheet + "}}";
        bool accepted = true;
        CHECK_NOTHROW(accepted = parseManifest(json, m, &err));
        CHECK_FALSE(accepted);
        CHECK_FALSE(err.empty());
        CHECK(m.sheets.empty());
    }
    Manifest m;
    m.sheets["previous"] = makeSheet(false);
    std::string err;
    bool accepted = true;
    CHECK_NOTHROW(accepted = parseManifest(R"({"version":"x","sheets":{}})", m, &err));
    CHECK_FALSE(accepted);
    CHECK_FALSE(err.empty());
    CHECK(m.sheets.empty());
}

TEST_CASE("ui_chrome manifest keeps main's tolerance for odd but readable fields") {
    const std::vector<std::string> okSheets = {
        R"({"size":[4,4],"widgets":[]})", R"({"size":[4,4],"widgets":"x"})", R"({"size":[4,4],"mode":"x"})",
        R"({"size":[4.0,4]})", R"({"size":[4,4],"pad":true,"hires":true})", R"({"size":[4,4],"pad":2.0,"scale":1.0,"hires":1.0})",
        R"({"size":[4,4],"widgets":{"w":{"rect":[0,0,4,4],"nine":"x"}}})",
        R"({"size":[4,4],"widgets":{"w":{"rect":[0,0,4,4],"nine":[0,0]}}})",
        R"({"size":[4,4],"widgets":{"w":{"rect":[0,0,4,4],"nine":[9,0,9,0]}}})"
    };
    for (const auto& sheet : okSheets) {
        INFO(sheet);
        Manifest m;
        std::string err;
        CHECK(parseManifest(std::string(R"({"version":1,"sheets":{"a":)") + sheet + "}}", m, &err));
        CHECK(m.sheets.size() == 1);
    }
}

TEST_CASE("ui_chrome scaled allocation boundary and diagnostic context") {
    Manifest m;
    std::string err;
    CHECK(parseManifest(R"({"version":1,"sheets":{"s":{"size":[2048,2048],"scale":8,"hires":8}}})", m, &err));
    CHECK_FALSE(parseManifest(R"({"version":1,"sheets":{"s":{"size":[2049,2048],"hires":8}}})", m, &err));
    CHECK(m.sheets.empty());
    CHECK(err.find("sheet s scaled size") != std::string::npos);
    CHECK_FALSE(parseManifest(R"({"version":1,"sheets":{"s":{"size":[4,4],"pad":"x"}}})", m, &err));
    CHECK(err.find("manifest.json: sheet s pad") != std::string::npos);
}
