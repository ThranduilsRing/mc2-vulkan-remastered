#include "doctest.h"
#include "objectives_panel.h"
#include "RenderCore/CursorMap.h"
#include "RenderCore/HudCanvasRemap.h"
#include <array>
#include <cmath>
#include <vector>

namespace {
#include "objectives_canvas.inc"

// Exercise the production batch transform without linking the renderer.
struct Vertex { float x, y, u = 0.f, v = 0.f; };
struct Call {
    std::vector<Vertex> vertices;
    bool scaleExempt = false, canvasExempt = true;
    float postOffsetFx = 0.f;
};
float g_leftAnchorFx = -0.125f;   // a 21:9 surface: the 16:9 canvas starts 12.5% in
static float hudPanelLeftAnchorFx() { return g_leftAnchorFx; }
struct gosRenderer {
    std::vector<Call> hudBatch_;
    void endHudPanel(size_t firstDraw, float scale);
};
#include "objectives_batch.inc"
}

TEST_CASE("cursor map: window and drawable canvas round trip") {
    for (auto [w, h] : {std::array{800, 600}, std::array{1024, 768},
                        std::array{1920, 1080}, std::array{3440, 1440}}) {
        for (float dpi : {1.0f, 1.25f, 2.0f}) {
            const int dw = static_cast<int>(w * dpi), dh = static_cast<int>(h * dpi);
            int bx, by, bw, bh;
            computeUiCanvas(dw, dh, &bx, &by, &bw, &bh);
            const auto draw = mc2::makeCursorMap(800, 600, bx, by, bw, bh, dw, dh, w, h);
            const auto input = mc2::makeCursorMap(1, 1, bx, by, bw, bh, dw, dh, w, h);
            for (float x : {0.0f, 19.0f, w * 0.5f, w - 1.0f})
                CHECK(std::abs(draw.x(input.inverseX(x) * 800) - x) <= 1.0f);
            for (float y : {0.0f, 19.0f, h * 0.5f, h - 1.0f})
                CHECK(std::abs(draw.y(input.inverseY(y) * 600) - y) <= 1.0f);
        }
    }
}

TEST_CASE("objectives panel: stock size through 1080p and slower growth above") {
    using mc2::objectives_panel::scaleForCanvasHeight;
    for (int height : {432, 576, 600, 768, 900, 1080})
        CHECK(scaleForCanvasHeight(height) == 1.f);
    CHECK(scaleForCanvasHeight(1440) == doctest::Approx(0.8660254f));
    CHECK(scaleForCanvasHeight(2160) == doctest::Approx(0.7071068f));
    CHECK(scaleForCanvasHeight(0) == 1.f);
}

TEST_CASE("objectives panel: a slide rests at the scaled last keyframe") {
    using namespace mc2::objectives_panel;
    CHECK(slideRestingDelta(-10.0f, 800, 0.0f) == doctest::Approx(-12.5f));
    CHECK(slideRestingDelta(-10.0f, 640, 0.0f) == doctest::Approx(-10.0f));
    CHECK(slidePosition(-65.0f, 800) == doctest::Approx(-81.25f));
}

TEST_CASE("objectives panel: all aspect classes use the usable canvas height") {
    struct Case { int width, height; float expected; };
    for (const auto& test : {Case{1024,768,1.f}, Case{1920,1080,1.f},
             Case{2560,1440,0.8660254f}, Case{2560,1600,0.8215838f},
             Case{3440,1440,0.8660254f}, Case{5120,1440,0.8660254f},
             Case{3840,2160,0.7071068f}, Case{3840,2400,0.6708204f},
             Case{2880,2160,0.7745967f}}) {
        int x, y, width, height;
        computeUiCanvas(test.width, test.height, &x, &y, &width, &height);
        CHECK(mc2::objectives_panel::scaleForCanvasHeight(height)
            == doctest::Approx(test.expected));
    }
}

TEST_CASE("ui canvas: whole window between 16:10 and 16:9, 16:10 letterbox below") {
    int x, y, w, h;
    CHECK_FALSE(computeUiCanvas(1280, 800, &x, &y, &w, &h));
    CHECK_FALSE(computeUiCanvas(1920, 1080, &x, &y, &w, &h));
    CHECK(computeUiCanvas(1024, 768, &x, &y, &w, &h));
    CHECK(w == 1024);
    CHECK(h == 640);
    CHECK(y == 64);
}

TEST_CASE("loading doors: UI canvas rectangle wins over the HUD canvas at every aspect") {
    struct Case { int w, h, x, y, cw, ch; };
    for (const auto& c : {Case{1280,800,0,0,1280,800}, Case{1920,1080,0,0,1920,1080},
                          Case{3440,1440,440,0,2560,1440}, Case{1024,768,0,64,1024,640}}) {
        const mc2::HudCanvasRect r = mc2::frameCanvasRect(c.w, c.h, true, true);
        CHECK(r.x == c.x); CHECK(r.y == c.y); CHECK(r.w == c.cw); CHECK(r.h == c.ch);
        const mc2::HudCanvasRect hud = mc2::frameCanvasRect(c.w, c.h, false, true);
        CHECK(hud.x == mc2::hudCanvasRect(c.w, c.h).x);   // HUD frames keep their bottom-anchored canvas
        CHECK(hud.y == mc2::hudCanvasRect(c.w, c.h).y);
    }
}

TEST_CASE("objectives panel: complete batch scales text and tiles once without leaking") {
    gosRenderer renderer;
    renderer.hudBatch_ = {
        {{{10,20}}},                       // earlier unrelated HUD draw
        {{{-4,80,.2f,.3f},{100,500,.4f,.5f}}}, // panel: both sides of 60% band
        {{{20,90},{30,100},{40,110}}}       // panel: bitmap glyph geometry
    };
    renderer.endHudPanel(1, .5f);
    CHECK(renderer.hudBatch_[0].vertices[0].x == 10.f);
    CHECK_FALSE(renderer.hudBatch_[0].scaleExempt);
    CHECK(renderer.hudBatch_[0].canvasExempt);
    CHECK(renderer.hudBatch_[0].postOffsetFx == 0.f);
    // Panel draws hug the screen's left edge on ultrawide; unrelated draws keep the canvas.
    CHECK(renderer.hudBatch_[1].postOffsetFx == -0.125f);
    CHECK(renderer.hudBatch_[2].postOffsetFx == -0.125f);
    CHECK(renderer.hudBatch_[1].vertices[0].x == -2.f);
    CHECK(renderer.hudBatch_[1].vertices[0].y == 40.f);
    CHECK(renderer.hudBatch_[1].vertices[1].y == 250.f);
    CHECK(renderer.hudBatch_[1].vertices[0].u == .2f);
    CHECK(renderer.hudBatch_[1].vertices[0].v == .3f);
    CHECK(renderer.hudBatch_[2].vertices[2].x == 20.f);
    for (size_t i = 1; i < renderer.hudBatch_.size(); ++i) {
        CHECK(renderer.hudBatch_[i].scaleExempt);
        CHECK_FALSE(renderer.hudBatch_[i].canvasExempt);
    }
    renderer.hudBatch_.push_back({{{60,70}}});
    CHECK(renderer.hudBatch_.back().vertices[0].x == 60.f);
    CHECK_FALSE(renderer.hudBatch_.back().scaleExempt);
}

TEST_CASE("objectives panel: black surround is clear and colored art keeps alpha") {
    using Pixel = std::array<uint8_t,4>;
    Pixel black{0,0,0,255}, translucent{0,0,0,127};
    Pixel red{255,0,0,255}, green{0,255,0,128}, white{255,255,255,255};
    mc2::objectives_panel::clearMarkerBackground(black.data());
    mc2::objectives_panel::clearMarkerBackground(translucent.data());
    CHECK(black[3] == 0);
    CHECK(translucent[3] == 0);
    for (const Pixel before : {red,green,white,Pixel{1,0,0,200},Pixel{255,0,0,0}}) {
        auto after = before;
        mc2::objectives_panel::clearMarkerBackground(after.data());
        CHECK(after == before);
    }
}
