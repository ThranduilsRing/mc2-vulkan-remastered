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

namespace {
struct V3 { float x = 0, y = 0, z = 0; };
// Mirrors what the real camera does: setRotation sets pitch, rotation and altitude, update() eases the altitude toward the goal,
// activate() resets to the preset (allNormal).
struct FakeCam {
    float pitch = 0, rotation = 0, altitude = 0, desired = 0;
    void activate() { pitch = 35.0f; rotation = 0.0f; altitude = 1200.0f; desired = 1200.0f; }
    void setRotation(V3 r) { pitch = r.x; rotation = r.y; altitude = r.z; }
    void setCameraAltitudeDesired(float a) { desired = a; }
    void tiltValue(float p) { pitch = p; }
    void update() { altitude += (desired - altitude) * 0.5f; }
};
}

TEST_CASE("a load restores tilt, rotation and zoom after activate() and the first update keeps them") {
    const mc2cam::LoadedCameraPose saved{52.0f, 135.0f, 800.0f};
    FakeCam cam;
    cam.activate();
    mc2cam::restoreLoadedCameraPose<FakeCam, V3>(cam, saved);
    cam.update();
    cam.update();
    CHECK(cam.pitch == doctest::Approx(52.0f));
    CHECK(cam.rotation == doctest::Approx(135.0f));
    CHECK(cam.altitude == doctest::Approx(800.0f));
}

TEST_CASE("without the restore the preset wins") {
    FakeCam cam;
    cam.activate();
    CHECK(cam.pitch != doctest::Approx(52.0f));
    CHECK(cam.altitude != doctest::Approx(800.0f));
}
