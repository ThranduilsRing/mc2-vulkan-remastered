// UI-SCALE-1: the HUD scale transform and its inverse (draw and mouse hit-test share them).
#include "doctest.h"
#include "RenderCore/HudCanvasRemap.h"
#include "Gates/render_options.h"
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
struct Screen { int dw, dh; float vl, vr; };   // surface and the visible fractions of its width
// The scale an option step draws at on a screen, through the same canvas and fit code the engine uses.
float stepScale(const Screen& s, int step) {
    const mc2::HudCanvasRect r = mc2::hudCanvasRect(s.dw, s.dh, s.vl, s.vr);
    const float fit = mc2::hudFitSpan(s.vl * float(s.dw), s.vr * float(s.dw), float(r.x) + 0.5f * float(r.w), float(r.w));
    return mc2::hudUiStepScale(step, mc2::kHudBaseScale, fit);
}
constexpr std::array<Screen, 6> kScreens{{{1600, 1200, 0, 1}, {1920, 1080, 0, 1}, {2560, 1440, 0, 1}, {3440, 1440, 0, 1}, {5120, 1440, 0, 1},
                                         {3440, 1440, 0.0f, 1920.0f / 3440.0f}}};   // a 3440 window on a 1920-wide display
}

TEST_CASE("ui scale: the stored default and the shipped look") {
    CHECK(mc2::options::RenderOptions{}.uiScale == 1);   // an options.cfg without the key reads 100%
    for (const auto s : kScreens) CHECK(stepScale(s, 1) == doctest::Approx(0.92f));   // 100% is the shipped scale everywhere
}

TEST_CASE("ui scale: the block stays inside the visible span at every step") {
    for (const auto s : kScreens) {
        const mc2::HudCanvasRect r = mc2::hudCanvasRect(s.dw, s.dh, s.vl, s.vr);
        const float centre = float(r.x) + 0.5f * float(r.w);
        for (int step = 0; step < 4; ++step) {
            const float w = stepScale(s, step) * float(r.w);
            // The block is wider than its 16:9 canvas only when the scale exceeds 1, and then it must still fit the visible span.
            const float half = std::min(centre - s.vl * float(s.dw), s.vr * float(s.dw) - centre);
            if (stepScale(s, step) > 1.0f) CHECK(w <= 2.0f * half + 0.5f);
        }
    }
}

TEST_CASE("ui scale: steps are honest, increasing, and never silently equal") {
    for (const auto s : kScreens) {
        const float a = stepScale(s, 0), b = stepScale(s, 1), c = stepScale(s, 2), d = stepScale(s, 3);
        CHECK(a < b);
        CHECK(b < c);   // Large is always bigger than 100%
        CHECK(c < d);   // and Largest is always bigger than Large
        CHECK(d <= 1.5f * mc2::kHudBaseScale + 1e-4f);
        CHECK(c <= 1.25f * mc2::kHudBaseScale + 1e-4f);
    }
    // Where there is room the steps are the advertised 75/100/125/150%.
    CHECK(mc2::hudScalePercent(stepScale({5120, 1440, 0, 1}, 0)) == 75);
    CHECK(mc2::hudScalePercent(stepScale({5120, 1440, 0, 1}, 2)) == 125);
    CHECK(mc2::hudScalePercent(stepScale({5120, 1440, 0, 1}, 3)) == 150);
    // 16:9 holds the block to the screen width: about 109% at most (the percent the panel shows).
    CHECK(mc2::hudScalePercent(stepScale({2560, 1440, 0, 1}, 3)) == 109);
    CHECK(mc2::hudScalePercent(stepScale({2560, 1440, 0, 1}, 2)) == 104);
}

TEST_CASE("ui scale: a window wider than its display fits the visible span, not the whole window") {
    const Screen whole{3440, 1440, 0, 1}, clipped{3440, 1440, 0.0f, 1920.0f / 3440.0f};
    CHECK(stepScale(clipped, 3) < stepScale(whole, 3));
    CHECK(stepScale(clipped, 3) <= 1.0f);   // a 1920-wide visible span holds the 16:9 block at most at 100% of the canvas
}

TEST_CASE("ui scale: draw then inverse round-trips") {
    for (const auto s : kScreens) {
        const mc2::HudCanvasRect r = mc2::hudCanvasRect(s.dw, s.dh, s.vl, s.vr);
        const float lw = 800.0f, dw = float(s.dw);
        for (int step = 0; step < 4; ++step) {
            const float eff = stepScale(s, step);
            // A button authored at x 436..562 of the 800-wide layout: band scale about bottom-centre, then canvas remap.
            for (const float ax : {436.0f, 499.0f, 562.0f}) {
                const float scaled = mc2::hudAnchorForward(ax, lw * 0.5f, eff);
                const float drawn = mc2::hudCanvasRemap(scaled, lw, dw, float(r.x), float(r.w));
                const float back = mc2::hudAnchorInverse(mc2::hudCanvasInverse(drawn, lw, dw, float(r.x), float(r.w)), lw * 0.5f, eff);
                CHECK(back == doctest::Approx(ax).epsilon(1e-4));
            }
            const float sh = 600.0f;
            CHECK(mc2::hudRenderedBandTop(sh, eff) == doctest::Approx(sh - 0.4f * sh * eff));
        }
    }
}

TEST_CASE("ui scale: chrome above the band (pause panel) round-trips by the canvas inverse alone, at every step") {
    for (const auto s : kScreens) {
        const mc2::HudCanvasRect r = mc2::hudCanvasRect(s.dw, s.dh, s.vl, s.vr);
        const float lh = 600.0f, dh = float(s.dh);
        for (int step = 0; step < 4; ++step) {
            const float eff = stepScale(s, step);
            // RETURN TO GAME is authored at y 278..300: above the 0.6 draw gate, so drawn without the band scale.
            for (const float ay : {278.0f, 289.0f, 300.0f}) {
                const float drawn = mc2::hudCanvasRemap(ay, lh, dh, float(r.y), float(r.h));
                CHECK(mc2::hudCanvasInverse(drawn, lh, dh, float(r.y), float(r.h)) == doctest::Approx(ay).epsilon(1e-4));
                // Where the band top is above the button (scale > 1), the band inverse would move it: the pause window must not apply it.
                if (mc2::hudRenderedBandTop(lh, eff) < ay)
                    CHECK(mc2::hudAnchorInverse(ay, lh, eff) != doctest::Approx(ay).epsilon(1e-3));
            }
        }
    }
}

TEST_CASE("ui scale: a point hits a bottom HUD rectangle exactly where that rectangle is drawn") {
    const float sw = 800.0f, sh = 600.0f;
    // authored rects: a tab at about 0.32 above the bottom, the band top edge, and a wide button near the bottom
    const float rects[3][4] = {{436.0f, 0.66f * sh, 562.0f, 0.72f * sh}, {100.0f, 0.60f * sh, 700.0f, 0.63f * sh}, {300.0f, 0.90f * sh, 500.0f, sh}};
    for (const auto s : kScreens) {
        for (int step = 0; step < 4; ++step) {
            const float eff = stepScale(s, step);
            for (const auto& r : rects) {
                const float dx0 = mc2::hudAnchorForward(r[0], sw * 0.5f, eff), dx1 = mc2::hudAnchorForward(r[2], sw * 0.5f, eff);
                const float dy0 = mc2::hudAnchorForward(r[1], sh, eff), dy1 = mc2::hudAnchorForward(r[3], sh, eff);
                for (float py = 0.0f; py < sh; py += 1.5f) {
                    for (float px = 0.0f; px < sw; px += 2.5f) {
                        float x = px, y = py;
                        mc2::hudInversePoint(x, y, sw, sh, eff);
                        const bool hit = x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3];
                        const bool drawn = px >= dx0 && px <= dx1 && py >= dy0 && py <= dy1;
                        CHECK(hit == drawn);
                    }
                }
            }
        }
    }
}

// 2279: the same for every pressable button the shipped mission layouts put in the bottom band, at every step and screen.
namespace {
struct BandButton { std::string file, id; float l, t, r, b, sw, sh; };
std::vector<BandButton> bandButtons() {
    std::vector<BandButton> out;
    const std::filesystem::path dir = std::filesystem::path(MC2_REPO_ROOT) / "data/defs/ui/game/legacy_imgui";
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("buttonlayout", 0) != 0) continue;
        std::ifstream in(e.path());
        std::string line, type, key, rect, visible;
        float sw = 0, sh = 0;
        while (std::getline(in, line)) {
            const auto value = [&](const char* k) {
                const size_t p = line.find(std::string(k) + " = ");
                if (p == std::string::npos || line.find_first_not_of(" \t") != p) return std::string();
                std::string v = line.substr(p + std::string(k).size() + 3);
                while (!v.empty() && (v.back() == '\r' || v.back() == '"')) v.pop_back();
                return v.front() == '"' ? v.substr(1) : v;
            };
            if (line.rfind("Gui", 0) == 0) { type = line.substr(0, line.find_first_of(" {")); key.clear(); rect.clear(); visible.clear(); }
            if (type == "GuiPage") { if (!value("localWidth").empty()) sw = float(std::atoi(value("localWidth").c_str())); if (!value("localHeight").empty()) sh = float(std::atoi(value("localHeight").c_str())); }
            if (!value("key").empty()) key = value("key");
            if (!value("rect").empty()) rect = value("rect");
            if (!value("visible").empty()) visible = value("visible");
            if (type == "GuiButton" && !line.empty() && line[0] == '}' && visible != "false") {
                int x, y, w, h;
                if (std::sscanf(rect.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && float(y) >= 0.60f * sh && w > 0 && h > 0)
                    out.push_back({name, key, float(x), float(y), float(x + w), float(y + h), sw, sh});
            }
        }
    }
    return out;
}
}

TEST_CASE("ui scale: every command-bar button reacts exactly where it is drawn, at every step and screen") {
    const std::vector<BandButton> buttons = bandButtons();
    REQUIRE(buttons.size() > 20);
    // The four steps are 75, 100, 125 and 150 percent; the screens are the four sizes a player reports.
    const Screen screens[] = {{1280, 800, 0, 1}, {1920, 1080, 0, 1}, {3440, 1440, 0, 1}, {3840, 2160, 0, 1}};
    for (const auto& s : screens) {
        const mc2::HudCanvasRect c = mc2::hudCanvasRect(s.dw, s.dh, s.vl, s.vr);
        for (int step = 0; step < 4; ++step) {
            const float eff = stepScale(s, step);
            for (const auto& b : buttons) {
                // The drawn rectangle in logical space, then the screen point of a probe, then back through the canvas inverse and the band inverse.
                const float dl = mc2::hudAnchorForward(b.l, b.sw * 0.5f, eff), dr = mc2::hudAnchorForward(b.r, b.sw * 0.5f, eff);
                const float dt = mc2::hudAnchorForward(b.t, b.sh, eff), db = mc2::hudAnchorForward(b.b, b.sh, eff);
                const auto hits = [&](float lx, float ly) {
                    const float px = mc2::hudCanvasRemap(lx, b.sw, float(s.dw), float(c.x), float(c.w));
                    const float py = mc2::hudCanvasRemap(ly, b.sh, float(s.dh), float(c.y), float(c.h));
                    float x = mc2::hudCanvasInverse(px, b.sw, float(s.dw), float(c.x), float(c.w));
                    float y = mc2::hudCanvasInverse(py, b.sh, float(s.dh), float(c.y), float(c.h));
                    mc2::hudInversePoint(x, y, b.sw, b.sh, eff);
                    return x >= b.l && x <= b.r && y >= b.t && y <= b.b;
                };
                const float mx = 0.5f * (dl + dr), my = 0.5f * (dt + db);
                INFO(b.file << " " << b.id << " screen " << s.dw << "x" << s.dh << " step " << step);
                CHECK(hits(mx, my));
                CHECK(hits(dl + 0.5f, my));
                CHECK(hits(dr - 0.5f, my));
                CHECK(hits(mx, dt + 0.5f));
                CHECK(hits(mx, db - 0.5f));
                CHECK_FALSE(hits(dl - 0.5f, my));
                CHECK_FALSE(hits(dr + 0.5f, my));
                CHECK_FALSE(hits(mx, dt - 0.5f));
                CHECK_FALSE(hits(mx, db + 0.5f));
                // Nothing reacts above the drawn band (the strip between the authored and the drawn band top at 75%).
                CHECK_FALSE(hits(mx, mc2::hudRenderedBandTop(b.sh, eff) - 0.5f));
            }
        }
    }
}

TEST_CASE("ui scale: only a non-unit scale changes the HUD") {
    CHECK(mc2::hudScaleActive(0.92f));
    CHECK_FALSE(mc2::hudScaleActive(1.0f));
    CHECK(mc2::hudScaleActive(1.15f));
}

TEST_CASE("ui scale: loading doors keep their geometry after the mission enables HUD scaling") {
    CHECK_FALSE(mc2::hudFrameUsesMissionScale(true, true, 0.92f));
    CHECK(mc2::hudFrameUsesMissionScale(true, false, 0.92f));
    CHECK_FALSE(mc2::hudFrameUsesMissionScale(false, false, 0.92f));
    CHECK_FALSE(mc2::hudFrameUsesMissionScale(true, false, 1.0f));
}

#include "RenderCore/HudSegmentLayout.h"

TEST_CASE("segment layout: one integer width and gap, ends within one pixel of the span, at every span") {
    for (int span = 48; span <= 260; ++span) {
        const mc2::HudSegmentLayout l = mc2::hudSegmentLayout(100, 100 + span, 6);
        CHECK(l.width >= 1);
        CHECK(l.gap >= 1);
        CHECK(l.leftover == span - (5 * l.gap + 6 * l.width));
        CHECK(l.x0 - 100 <= 1);                          // left end within a pixel of the portrait edge
        CHECK(100 + span - (l.x0 + 5 * l.gap + 6 * l.width + 0) <= 1);   // right end within a pixel
    }
}

TEST_CASE("roster strip: mech bar and pips share rows, equal margins, gap centred on the divider, equal insets") {
    const int heights[] = {1080, 1440, 2160};
    for (int H : heights) {
        for (int stripH = 8; stripH <= 40; ++stripH) {
            for (int v = 0; v < 3; ++v) {
                mc2::HudStripIn in;
                in.drawH = H; in.backed = v >= 1; in.tall = v == 2;
                in.cardL = 100; in.cardR = 100 + 300 * H / 1080;
                in.stripT = 500; in.stripB = 500 + stripH;
                in.mechL = in.cardL + 3; in.portraitR = in.cardR - 4;
                in.divider = in.cardL + (in.cardR - in.cardL) * 45 / 100;
                const mc2::HudStripLayout l = mc2::hudStripLayout(in);
                const int above = l.barTop - l.ring - in.stripT, below = in.stripB - (l.barBottom + l.ring);
                CHECK(above >= 0);
                CHECK(below >= above);
                CHECK(below - above <= (l.barBottom - l.barTop <= 3 ? 1 : 0));   // equal margins (a 3-row bar cannot give way)
                CHECK((l.mechL - l.ring - in.mechL) == (in.portraitR - (l.pipR + l.ring)));   // equal insets
                // the gap between the bars is centred on the divider pixel column
                CHECK((in.divider - l.mechR) == (l.pipL - (in.divider + 1)));
            }
        }
    }
}

// ACCESS-03 slice 1: the TextScale option grows the game's ImGui text 100%..200%; the default is exactly the old size.
#include "../../GuiRuntime/GuiWindowPolicy.h"
#include "../../GuiRuntime/GraphicsPanelModel.h"
#include <string>

TEST_CASE("text scale: default 100% is the shipped size, steps run 100..200% and clamp") {
    CHECK(mc2::options::RenderOptions{}.textScale == 0);
    CHECK(gui_window_policy::textScaleForOption(0) == 1.0f);   // exact: the default font scale is unchanged
    CHECK(gui_window_policy::textScaleForOption(1) == doctest::Approx(1.25f));
    CHECK(gui_window_policy::textScaleForOption(2) == doctest::Approx(1.5f));
    CHECK(gui_window_policy::textScaleForOption(3) == doctest::Approx(1.75f));
    CHECK(gui_window_policy::textScaleForOption(4) == doctest::Approx(2.0f));
    CHECK(gui_window_policy::textScaleForOption(-3) == 1.0f);
    CHECK(gui_window_policy::textScaleForOption(9) == doctest::Approx(2.0f));
}

TEST_CASE("text scale: the Display row offers every step the option accepts") {
    const mc2::options::gfxpanel::Row* row = nullptr;
    for (const auto& r : mc2::options::gfxpanel::kRows)
        if (std::string(r.key) == "TextScale") row = &r;
    REQUIRE(row != nullptr);
    CHECK(row->section == mc2::options::gfxpanel::Section::Display);
    CHECK(row->first == 0);
    CHECK(row->count == 5);
    CHECK(std::string(row->choices[0]) == "100%");
    CHECK(std::string(row->choices[4]) == "200%");
}

TEST_CASE("hover name: the box is sized by the text measured at the drawn size, not the base width times the step") {
    std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "code/controlgui_vehicle.cpp");
    REQUIRE(input.good());
    const std::string text(std::istreambuf_iterator<char>(input), {});
    const auto tip = text.substr(text.find("void ControlGui::renderHoverTip"));
    CHECK(tip.find("gos_TextStringLength( &width, &height, buffer )") != std::string::npos);
    CHECK(tip.find("width * k") == std::string::npos);
    CHECK(tip.find("cachedK != k") != std::string::npos);
}
