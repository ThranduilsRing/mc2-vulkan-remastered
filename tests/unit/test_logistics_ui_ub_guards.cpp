// tests/unit/test_logistics_ui_ub_guards.cpp
//
// HIGH-1219 (Astra triage), logistics UI undefined behaviour on modded content. Pure helpers are proven directly;
// the call sites are pinned by reading the source slice they live in (each guard is red on the pre-fix source).
#include "doctest.h"
#include "file.h"
#include "logistics_ui_guards.h"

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
    const auto fn = slice(src, "char blurb[4096]", "int LogisticsMapInfoDialog::init()");
    REQUIRE_FALSE(fn.empty());
    CHECK(declInitialized(fn, "char blurb[4096]"));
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
    CHECK(rangeTextColor(0, kFallback) == kRangeColors[0]);      // short
    CHECK(rangeTextColor(1, kFallback) == kRangeColors[1]);      // medium
    CHECK(rangeTextColor(2, kFallback) == kRangeColors[2]);      // long
    for (const auto c : kRangeColors) CHECK(contrastOnBlack(c) >= 4.5);
    CHECK(rangeLetterSuffix(0) == " (S)");
    CHECK(rangeLetterSuffix(1) == " (M)");
    CHECK(rangeLetterSuffix(2) == " (L)");
    CHECK(rangeLetterSuffix(3).empty());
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

TEST_CASE("1665 closing the game on the won mission's result pages finishes and saves it once") {
    const std::string header = readSource("code/missionresults.h");
    const std::string results = readSource("code/missionresults.cpp");
    const std::string logistics = readSource("code/logistics.cpp");
    const std::string frame = readSource("code/mechcmd2_frame.cpp");
    CHECK(header.find("void closeOnQuit();") != std::string::npos);
    CHECK(header.find("finalWin = false;") != std::string::npos);
    const std::string close = slice(results, "void MissionResults::closeOnQuit()", "\n}");
    REQUIRE_FALSE(close.empty());
    CHECK(results.find("quitSaveChoice(") != std::string::npos);
    CHECK(close.find("pSalvageScreen->updateSalvage();") != std::string::npos); // ticked salvage is received, once
    const std::string save = slice(results, "void MissionResults::saveOnQuit()", "\n}");
    REQUIRE_FALSE(save.empty());
    CHECK(save.find("end();") != std::string::npos);                             // the same save path, format unchanged
    CHECK(save.find("hubSaveFailed") != std::string::npos);                      // a career's failed hub save is a failed save: RETRY is asked
    const std::string retry = slice(results, "void MissionResults::retryQuitSave()", "\n}");
    for (const char* settles : {"closeOnQuit", "updateSalvage", "updatePilots"}) CHECK(retry.find(settles) == std::string::npos);   // a retry saves again and settles nothing twice
    const std::string blocked = slice(results, "bool MissionResults::quitBlocked() const", "\n}");
    REQUIRE_FALSE(blocked.empty());
    CHECK(blocked.find("pShellScreen") != std::string::npos);                    // the campaign's own page settles itself: no quit does
    CHECK(blocked.find("promotePilot()") != std::string::npos);                  // any promoted pilot whose list has not run out may owe a pick
    CHECK(blocked.find("s_curPromotion") == std::string::npos);                  // not only the panel that is open this frame
    // Options before the close (a specialty may be owed): the close is kept, Options goes first, the question waits for its dialog, held steps run on.
    CHECK(slice(logistics, "bool mc2_deferWindowClose(", "\n}").find("optionsOpen()") == std::string::npos);
    CHECK(logistics.find("( closeRequested && !optionsOpen() )") != std::string::npos);
    CHECK(slice(frame, "if (mc2_closeQuestionUp())\n\t\t\t\t\toptionsScreenWrapper->", "optionsScreenWrapper->update();").find("closeForQuestion();") != std::string::npos);
    CHECK(frame.find("if (mc2_closeQuestionUp())\n\t\t\tdoTransformMath = true;") != std::string::npos);
    CHECK(slice(logistics, "bool mc2_deferWindowClose(", "\n}").find("gos_NoUserPresentRequested()") != std::string::npos);   // no person, no question
    REQUIRE_FALSE(slice(results, "void MissionResults::retryQuitSave()", "\n}").empty());
    CHECK(slice(logistics, "bool mc2_deferWindowClose(", "\n}").find("isActive") == std::string::npos);   // a won last mission is still active there
    CHECK(logistics.find("AtExit publishAskable") != std::string::npos);         // the close is held only while the pages are really up
    CHECK(readSource("GameOS/gameos/gameosmain.cpp").find("std::exchange(g_windowCloseSeen, false)") != std::string::npos);   // a signal still ends the game
    CHECK(close.find("setMissionCompleted") == std::string::npos);               // the reward is not paid twice
    CHECK(close.find("promotePilot") == std::string::npos);                      // promotions were booked in begin(), not again here
    CHECK(close.find("Dialog") == std::string::npos);                            // a failed save never opens a box that blocks the close
    CHECK(save.find("IDS_FINAL_MISSION") != std::string::npos);                 // a won last mission saves its final result too
    CHECK(save.find("saveMissionResult") != std::string::npos);
    CHECK(results.find("saveAfterMission( pathOf( target.name ), file,") != std::string::npos);
    const std::string own = slice(results, "bool MissionResults::beginOwnPage( bool lost )", "\nvoid MissionResults::begin()");
    REQUIRE_FALSE(own.empty());
    CHECK(own.find("finalWin = true;") != std::string::npos);
    const std::string end = slice(results, "void MissionResults::end()", "\nvoid MissionResults::closeOnQuit()");
    REQUIRE_FALSE(end.empty());
    CHECK(end.find("finalWin = false;") != std::string::npos);
    const std::string release = slice(logistics, "void Logistics::releaseAblModules (void)", "\n}");
    REQUIRE_FALSE(release.empty());
    CHECK(release.find("missionResults->closeOnQuit();") != std::string::npos);
    const auto releaseCall = frame.find("logistics->releaseAblModules();");
    const auto missionDestroy = frame.find("mission->destroy(false);");
    REQUIRE(releaseCall != std::string::npos);
    REQUIRE(missionDestroy != std::string::npos);
    CHECK(releaseCall < missionDestroy);   // finishes the mission while its objects are still alive
    const std::string closeCamp = slice(logistics, "void Logistics::closeCampaign (void)", "\n}");
    REQUIRE_FALSE(closeCamp.empty());
    CHECK(closeCamp.find("missionResults->finalWin = false;") != std::string::npos);
}

TEST_CASE("1665 quit choice: one save after a win, none after a loss, multiplayer or a finished end") {
    CHECK(closeAskable({true, false, false, false, false, true}));    // also with a won last mission still standing behind the pages
    CHECK(closeAskable({true, false, false, false, true, false}));    // a failed save has settled the pages: its question stays
    CHECK_FALSE(closeAskable({false, false, false, false, false, true}));
    CHECK_FALSE(closeAskable({true, true, false, false, false, true}));
    CHECK_FALSE(closeAskable({true, false, true, false, false, true}));
    CHECK_FALSE(closeAskable({true, false, false, true, false, true}));
    CHECK_FALSE(closeAskable({true, false, false, false, false, false}));
    CHECK(quitSaveChoice(false, true, false, false) == QuitSave::Autosave);
    CHECK(quitSaveChoice(false, true, false, true) == QuitSave::Autosave);
    CHECK(quitSaveChoice(false, false, true, false) == QuitSave::FinalSave);
    CHECK(quitSaveChoice(false, false, true, true) == QuitSave::Autosave);   // a career keeps its own file
    CHECK(quitSaveChoice(false, false, false, false) == QuitSave::None);     // lost, aborted, or end() already ran
    CHECK(quitSaveChoice(true, true, true, false) == QuitSave::None);
}

TEST_CASE("1663 empty team only dims NEXT; weight buttons dim when off") {
    const std::string upd = readSource("code/mechbayscreen_update.cpp");
    CHECK(upd.find("setDefsElementDisabled( \"game.mcl_mb_layout.button.next_button\", overLimit );") != std::string::npos);
    CHECK(upd.find("setDefsElementLookDisabled( \"game.mcl_mb_layout.button.next_button\", emptyTeam );") != std::string::npos);
    CHECK(upd.find("status = NEXT;") != std::string::npos);
    const std::string ui = readSource("gui/UiDefs_draw.cpp");
    CHECK(ui.find("if (e.forceDisabled)") != std::string::npos);
    CHECK(ui.find("lookDisabled") == std::string::npos);   // the look flag never removes clicks or keyboard focus
    for (const char* f : {"data/defs/ui/packages/default/game/mcl_mb_layout.fit",
                          "data/defs/ui/packages/default/game/mcl_mb_layout_classic.fit"})
        CHECK(readSource(f).find("disabledTextColorArgb = \"0xff8c9e00\"") != std::string::npos);
}

TEST_CASE("1657 storage rows keep hide-price settings and grouped prices") {
    const auto ctor = slice(readSource("code/mechlistbox.cpp"), "MechListBoxItem::MechListBoxItem(", "\nMechListBoxItem::~MechListBoxItem()");
    const size_t guard = ctor.find("if ( !s_templateItem )"), copy = ctor.find("*this = *s_templateItem;");
    const size_t draw = ctor.find("drawCBills = showCBills;"), anim = ctor.find("animTime = 0.f;");
    for (const size_t pos : {guard, copy, draw, anim}) CHECK(pos != std::string::npos);
    CHECK(guard < copy);
    CHECK(copy < draw);
    CHECK(copy < anim);
    CHECK(ctor.find("costText.setText( mc2::shell::grouped( std::to_string( saleValue( *pMech ) ) ) );") != std::string::npos);
}

TEST_CASE("1669 shop disabled name stays readable and the Mech Lab parts list prefixes only when it fits") {
    CHECK(contrastRatio(kShopDisabledTextColor, 0xff060a0fu) >= 4.5);
    CHECK(readSource("code/mechpurchasescreen.cpp").find("kShopDisabledTextColor") != std::string::npos);
    const auto parts = readSource("code/componentlistbox.cpp");
    CHECK(parts.find("rangeLetterSuffix( pComponent->getRangeType() )") != std::string::npos);
    CHECK(parts.find("name.font.width(") == std::string::npos);   // the bitmap-face width test hid every letter
    CHECK(parts.find("name.setText( marked );") != std::string::npos);
}

TEST_CASE("1583 shop rows sort by a heading, a second click turns the order, and the owned-Mech delta carries its sign") {
    std::vector<ShopRow> rows = {{0, 50.f, 300, 90, 900000}, {1, 20.f, 100, 140, 300000}, {2, 80.f, 500, 60, 1500000}};
    ShopSort by = ShopSort::Listed;
    bool descending = true;
    clickShopHeading(by, descending, ShopSort::Price);
    REQUIRE(by == ShopSort::Price);
    CHECK_FALSE(descending);
    sortShopRows(rows, by, descending);
    CHECK(rows[0].index == 1);
    clickShopHeading(by, descending, ShopSort::Price);
    CHECK(descending);
    sortShopRows(rows, by, descending);
    CHECK(rows[0].index == 2);
    clickShopHeading(by, descending, ShopSort::Speed);
    CHECK_FALSE(descending);
    sortShopRows(rows, by, descending);
    CHECK(rows[0].index == 2);
    CHECK(signedDelta(40) == "+40");
    CHECK(signedDelta(-5) == "-5");
    CHECK(signedDelta(0) == "+0");
}

TEST_CASE("1707 shop, lab and briefing small errors stay repaired") {
    const auto shop = readSource("code/mechpurchasescreen.cpp");
    CHECK(shop.find("\"'MECHS\"") != std::string::npos);
    CHECK(shop.find("\" 'Mechs\"") != std::string::npos);
    CHECK(shop.find("\"> \" : \"\"") == std::string::npos);                      // one mark on a group heading, not an arrow and a ">"
    CHECK(shop.find("shopRowLabel(mech->getChassisDisplayName()") != std::string::npos);
    CHECK(shop.find("renderRangeLegend(xOffset, yOffset)") != std::string::npos);
    CHECK(shop.find("TextColored(ImVec4(((argb") == std::string::npos);          // the legend is not above the 'Mech list
    const auto lab = readSource("code/mechlabscreen.cpp");
    CHECK(lab.find("mc2::shell::grouped( std::to_string( LogisticsData::instance->getCBills() ) )") != std::string::npos);
    CHECK(lab.find("bounds[3] + 27.f") == std::string::npos);
    CHECK(readSource("data/defs/ui/packages/default/game/mcl_mn.fit").find("textRect = \"33,550,85,30\"") == std::string::npos);
}
