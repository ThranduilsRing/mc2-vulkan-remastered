#include "../../Platform/Process.hpp"
#include "doctest.h"
#include "../../code/preview_choice.h"
#include "../../code/layout_index.h"
#include "../../code/loadout_list_lines.h"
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
}

namespace {
namespace attribute_meter_test {
struct GUI_RECT { long left = 0, top = 0, right = 0, bottom = 0; };
struct Drawn { GUI_RECT rect; unsigned long color; };
std::vector<Drawn> fills, outlines;
void drawRect(const GUI_RECT& r, unsigned long c) { fills.push_back({r, c}); }
void drawEmptyRect(const GUI_RECT& r, unsigned long c, unsigned long) { outlines.push_back({r, c}); }
struct aObject { static bool getGuiBridgeTransform(float&, float&, float&, float&) { return false; } };
namespace GuiRuntime { void DrawUiRect(float, float, float, float, unsigned long, bool) {} }
// The colour tells which range it came from and how far along it is, in percent.
long interpolateColor(long from, long, float part) { return from + std::lround(part * 100); }
struct AttributeMeter {
    GUI_RECT outsideRect{0, 0, 130, 20};
    long unitWidth = 10, skipWidth = 2, rectColor = 7, numBars = 10;
    long colorMin = 1000, colorMax = 0, addedColorMin = 2000, addedColorMax = 0;
    float percent = 0, addedPercent = 0;
    bool bShow = true;
    void render(long, long);
};
#include "attribute_meter_render.inc"
void draw(float value, float added, bool show = true) {
    fills.clear();
    outlines.clear();
    AttributeMeter meter;
    meter.percent = value;
    meter.addedPercent = added;
    meter.bShow = show;
    meter.render(0, 0);
}
}

namespace sorted_item_test {
struct LogisticsComponent {
    std::string name;
    int width, height;
    const char* getName() const { return name.c_str(); }
    int getComponentWidth() const { return width; }
    int getComponentHeight() const { return height; }
};
struct aListItem { virtual ~aListItem() = default; };
struct ComponentListItem : aListItem {
    LogisticsComponent* component = nullptr;
    LogisticsComponent* getComponent() { return component; }
};
struct aListBox {
    std::vector<aListItem*> items;
    int itemCount = 0;
    void InsertItem(aListItem* item, int where) { items.insert(items.begin() + where, item); ++itemCount; }
    void AddItem(aListItem* item) { InsertItem(item, itemCount); }
};
struct ComponentIconListBox : aListBox { void addSortedItem(ComponentListItem* pItem); };
#include "component_sorted_item.inc"
std::vector<std::string> sorted(std::vector<LogisticsComponent> components) {
    std::vector<ComponentListItem> rows(components.size());
    ComponentIconListBox box;
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i].component = &components[i];
        box.addSortedItem(&rows[i]);
    }
    std::vector<std::string> names;
    for (auto* item : box.items) names.push_back(static_cast<ComponentListItem*>(item)->component->name);
    return names;
}
}

namespace pilot_animation_test {
constexpr long NO_ERR = 0;
struct FitIniFile {
    const char* animation;   // null: the block has no such key
    const char* getFilename() const { return "pilot.fit"; }
    long readIdString(const char*, char* out, unsigned long) {
        if (!animation) return -1;
        std::strcpy(out, animation);
        return NO_ERR;
    }
};
struct LogisticsPilotListBoxItem {
    int animations[3] = {};
    std::array<int, 7> pChildAnimations{};
    static std::unique_ptr<LogisticsPilotListBoxItem> s_templateItem;
    static void setAnimation(FitIniFile& file, int whichOne);
};
std::unique_ptr<LogisticsPilotListBoxItem> LogisticsPilotListBoxItem::s_templateItem;
#include "pilot_set_animation.inc"
int animationOf(const char* text) {
    LogisticsPilotListBoxItem::s_templateItem = std::make_unique<LogisticsPilotListBoxItem>();
    FitIniFile file{text};
    LogisticsPilotListBoxItem::setAnimation(file, 3);
    return LogisticsPilotListBoxItem::s_templateItem->pChildAnimations[3];
}
}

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

TEST_CASE("LogisticsUI/attribute meter splits its segments into filled, added and empty") {
    using namespace attribute_meter_test;
    struct { float value, added; size_t drawn, empty; } cases[] = {
        {0.35f, 0.2f, 3 + 2, 5}, {0.f, 0.f, 0, 10}, {2.f, 0.f, 10, 0}, {1.f, 0.5f, 10, 0}};
    for (const auto& c : cases) {
        draw(c.value, c.added);
        CHECK(fills.size() == c.drawn);
        CHECK(outlines.size() == 1 + c.empty);   // the frame, then the empty segments
    }
    draw(0.35f, 0.2f, false);
    CHECK(fills.empty());
    CHECK(outlines.empty());
}
TEST_CASE("LogisticsUI/attribute meter: each segment has the colour worked out by the one before it") {
    using namespace attribute_meter_test;
    draw(0.35f, 0.2f);
    REQUIRE(fills.size() == 5);
    CHECK(fills[0].color == 1000);
    CHECK(fills[2].color == 1010);
    CHECK(fills[3].color == 1020);   // first added segment: carried over from the filled ones
    CHECK(fills[4].color == 2000);
    CHECK(fills[4].rect.left == 4 + 4 * 12);
    CHECK(outlines[1].rect.left == 4 + 5 * 12);
    CHECK(outlines[1].rect.right - outlines[1].rect.left == 9);
    draw(0.f, 0.2f);
    REQUIRE(fills.size() == 2);
    CHECK(fills[0].color == 1000);
}
TEST_CASE("LogisticsUI/component list: larger icons first, then names without case, equal names in insertion order") {
    using sorted_item_test::sorted;
    using Names = std::vector<std::string>;
    CHECK(sorted({{"a", 2, 2}, {"b", 1, 2}, {"c", 2, 3}, {"d", 4, 1}}) == Names{"c", "a", "d", "b"});
    CHECK(sorted({{"gamma", 1, 1}, {"Beta", 1, 1}, {"alpha", 1, 1}}) == Names{"alpha", "Beta", "gamma"});
    CHECK(sorted({{"alpha", 1, 1}, {"gamma", 1, 1}, {"Beta", 1, 1}}) == Names{"alpha", "Beta", "gamma"});
    CHECK(sorted({{"Laser", 1, 1}, {"LASER", 1, 1}}) == Names{"Laser", "LASER"});
    CHECK(sorted({{"LASER", 1, 1}, {"Laser", 1, 1}}) == Names{"LASER", "Laser"});
}
TEST_CASE("LogisticsUI/pilot entry animation number is the first digit of the key") {
    using pilot_animation_test::animationOf;
    CHECK(animationOf("Animation0") == 0);
    CHECK(animationOf("Animation12") == 1);
    CHECK(animationOf("a2b3") == 2);
    CHECK(animationOf("a7b3") == -1);   // past the three animations of the entry: none, with a log line
    CHECK(animationOf("none") == -1);
    CHECK(animationOf("") == -1);
    CHECK(animationOf(nullptr) == -1);
}
TEST_CASE("LogisticsUI/component rows: counted per component, ordered by range class") {
    using namespace component_rows_test;
    LogisticsComponent a{"A", 1, LogisticsComponent::SHORT}, b{"B", 2, LogisticsComponent::SHORT},
        jets{"C", 3, LogisticsComponent::NO_RANGE, COMPONENT_FORM_JUMPJET};
    LogisticsComponent* input[] = {&jets, &a, &b, &a, &jets};
    ComponentListBox box;
    box.setComponents(5, input);
    REQUIRE(box.rows.size() == 3);
    CHECK(box.rows[0]->text == "2/2 A");
    CHECK(box.rows[1]->text == "1/1 B");
    CHECK(box.rows[2]->text == "C");
    CHECK(box.rows[0]->color == 0xff6E7C00);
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
    CHECK(box.rows.back()->text == "1/1 64");
    CHECK(box.rows.back()->color == 0xff005392);
}
