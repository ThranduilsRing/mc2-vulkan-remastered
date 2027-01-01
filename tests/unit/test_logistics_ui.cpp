#include "../../Platform/Process.hpp"
#include "doctest.h"
#include "../../code/preview_choice.h"
#include "../../code/layout_index.h"
#include "../../code/loadout_list_lines.h"
#include "../../code/logistics_ui_guards.h"
#include "mc2fmt.h"
#include "platform_str.h"
#include "memfunc.h" // also lets the characterization harness compile the old grouping implementation
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <future>
#include <chrono>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <memory>
#include <new>
#include <vector>
namespace {
#include "import_job.inc"
constexpr unsigned ES_EDITREADONLY = 1;
constexpr int ENTRY_MARGIN = 2;
struct aEdit {
    unsigned dwStyleFlags = 0;
    int nLeftOffset = 0, nInsertion2 = 40;
    int width() const { return 20; }
    int charXPos(int n) const { return n; }
    void makeCursorVisible();
    void flushCursorRight();
};
#include "edit_scroll.inc"
struct SimpleCamera {
    bool pObject = true;
    bool framed_ = false, fitPresented_ = false;
    int fitIters_ = 0;
    mutable int composites = 0;
    void drawPreviewToPanel(float, float, float, float) const;
};
#include "preview_panel_guard.inc"
constexpr int IDS_DIALOG_LB_FONT = 0;
struct LogisticsVariantDialog {
    LogisticsVariantDialog();
    ~LogisticsVariantDialog();
    static LogisticsVariantDialog* s_instance;
    struct { void destroy() {} } gameListBox;
    struct Item { explicit Item(int) {} } templateItem;
};
LogisticsVariantDialog* LogisticsVariantDialog::s_instance = nullptr;
#include "variant_dialog_instance.inc"
}
// Player crash 0.1.1: the mech lab makes a new save-variant dialog per logistics session, and the
// list was filled from the first (destroyed) dialog's template item.
TEST_CASE("LogisticsUI/variant dialog instance follows the live dialog") {
    auto first = std::make_unique<LogisticsVariantDialog>();
    CHECK(LogisticsVariantDialog::s_instance == first.get());
    first.reset();
    CHECK(LogisticsVariantDialog::s_instance == nullptr);
    auto second = std::make_unique<LogisticsVariantDialog>();
    CHECK(LogisticsVariantDialog::s_instance == second.get());
}
TEST_CASE("LogisticsUI/enc choice releases failures and preserves precedence") {
    struct Type { bool baseShapeLoadFailed; } enc{false}, plain{false};
    for (int scenario = 0; scenario < 5; ++scenario) {
        enc.baseShapeLoadFailed = scenario == 1 || scenario == 4;
        plain.baseShapeLoadFailed = scenario == 4;
        bool selected = false;
        int loads = 0, releases = 0;
        auto* result = choosePreviewType(true, selected, [&](bool useEnc) -> Type* {
            ++loads;
            if (!useEnc) CHECK(releases == (scenario == 1 || scenario == 4 ? 1 : 0));
            return useEnc ? (scenario == 2 || scenario == 3 ? nullptr : &enc) : (scenario == 3 ? nullptr : &plain);
        }, [&](Type* type) { CHECK(type->baseShapeLoadFailed); ++releases; });
        CHECK(selected == (scenario == 0));
        CHECK(result == (scenario == 0 ? &enc : scenario >= 3 ? nullptr : &plain));
        CHECK(loads == (scenario == 0 ? 1 : 2));
        CHECK(releases == (scenario == 4 ? 2 : scenario == 1 ? 1 : 0));
    }
}
TEST_CASE("LogisticsUI/missing model message names the mech and the file") {
    const std::string none = missingModelMessage("bloodasp2", "data/tgl/bloodasp2.ini", false);
    CHECK(none.find("bloodasp2") != std::string::npos);
    CHECK(none.find("missing data/tgl/bloodasp2.ini") != std::string::npos);
    CHECK(missingModelMessage("bloodasp2", "data/tgl/bloodasp2.ini", true).find("base shape of") != std::string::npos);
}
TEST_CASE("LogisticsUI/a preview with no type or no shape is a missing model") {
    int type = 0, shape = 0;
    CHECK(previewModelMissing(nullptr, &shape));
    CHECK(previewModelMissing(&type, nullptr));
    CHECK_FALSE(previewModelMissing(&type, &shape));
}
TEST_CASE("LogisticsUI/read-only label starts left; editable cursor still scrolls") {
    aEdit edit;
    edit.flushCursorRight(); CHECK(edit.nLeftOffset == 24);
    edit.dwStyleFlags = ES_EDITREADONLY;
    edit.flushCursorRight(); CHECK(edit.nLeftOffset == 0);
    edit.nLeftOffset = 15;
    edit.makeCursorVisible(); CHECK(edit.nLeftOffset == 0);
    edit.dwStyleFlags = 0;
    edit.makeCursorVisible(); CHECK(edit.nLeftOffset == 24);
}
TEST_CASE("LogisticsUI/import launch publishes completion and errors without blocking") {
    ImportJob job;
    std::promise<ImportLaunchResult> completion;
    auto result = completion.get_future();
    job.start([&] { return result.get(); });
    CHECK(job.valid()); CHECK_FALSE(job.poll()); CHECK_FALSE(job.launchResult());
    ImportLaunchResult failed; failed.errorCode = 37;
    completion.set_value(failed);
    job.launch.wait();
    CHECK(job.launchResult() == 37); CHECK_FALSE(job.valid());
    job.start([]() -> ImportLaunchResult { throw 1; });
    job.launch.wait(); CHECK(job.launchResult() == 1); CHECK_FALSE(job.valid());
    job.start([] { return ImportLaunchResult{}; });
    job.launch.wait(); CHECK(job.launchResult() == 0); CHECK_FALSE(job.valid());
}
TEST_CASE("LogisticsUI/missing panel suppresses only its own composite") {
    SimpleCamera bay, purchase;
    bay.drawPreviewToPanel(0, 0, 1, 1);
    bay.pObject = false;
    bay.drawPreviewToPanel(0, 0, 1, 1);
    purchase.drawPreviewToPanel(0, 0, 1, 1);
    CHECK(bay.composites == 1); CHECK(purchase.composites == 1);
    bay.pObject = true;
    bay.drawPreviewToPanel(0, 0, 1, 1);
    CHECK(bay.composites == 2);
    bay.framed_ = true; bay.fitIters_ = 3;
    bay.drawPreviewToPanel(0, 0, 1, 1);
    CHECK(bay.composites == 2);   // the hidden fit draws no composite
    bay.fitPresented_ = true;
    bay.drawPreviewToPanel(0, 0, 1, 1);
    CHECK(bay.composites == 3);   // the presented fit frame does (the backdrop)
}

#include "../../code/save_delete_target.h"
TEST_CASE("LogisticsUI/save delete resolves the typed name to the stored save") {
    const std::vector<std::string> saves = {"Alpha", "BetaSave"};
    CHECK_FALSE(mc2::save_delete::resolve("Gamma", saves).has_value());
    CHECK_FALSE(mc2::save_delete::resolve("", saves).has_value());
    CHECK_FALSE(mc2::save_delete::resolve("Alph", saves).has_value());
    auto r = mc2::save_delete::resolve("betasave", saves);
    REQUIRE(r.has_value());
    CHECK(*r == "BetaSave"); // removal path and prompt use the on-disk case
    CHECK_FALSE(mc2::save_delete::resolve("Gamma", {}).has_value());
    CHECK(mc2::save_delete::confirmed("Alpha", "Alpha"));
    CHECK_FALSE(mc2::save_delete::confirmed("Alpha", "BetaSave"));   // asked on A, picked B: nothing is deleted
    CHECK_FALSE(mc2::save_delete::confirmed("", ""));
    CHECK(*mc2::save_delete::resolve("day1", {"Day1", "day1"}) == "day1");
    CHECK(mc2::save_delete::removalPath("data/saves/", "Day1")== "data/saves/Day1.fit");
    CHECK(mc2::save_delete::removalPath("data/saves/", "Day1.FIT") == "data/saves/Day1.FIT");
}

namespace {
namespace component_rows_test {
constexpr int IDS_SALVAGE_AREA_COMPONENTS = 1, IDS_HELP_COMP0 = 5000, COMPONENT_FORM_JUMPJET = 11, COMPONENT_FORM_SENSOR = 12, COMPONENT_FORM_ECM = 13;
struct LogisticsComponent {
    enum WEAPON_RANGE { SHORT, MEDIUM, LONG, NO_RANGE };
    std::string name;
    int id;
    WEAPON_RANGE range;
    int type = 0;
    const char* getName() const { return name.c_str(); }
    int getID() const { return id; }
    WEAPON_RANGE getRangeType() const { return range; }
    int getType() const { return type; }
};
struct aTextListItem {
    std::string text;
    unsigned long color = 0;
    long helpID = 0;
    explicit aTextListItem(int) {}
    void setText(std::string value) { text = std::move(value); }
    void setColor(unsigned long value) { color = value; }
    void setHelpID(long value) { helpID = value; }
};
struct ComponentListBox {
    std::vector<std::unique_ptr<aTextListItem>> rows;
    void AddItem(aTextListItem* item) { rows.emplace_back(item); }
    void setComponents(long componentCount, LogisticsComponent** components);
};
#include "component_rows.inc"
}
}

TEST_CASE("LogisticsUI/component rows: counted per component, ordered by range class") {
    using namespace component_rows_test;
    LogisticsComponent a{"A", 1, LogisticsComponent::SHORT}, b{"B", 2, LogisticsComponent::SHORT},
        jets{"C", 3, LogisticsComponent::NO_RANGE, COMPONENT_FORM_JUMPJET};
    LogisticsComponent* input[] = {&jets, &a, &b, &a, &jets};
    ComponentListBox box;
    box.setComponents(5, input);
    REQUIRE(box.rows.size() == 3);
    CHECK(box.rows[0]->text == "2/2 A (S)");
    CHECK(box.rows[1]->text == "1/1 B (S)");
    CHECK(box.rows[2]->text == "C");
    CHECK(box.rows[0]->color == 0xffb4c830);
    CHECK(box.rows[2]->color == 0xffC29B00);
    CHECK(box.rows[1]->helpID == 5002);

    ComponentListBox none;
    none.setComponents(0, input);
    CHECK(none.rows.empty());
}
TEST_CASE("LogisticsUI/component rows: more than 64 different components in one class") {
    using namespace component_rows_test;
    std::vector<LogisticsComponent> components;
    for (int id = 0; id < 65; ++id) components.push_back({std::to_string(id), id, LogisticsComponent::MEDIUM});
    std::vector<LogisticsComponent*> input;
    for (auto& component : components) input.push_back(&component);
    ComponentListBox box;
    box.setComponents(static_cast<long>(input.size()), input.data());
    REQUIRE(box.rows.size() == 65);
    CHECK(box.rows.back()->text == "1/1 64 (M)");
    CHECK(box.rows.back()->color == 0xff4da6ff);
}

#include "../../code/mechlab_rows.h"
TEST_CASE("LogisticsUI/mech lab: the empty jump jet slot stays drawn after the jets are removed (#58)") {
    using mc2::mechlab_rows::showEmptyJumpJetSlot;
    CHECK(showEmptyJumpJetSlot(false, true, false));        // jets removed: the empty slot shows
    CHECK_FALSE(showEmptyJumpJetSlot(false, true, true));   // jets installed: they draw themselves
    CHECK_FALSE(showEmptyJumpJetSlot(false, false, false)); // chassis takes no jets
    CHECK_FALSE(showEmptyJumpJetSlot(true, true, false));   // location view blanks the page
}

TEST_CASE("LogisticsUI/mech lab: sensors, ECM, probes and engines show no weapon statistics (#57)") {
    using namespace mc2::mechlab_rows;
    for (int form = 0; form < NUM_COMPONENT_FORMS; ++form) {
        const bool weapon = form == COMPONENT_FORM_WEAPON || form == COMPONENT_FORM_WEAPON_ENERGY ||
                            form == COMPONENT_FORM_WEAPON_BALLISTIC || form == COMPONENT_FORM_WEAPON_MISSILE;
        CHECK(isWeaponForm(form) == weapon);
    }
    for (int form : {COMPONENT_FORM_SENSOR, COMPONENT_FORM_ECM, COMPONENT_FORM_PROBE, COMPONENT_FORM_ENGINE}) {
        CHECK_FALSE(isWeaponForm(form));
        CHECK_FALSE(showsHeatDamageLine(form));
    }
    CHECK(showsHeatDamageLine(COMPONENT_FORM_WEAPON_MISSILE));
    CHECK(showsHeatDamageLine(COMPONENT_FORM_JUMPJET));
    CHECK(showsHeatDamageLine(COMPONENT_FORM_BULK));
}

TEST_CASE("LogisticsUI/mech lab: opening the mech being edited keeps the edit, opening another ends it") {
    using namespace mc2::mechlab_rows;
    int a = 0, b = 0;
    CHECK(editStep(&a, &a) == EditStep::KeepEdit);
    CHECK(editStep(&a, &b) == EditStep::EndOpenEditThenSwitch);
    CHECK(editStep(nullptr, &b) == EditStep::Switch);
}

TEST_CASE("LogisticsUI/mech lab: a range class outside 0 to 2 shows a dash") {
    using mc2::mechlab_rows::rangeClassLabel;
    CHECK(std::string(rangeClassLabel(0)) == "Short");
    CHECK(std::string(rangeClassLabel(1)) == "Medium");
    CHECK(std::string(rangeClassLabel(2)) == "Long");
    CHECK(std::string(rangeClassLabel(3)) == "-");
    CHECK(std::string(rangeClassLabel(-1)) == "-");
    CHECK(std::string(rangeClassLabel(77)) == "-");
}
