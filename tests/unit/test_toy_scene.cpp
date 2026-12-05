#include "doctest.h"
#include "../../tools/toy_scene/ToySceneHost.h"

TEST_CASE("toy scene orbit stays orthonormal at low and overhead angles") {
    toy_scene::OrbitCamera camera;
    for (float angle : {1.0f, 10.0f, 45.0f, 90.0f}) {
        camera.elevation = angle;
        const auto view = camera.view();
        float rr = 0, uu = 0, ru = 0, re = 0, ue = 0, ee = 0;
        for (int i = 0; i < 3; ++i) {
            const float offset = view.eye[i] - camera.target[i];
            CHECK(std::isfinite(view.eye[i]));
            rr += view.right[i] * view.right[i];
            uu += view.up[i] * view.up[i];
            ru += view.right[i] * view.up[i];
            re += view.right[i] * offset;
            ue += view.up[i] * offset;
            ee += offset * offset;
        }
        CHECK(rr == doctest::Approx(1.0f));
        CHECK(uu == doctest::Approx(1.0f));
        CHECK(std::abs(ru) < 0.0001f);
        CHECK(std::abs(re) < 0.0001f);
        CHECK(std::abs(ue) < 0.0001f);
        CHECK(ee == doctest::Approx(camera.distance * camera.distance));
    }
}

TEST_CASE("toy scene orbit is MC2 z-up: elevation raises the eye, not the north axis") {
    toy_scene::OrbitCamera camera;
    camera.yaw = 0.0f; camera.elevation = 30.0f; camera.distance = 100.0f;
    const auto view = camera.view();
    CHECK(view.eye[2] == doctest::Approx(50.0f));
    CHECK(view.eye[1] == doctest::Approx(86.6025f));
    CHECK(view.up[2] > 0.0f);
}

TEST_CASE("toy scene camera specs and presets resolve by name") {
    toy_scene::OrbitCamera camera;
    CHECK(toy_scene::parseCameraSpec("low", camera));
    CHECK(camera.elevation == doctest::Approx(12.0f));
    CHECK(toy_scene::parseCameraSpec("90,45,200", camera));
    CHECK(camera.distance == doctest::Approx(200.0f));
    CHECK_FALSE(toy_scene::parseCameraSpec("sideways", camera));
    CHECK_FALSE(toy_scene::parseCameraSpec("1,2,0", camera));
    REQUIRE(toy_scene::findPreset("night") != nullptr);
    CHECK(toy_scene::findPreset("night")->night);
    CHECK_FALSE(toy_scene::findPreset("day")->night);
    CHECK(toy_scene::findPreset("noon") == nullptr);
}
