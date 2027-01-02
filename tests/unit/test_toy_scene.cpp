#include "doctest.h"
#include <limits>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>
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

TEST_CASE("toy scenes resolve by name and every scene default camera is a bookmark of that scene") {
    for (const char* name : {"patch", "nightlamp", "shoreline", "detail"}) {
        const auto* scene = toy_scene::findScene(name);
        REQUIRE(scene != nullptr);
        REQUIRE(toy_scene::findPreset(scene->preset) != nullptr);
        toy_scene::OrbitCamera camera;
        CHECK(toy_scene::parseCameraSpec(scene->camera, camera));
    }
    CHECK(toy_scene::findScene("moon") == nullptr);
    toy_scene::OrbitCamera camera;
    CHECK(toy_scene::parseCameraSpec("lamp-grazing", camera));
    CHECK(camera.elevation == doctest::Approx(3.5f));   // a grazing low angle is a first-class view
    CHECK(toy_scene::parseCameraSpec("detail-grazing", camera));
    CHECK(camera.elevation < 10.0f);
}

TEST_CASE("toy scene open needs no game file and is the only scene that says so") {
    const auto* open = toy_scene::findScene("open");
    REQUIRE(open != nullptr);
    CHECK(std::string(open->preset) == "day");
    CHECK(std::string(open->camera) == "low");
    for (const auto& scene : toy_scene::kScenes) CHECK(scene.noGameFiles == (std::string(scene.name) == "open"));
}

TEST_CASE("toy scene generated images repeat byte for byte and the checker has two colours") {
    using toy_scene::ImageKind;
    const auto a = toy_scene::generatedImage(ImageKind::Checker, 16, 77u);
    CHECK(a == toy_scene::generatedImage(ImageKind::Checker, 16, 77u));
    CHECK(toy_scene::generatedImage(ImageKind::Noise, 16, 5u) == toy_scene::generatedImage(ImageKind::Noise, 16, 5u));
    std::set<unsigned> colours;
    for (size_t i = 0; i < a.size(); i += 4) colours.insert(a[i] | a[i + 1] << 8 | a[i + 2] << 16);
    CHECK(colours.size() == 2);
}

TEST_CASE("synthetic scene terrain is deterministic and has the shape each scene needs") {
    using namespace toy_scene;
    CHECK(sceneHeight(SceneKind::NightLamp, 12.5f, -40.f) == sceneHeight(SceneKind::NightLamp, 12.5f, -40.f));
    CHECK(nightLampHeight(0.f, 0.f) == doctest::Approx(0.f));             // the lamp plateau is flat
    CHECK(nightLampHeight(-400.f, 0.f) < -20.f);                          // the west slope falls away
    CHECK(shorelineHeight(0.f, -100.f) < shorelineHeight(0.f, -10.f));    // the bottom shelves down into the water
    CHECK(shorelineHeight(0.f, 60.f) > 0.f);                              // the beach is above the waterline datum
    CHECK(shorelineHeight(0.f, 60.f) < 6.f);                              // and rises gently (sand lives within ~5 wu)
    CHECK(std::abs(detailHeight(0.f, 0.f)) < 4.f);
    CHECK(sceneHeight(SceneKind::Patch, 1.f, 2.f) == 0.f);
}

TEST_CASE("mech loop keeps its radius, heads along the tangent, and wave phase steps are fixed points of the swash cycle") {
    using namespace toy_scene;
    for (float t : {0.f, 1.5f, 7.f, 30.f}) {
        const auto pose = mechLoopPose(t, 10.f, -5.f, 150.f, 12.f);
        CHECK(std::hypot(pose.x - 10.f, pose.y + 5.f) == doctest::Approx(150.f));
    }
    const auto a = mechLoopPose(0.f, 0.f, 0.f, 100.f, 10.f);
    CHECK(a.x == doctest::Approx(100.f));
    CHECK(std::cos(a.heading) == doctest::Approx(0.f).epsilon(0.001));   // counter-clockwise: at +x it moves along +y
    CHECK(std::sin(a.heading) == doctest::Approx(1.f));
    CHECK(mechLoopPose(5.f, 0.f, 0.f, 0.f, 10.f).x == doctest::Approx(0.f));   // radius 0 = stand still
    CHECK(wavePhaseSeconds(0, 8, 1.0f) == doctest::Approx(0.f));
    CHECK(wavePhaseSeconds(4, 8, 1.0f) == doctest::Approx(3.14159265f));
    CHECK(wavePhaseSeconds(8, 8, 1.0f) == doctest::Approx(0.f));   // steps wrap
    CHECK(wavePhaseSeconds(-1, 8, 1.0f) == wavePhaseSeconds(7, 8, 1.0f));
    CHECK(wavePhaseFraction(0.5f, 1.0f) == doctest::Approx(3.14159265f));
    CHECK(wavePhaseFraction(0.25f, 1.0f) == doctest::Approx(1.5707963f));
    CHECK(wavePhaseFraction(1.0f, 1.0f) == doctest::Approx(0.f));
}

TEST_CASE("toy scene rejects non-finite coordinates before they index the height grid (--cam-target nan,0,0 / --fx-line)") {
    const float ok[3] = {1.f, -2.f, 3.f};
    const float nan[3] = {std::nanf(""), 0.f, 0.f};
    const float inf[3] = {0.f, std::numeric_limits<float>::infinity(), 0.f};
    CHECK(toy_scene::allFinite(ok, 3));
    CHECK_FALSE(toy_scene::allFinite(nan, 3));
    CHECK_FALSE(toy_scene::allFinite(inf, 3));
    float parsed[3];
    REQUIRE(std::sscanf("nan,0,0", "%f,%f,%f", &parsed[0], &parsed[1], &parsed[2]) == 3);   // the sscanf validation alone accepts it
    CHECK_FALSE(toy_scene::allFinite(parsed, 3));
}

TEST_CASE("truth capture preserves files on output failure") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mc2_truth_replace_test";
    fs::create_directories(dir);
    const std::string png = (dir / "a.png").string(), ppm = (dir / "a.png.ppm").string();
    auto slurp = [](const std::string& p) { std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
    { std::ofstream(png, std::ios::binary) << "old png"; std::ofstream(ppm, std::ios::binary) << "old ppm"; }
    const std::vector<unsigned char> fresh = {'n', 'e', 'w', ' ', 'p', 'n', 'g'};
    CHECK_FALSE(toy_scene::replaceFile(png, fresh, 3));             // the write stops part way
    CHECK(slurp(png) == "old png");                                 // the existing picture is untouched
    CHECK(slurp(ppm) == "old ppm");                                 // the PPM sibling is never a target
    CHECK_FALSE(fs::exists(png + ".tmp"));                          // and no partial file is left behind
    CHECK(toy_scene::replaceFile(png, fresh));
    CHECK(slurp(png) == "new png");
    CHECK(slurp(ppm) == "old ppm");
    CHECK_FALSE(toy_scene::replaceFile((dir / "no_such_dir" / "b.png").string(), fresh));   // a refused open reports failure
    // Existing entries at the names a fixed temporary would use: a file, an empty directory, and the destination's own name.
    { std::ofstream(png + ".tmp", std::ios::binary) << "someone else"; }
    fs::create_directories(png + ".new.tmp");
    CHECK(toy_scene::replaceFile(png, fresh));
    CHECK(slurp(png + ".tmp") == "someone else");
    CHECK(fs::is_directory(png + ".new.tmp"));
    const std::string aliased = (dir / "c.tmp").string();
    { std::ofstream(aliased, std::ios::binary) << "old tmp"; }
    CHECK_FALSE(toy_scene::replaceFile(aliased, fresh, 2));
    CHECK(slurp(aliased) == "old tmp");                             // a destination that itself looks like a temporary is not clobbered by a failure
    CHECK(toy_scene::replaceFile(aliased, fresh));
    CHECK(slurp(aliased) == "new png");
    CHECK_FALSE(toy_scene::replaceFile(png, {'x'}, static_cast<size_t>(-1), true));   // a close that fails after a full write
    CHECK(slurp(png) == "new png");
    // Capture setup: a truth capture drops every screenshot path, so the dump's delete-at-start never reaches the destination or a PPM.
    CHECK(toy_scene::captureScreenshotPath(png, 16).empty());
    CHECK(toy_scene::captureScreenshotPath(png, 0) == png + ".ppm");
    fs::remove_all(dir);
}

TEST_CASE("toy scene screenshot proves only the run that reached its capture frame") {
    CHECK(toy_scene::screenshotProvesThisRun(false, false, false));    // none requested
    CHECK(toy_scene::screenshotProvesThisRun(true, true, true));
    CHECK_FALSE(toy_scene::screenshotProvesThisRun(true, true, false)); // old.ppm exists, run ended before --capture-at
    CHECK_FALSE(toy_scene::screenshotProvesThisRun(true, false, true));
}

#include "../../tools/toy_scene/mech_look_sheet.h"

TEST_CASE("mech look sheet: pixels, table, layout, camera, output folder") {
    // 0.5 m at 12 pixels per metre
    CHECK(mc2look::pixelsOf(0.5f, 12.f) == doctest::Approx(6.f));
    // a cell that is not driven: the table says no and leaves the numbers empty, not 0
    mc2look::Cell off;
    off.mech = "zeus"; off.row = "fire"; off.note = "no clip";
    off.slideMetres = 0.0;   // a stray number must not reach the line of a cell that was not driven
    const std::string line = mc2look::tableLine(off);
    CHECK(line == "zeus\tfire\tno\t\t\t\t\tno clip");
    mc2look::Cell on = off;
    on.driven = true; on.slideMetres = 0.0; on.slidePixels = 0.0;
    CHECK(mc2look::tableLine(on).find("\t0.000\t0.0\t") != std::string::npos);   // a measured 0 stays a 0
    // eight 64 x 64 pictures with a base strip: one 1024 x 64 image, the base on the left
    std::vector<mc2look::Image> mine(8, mc2look::Image(64, 64, 200)), base(8, mc2look::Image(64, 64, 10));
    const auto strip = mc2look::layoutStrip(mine, base, 64, 64);
    CHECK(strip.w == 1024);
    CHECK(strip.h == 64);
    CHECK(strip.rgb[(32 * 1024 + 10) * 3] == 10);
    CHECK(strip.rgb[(32 * 1024 + 1000) * 3] == 200);
    // a point 5 m above the view's centre against one 5 m below: the screen height is the scale of an upright metre times 10
    const float wu = 4.20297144f;
    for (const auto& view : {mc2look::normalView(), mc2look::lowView()}) {
        const auto top = mc2look::project(view, 0, 0, 5 * wu), bottom = mc2look::project(view, 0, 0, -5 * wu);
        CHECK(std::abs((bottom.y - top.y) - 10 * mc2look::pixelsPerMetre(view, wu)) < 1.0f);
    }
    // an existing output folder is refused and nothing is written into it
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mc2_look_sheet_test";
    fs::remove_all(dir);
    CHECK(mc2look::reserveOutput(dir));
    CHECK_FALSE(mc2look::reserveOutput(dir));
    CHECK(fs::is_empty(dir));
    fs::remove_all(dir);
}
