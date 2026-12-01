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
