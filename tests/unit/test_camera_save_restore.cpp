// 1040 (773): a loaded game keeps the zoom, tilt and rotation it was saved with.
//
// WHAT: mc2cam::altitudeOfScale is the inverse of the zoom scale a save carries (NewScale), and Mission::load puts the saved view back AFTER
// GameCamera::activate, which resets tilt, zoom and rotation to normal and centres on the first unit.
// WHY: Camera::init reads NewScale and then overwrites it from the default altitude, so the zoom was lost even without activate. The camera needs
// the whole engine to construct, so the order of the calls is checked in the source.
#include "doctest.h"
#include "../../mclib/camera_elevation.h"

#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#define MC2_REPO_ROOT "."
#endif

namespace {
constexpr float kMin = 560.0f, kRange = 6200.0f;
float scaleOf(float altitude) { return 1.0f - (altitude - kMin) / kRange; }   // as Camera::setRotation and Camera::update write it
}

TEST_CASE("camera save: the altitude of a saved zoom scale is the altitude it was made from") {
    for (float altitude : {560.0f, 900.0f, 1200.0f, 3333.0f, 6760.0f})
        CHECK(mc2cam::altitudeOfScale(scaleOf(altitude), kMin, kRange).value() == doctest::Approx(altitude).epsilon(0.001));
}

TEST_CASE("camera save: a scale no camera can have leaves the default zoom") {
    CHECK_FALSE(mc2cam::altitudeOfScale(std::numeric_limits<float>::quiet_NaN(), kMin, kRange).has_value());
    CHECK_FALSE(mc2cam::altitudeOfScale(1.5f, kMin, kRange).has_value());
    CHECK_FALSE(mc2cam::altitudeOfScale(-0.5f, kMin, kRange).has_value());
    CHECK_FALSE(mc2cam::altitudeOfScale(0.5f, kMin, 0.0f).has_value());
}

TEST_CASE("camera save: the saved view goes back after activate, before the first update") {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / "code/saveload_load.cpp", std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    const std::string text = all.str();
    const auto body = text.find("void Mission::loadActivateAndFinalize()");
    REQUIRE(body != std::string::npos);
    const auto activate = text.find("eye->activate();", body);
    const auto restore = text.find("restoreSavedView(*eye);", body);
    const auto update = text.find("eye->update();", body);
    REQUIRE(activate != std::string::npos);
    REQUIRE(restore != std::string::npos);
    REQUIRE(update != std::string::npos);
    CHECK(activate < restore);
    CHECK(restore < update);
}
