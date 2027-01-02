// The shared scene debug view (RenderCore/EngineView.h): one mode list and category list for the editor's View dropdown and the game's
// Renderer Features window, the shader codes, the Wireframe option that only exists where the device can draw it, and the dev settings
// file (mode/visible lines, session-only overrides that are never saved, hide-key lists).
#include "doctest.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "../../RenderCore/EngineView.h"

namespace {
void resetState() {
    RenderCore::SceneDebugView& dv = RenderCore::sceneDebugView();
    dv.mode = RenderCore::ViewMode::Visual; dv.visible = RenderCore::kSceneAllCategories; dv.persist = true;
}
struct WireframeScope {   // restores the device flags; the capability is reported as known, as after device creation
    bool before = RenderCore::sceneWireframeSupported();
    bool knownBefore = RenderCore::sceneWireframeSupportKnown();
    WireframeScope() { RenderCore::sceneWireframeSupportKnown() = true; }
    ~WireframeScope() { RenderCore::sceneWireframeSupported() = before; RenderCore::sceneWireframeSupportKnown() = knownBefore; }
};
const char* kFile = "scene_debug_view_test_settings.txt";
struct FileScope { ~FileScope() { std::remove(kFile); } };
}

TEST_SUITE("SceneDebugView") {

TEST_CASE("scene debug view: one shared mode and category table") {
    using namespace RenderCore;
    CHECK(kSceneDebugModeCount == 9);
    CHECK(kSceneDebugModeCount == 8 + 1);                       // Lit, clay, albedo, normals, lighting, mech damage, hard bands, hard mismatch + wireframe
    CHECK(std::string(kSceneDebugModes[kSceneDebugModeCount - 1].key) == "wireframe");   // last, so it can drop off unlisted
    CHECK(sceneDebugShaderCode(ViewMode::Wireframe) == 5);
    CHECK(sceneDebugShaderCode(ViewMode::LightingOnly) == 4);
    CHECK(sceneDebugShaderCode(ViewMode::MechDamage) == 6);       // LOOK-TGT-C: mechs show their damage, the rest renders lit
    CHECK(std::string(kSceneDebugModes[5].key) == "damage");
    CHECK(sceneDebugModeFromKey("Damage").value_or(-1) == 5);
    CHECK(std::string(toString(ViewMode::MechDamage)) == "MechDamage");
    CHECK(sceneDebugShaderCode(ViewMode::HardBands) == 7);
    CHECK(sceneDebugShaderCode(ViewMode::HardMismatch) == 8);
    CHECK(sceneDebugModeFromKey("hardbands").value_or(-1) == 6);
    CHECK(sceneDebugModeFromKey("HardMismatch").value_or(-1) == 7);
    CHECK(sceneDebugShaderCode(ViewMode::Visual) == 0);
    CHECK(kSceneDebugCategoryCount == 7);
    for (int i = 0; i < kSceneDebugCategoryCount; ++i) {
        CHECK(kSceneDebugCategories[i].bit != 0);
        for (int j = 0; j < i; ++j) CHECK(kSceneDebugCategories[j].bit != kSceneDebugCategories[i].bit);
        for (int j = 0; j < kSceneDebugModeCount; ++j)
            CHECK(std::string(kSceneDebugModes[j].key) != std::string(kSceneDebugCategories[i].key));
    }
    CHECK(kSceneDebugCategories[2].bit == kSceneProps);
    CHECK(kSceneDebugCategories[3].bit == kSceneTrees);
}

TEST_CASE("scene debug view: the wireframe option exists only where the device can draw it") {
    using namespace RenderCore;
    WireframeScope restore;
    sceneWireframeSupported() = false;
    CHECK(sceneDebugModeCount() == 8);
    CHECK(sceneDebugModeSupported(7));                          // the hard-field views need no device feature
    CHECK_FALSE(sceneDebugModeSupported(8));
    CHECK(sceneDebugModeFromKey("Wireframe").value_or(-1) == 8);             // known, but unsupported
    sceneWireframeSupported() = true;
    CHECK(sceneDebugModeCount() == 9);
    CHECK(sceneDebugModeSupported(8));
}

TEST_CASE("scene debug view: settings file round trip and hide-key lists") {
    using namespace RenderCore;
    WireframeScope restore;
    FileScope file;
    sceneWireframeSupported() = true;
    resetState();
    std::remove(kFile);
    CHECK(sceneDebugModeFromKey("CLAY").value_or(-1) == 1);                  // case-insensitive keys
    CHECK_FALSE(sceneDebugModeFromKey("nope").has_value());
    sceneDebugHideKeys("props, TREES, unknown");
    CHECK(sceneDebugView().visible == (kSceneAllCategories & ~(kSceneProps | kSceneTrees)));
    sceneDebugHideKeys("none");                                 // an unknown key hides nothing
    CHECK(sceneDebugView().visible == kSceneAllCategories);
    sceneDebugHideKeys("mechs");
    sceneDebugView().mode = ViewMode::Clay;
    saveSceneDebugSettings(kFile);
    resetState();
    loadSceneDebugSettings(kFile);                              // the saved choice comes back
    CHECK(static_cast<int>(sceneDebugView().mode) == static_cast<int>(ViewMode::Clay));
    CHECK(sceneDebugView().visible == (kSceneAllCategories & ~kSceneMechs));

    loadSceneDebugSettings(kFile, "lighting", "water,sky");     // a session override: applied, never saved
    CHECK(static_cast<int>(sceneDebugView().mode) == static_cast<int>(ViewMode::LightingOnly));
    CHECK(sceneDebugView().visible == (kSceneAllCategories & ~(kSceneWater | kSceneSky)));
    CHECK(sceneDebugView().persist == false);
    resetState();
    loadSceneDebugSettings(kFile);
    CHECK(static_cast<int>(sceneDebugView().mode) == static_cast<int>(ViewMode::Clay));             // the file still holds the saved choice
    CHECK(sceneDebugView().visible == (kSceneAllCategories & ~kSceneMechs));

    sceneWireframeSupported() = false;                          // a saved mode this device cannot draw falls back to Lit
    sceneDebugView().mode = ViewMode::Wireframe;
    saveSceneDebugSettings(kFile);
    resetState();
    loadSceneDebugSettings(kFile);
    CHECK(static_cast<int>(sceneDebugView().mode) == static_cast<int>(ViewMode::Visual));
    resetState();
}

TEST_CASE("scene debug view: hard mismatch never reaches the cache bake") {
    // Baked tiles outlive the view and it is not in the cache keys, so the bake pass must ignore it.
    std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "shaders/vulkan/terrain_tier1_baked.frag.slang");
    REQUIRE(input.good());
    std::ostringstream text; text << input.rdbuf();
    const auto src = text.str();
    const auto fray = src.find("dvMode() == 8");
    REQUIRE(fray != std::string::npos);
    CHECK(src.substr(fray, 40).find("kTerrainCache != 2") != std::string::npos);
    const auto hide = src.find("dvHidden(DV_TERRAIN)");
    REQUIRE(hide != std::string::npos);
    CHECK(src.substr(hide - 30, 30).find("kTerrainCache != 2") != std::string::npos);
}
}   // TEST_SUITE(SceneDebugView)
