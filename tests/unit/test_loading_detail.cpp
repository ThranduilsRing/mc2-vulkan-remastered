// Loading-screen detail lines: the text is a pure function of its values.
#include "doctest.h"
#include "../../code/loading_detail.h"
#include "../../GameOS/gameos/load_status.h"
using mc2::loaddetail::format;
using mc2::loaddetail::Info;

TEST_CASE("loading detail: stage, memory and settings lines") {
    Info i;
    i.stage = "Terrain textures";
    i.hasProgress = true;
    i.progress = 48.5f;
    i.ramUsed = 10522669824ull;
    i.ramTotal = 34359738368ull;
    i.vramUsed = 3ull << 29;
    i.vramBudget = 2ull << 30;
    i.width = 3840;
    i.height = 2160;
    i.preset = "High";
    CHECK(format(i) ==
          "Terrain textures 48%\n"
          "RAM   9.8 / 32.0 GB\n"
          "VRAM  1.5 / 2.0 GB\n"
          "3840x2160  Preset High\nQuality High  Shadows High  Textures Ultra  AA SMAA 1x");
}

TEST_CASE("load status: text per step, counts only where known, step changes dwell") {
    using namespace mc2::load;
    CHECK(statusText({Step::None, 0, 0}).empty());
    CHECK(statusText({Step::Shaders, 37, 108}) == "Preparing graphics for your card: 37 of 108. Only the first time.");
    CHECK(statusText({Step::Shaders, 3, 0}) == "Preparing graphics for your card. Only the first time.");
    CHECK(statusText({Step::Textures, 5, 0}) == "Loading textures");
    CHECK(statusText({Step::Shadows, 9, 4}) == "Preparing shadows  4 / 4");   // a count never reads past its total
    CHECK(statusText({Step::Sky, 0, 0}) == "Loading sky");
    CHECK(stepForPhase("terrain_objects_ready") == Step::Textures);
    CHECK(stepForPhase("render_prewarm_ready") == Step::None);
    CHECK(stepForPhase("gpu_finalize_ready") == Step::Models);   // never "shaders (first time only)" without a real compile

    StatusDwell dwell;
    setStatus(Step::None);
    CHECK(dwell.show("terrain_data_ready", 1000) == "Building terrain");   // no explicit step: the phase names it
    setStatus(Step::Shaders, 1, 108);
    CHECK(dwell.show("terrain_data_ready", 1100) == "Building terrain");   // inside the dwell: the old line stays
    CHECK(dwell.show("terrain_data_ready", 1800).find("Preparing graphics") == 0);
    setStatus(Step::Shaders, 2, 108);
    CHECK(dwell.show("terrain_data_ready", 1810).find("2 of 108") != std::string::npos);   // counts move at once
    setStatus(Step::None);
}

TEST_CASE("loading detail: the status line goes last and only when set") {
    Info i;
    const auto plain = format(i);
    i.status = "Preparing graphics for your card: 37 of 108. Only the first time.";
    CHECK(format(i) == plain + "\nPreparing graphics for your card: 37 of 108. Only the first time.");
}

TEST_CASE("loading detail: unknown values read n/a and a level past its table falls back to the first") {
    Info i;
    i.quality = 99;
    i.shadows = -1;
    i.textures = 7;
    i.antiAliasing = 4;
    CHECK(format(i) ==
          "Mission\n"
          "RAM   n/a\n"
          "VRAM  n/a\n"
          "Preset Custom\nQuality Potato  Shadows Potato  Textures Low  AA FSR 3.1");
    i.hasProgress = true;
    i.progress = 250.f;
    CHECK(format(i).substr(0, 13) == "Mission 100%\n");
    i.vramBudget = 2ull << 30;
    CHECK(format(i).find("VRAM  n/a\n") != std::string::npos);
    i.vramUsed = 0;
    CHECK(format(i).find("VRAM  0.0 / 2.0 GB\n") != std::string::npos);
    Info named;
    named.stage = "Mission";
    named.mission = "Scouting Patrol";
    CHECK(format(named).starts_with("Mission: Scouting Patrol\n"));
}

TEST_CASE("loading detail: mission goals are cached per mission and list visible primary goals first") {
    struct Goal {
        bool hidden = false, active = true;
        int priority = 2;
        std::string text;
        bool IsHiddenTrigger() const { return hidden; }
        bool IsActive() const { return active; }
        int Priority() const { return priority; }
        std::string LocalizedDescription() const { return text; }
    };
    Goal hidden{true, true, 1, "Hidden"}, done{false, false, 1, "Inactive"}, second{false, true, 2, "Secondary"}, first{false, true, 1, "Primary"};
    struct Goals { std::vector<Goal*> items; auto begin() const { return items.begin(); } auto end() const { return items.end(); } } goals{{&hidden, &done, &second, &first}};
    using namespace mc2::loaddetail;
    cacheGoalsFrom(goals, "MC2_07.fit");
    CHECK(goalsFor("mc2_07") == (std::vector<std::string>{"Primary", "Secondary"}));
    CHECK(goalsFor("mc2_08").empty());
    setGoals("mc2_08", {});
    CHECK(goalsFor("mc2_08").empty());
    CHECK(goalsFor("mc2_07").empty());
}

TEST_CASE("loading detail: goal panel stays up with empty phase, scales text and marks cut goals") {
    using namespace mc2::loaddetail;
    CHECK(goalPanelUp(false, false));        // phase gone while the doors are still closed or moving
    CHECK_FALSE(goalPanelUp(false, true));   // panel has left the screen
    CHECK(goalTextSize(33.6f, 1.f) == 22);   // 2x the old 11 px detail size at 1920x1080
    CHECK(goalTextSize(16.7f, 0.9f) == 10);   // scaled down to the 10 px UI font at 1280x800
    CHECK(panelFreeWidth(287.f, 993.f) == 706.f);   // 1280 layout: between the side doors, wider than the label box
    CHECK(loadingLabelWithProgress("LOADING...", 48.f) == "LOADING... 48%");
    CHECK(loadingLabelWithProgress("LOADING...", 0.f) == "LOADING...");
    CHECK(loadingLabelWithProgress("LOADING...", 100.f) == "LOADING...");
    CHECK(loadingLabelTop(272, 800, 24) == 272);   // the label stays on its panel while the doors move
    const auto wrap = [](const std::string& s) { return std::vector<std::string>{s}; };
    const auto elide = [](std::string s, bool force) { if (force) s += "..."; return s; };
    CHECK(layoutGoalLines({"A", "B", "C", "D"}, 3, wrap, elide) == (std::vector<std::string>{"- A", "- B", "- C..."}));
    CHECK(layoutGoalLines({"Long goal"}, 1, [](const std::string& s) { return std::vector<std::string>{s, "more"}; }, elide) ==
          (std::vector<std::string>{"- Long goal..."}));
}
