#include "doctest.h"
#include "camera_elevation.h"
#include <cstdio>

// Trigger paths: camera_elevation.h, camera_input.cpp, missiongui_orders.cpp, code/ablmc2_camera.cpp (the scripted cut).
TEST_CASE("CameraElevation/wheel notches retain monotonic intermediate altitudes") {
    for (float bound : {60.0f, 6000.0f}) for (float speed : {1.0f, 2.0f}) {
        float reference = 0;
        for (int fps : {30, 60, 144}) {
            float altitude = 3000, target = altitude, velocity = 0;
            for (int notch = 0; notch < 12; ++notch) {
                const float previous = altitude;
                const float scale = 1.0f - (altitude - 60) / 6000;
                target = mc2cam::zoomElevationTarget(target, bound,
                    mc2cam::wheelZoomAmount(10 * speed, 15, scale), scale, 1);
                for (int frame = 0; frame < fps; ++frame)
                    altitude = mc2cam::easeElevation(altitude, target, velocity, 1.0f / fps, 60, 6000);
                CHECK((altitude - previous) * (bound - previous) > 0);
                CHECK(altitude > 60);
                CHECK(altitude < 6000);
            }
            if (fps == 30) reference = altitude;
            CHECK(altitude == doctest::Approx(reference).epsilon(0.00001));
        }
    }
    CHECK(mc2cam::zoomElevationTarget(3000, 60, 1e6f, 0, 5) == 2265);
}

TEST_CASE("CameraElevation/edge and keyboard pan stay bounded at far zoom and stalls") {
    for (float scale : {0.0f, 0.01f, 0.1f, 0.5f, 1.0f}) {
        CHECK(mc2cam::panStep(10000, scale, 1, 15) <= doctest::Approx(1000.0f / 3));
        CHECK(mc2cam::panStep(10000, scale, -1, 15) == 0);
        const float step = mc2cam::panStep(10000, scale, 1.0f / 60, 15);
        CHECK(step * 2 == doctest::Approx(mc2cam::panStep(10000, scale, 1.0f / 30, 15)));
    }
}

TEST_CASE("CameraElevation/exact damped step agrees at 30 60 and 144 fps") {
    for (float target : {10.0f, 88.0f, 60.0f}) {
        float reference = 45, refVelocity = 0;
        reference = mc2cam::easeElevation(reference, target, refVelocity, 0.5f, -20, 88);
        for (int fps : {30, 60, 144}) {
            float value = 45, velocity = 0;
            for (int frame = 0; frame < fps / 2; ++frame) {
                const float prev = value;
                value = mc2cam::easeElevation(value, target, velocity, 1.0f / fps, -20, 88);
                CHECK(value >= std::min(45.0f, target));
                CHECK(value <= std::max(45.0f, target));
                CHECK(std::abs(value - target) <= std::abs(prev - target));
            }
            CHECK(value == doctest::Approx(reference).epsilon(0.00001));
            for (int frame = 0; frame < fps * 2; ++frame)
                value = mc2cam::easeElevation(value, target, velocity, 1.0f / fps, -20, 88);
            CHECK(value == doctest::Approx(target).epsilon(0.00001));
        }
    }
}

TEST_CASE("CameraElevation/clamps targets and moving bounds without overshoot") {
    float value = 40, velocity = 0;
    for (float target : {200.0f, -200.0f, 55.0f}) {
        for (int i = 0; i < 180; ++i) {
            value = mc2cam::easeElevation(value, target, velocity, 1.0f / 60, -20, 88);
            CHECK(value >= -20);
            CHECK(value <= 88);
        }
        CHECK(value == doctest::Approx(std::clamp(target, -20.0f, 88.0f)).epsilon(0.00001));
    }
    CHECK(mc2cam::easeElevation(500, 900, velocity, 0, 60, 400) == 400);
}

TEST_CASE("CameraElevation/per-frame before after pitch and altitude trace") {
    float pitch = 45, pv = 0, altitude = 1200, av = 0, beforeAlt = altitude;
    std::printf("elevation_trace,frame,dt,before_pitch,after_pitch,before_alt,after_alt\n");
    for (int frame = 0; frame < 120; ++frame) {
        const float prev = pitch;
        pitch = mc2cam::easeElevation(pitch, 46.125f, pv, 1.0f / 60, -20, 88);
        altitude = mc2cam::easeElevation(altitude, 1100, av, 1.0f / 60, 60, 6000);
        beforeAlt += (1100 - beforeAlt) * (1.0f - std::exp(-1.0f / 6));
        CHECK(pitch - prev < 0.15f);
        std::printf("elevation_trace,%d,0.016666667,46.125,%.6f,%.6f,%.6f\n", frame, pitch, beforeAlt, altitude);
    }
}

TEST_CASE("CameraElevation/zoom across a ridge keeps eye height monotonic and pitch continuous") {
    // Low-angle view (20 deg) zooming in over a ridge that rises under the eye, then back out.
    const float focusGround = 0.0f, pitch = 20.0f * 3.14159265f / 180.0f, band = 32.0f, minimum = 10.0f;
    auto ridge = [](float d) { return 180.0f * std::exp(-((d - 900.0f) * (d - 900.0f)) / (2.0f * 250.0f * 250.0f)); };
    auto eye = [&](float alt, float& eyePitch) {
        const float d = alt * std::cos(pitch), ideal = focusGround + alt * std::sin(pitch);
        const float lifted = ideal + mc2cam::floorLift(ideal - (ridge(d) + minimum), band);
        eyePitch = std::atan2(lifted - focusGround, d) * 180.0f / 3.14159265f;
        return lifted;
    };
    for (bool zoomIn : {true, false}) {
        float alt = zoomIn ? 3000.0f : 150.0f, velocity = 0, ep, prevPitch, prevEye = eye(alt, prevPitch);
        const float target = zoomIn ? 150.0f : 3000.0f;
        for (int frame = 0; frame < 240; ++frame) {
            alt = mc2cam::easeElevation(alt, target, velocity, 1.0f / 60, 60, 6000);
            const float e = eye(alt, ep);
            if (zoomIn) CHECK(e <= prevEye + 1e-3f); else CHECK(e >= prevEye - 1e-3f);
            CHECK(std::fabs(ep - prevPitch) < 1.0f);
            prevEye = e; prevPitch = ep;
        }
    }
    for (float c = -2 * band; c < 2 * band; c += 0.25f)
        CHECK(std::fabs(mc2cam::floorLift(c + 0.25f, band) - mc2cam::floorLift(c, band)) <= 0.25f * 1.0001f);
}

TEST_CASE("scripted cinematic focus never sinks below the terrain") {
    CHECK(mc2cam::scriptedFocusZ(256.0f, 398.0f) == 398.0f);
    CHECK(mc2cam::scriptedFocusZ(451.0f, 397.0f) == 451.0f);
}

TEST_CASE("CameraElevation/scripted cut opens on the altitude the shot holds; a held shot is not a cut") {
    using mc2cam::ViewPose;
    const ViewPose held{-5249.0f, -1456.0f, 10.0f, -138.4f}, other{-5144.0f, -1881.6f, 10.0f, -167.6f};
    CHECK(mc2cam::movesView(other, held));
    CHECK_FALSE(mc2cam::movesView(held, held));
    CHECK_FALSE(mc2cam::movesView({0, 0, 0, 20.0f}, {0.5f, 0, 0, 20.0f}));          // tracking drift is not a cut
    CHECK(mc2cam::movesView({0, 0, 0, 20.0f}, {0, 2.0f, 0, 20.0f}));                 // a focus move alone is
    CHECK_FALSE(mc2cam::movesView({0, 0, 0, 20.0f}, {0, 0, 0, -340.0f}));            // yaw compares on the circle
    CHECK(mc2cam::movesView({0, 0, 0, 20.0f}, {0, 0, 0.02f, 20.0f}));
    for (float desired : {600.0f, 300.0f, 1500.0f}) {
        // The cut: a new view after a settled shot, with any scripted altitude and momentum.
        float velocity = 100.0f;
        float altitude = mc2cam::scriptedAltitude(60.0f, desired, velocity, mc2cam::movesView(other, held));
        CHECK(altitude == desired);
        CHECK(velocity == 0.0f);
        for (int frame = 0; frame < 30; ++frame) {
            const float previous = altitude;
            altitude = mc2cam::easeElevation(altitude, desired, velocity, 1.0f / 30, 60, 6000);
            CHECK(altitude == doctest::Approx(previous).epsilon(0.00001));
        }
    }
    // Not a cut: the same pose again (a shot the script re-applies every frame) keeps its scripted altitude and momentum.
    float velocity = 100.0f;
    CHECK(mc2cam::scriptedAltitude(1200.0f, 600.0f, velocity, mc2cam::movesView(held, held)) == 1200.0f);
    CHECK(velocity == 100.0f);
    // An input zoom (no scripted set) still eases: its first step is partial.
    float altitude = 1500.0f, zoomVelocity = 0;
    const float next = mc2cam::easeElevation(altitude, 600.0f, zoomVelocity, 1.0f / 30, 60, 6000);
    CHECK(next < altitude);
    CHECK(next > 600.0f);
}

TEST_CASE("CameraElevation/view file NOCLAMP token lifts the altitude ceiling only when present") {
    const auto writer = mc2cam::parseSavedView("X=0.0000 Y=12.5000 Z=3.0000 ROT=135.0000 ANGLE=30.0000 ALT=1200.0000
");
    CHECK(writer.valid);
    CHECK(writer.clamp);
    CHECK(writer.alt == doctest::Approx(1200.0f));
    const auto bare = mc2cam::parseSavedView("X=0 Y=5 Z=0 ROT=0 ANGLE=30 ALT=27000 NOCLAMP=0");
    CHECK(bare.valid);
    CHECK(bare.clamp);
    const auto open = mc2cam::parseSavedView("X=0 Y=5 Z=0 ROT=0 ANGLE=30 ALT=27000 NOCLAMP=1");
    CHECK(open.valid);
    CHECK_FALSE(open.clamp);
    CHECK_FALSE(mc2cam::parseSavedView("X=0 Y=5").valid);
    CHECK_FALSE(mc2cam::parseSavedView(nullptr).valid);
    CHECK(mc2cam::altitudeCeiling(true, 6200.0f, 10.0f, 27000.0f) == 6200.0f);
    CHECK(mc2cam::altitudeCeiling(false, 6200.0f, 10.0f, 27000.0f) == 27000.0f);
    float velocity = 0;
    CHECK(mc2cam::easeElevation(27000, 27000, velocity, 1.0f / 60, 10, mc2cam::altitudeCeiling(false, 6200.0f, 10.0f, 27000.0f)) == 27000.0f);
    CHECK(mc2cam::easeElevation(27000, 27000, velocity, 1.0f / 60, 10, mc2cam::altitudeCeiling(true, 6200.0f, 10.0f, 27000.0f)) == 6200.0f);
}
