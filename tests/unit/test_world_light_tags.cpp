#include "doctest.h"
#include "../../mclib/sim_overlap.h"
#include "../../mclib/spotlight_diag.h"
#include "../../code/preview_choice.h"
#include <cstdint>
#include <memory>
#include <string>

namespace {
// Constructed before the lazy registry: its destructor exercises late camera teardown.
struct LateCameraReset {
    ~LateCameraReset() { mc2_spotlight_diag::reset(this); mc2_spotlight_diag::reset(nullptr); }
} lateCameraReset;
using DWORD = uint32_t;
struct Light {};
using TG_LightPtr = Light*;
constexpr int MAX_LIGHTS_IN_WORLD = 4;
// Compile the production slot methods; only the renderer callback is replaced.
struct CameraSlots {
    TG_LightPtr worldLights[MAX_LIGHTS_IN_WORLD]{};
    long numLights = 0;
    int updates = 0;
    void updateLights() { ++updates; }
#include "camera_world_lights.inc"
};
using CameraPtr = CameraSlots*;
CameraPtr eye = nullptr;
struct Mech3DAppearanceType { bool baseShapeLoadFailed = false; };
struct GVAppearanceType { bool baseShapeLoadFailed = false; };
struct AppearanceTypeListStub {
    int removed = 0;
    AppearanceTypeListStub* operator->() { return this; }
    explicit operator bool() const { return true; }
    void removeAppearance(const void*) { ++removed; }
} appearanceTypeList;
struct PreviewAppearance {
    CameraPtr* observed = nullptr;
    TG_LightPtr light = nullptr;
    long slot = 0;
    virtual ~PreviewAppearance() {
        if (!observed) return;
        *observed = eye;
        eye->removeWorldLight(static_cast<DWORD>(slot), light);
    }
};
struct SimpleCamera : CameraSlots {
    std::unique_ptr<PreviewAppearance> pObject;
    std::string modelCredit_ = "previous model";
    std::string missingModel_ = "previous mech";
    std::string fitChassis_;
    int reports = 0, pops = 0, activations = 0;
    void releaseObject();
    // The two failure paths of setMech and setVehicle, compiled from simplecamera.cpp; only the loader is replaced.
    void reportMissingModel() { ++reports; missingModel_ = fitChassis_; }
    void popContext() { ++pops; }
    void activate() { ++activations; }
    void probeMechType(Mech3DAppearanceType* appearanceType, bool& passed);
    void probeMechShape(bool& passed);
    void probeVehicleType(GVAppearanceType* appearanceType, bool& passed);
    void probeVehicleShape(GVAppearanceType* appearanceType, bool& passed);
};
// File statics the viewer's animation preview added to simplecamera.cpp (read by releaseObject).
SimpleCamera* animationCamera = nullptr;
struct PreviewAnimationStub {} animationPreview;
#include "camera_release_object.inc"
#include "camera_eye_scope.inc"
int someShape = 0;
struct Mech3DAppearance : PreviewAppearance {
    int* shape = nullptr;
    int* previewShape() { return shape; }
};
struct GVAppearance : PreviewAppearance {
    int* shape = nullptr;
    int* previewShape() { return shape; }
};
void SimpleCamera::probeMechType(Mech3DAppearanceType* appearanceType, bool& passed) {
#include "missing_mech_type.inc"
    passed = true;
}
void SimpleCamera::probeMechShape(bool& passed) {
#include "missing_mech_shape.inc"
    passed = true;
}
void SimpleCamera::probeVehicleType(GVAppearanceType* appearanceType, bool& passed) {
#include "missing_vehicle_type.inc"
    passed = true;
}
void SimpleCamera::probeVehicleShape(GVAppearanceType* appearanceType, bool& passed) {
#include "missing_vehicle_shape.inc"
    passed = true;
}
using namespace mc2_spotlight_diag;
struct Tags {
    Tags() { reset(); }
    ~Tags() { reset(); }
};
}

TEST_CASE("WorldLightTags/slot reuse discards the previous appearance's mover tag") {
    Tags cleanup;
    CameraSlots camera;
    Light oldMover, building;
    tag_slot(&camera, 0, Mech, &oldMover);
    REQUIRE(camera.addWorldLight(&building) == 0);
    CHECK_FALSE(is_e_slot(&camera, 0));
    CHECK(slot_owner(&camera, 0) == nullptr);
    tag_slot(&camera, 0, Bldg, &building);
    const auto src = is_e_slot(&camera, 0);
    REQUIRE(src);
    CHECK(src == Bldg);
    camera.removeWorldLight(0, &building);
    CHECK_FALSE(is_e_slot(&camera, 0));
    CHECK(camera.updates == 1);
}

TEST_CASE("WorldLightTags/removal follows the light when the saved slot is stale") {
    Tags cleanup;
    CameraSlots camera;
    Light building, mover;
    REQUIRE(camera.addWorldLight(&building) == 0);
    REQUIRE(camera.addWorldLight(&mover) == 1);
    tag_slot(&camera, 0, Bldg, &building);
    tag_slot(&camera, 1, Gv, &mover);
    camera.removeWorldLight(0, &mover);
    CHECK(camera.worldLights[0] == &building);
    CHECK(camera.worldLights[1] == nullptr);
    CHECK(slot_owner(&camera, 0) == &building);
    CHECK_FALSE(is_e_slot(&camera, 1));
    CHECK(camera.updates == 1);
}

TEST_CASE("WorldLightTags/full pool and absent removal preserve live owners") {
    Tags cleanup;
    CameraSlots camera;
    Light lights[MAX_LIGHTS_IN_WORLD + 1];
    for (int i = 0; i < MAX_LIGHTS_IN_WORLD; ++i) {
        REQUIRE(camera.addWorldLight(&lights[i]) == i);
        tag_slot(&camera, i, Mech, &lights[i]);
    }
    CHECK(camera.addWorldLight(&lights[MAX_LIGHTS_IN_WORLD]) == -1);
    camera.removeWorldLight(UINT32_MAX, &lights[MAX_LIGHTS_IN_WORLD]);
    for (int i = 0; i < MAX_LIGHTS_IN_WORLD; ++i)
        CHECK(slot_owner(&camera, i) == &lights[i]);
    camera.removeWorldLight(UINT32_MAX, &lights[2]);
    CHECK_FALSE(is_e_slot(&camera, 2));
    CHECK(slot_owner(&camera, 1) == &lights[1]);
}

TEST_CASE("WorldLightTags/a mech or vehicle that cannot be shown is reported and the panel keeps its name") {
    Tags cleanup;
    CameraSlots mainCamera;
    eye = &mainCamera;
    const auto fresh = [](SimpleCamera& camera) {
        camera.fitChassis_ = "bloodasp2";
        camera.missingModel_.clear();
        camera.reports = camera.pops = camera.activations = 0;
    };
    {   // setMech: the type did not load
        SimpleCamera camera; fresh(camera); bool passed = false;
        camera.probeMechType(nullptr, passed);
        CHECK_FALSE(passed);
        CHECK(camera.reports == 1);
        CHECK(camera.pops == 1);
        CHECK(camera.missingModel_ == "bloodasp2");
    }
    {   // setMech: the type loaded but its base shape did not (the type is released too)
        SimpleCamera camera; fresh(camera); bool passed = false;
        Mech3DAppearanceType type; type.baseShapeLoadFailed = true;
        const int removedBefore = appearanceTypeList.removed;
        camera.probeMechType(&type, passed);
        CHECK_FALSE(passed);
        CHECK(camera.reports == 1);
        CHECK(appearanceTypeList.removed == removedBefore + 1);
        CHECK(camera.missingModel_ == "bloodasp2");
    }
    {   // setMech: a usable type goes on without a report
        SimpleCamera camera; fresh(camera); bool passed = false;
        Mech3DAppearanceType type;
        camera.probeMechType(&type, passed);
        CHECK(passed);
        CHECK(camera.reports == 0);
    }
    {   // setMech: an object with no shape is released and reported
        SimpleCamera camera; fresh(camera); bool passed = false;
        camera.pObject = std::make_unique<Mech3DAppearance>();
        camera.probeMechShape(passed);
        CHECK_FALSE(passed);
        CHECK(camera.pObject == nullptr);
        CHECK(camera.reports == 1);
        CHECK(camera.pops == 1);
        CHECK(camera.missingModel_ == "bloodasp2");
    }
    {
        SimpleCamera camera; fresh(camera); bool passed = false;
        auto mech = std::make_unique<Mech3DAppearance>();
        mech->shape = &someShape;
        camera.pObject = std::move(mech);
        camera.probeMechShape(passed);
        CHECK(passed);
        CHECK(camera.pObject != nullptr);
        CHECK(camera.reports == 0);
    }
    {   // setVehicle: the type did not load
        SimpleCamera camera; fresh(camera); bool passed = false;
        camera.probeVehicleType(nullptr, passed);
        CHECK_FALSE(passed);
        CHECK(camera.reports == 1);
        CHECK(camera.pops == 1);
        CHECK(camera.missingModel_ == "bloodasp2");
    }
    {   // setVehicle: a type whose base shape failed is released and reported
        SimpleCamera camera; fresh(camera); bool passed = false;
        GVAppearanceType type; type.baseShapeLoadFailed = true;
        const int removedBefore = appearanceTypeList.removed;
        camera.probeVehicleType(&type, passed);
        CHECK_FALSE(passed);
        CHECK(camera.reports == 1);
        CHECK(appearanceTypeList.removed == removedBefore + 1);
        CHECK(camera.missingModel_ == "bloodasp2");
    }
    {   // setVehicle: a usable type goes on without a report
        SimpleCamera camera; fresh(camera); bool passed = false;
        GVAppearanceType type;
        camera.probeVehicleType(&type, passed);
        CHECK(passed);
        CHECK(camera.reports == 0);
    }
    {   // setVehicle: an object with no shape is released and reported
        SimpleCamera camera; fresh(camera); bool passed = false;
        GVAppearanceType type;
        camera.pObject = std::make_unique<GVAppearance>();
        camera.probeVehicleShape(&type, passed);
        CHECK_FALSE(passed);
        CHECK(camera.pObject == nullptr);
        CHECK(camera.reports == 1);
        CHECK(camera.activations == 0);
        CHECK(camera.missingModel_ == "bloodasp2");
    }
    {
        SimpleCamera camera; fresh(camera); bool passed = false;
        GVAppearanceType type;
        auto vehicle = std::make_unique<GVAppearance>();
        vehicle->shape = &someShape;
        camera.pObject = std::move(vehicle);
        camera.probeVehicleShape(&type, passed);
        CHECK(passed);
        CHECK(camera.reports == 0);
        CHECK(camera.activations == 1);
    }
}

TEST_CASE("WorldLightTags/preview teardown uses its owner camera and restores the active camera") {
    Tags cleanup;
    CameraSlots mainCamera;
    SimpleCamera preview;
    Light lamp, missionLamp;
    REQUIRE(mainCamera.addWorldLight(&missionLamp) == 0);
    tag_slot(&mainCamera, 0, Gv, &missionLamp);
    const long slot = preview.addWorldLight(&lamp);
    tag_slot(&preview, slot, Mech, &preview);
    CHECK(slot_owner(&mainCamera, 0) == &missionLamp);
    CameraPtr observed = nullptr;
    preview.pObject = std::make_unique<PreviewAppearance>();
    preview.pObject->observed = &observed;
    preview.pObject->light = &lamp;
    preview.pObject->slot = slot;
    eye = &mainCamera;
    preview.releaseObject();
    CHECK(preview.modelCredit_.empty());
    CHECK(preview.missingModel_.empty());
    CHECK(observed == &preview);
    CHECK(eye == &mainCamera);
    CHECK(preview.worldLights[slot] == nullptr);
    CHECK_FALSE(is_e_slot(&preview, slot));
    CHECK(mainCamera.worldLights[0] == &missionLamp);
    CHECK(slot_owner(&mainCamera, 0) == &missionLamp);
    const auto src = is_e_slot(&mainCamera, 0);
    REQUIRE(src);
    CHECK(src == Gv);
    REQUIRE(preview.addWorldLight(&lamp) == 0);
    tag_slot(&preview, 0, Mech, &lamp);
    reset(&preview);
    CHECK_FALSE(is_e_slot(&preview, 0));
    CHECK(slot_owner(&mainCamera, 0) == &missionLamp);
    tag_slot(&preview, 0, Mech, &lamp);
    preview.removeWorldLight(0, &lamp);
    CHECK(slot_owner(&mainCamera, 0) == &missionLamp);
    reset(&preview);
    CHECK(slot_owner(&mainCamera, 0) == &missionLamp);
    eye = nullptr;
}

TEST_CASE("WorldLightTags/a preview camera is the active one only until its setup returns") {
    CameraSlots mission, preview;
    const auto setUp = [&](bool leaveEarly) {
        const EyeScope scope(&preview);
        CHECK(eye == &preview);
        if (leaveEarly) return;
        CHECK(eye == &preview);
    };
    for (CameraPtr before : {&mission, static_cast<CameraPtr>(nullptr)}) {
        for (bool leaveEarly : {false, true}) {
            eye = before;
            setUp(leaveEarly);
            CHECK(eye == before);
        }
    }
    eye = nullptr;
}
