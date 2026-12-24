#include "doctest.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "camera_frustum_math.h"
#include "tacmap_footprint.h"
#include "xform_conventions.h"
#include "../../3rdparty/glm/glm/ext/matrix_transform.hpp"

TEST_CASE("camera projection: mission anchors match the rendered point") {
    const glm::mat4 toNdc = mc2xform::makePixelHomogToGLNDC();
    for (auto extent : {glm::vec2(800, 600), glm::vec2(1920, 1080), glm::vec2(3440, 1440)}) {
        const float viewMulX = 800, viewMulY = 600, viewAddX = 0, viewAddY = 0;
        glm::mat4 projection(0.0f);
        projection[0][0] = -extent.y / extent.x;
        projection[1][1] = -1.0f;
        projection[2][0] = projection[2][1] = 0.5f;
        projection[2][3] = 1.0f;
        for (float pitch : {10.f, 20.f, 75.f, 90.f}) {
            for (float yaw : {0.f, 45.f, 90.f, 135.f, 180.f, 225.f, 270.f, 315.f}) {
                const float az = glm::radians(yaw), el = glm::radians(pitch);
                for (float distance : {50.f, 150.f}) {
                    const glm::vec3 eye = distance * glm::vec3(cosf(az) * cosf(el), sinf(az) * cosf(el), sinf(el));
                    const auto view = glm::lookAt(eye, glm::vec3(0), glm::vec3(-cosf(az) * sinf(el), -sinf(az) * sinf(el), cosf(el)));
                    for (float x : {-12.f, -.001f, 0.f, .001f, 12.f}) {
                        for (float y : {-12.f, -.001f, 0.f, .001f, 12.f}) {
                            glm::vec4 camera = view * glm::vec4(x, y, 0, 1);
                            camera.z = -camera.z;
                            const glm::vec4 xformCoords = projection * camera;
                            glm::vec4 screen{};
#include "camera_screen_xy.inc"
                            const glm::vec4 clip = xformCoords * toNdc;
                            CHECK(std::abs(screen.x * extent.x / viewMulX - (1 + clip.x / clip.w) * extent.x / 2) <= 1);
                            CHECK(std::abs(screen.y * extent.y / viewMulY - (1 - clip.y / clip.w) * extent.y / 2) <= 1);
                        }
                    }
                }
            }
        }
    }
}

// Trigger paths: mclib/tacmap_footprint.h, code/gametacmap.cpp.
TEST_CASE("tacmap_footprint/corner_unprojection") {
    glm::dmat4 projection(0.0);
    projection[0][0] = projection[1][1] = 1.0; // 90 degree FOV, square
    projection[2][3] = -1.0;
    projection[3][2] = 1.0; // infinite reverse-Z, near=1
    const auto camera = [&](glm::dvec3 eye, glm::dvec3 up) {
        return glm::mat4(glm::transpose(projection * glm::lookAt(eye, glm::dvec3(0), up)));
    };
    const auto top = camera({0, 0, 10}, {0, 1, 0});
    const auto square = mc2::tacmapFootprint(top, 0, 100);
    REQUIRE(square.size() == 4);
    for (const auto& p : square) {
        CHECK(std::abs(p.x) == doctest::Approx(10));
        CHECK(std::abs(p.y) == doctest::Approx(10));
        CHECK(p.z == 0);
    }
    SUBCASE("zoom and look-at elevation") {
        const auto smaller = mc2::tacmapFootprint(top, 5, 100);
        REQUIRE(smaller.size() == 4);
        for (const auto& p : smaller) {
            CHECK(std::abs(p.x) == doctest::Approx(5));
            CHECK(std::abs(p.y) == doctest::Approx(5));
        }
    }
    for (const glm::dvec3 eye : {glm::dvec3(0, -5, 10), glm::dvec3(5, 0, 10),
                                glm::dvec3(0, -10, 1), glm::dvec3(10, 0, 1)}) {
        const auto view = camera(eye, {0, 0, 1});
        const auto polygon = mc2::tacmapFootprint(view, 0, 100);
        REQUIRE(polygon.size() >= 3);
        CHECK(polygon.size() <= 9);
        bool mapEdge = false;
        for (const auto& p : polygon) {
            CHECK(std::isfinite(p.x));
            CHECK(std::isfinite(p.y));
            CHECK(std::abs(p.x) <= 100.00001);
            CHECK(std::abs(p.y) <= 100.00001);
            const glm::dvec4 clip = glm::dvec4(p, 1) * glm::dmat4(view);
            CHECK(clip.w > 0);
            CHECK(std::abs(clip.x / clip.w) <= 1.00001);
            CHECK(std::abs(clip.y / clip.w) <= 1.00001);
            CHECK(clip.z / clip.w <= 1.00001);
            mapEdge |= std::abs(p.x) > 99.999 || std::abs(p.y) > 99.999;
        }
        if (eye.z == 1) CHECK(mapEdge); // horizon rays stop at map bounds
    }
    CHECK(mc2::tacmapFootprint(glm::mat4(0), 0, 100).empty());
}

// 1217: the view shape of a map drawn turned by 45 degrees ended above the minimap's frame.
TEST_CASE("tacmap_footprint/nothing outside the frame") {
    const glm::vec2 low(10, 20), high(110, 95);
    const std::vector<glm::vec2> inside = {{20, 30}, {90, 30}, {50, 80}};
    CHECK(mc2::clipToRect(inside, low, high) == inside);
    CHECK(mc2::clipToRect({{120, 0}, {150, 0}, {130, 50}}, low, high).empty());
    for (int heading = 0; heading < 360; heading += 15) {   // a view cone from the middle, longer than the frame
        const auto ray = [&](float turn) { const float a = glm::radians(heading + turn); return glm::vec2(60, 57) + 300.0f * glm::vec2(std::cos(a), std::sin(a)); };
        const auto part = mc2::clipToRect({{60, 57}, ray(-25), ray(25)}, low, high);
        REQUIRE(part.size() >= 3);
        for (const auto& p : part) CHECK((p.x >= low.x && p.y >= low.y && p.x <= high.x && p.y <= high.y));
    }
}

namespace {
namespace cf = camera_frustum_math;

static void unitFrustum(float planes[6][4]) {

    const float P[6][4] = {
        { 1, 0, 0, 1}, {-1, 0, 0, 1},
        { 0, 1, 0, 1}, { 0,-1, 0, 1},
        { 0, 0, 1, 1}, { 0, 0,-1, 1},
    };
    for (int i = 0; i < 6; ++i) for (int j = 0; j < 4; ++j) planes[i][j] = P[i][j];
}

TEST_CASE("camera_frustum_harness/aabb_inside_admitted") {
    float pl[6][4]; unitFrustum(pl);
    const float mn[3] = {-0.5f,-0.5f,-0.5f}, mx[3] = {0.5f,0.5f,0.5f};
    CHECK((cf::aabbInFrustum(pl, mn, mx)));
    return;
}

TEST_CASE("camera_frustum_harness/aabb_behind_one_plane_rejected") {
    float pl[6][4]; unitFrustum(pl);

    const float mn[3] = {2.0f,-0.5f,-0.5f}, mx[3] = {3.0f,0.5f,0.5f};
    CHECK((!cf::aabbInFrustum(pl, mn, mx)));
    return;
}

TEST_CASE("camera_frustum_harness/aabb_straddling_admitted") {
    float pl[6][4]; unitFrustum(pl);

    const float mn[3] = {0.5f,-0.5f,-0.5f}, mx[3] = {2.0f,0.5f,0.5f};
    CHECK((cf::aabbInFrustum(pl, mn, mx)));
    return;
}

TEST_CASE("camera_frustum_harness/terrain_patch_straddles_near_plane") {
    // Eye at the origin, looking down +Z. The perspective near plane is z=1.
    const float planes[6][4] = {
        {1, 0, 1, 0}, {-1, 0, 1, 0}, {0, 1, 1, 0}, {0, -1, 1, 0},
        {0, 0, 1, -1}, {0, 0, -1, 1000},
    };
    const float mn[3] = {-2, -2, -1};
    const float acrossNear[3] = {2, 2, 4};
    const float beforeNear[3] = {2, 2, 0.5f};
    const float beyondFarMin[3] = {-2, -2, 1001};
    const float beyondFarMax[3] = {2, 2, 1004};
    CHECK(cf::aabbInFrustum(planes, mn, acrossNear));
    CHECK_FALSE(cf::aabbInFrustum(planes, mn, beforeNear));
    CHECK_FALSE(cf::aabbInFrustum(planes, beyondFarMin, beyondFarMax));
}

TEST_CASE("camera_frustum_harness/aabb_zero_extent_no_nan") {
    float pl[6][4]; unitFrustum(pl);
    const float p[3] = {0.0f,0.0f,0.0f};
    CHECK((cf::aabbInFrustum(pl, p, p)));
    const float q[3] = {5.0f,5.0f,5.0f};
    CHECK((!cf::aabbInFrustum(pl, q, q)));
    return;
}

TEST_CASE("camera_frustum_harness/mirrored_lr_plane_rejects") {
    float pl[6][4]; unitFrustum(pl);

    pl[1][0] = 1.0f;
    pl[1][3] = -10.0f;
    const float mn[3] = {-0.5f,-0.5f,-0.5f}, mx[3] = {0.5f,0.5f,0.5f};
    CHECK((!cf::aabbInFrustum(pl, mn, mx)));
    return;
}

TEST_CASE("camera_frustum_harness/point_in_tri_inside") {

    CHECK((cf::pointInScreenTri(0,0, 10,0, 0,10, 2, 2)));
    return;
}

TEST_CASE("camera_frustum_harness/point_in_tri_outside") {
    CHECK((!cf::pointInScreenTri(0,0, 10,0, 0,10, 9, 9)));
    CHECK((!cf::pointInScreenTri(0,0, 10,0, 0,10, -1, -1)));
    return;
}

TEST_CASE("camera_frustum_harness/pillarbox_16x9") {
    int ox, oy, obw, obh;
    bool active = cf::compute43BoxRect(1920, 1080, &ox, &oy, &obw, &obh);
    CHECK((active));
    CHECK((obw == 1440 && obh == 1080));
    CHECK((ox == 240 && oy == 0));
    return;
}

TEST_CASE("camera_frustum_harness/box_4x3_is_noop") {
    int ox, oy, obw, obh;
    bool active = cf::compute43BoxRect(1024, 768, &ox, &oy, &obw, &obh);
    CHECK((!active));
    CHECK((obw == 1024 && obh == 768 && ox == 0 && oy == 0));
    return;
}

TEST_CASE("camera_frustum_harness/letterbox_taller_than_43") {
    int ox, oy, obw, obh;
    bool active = cf::compute43BoxRect(800, 900, &ox, &oy, &obw, &obh);
    CHECK((active));
    CHECK((obw == 800));
    CHECK((obh == (int)(800.0/(4.0/3.0)+0.5)));
    CHECK((oy == (900 - obh) / 2));
    return;
}

TEST_CASE("camera_frustum_harness/box_degenerate_no_div0") {
    int ox, oy, obw, obh;
    CHECK((!cf::compute43BoxRect(0, 0, &ox, &oy, &obw, &obh)));
    CHECK((!cf::compute43BoxRect(100, 0, &ox, &oy, &obw, &obh)));
    return;
}

TEST_CASE("camera_frustum_harness/demo_intentional_fail" * doctest::should_fail()) {
    int ox, oy, obw, obh;
    cf::compute43BoxRect(1920, 1080, &ox, &oy, &obw, &obh);
    CHECK((obw == 9999));
    return;
}

}
