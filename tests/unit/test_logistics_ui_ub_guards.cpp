// tests/unit/test_logistics_ui_ub_guards.cpp
//
// HIGH-1219 (Astra triage), logistics UI undefined behaviour on modded content. Pure helpers are proven directly;
// the call sites are pinned by reading the source slice they live in (each guard is red on the pre-fix source).
#include "doctest.h"
#include "file.h"
#include "logistics_ui_guards.h"

#include <cmath>
#include <fstream>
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

TEST_CASE("ui ub #22: componentlistbox sizes its part list to the full component count") {
    const auto src = readSource("code/componentlistbox.cpp");
    const auto fn = slice(src, "getAllComponents( nullptr, count );", "masterComponentList.push_back");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.rfind("getAllComponents( nullptr, count );", 0) == 0);
    CHECK(fn.find("std::vector<LogisticsComponent*> pComp( count );") != std::string::npos);
    CHECK(fn.find("getAllComponents( pComp.data(), count );") != std::string::npos);
    CHECK(fn.find("for ( int i = 0; i < count; i++ )") != std::string::npos);
}

TEST_CASE("ui ub #9017: failed screen layouts reset stale state instead of keeping the old screen") {
    const auto ms = slice(readSource("code/missionselectionscreen.cpp"), "if ( NO_ERR != file.open( fileName ) )", "operationScreen.moveTo");
    CHECK(ms.find("missionCount = 0;") != std::string::npos);
    CHECK(ms.find("pressedButton = -1;") != std::string::npos);
    CHECK(ms.find("memset( missionNames") != std::string::npos);
    CHECK(ms.find("showGUIWindow( 0 )") != std::string::npos);
    const auto br = slice(readSource("code/missionbriefingscreen.cpp"), "NO_ERR != fitFile.open( fitPath )", "long turned = 0;");
    CHECK(br.find("briefingTabs = {};") != std::string::npos);
    CHECK(br.find("activeTab = 0;") != std::string::npos);
    CHECK(br.find("syncObjectivesToDefs( true );") != std::string::npos);
    const auto mm = slice(readSource("code/mainmenu.cpp"), "case MM_MSG_OPTIONS:", "case MM_MSG_ENCYCLOPEDIA:");
    CHECK(mm.find("bOptions = !optionsScreenWrapper->isDone();") != std::string::npos);
    CHECK(mm.find("bOptions = true;") == std::string::npos);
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

TEST_CASE("compbas header at the read limit consumes CRLF and keeps the next row") {
    const auto src = readSource("code/logisticsdata_init.cpp");
    CHECK(src.find("BYTE line[1025];") != std::string::npos);
    CHECK(src.find("dataFile.readLine(line, 1024);") != std::string::npos);
    const auto pilot = readSource("editor/EditorObjects_pilot.cpp");
    CHECK(pilot.find("char pilotFileName[257];") != std::string::npos);
    CHECK(pilot.find("readLine( (BYTE*)pilotFileName, 256 )") != std::string::npos);
    std::string text(1023, 'x');
    text += "\r\nrow\r\n";
    File file;
    REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
    unsigned char line[1025] = {};
    CHECK(file.readLine(line, 1024) == 1024);
    CHECK(std::string(reinterpret_cast<char*>(line)) == std::string(1023, 'x'));
    CHECK(file.readLine(line, 1024) == 4);
    CHECK(std::string(reinterpret_cast<char*>(line)) == "row");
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
    CHECK(rangeTextColor(0, kFallback) == 0xff9bb800u);        // short
    CHECK(rangeTextColor(1, kFallback) == 0xff3a8fd9u);        // medium
    CHECK(rangeTextColor(2, kFallback) == 0xffff5c33u);        // long
    CHECK(rangeTextColor(kNoRange, 0x12345678u) == 0x12345678u);
    // 1583: every range tone is readable on black (WCAG AA 4.5:1) and the three stay distinct.
    const auto contrastOnBlack = [](std::uint32_t argb) {
        const auto ch = [](std::uint32_t v) { const double s = (v & 0xffu) / 255.0; return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4); };
        return (0.2126 * ch(argb >> 16) + 0.7152 * ch(argb >> 8) + 0.0722 * ch(argb) + 0.05) / 0.05;
    };
    for (int range = 0; range < 3; ++range)
        CHECK(contrastOnBlack(rangeTextColor(range, kFallback)) >= 4.5);
}
TEST_CASE("1583 one range colour table, S/M/L letters and legend") {
    const auto list = readSource("code/simplecomponentlistbox.cpp");
    const auto stats = readSource("code/logisticsvariant_stats.cpp");
    const auto info = readSource("code/infowindow.cpp");
    CHECK(readSource("code/logistics_ui_guards.h").find("kWeaponRangeColors") != std::string::npos);
    CHECK(list.find("kWeaponRangeColors") != std::string::npos);
    CHECK(stats.find("kWeaponRangeColors") != std::string::npos);
    CHECK(info.find("rangeTextColor") != std::string::npos);
    for (const auto* range : {"6e7c00", "6E7C00", "a21600", "A21600"}) {
        CHECK(list.find(range) == std::string::npos); CHECK(stats.find(range) == std::string::npos);
        CHECK(info.find(range) == std::string::npos);
    }
    CHECK(list.find("weaponRangePrefixedName") != std::string::npos);
    CHECK(info.find("weaponRangePrefixedName") != std::string::npos);
    CHECK(info.find("kWeaponRangeLegend") != std::string::npos);
}
TEST_CASE("1583 shop sort, owned reference, stat diff and price help line") {
    using namespace mc2::logistics_ui;
    ShopSort s;
    CHECK_FALSE(s.active);
    s = shopSortAfterClick(s, ShopColumn::Price);
    CHECK((s.active && s.column == ShopColumn::Price && !s.descending));
    s = shopSortAfterClick(s, ShopColumn::Price);
    CHECK(s.descending);
    s = shopSortAfterClick(s, ShopColumn::Armor);
    CHECK((s.column == ShopColumn::Armor && !s.descending));
    const ShopRowKey a{35.f, 80, 8, 900}, b{90.f, 240, 4, 4000};
    CHECK(shopRowLess(a, b, ShopSort{ShopColumn::Tons, false, true}));
    CHECK(shopRowLess(b, a, ShopSort{ShopColumn::Tons, true, true}));
    CHECK(shopRowLess(a, b, ShopSort{ShopColumn::Armor, false, true}));
    CHECK(shopRowLess(b, a, ShopSort{ShopColumn::Speed, false, true}));
    CHECK(shopRowLess(a, b, ShopSort{ShopColumn::Price, false, true}));
    CHECK(std::string(shopColumnLabel(ShopColumn::Price)) == "PRICE");
    const float tons[] = {30.f, 80.f, 55.f};
    CHECK(heaviestOwnedIndex(3, [&](int i) { return tons[i]; }) == 1);
    CHECK(heaviestOwnedIndex(0, [&](int) { return 0.f; }) == -1);
    CHECK(statDifference(120, 105) == "+15");
    CHECK(statDifference(120, 128) == "-8");
    CHECK(statDifference(120, 120) == "0");
    CHECK(shopPriceHelpLine(1250, 5000).find("3750") != std::string::npos);
    CHECK(shopPriceHelpLine(1250, 1000).find("250") != std::string::npos);
    const auto shop = readSource("code/mechpurchasescreen.cpp");
    for (const auto* key : {"shopSortAfterClick", "FindUiFont(", "heaviestOwnedIndex", "shopPriceHelpLine"})
        CHECK(shop.find(key) != std::string::npos);
    const auto disp = readSource("code/logisticsmechdisplay.cpp");
    CHECK(disp.find("statDifference") != std::string::npos);
    CHECK(disp.find("setReferenceMech") != std::string::npos);
    const auto fit = readSource("data/defs/ui/packages/default/game/mcl_mechinfo.fit");
    CHECK(fit.find("for_mech_armor_vs_owned") != std::string::npos);
    CHECK(fit.find("for_mech_speed_vs_owned") != std::string::npos);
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

TEST_CASE("1341 a missing operation page clears old details, shows the file and disables Next") {
    const auto src = readSource("code/missionselectionscreen.cpp");
    const auto missing = slice(src, "if ( NO_ERR != file.open( fileName ) )", "operationScreen.moveTo");
    REQUIRE_FALSE(missing.empty());
    CHECK(missing.find("updateListBox( errorStr )") != std::string::npos);
    CHECK(missing.find("next->disable( true )") != std::string::npos);
    CHECK(src.find("next->disable( false )") != std::string::npos);
}

TEST_CASE("1341 a missing purchase file does not disable the mission; another refusal shows the mission and puts the marker back") {
    const auto src = readSource("code/missionselectionscreen.cpp");
    const auto fn = slice(src, "bool MissionSelectionScreen::setMission(", "static std::string formatMissionBlurb");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("if ( !LogisticsData::instance->setCurrentMission( missionName ) )") != std::string::npos);
    CHECK(fn.find("operationScreen.buttons[whichOne].press( false )") != std::string::npos);
    CHECK(fn.find("operationScreen.buttons[pressedButton].press( true )") != std::string::npos);
    CHECK(fn.find("getMissionPurchaseFile") == std::string::npos);
    CHECK(fn.find("Couldn't open mission {}") != std::string::npos);
    CHECK(fn.find("current_mission_blurb") != std::string::npos);
    const auto begin = slice(src, "void MissionSelectionScreen::begin()", "void MissionSelectionScreen::end()");
    CHECK(begin.find("getMissionPurchaseFile") == std::string::npos);
    CHECK(begin.find("Too many missions in this group") != std::string::npos);
    const auto prog = slice(readSource("code/logisticsmissioninfo_progress.cpp"), "std::expected<void, long> LogisticsMissionInfo::setNextMission(", "std::expected<void, long> LogisticsMissionInfo::setMissionAnyStage(");
    REQUIRE_FALSE(prog.empty());
    CHECK(prog.find("playing with an empty shop") != std::string::npos);
    CHECK(prog.find("return std::unexpected(NO_PURCHASE_FILE)") == std::string::npos);
}

TEST_CASE("1363 a purchase file that does not open skips only its file reads and keeps the hired pilots and other passes") {
    const auto src = readSource("code/logisticsdata_availability.cpp");
    const auto fn = slice(src, "long LogisticsData::updateAvailability()", "void LogisticsData::dumpFrontEndState(");
    REQUIRE_FALSE(fn.empty());
    const size_t log = fn.find("cannot be opened; playing with an empty shop");
    REQUIRE(log != std::string::npos);
    CHECK(fn.find("return NO_PURCHASE_FILE") == std::string::npos);   // the missing file is not an early return
    const size_t filePasses = fn.find("appendEquipmentAddFillComponents();", log);
    REQUIRE(filePasses != std::string::npos);
    for (const char* pass : {"getAdditionalPurachaseFiles", "getAllPurchaseFiles", "applyEquipmentEnableWireIfEnabled",
                             "addStock();", "hiredPilots.contains"})
        CHECK(fn.find(pass, filePasses) != std::string::npos);
    CHECK(fn.find("if ( purchaseFileOpened && NO_ERR == file.seekBlock( \"Mechs\" ) )") != std::string::npos);
    CHECK(fn.find("if ( purchaseFileOpened )") != std::string::npos);
    CHECK(fn.find("purchaseFileOpened && i < 255") != std::string::npos);
    CHECK(fn.rfind("purchaseFileOpened && i < 255") != std::string::npos);
    CHECK(fn.find("purchaseFileOpened && i < 255") < fn.rfind("purchaseFileOpened && i < 255"));
}

TEST_CASE("1341 getCurrentMissions refuses seven visible missions and hidden ones do not count") {
    const auto p = readSource("code/logisticsmissioninfo_progress.cpp");
    const auto cur = slice(p, "long LogisticsMissionInfo::getCurrentMissions(", "std::expected<void, long> LogisticsMissionInfo::setNextMission(");
    REQUIRE_FALSE(cur.empty());
    CHECK(cur.find("kMaxMissionsShown") != std::string::npos);
    CHECK(cur.find("return NEED_BIGGER_ARRAY;") != std::string::npos);
    const auto init = readSource("code/logisticsmissioninfo.cpp");
    CHECK(init.find("lists {} missions; at most 6 missions can be shown in a group") == std::string::npos);
}

TEST_CASE("1341 campaign load and new campaign pick a mission that passes the purchase file check") {
    const auto lmi = readSource("code/logisticsmissioninfo.cpp");
    const auto load = slice(lmi, "if ( pNext )", "if ( !savedDropWeight.mission.empty() && savedDropWeight.mission == currentMissionName )");
    REQUIRE_FALSE(load.empty());
    CHECK(load.find("another open mission is used") != std::string::npos);
    CHECK(load.find("for ( const auto& info : pGroup->infos )") != std::string::npos);
    const auto ld = readSource("code/logisticsdata.cpp");
    const auto start = slice(ld, "LogisticsMissionInfo probe;", "mc2::rules::publish( prefs.gameRules );");
    REQUIRE_FALSE(start.empty());
    CHECK(start.find("probe.setNextMission") != std::string::npos);
    const auto di = readSource("code/logisticsdata_init.cpp");
    CHECK(di.find("no selectable mission") != std::string::npos);
    const auto missions = slice(di, "int LogisticsData::getCurrentMissions(", "bool LogisticsData::getMissionAvailable");
    REQUIRE_FALSE(missions.empty());
    CHECK(missions.find("return static_cast<int>( result )") != std::string::npos);
}

TEST_CASE("1341 list boxes guard a negative row and the pilot review guards the row past the last pilot") {
    const auto box = readSource("gui/alistbox.cpp");
    const auto get = slice(box, "aListItem* aListBox::GetItem(long itemNumber)", "void aListBox::scroll(");
    REQUIRE_FALSE(get.empty());
    CHECK(get.find("itemNumber < 0") != std::string::npos);
    const auto review = readSource("code/pilotreviewarea.cpp");
    const auto update = slice(review, "void PilotListBox::update()", "PilotListBox::PilotListBox()");
    REQUIRE_FALSE(update.empty());
    const size_t first = update.find("curItem < itemCount");
    REQUIRE(first != std::string::npos);
    const size_t second = update.find("curItem < itemCount", first + 1);
    CHECK(second != std::string::npos);
}

TEST_CASE("1341 a missing campaign shell page shows its name") {
    const auto src = readSource("code/campaign_shell.cpp");
    const auto page = slice(src, "else if ( verb == \"page\" )", "else if ( verb == \"menu\" )");
    REQUIRE_FALSE(page.empty());
    CHECK(page.find("note_ = \"Couldn't open page \" + name") != std::string::npos);
}

TEST_CASE("logistics: an empty File Name cell is skipped and a mech already in its slot is not doubled") {
    const std::string read = slice(readSource("code/logisticsdata_init.cpp"), "static bool readCsvFileName(", "\nvoid LogisticsData::initVariants(");
    CHECK(read.find("if ( result == NO_ERR )") != std::string::npos);
    CHECK(read.find("!= -2") == std::string::npos);
    const std::string add = slice(readSource("code/logisticsdata_inventory.cpp"), "LogisticsData::addMechToForceGroup( LogisticsMech* pMech, int slot )", "\nstd::expected<void, int> LogisticsData::removeMechFromForceGroup(");
    CHECK(add.find("if ( pMech->getForceGroup() == slot )") != std::string::npos);
}
