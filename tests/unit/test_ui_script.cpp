#include "doctest.h"
#include "../../GuiRuntime/UiScript.h"

TEST_CASE("ui_script parser preserves IDs and rejects malformed scripts") {
    std::istringstream input("# exercise\nwait 3\nclick \"Scene Outliner\" \"##search\"\nkey Ctrl+Z\ntext \"a b\"\nscreenshot \"G:/proof/a.tga\"\n");
    auto script = ui_script::parse(input);
    REQUIRE(script.error.empty());
    const auto& steps = script.steps;
    REQUIRE(steps.size() == 5);
    CHECK(steps[0].frames == 3);
    CHECK(steps[1].window == "Scene Outliner");
    CHECK(steps[1].item == "##search");
    CHECK(steps[3].item == "a b");
    std::istringstream more("drag Tools @title -20 30\ncommand 40032\nresize 1280 720\n");
    auto gestureScript = ui_script::parse(more);
    REQUIRE(gestureScript.error.empty());
    const auto& gestures = gestureScript.steps;
    CHECK(gestures[0].dx == -20);
    CHECK(gestures[1].frames == 40032);
    CHECK(gestures[2].dy == 720);
    for (const auto* bad : {"wait -1", "wait 36001", "click Tools", "unknown", "key W extra", "wait nope"}) {
        std::istringstream invalid(bad);
        auto rejected = ui_script::parse(invalid);
        CHECK(rejected.steps.empty());
        CHECK(rejected.error.find("line 1") != std::string::npos);
    }
}
