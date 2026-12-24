// A load puts the saved zoom back: the altitude rebuilt from the saved NewScale gives that NewScale again.
#include "doctest.h"
#include "../../mclib/camera_save_restore.h"
#include <cmath>

TEST_CASE("saved NewScale rebuilds an altitude that maps back to it") {
    const float altMin = 400.0f;
    const float testMaxes[] = {2200.0f, 3100.0f, 4800.0f};
    for (float testMax : testMaxes) {
        for (float scale : {0.05f, 0.31f, 0.5f, 0.77f, 0.98f}) {
            const float alt = mc2cam::altitudeFromNewScale(scale, altMin, testMax);
            CHECK(std::fabs(mc2cam::newScaleFromAltitude(alt, altMin, testMax) - scale) < 1e-5f);
        }
    }
}

TEST_CASE("a zoomed-in save does not come back at the preset altitude") {
    const float altMin = 400.0f, testMax = 3000.0f, presetAlt = 1200.0f;
    const float zoomedIn = 0.9f;
    CHECK(mc2cam::altitudeFromNewScale(zoomedIn, altMin, testMax) == doctest::Approx(700.0f));
    CHECK(mc2cam::altitudeFromNewScale(zoomedIn, altMin, testMax) != doctest::Approx(presetAlt));
}
