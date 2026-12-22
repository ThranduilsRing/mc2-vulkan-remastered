#include "doctest.h"
#include <cstring>
#include "../../RenderCore/CameraClipHistory.h"

namespace {
struct Clip { float m[16]{}; explicit Clip(float tag) { m[0] = tag; m[15] = 1.0f; } };
bool same(const float* a, const Clip& b) { return std::memcmp(a, b.m, sizeof(b.m)) == 0; }
}

TEST_CASE("CameraClipHistory: previous is the last matrix of render frame N-1, a gap resets") {
    RenderCore::CameraClipHistory h;
    const Clip a(1.0f), b(2.0f), c(3.0f), d(4.0f);
    CHECK(same(h.update(100, a.m), a));    // first frame: reset
    CHECK(same(h.update(101, b.m), a));    // next render frame: last of 100
    CHECK(same(h.update(101, c.m), a));    // second call in the same frame keeps frame 100's matrix
    CHECK(same(h.update(102, d.m), c));    // the LAST matrix of frame 101
    CHECK(same(h.update(104, a.m), a));    // a skipped render frame is a reset
}

TEST_CASE("CameraClipHistory: keyed on the render clock, a multi-tick frame keeps camera motion (870 r12)") {
    // The sim counter jumped by the tick count per render frame (2 ticks -> +2) and read as a camera cut: zero motion vectors
    // under zoom/orbit. The render clock advances once per presented frame whatever the tick count.
    RenderCore::CameraClipHistory h;
    const Clip zoomA(1.0f), zoomB(1.5f), zoomC(2.0f);
    uint32_t renderFrame = 10;
    h.update(renderFrame, zoomA.m);
    CHECK(same(h.update(++renderFrame, zoomB.m), zoomA));
    CHECK(same(h.update(++renderFrame, zoomC.m), zoomB));
    CHECK_FALSE(same(h.update(renderFrame, zoomC.m), zoomC));   // never identity while the camera moved
}
