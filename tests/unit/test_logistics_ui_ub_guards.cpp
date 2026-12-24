// tests/unit/test_logistics_ui_ub_guards.cpp
//
// HIGH-1219 (Astra triage), logistics UI undefined behaviour on modded content. Pure helpers are proven directly;
// the call sites are pinned by reading the source slice they live in (each guard is red on the pre-fix source).
#include "doctest.h"
#include "logistics_ui_guards.h"
#include "platform_str.h"

#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#error "MC2_REPO_ROOT must be defined by the build"
#endif

using namespace mc2::logistics_ui;

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Text from `begin` up to the next `end` (or the file end). Empty when `begin` is missing, so a moved function fails loud.
std::string slice(const std::string& text, const char* begin, const char* end) {
    const size_t a = text.find(begin);
    if (a == std::string::npos) return {};
    const size_t b = end ? text.find(end, a + 1) : std::string::npos;
    return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

// True when `decl` (e.g. "char blurb[1024]") occurs in `body` and is followed by an initializer.
bool declInitialized(const std::string& body, const char* decl) {
    const size_t a = body.find(decl);
    if (a == std::string::npos) return false;
    size_t p = a + std::string(decl).size();
    while (p < body.size() && (body[p] == ' ' || body[p] == '\t')) ++p;
    return p < body.size() && body[p] == '=';
}
}

TEST_CASE("ui ub: clampListCount keeps the written slots only (22, 87)") {
    CHECK(clampListCount(300, 256) == 256);
    CHECK(clampListCount(257, 256) == 256);
    CHECK(clampListCount(256, 256) == 256);
    CHECK(clampListCount(10, 256) == 10);
    CHECK(clampListCount(-1, 256) == 0);
}

TEST_CASE("ui ub: equipment sentinel 255 survives a signed char (42)") {
    char stored = static_cast<char>(255);
    CHECK(equipmentSlotPresent(stored) == false);
    CHECK(equipmentSlotPresent(3));
    CHECK(equipmentSlotPresent(0));
}

TEST_CASE("ui ub: ammo index bounds (54)") {
    CHECK(ammoIndexValid(0, 512));
    CHECK(ammoIndexValid(511, 512));
    CHECK_FALSE(ammoIndexValid(512, 512));
    CHECK_FALSE(ammoIndexValid(-1, 512));
}

TEST_CASE("ui ub #23: componentlistbox assignAnimation initialises tmpAnimName") {
    const auto src = readSource("code/componentlistbox.cpp");
    const auto fn = slice(src, "void ComponentListItem::assignAnimation(", "void ComponentListItem::render(");
    REQUIRE_FALSE(fn.empty());
    CHECK(declInitialized(fn, "tmpAnimName[32]"));
}

namespace {
namespace assign_animation_test {
constexpr int COMP_ANIMATION_COUNT = 5;
struct aObject {};
struct aAnimGroup { int unused = 0; };
struct FitIniFile {
    const char* animation;   // null: the block has no such key
    long readIdString(const char*, char* out, unsigned long) {
        if (!animation) return -1;
        std::strcpy(out, animation);
        return 0;
    }
};
struct ComponentListItem {
    aAnimGroup animations[COMP_ANIMATION_COUNT];
    aAnimGroup* pChildAnims[2] = {};
    int children = 0;
    void addChild(aObject*) { ++children; }
    static std::unique_ptr<ComponentListItem> s_templateItem;
    static void assignAnimation(FitIniFile& file, int whichChild, char animNames[COMP_ANIMATION_COUNT][32], aObject* object);
};
std::unique_ptr<ComponentListItem> ComponentListItem::s_templateItem;
#include "component_assign_animation.inc"
}
}

TEST_CASE("ui ub #23: componentlistbox assignAnimation matches the group name without case, else none") {
    using namespace assign_animation_test;
    char names[COMP_ANIMATION_COUNT][32] = {"Animation0", "Animation1", "Animation2", "Animation3", "Animation4"};
    ComponentListItem::s_templateItem = std::make_unique<ComponentListItem>();
    auto& item = *ComponentListItem::s_templateItem;
    aObject child;
    const auto assigned = [&](const char* animation) {
        item.pChildAnims[1] = &item.animations[0];
        FitIniFile file{animation};
        ComponentListItem::assignAnimation(file, 1, names, &child);
        return item.pChildAnims[1];
    };
    CHECK(assigned("ANIMATION2") == &item.animations[2]);
    CHECK(assigned("Animation9") == nullptr);
    CHECK(assigned("") == nullptr);
    CHECK(assigned(nullptr) == nullptr);
    CHECK(item.children == 4);
}

TEST_CASE("ui ub #22: componentlistbox clamps the component count to the 256 pointers written") {
    const auto src = readSource("code/componentlistbox.cpp");
    const auto fn = slice(src, "LogisticsComponent* pComp[256];", "masterComponentList.push_back");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("clampListCount") != std::string::npos);
}

TEST_CASE("ui ub #87: mechlopedia clamps getAllComponents / getVehicles / getHelicopters counts") {
    const auto src = readSource("code/mechlopedia.cpp");
    const auto weapons = slice(src, "LogisticsComponent* comps[256];", "qsort(");
    REQUIRE_FALSE(weapons.empty());
    CHECK(weapons.find("clampListCount") != std::string::npos);
    const auto veh = slice(src, "const LogisticsVehicle* pVehicles[256];", "for ( int i = 1; i < count; ++i )");
    REQUIRE_FALSE(veh.empty());
    CHECK(veh.find("clampListCount( count") != std::string::npos);
    CHECK(veh.find("clampListCount( copterCount") != std::string::npos);
}

TEST_CASE("ui ub #88: reopening the encyclopedia re-enters the current sub screen") {
    const auto src = readSource("code/mechlopedia.cpp");
    const auto fn = slice(src, "void Mechlopedia::begin()", "\n//////");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("else if ( !currentScreen )") == std::string::npos);
}

TEST_CASE("ui ub #42: infowindow equipment slots are unsigned bytes") {
    const auto src = readSource("code/infowindow.cpp");
    const auto fn = slice(src, "// equipment: ecm / probe / jumpJets / sensor", "// INFO-IMGUI-SLICE-2: pilot section");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("unsigned char eq[4]") != std::string::npos);
    const auto hdr = readSource("code/infowindow.h");
    CHECK(hdr.find("unsigned char equipment[4]") != std::string::npos);
}

TEST_CASE("ui ub #54: compbas.csv Ammo[] writes and reads are bounded") {
    const auto src = readSource("code/logisticsdata_init.cpp");
    const auto fn = slice(src, "int\t\tAmmo[512];", "data.reset();");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("ammoIndexValid( counter") != std::string::npos);
    CHECK(fn.find("ammoIndexValid( component.getAmmo()") != std::string::npos);
}

TEST_CASE("ui ub #55: variant File Name read goes through readCsvFileName") {
    const auto src = readSource("code/logisticsdata_init.cpp");
    const auto fn = slice(src, "// ENCYCLO-3D-2: an EMPTY \"Mechlopedia Scale\"", "// ENCYCLO-3D-2 diagnostic");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("variantFile.readString( i, 1, variantFileName") == std::string::npos);
    CHECK(fn.find("readCsvFileName( variantFile, i, variantFileName") != std::string::npos);
}

TEST_CASE("ui ub #59: logisticsdialog blurb buffer is initialised") {
    const auto src = readSource("code/logisticsdialog.cpp");
    const auto fn = slice(src, "char blurb[1024]", "int LogisticsMapInfoDialog::init()");
    REQUIRE_FALSE(fn.empty());
    CHECK(declInitialized(fn, "char blurb[1024]"));
}

TEST_CASE("ui ub #60: tmpColor is initialised and getOptimalRangeString always writes its colour") {
    const auto disp = readSource("code/logisticsmechdisplay.cpp");
    const auto d = slice(disp, "uint32_t tmpColor", "textObjects[2].setText( rangeID )");
    REQUIRE_FALSE(d.empty());
    CHECK(declInitialized(d, "uint32_t tmpColor"));
    const auto st = readSource("code/logisticsvariant_stats.cpp");
    const auto fn = slice(st, "int\t\t\tLogisticsVariant::getOptimalRangeString(", "bool\t\tLogisticsVariant::allComponentsAvailable");
    REQUIRE_FALSE(fn.empty());
    const size_t firstColor = fn.find("color =");
    const size_t firstLoop = fn.find("for (");
    REQUIRE(firstColor != std::string::npos);
    CHECK(firstColor < firstLoop);
}

// #57/#61 (GitHub): the Armor/Jump Jet tab of 0.1.4 aborted the game (0xC0000409) because a part without a range
// (getRangeType() == NO_RANGE == 3) indexed the 3-entry range colour table. The production helper the mech lab calls
// must give every part without a range (jump jet, armor, heat sink, sensor, ECM, probe, ammo) the caller's colour.
TEST_CASE("ui ub #61 rangeTextColor: a part without a range gets the fallback colour, never a table slot") {
    constexpr std::uint32_t kFallback = 0xff005392u;
    constexpr int kNoRange = 3;   // LogisticsComponent::NO_RANGE
    CHECK(rangeTextColor(kNoRange, kFallback) == kFallback);   // jump jet, armor, heat sink, sensor, ECM, probe
    CHECK(rangeTextColor(-1, kFallback) == kFallback);
    CHECK(rangeTextColor(4, kFallback) == kFallback);
    CHECK(rangeTextColor(0x7fffffff, kFallback) == kFallback);
    CHECK(rangeTextColor(0, kFallback) == 0xff6e7c00u);        // short
    CHECK(rangeTextColor(1, kFallback) == 0xff005392u);        // medium
    CHECK(rangeTextColor(2, kFallback) == 0xffa21600u);        // long
    CHECK(rangeTextColor(kNoRange, 0x12345678u) == 0x12345678u);
}

TEST_CASE("1043 isShippingCampaign: only the stock campaign file with no mod mounted earns the house medals") {
    CHECK(isShippingCampaign("data/campaign/campaign.fit", ""));
    CHECK(isShippingCampaign("Data\\Campaign\\Campaign.fit", ""));
    CHECK_FALSE(isShippingCampaign("data/campaign/campaign.fit", "mco"));   // a mod may ship a file of that name
    CHECK_FALSE(isShippingCampaign("data/campaign/mycamp.fit", ""));
    CHECK_FALSE(isShippingCampaign("data/mycampaign/campaign.fit", ""));
    CHECK_FALSE(isShippingCampaign("", ""));
}

TEST_CASE("1043 a failed save after a mission is shown by Logistics::update on the first screen after it, and the frame loop keeps running") {
    CHECK(readSource("code/missionresults.cpp").find("mc2::pendingSaveNotice = notice") != std::string::npos);
    const std::string lg = readSource("code/logistics.cpp");
    CHECK(lg.find("mc2::pendingSaveNotice = notice") != std::string::npos);   // the save after the last mission
    // update(): open from the pending line after the video block, and hand back the state (0 = log_DONE would stop the screen)
    const std::string upd = slice(lg, "if ( !saveNoticeOpen && !mc2::pendingSaveNotice.empty() )", "Don't keep setting the mouse cursor");
    CHECK(upd.find("LogisticsOneButtonDialog::instance()->begin()") != std::string::npos);
    CHECK(upd.find("return logisticsState;") != std::string::npos);
    CHECK(upd.find("return 0;") == std::string::npos);
    const std::string rnd = slice(lg, "void Logistics::render", nullptr);
    CHECK(rnd.find("if ( saveNoticeOpen )") != std::string::npos);   // the dialog is drawn over whichever screen is up
}
