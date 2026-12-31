// tests/unit/test_career_scenarios.cpp
// GAMEPLAY-18.3 r6: every career scenario drives the REAL LogisticsData career adapter (engine-linked seam) on the REAL Carver V campaign
// and purchase data, read-only from a lane install (CAREER_SCENARIO_INSTALL = a directory with system.cfg, the .fst files, data/ and
// mods/carver-v-marik-intervention-4d783818; tools/career_scenario_install.py builds one from junctions; data/savegame is written).
// The state machine and the scenario table are E:/mc2-live/proofs/327-gameplay-18-3-career-order-toggle-r6-1220/state-machine.md; each
// TEST_CASE below is one row of that table (S01..S21); S37.. are item 1060, most of them with no mod mounted. A save is written by the adapter's own hub autosave and read back with
// LogisticsData::load after a full wipe (startNewCampaign), the way quit -> load goes.
#include "doctest.h"

#include "logisticsdata.h"
#include "logisticsmissioninfo.h"
#include "logisticspilot.h"
#include "logisticsvariant.h"
#include "gamesound.h"
#include "inifile.h"
#include "fastfile.h"
#include "paths.h"
#include "vfs.h"
#include "prefs.h"
#include "game_rules.h"
#include "campaign_mods.h"
#include "Gates/gate_name.h"
#include "Gates/gate_cold.h"
#include "career_content.h"
#include "career_roster.h"
#include "mc2str.h"
#include "career_contracts.h"
#include "career_preview.h"
#include "menu_save.h"
#include "../../res/strings.res.h"
#include "../../GameOS/gameos/utils/mc2log.h"
#include "../../GuiRuntime/PlayerFrontEnd.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <process.h>
#include <string>

namespace cr = mc2::career;

// Friend of LogisticsData: reads and edits the roster the way a mission or a purchase would.
struct CareerScenarioHarness {
    static inline LogisticsData* current = nullptr;   // the row's own LogisticsData (ScenarioScope)
    static LogisticsData& data() { return *current; }
    static std::size_t inventorySize() { return data().inventory.size(); }
    static std::size_t forceGroupSize() { return data().getForceGroup().size(); }
    static std::size_t seatedMechs() {
        return static_cast<std::size_t>(std::count_if(data().inventory.begin(), data().inventory.end(),
            [](const auto& m) { return m->getPilot() != nullptr; }));
    }
    static std::size_t deadSeated() {
        return static_cast<std::size_t>(std::count_if(data().inventory.begin(), data().inventory.end(),
            [](const auto& m) { return m->getPilot() && m->getPilot()->isDead(); }));
    }
    static std::size_t availablePilots() {
        return static_cast<std::size_t>(std::count_if(data().pilots.begin(), data().pilots.end(), [](auto& p) { return p.isAvailable(); }));
    }
    static bool allHired() {   // every available pilot is a hired (default) one: the campaign's own purchase file lists none
        return std::all_of(data().pilots.begin(), data().pilots.end(),
            [](auto& p) { return !p.isAvailable() || data().hiredPilots.contains(p.getFileName()); });
    }
    static void killPilots(std::size_t count) {
        for (auto& p : data().pilots) if (count && !p.isDead()) { p.bDead = true; --count; }
    }
    static void killAllPilots() { for (auto& p : data().pilots) p.bDead = true; }
    static void hideAllVariants(bool hide) { for (auto& v : data().variants) v->setAvailable(!hide); }
    static void restoreVariants() { data().updateAvailability(); }
    static std::size_t availableVariants() {
        return static_cast<std::size_t>(std::count_if(data().variants.begin(), data().variants.end(), [](auto& v) { return v->isAvailable(); }));
    }
    static std::vector<std::string> lastGroupMissions() { return data().missionInfo->lastGroupMissionNames(); }
    static void omitCompatChassis() { data().catalogBuild = {.leftOut = true}; }
    static void completeMission(LogisticsData& d) { d.missionInfo->setMissionComplete(); }
    static bool missionOpen(LogisticsData& d, const std::string& mission) { return d.missionInfo->isMissionOpen(mission.c_str()); }
    static bool holdsPurchaseFile(LogisticsData& d, std::string_view stem) {
        const char* names[512];
        long count = 512;
        const long held = d.missionInfo->getAdditionalPurachaseFiles(names, count);
        REQUIRE(held <= 512);   // more than fit: the list is left unfilled
        return std::any_of(names, names + held, [&](const char* name) { return cr::campaignStem(name) == stem; });
    }
    static bool onlyAVehicle() {   // the company owns one vehicle and no mech
        data().inventory.clear();
        for (auto& v : data().variants)
            if (v->isAvailable() && v->getChassis() && v->getChassis()->isVehicle()) { data().addMechToInventory(v.get(), nullptr, 0); break; }
        return data().inventory.size() == 1 && data().isVehicleUnit(data().inventory.front().get());
    }
    static void addSparePilotMech() {   // a spare mech nobody flies, for the sale scenarios
        for (auto& v : data().variants)
            if (v->isAvailable() && v->getChassis() && !v->getChassis()->isVehicle()) { data().addMechToInventory(v.get(), nullptr, 0); return; }
    }
    // Foot infantry the campaign does not sell (LogisticsData::footHidden): a company in an old save may still hold it.
    static LogisticsVariant* hiddenFoot() {
        for (auto& v : data().variants)
            if (v->getChassis() && data().footHidden(v.get())) return v.get();
        return nullptr;
    }
    static std::size_t hiddenInInventory() {
        return static_cast<std::size_t>(std::count_if(data().inventory.begin(), data().inventory.end(),
            [](const auto& m) { return data().footHidden(m->getVariant()); }));
    }
    // A foot unit (at most 5 t) on a MECH chassis (an MC2X/MCO Elemental): isVehicleUnit does not exclude it, only footHidden does.
    // The chassis flag is set for this row's own LogisticsData only (destroyed with the row).
    struct MechFoot { LogisticsVariant* variant = nullptr; LogisticsChassis* chassis = nullptr; };
    static MechFoot hiddenMechFoot() {
        MechFoot found;
        for (auto& v : data().variants) {
            if (!v->getChassis() || v->getChassis()->isVehicle() || v->getChassis()->isFoot() || v->isAvailable() || data().campaignSells(v.get())) continue;   // unsold and not offered, like a real hidden Elemental
            found.variant = v.get();
            found.chassis = const_cast<LogisticsChassis*>(v->getChassis());
            found.chassis->setFoot(true);
            return found;
        }
        return found;
    }
    // The same, but one that can be offered (not hidden by its own data): available and hidden, like an Elemental unlocked at mission 1.
    static MechFoot availableMechFoot() {
        MechFoot found;
        for (auto& v : data().variants) {
            if (!v->getChassis() || v->getChassis()->isVehicle() || v->getChassis()->isFoot() || data().campaignSells(v.get())) continue;
            v->setAvailable(true);
            if (!v->isAvailable()) continue;
            found.variant = v.get();
            found.chassis = const_cast<LogisticsChassis*>(v->getChassis());
            found.chassis->setFoot(true);
            return found;
        }
        return found;
    }
    static LogisticsVariant* otherMech(const LogisticsVariant* not_this) {   // any shown (not hidden) BattleMech variant
        for (auto& v : data().variants)
            if (v.get() != not_this && v->getChassis() && !v->getChassis()->isVehicle() && !data().footHidden(v.get())) return v.get();
        return nullptr;
    }
    static void stockpile(const std::string& name) { data().vehicleStock.add(name); }
    static long stockpiled() { return data().vehicleStock.total(); }
    static void emptyInventory() { data().inventory.clear(); }   // every deployed mech destroyed, no spare, no salvage
};

namespace {
using H = CareerScenarioHarness;
const char* activeModKey() {   // the typed gate's name: PlayerFrontEnd::activeModId reads the mounted campaign mod from it
    static const std::string key(mc2::gate::name<"MC2_ACTIVE_MOD">());
    return key.c_str();
}

struct World {
    bool ready = false;
    bool skipped = false;   // the install tool is not in this tree (a clean clone): reported, not failed
    std::string why, root;
};

std::filesystem::path installTool() {
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "tools" / "career_scenario_install.py";
}

std::string provisionInstall() {
    if (const char* root = std::getenv("CAREER_SCENARIO_INSTALL")) return root;
    const std::string script = installTool().string();
    const std::string out = (std::filesystem::temp_directory_path() / "mc2_career_scenario_install.txt").string();
    if (std::system(("py -3 \"" + script + "\" > \"" + out + "\"").c_str()) != 0) return {};
    FILE* f = std::fopen(out.c_str(), "r");
    char line[1024] = {};
    if (f) { if (!std::fgets(line, sizeof line, f)) line[0] = 0; std::fclose(f); }
    std::string path = line;
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
    return path;
}

World& world() {
    static World w;
    static bool tried = false;
    if (tried) return w;
    tried = true;
    // A tree with none of the maintainers' tools (a clean clone) skips with a message; a tree that has them but lost this one fails.
    const bool cleanClone = !std::filesystem::exists(installTool().parent_path().parent_path() / "scripts" / "deploy_payload.py");
    if (!std::getenv("CAREER_SCENARIO_INSTALL") && !std::filesystem::exists(installTool()) && cleanClone) {
        w.skipped = true;
        w.why = "skipped: no career scenario install (set CAREER_SCENARIO_INSTALL; the tool that builds one is not in this tree)";
        return w;
    }
    const std::string root = provisionInstall();
    if (root.empty() || !std::filesystem::exists(std::filesystem::path(root) / "system.cfg")) {
        w.why = "no career scenario install (set CAREER_SCENARIO_INSTALL or run tools/career_scenario_install.py)";
        return w;
    }
    w.root = root;
    const auto previous = std::filesystem::current_path();
    std::filesystem::current_path(root);   // the one-time boot below reads system.cfg relative to the install
    _putenv_s(activeModKey(), std::string(cr::carverMod).c_str());
    mc2::log::setSpec("*:info");
    std::strcpy(savePath, "data/savegame/");
    FitIniFile config;
    REQUIRE(config.open("system.cfg") == NO_ERR);
    REQUIRE(config.seekBlock("systemPaths") == NO_ERR);
    struct PathKey { const char* key; char* dest; };
    for (const PathKey& k : {PathKey{"artPath", artPath}, PathKey{"objectPath", objectPath}, PathKey{"missionPath", missionPath},
             PathKey{"warriorPath", warriorPath}, PathKey{"profilePath", profilePath}, PathKey{"interfacepath", interfacePath},
             PathKey{"fontPath", fontPath}, PathKey{"spritePath", spritePath}, PathKey{"texturepath", texturePath},
             PathKey{"tglpath", tglPath}, PathKey{"soundPath", soundPath}, PathKey{"terrainPath", terrainPath}})
        REQUIRE(config.readIdString(k.key, k.dest, 79) == NO_ERR);
    long files = 0;
    REQUIRE(config.seekBlock("FastFiles") == NO_ERR);
    REQUIRE(config.readIdLong("NumFastFiles", files) == NO_ERR);
    maxFastFiles = files;
    fastFiles = static_cast<FastFile**>(std::calloc(maxFastFiles, sizeof(FastFile*)));
    for (long i = 0; i < files; ++i) {
        char name[512];
        const auto key = "File" + std::to_string(i);
        REQUIRE(config.readIdString(key.c_str(), name, 511) == NO_ERR);
        REQUIRE(FastFileInit(name));
    }
    config.close();
    InitModSearchPaths("./mods/");
    std::filesystem::current_path(previous);
    w.ready = true;
    return w;
}

// Relative to the install (the cwd of a row). The install is shared by every run; the save folder is not.
std::string saveDir() { return "data/savegame-run" + std::to_string(_getpid()) + "/"; }

// The campaign mod a row plays under ("" = none). world() mounted Carver V; the file index is rebuilt only when a row wants another one.
void mountMod(const std::string& mod) {
    static std::string mounted(cr::carverMod);
    _putenv_s(activeModKey(), mod.c_str());
    if (mounted == mod) return;
    mc2::gate::invalidateAll();
    InitModSearchPaths("./mods/");
    mounted = mod;
}

// One row = one LogisticsData in the install, then everything the row changed in the process is put back (the cwd, the mod, the sound
// system, the singleton), so the seam's other cases still find their relative fixtures and may construct their own LogisticsData.
struct ScenarioScope {
    std::filesystem::path previous = std::filesystem::current_path();
    std::string savedPath = savePath;
    std::unique_ptr<LogisticsData> owned;
    explicit ScenarioScope(const std::string& root, const std::string& mod = std::string(cr::carverMod)) {
        std::filesystem::current_path(root);
        mountMod(mod);
        std::strcpy(savePath, saveDir().c_str());   // this process's own folder: concurrent runs never overwrite each other's saves
        static GameSoundSystem* const sound = new GameSoundSystem;   // never init()ed, never destroyed: the front end only needs a non-null system
        soundSystem = sound;
        owned = std::make_unique<LogisticsData>();
        owned->init();
        H::current = owned.get();
    }
    ~ScenarioScope() {
        H::current = nullptr;
        owned.reset();
        LogisticsData::instance = nullptr;
        soundSystem = nullptr;
        std::error_code ignored;
        std::filesystem::remove_all(saveDir(), ignored);
        std::strcpy(savePath, savedPath.c_str());
        _putenv_s(activeModKey(), "");
        std::filesystem::current_path(previous);
    }
};

// Every case starts here: no install = the row cannot run (reported, never silently green in the scenario table: the table counts rows run).
#define SCENARIO_WORLD() \
    auto& w = world(); \
    if (!w.ready) { if (w.skipped) { MESSAGE(w.why); return; } FAIL(w.why); } \
    ScenarioScope scope(w.root); \
    LogisticsData& data = H::data(); \
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()))   /* every row starts from the wiped campaign */
// Item 1060: the same with no campaign mod mounted.
#define SCENARIO_WORLD_NO_MOD() \
    auto& w = world(); \
    if (!w.ready) { if (w.skipped) { MESSAGE(w.why); return; } FAIL(w.why); } \
    ScenarioScope scope(w.root, ""); \
    LogisticsData& data = H::data(); \
    REQUIRE(PlayerFrontEnd::activeModId().empty()); \
    (void)cr::packMaps(true);   /* the packs are read on a thread, relative to the cwd: done before a row leaves the install */ \
    REQUIRE(data.startNewCampaign(std::string(cr::stockCampaign).c_str()))

const mc2::rules::GameRules rules;

// The hub transactions as the window issues them. CAREER_SCENARIOS_R5_ADAPTER builds the same rows against the r5 tip (374c65dd0), where the
// window, not the adapter, saved after a success and ran the board-entry grant on a phase edge: the RED run of the scenario table.
#ifdef CAREER_SCENARIOS_R5_ADAPTER
bool g_lastSaveOk = true;
void windowSave(LogisticsData& data, const std::string& refusal) { if (refusal.empty()) g_lastSaveOk = data.autosaveCareerHub(); }
std::string hubSavePath(LogisticsData& data) {
    return data.career.saveName;
}
std::string startCompany(LogisticsData& data, cr::Order order, const char* name = "Scenario Company") {
    auto why = data.startCareer(name, rules, order); windowSave(data, why); return why;
}
std::string acceptContract(LogisticsData& data, const cr::Contract& offer) {
    std::string why = data.career.accept(offer) ? std::string() : std::string("this contract can no longer be picked");
    windowSave(data, why); return why;
}
std::string cancelContract(LogisticsData& data) { auto why = data.cancelCareerContract(); windowSave(data, why); return why; }
std::string settleContract(LogisticsData& data) { auto why = data.settleCareer(); windowSave(data, why); return why; }
std::string travel(LogisticsData& data, const char* to) { auto why = data.travelCareer(to); windowSave(data, why); return why; }
std::string sellMech(LogisticsData& data, const std::string& name) { auto why = data.sellCareerMech(name); windowSave(data, why); return why; }
bool saveFailed(LogisticsData&) { return !g_lastSaveOk; }
bool boardEntry(LogisticsData& data) {   // the window's boardSeen latch: the grant runs when the phase changed since the last board frame
    static cr::Phase boardSeen = cr::Phase::inactive;
    if (data.career.phase != cr::Phase::board && data.career.phase != cr::Phase::settled) { boardSeen = cr::Phase::inactive; return true; }
    if (boardSeen == data.career.phase) return cr::rosterDeployable(data.careerRoster());
    boardSeen = data.career.phase;
    return data.ensureCareerRoster();
}
#else
std::string hubSavePath(LogisticsData& data) { return data.hubSavePath(); }
std::string startCompany(LogisticsData& data, cr::Order order, const char* name = "Scenario Company") { return data.startCareer(name, rules, order); }
std::string acceptContract(LogisticsData& data, const cr::Contract& offer) { return data.acceptCareerContract(offer); }
std::string cancelContract(LogisticsData& data) { return data.cancelCareerContract(); }
std::string settleContract(LogisticsData& data) { return data.settleCareer(); }
std::string travel(LogisticsData& data, const char* to) { return data.travelCareer(to); }
std::string sellMech(LogisticsData& data, const std::string& name) { return data.sellCareerMech(name); }
bool saveFailed(LogisticsData& data) { return data.hubSaveFailed; }
bool boardEntry(LogisticsData& data) { return data.careerBoardEntry(); }
#endif

// The staged hub save file the adapter wrote last.
std::string saveFile(LogisticsData& data) {
    FullPathFileName path;
    const std::string stem = hubSavePath(data);
    path.init(savePath, stem.c_str(), ".fit");
    return std::string(path);
}

cr::Contract firstOffer(LogisticsData& data) {
    const auto offers = data.careerOffers();
    REQUIRE_FALSE(offers.empty());
    return offers.front();
}

// quit -> load: nothing of the running session survives, the save file does.
void quitAndLoad(LogisticsData& data) {
    const std::string file = saveFile(data);
    REQUIRE(std::filesystem::exists(file));
    REQUIRE(data.startNewCampaign(std::string(PlayerFrontEnd::activeModId().empty() ? cr::stockCampaign : cr::carverCampaign).c_str()));   // the wipe a fresh process has
    REQUIRE(data.career.phase == cr::Phase::inactive);
    FitIniFile in;
    REQUIRE(in.open(file.c_str(), READ, 50, true) == NO_ERR);
    const auto loaded = data.load(in);
    in.close();
    REQUIRE(loaded.has_value());
}

// What logistics.cpp does at a mission end (log_RESULTS): the debrief, then the campaign's own completion on a win. setMissionCompleted needs a
// live mission (Team::home, the object manager) for the objectives' pay and the recovered survivors; the campaign step it takes first, and the
// only one a hub row depends on, is missionInfo->setMissionComplete(). The lance survives the mission (nobody is lost), so it stays in the inventory.
void missionEnd(LogisticsData& data, bool won) {
    data.careerDebrief(won);
    if (won) H::completeMission(data);
    data.careerDebriefSave();   // logistics.cpp saves after the completion step, the pay and the recovered survivors
}

// Pick the first offer, freeze it, launch it: phase deployed.
void deployFirstOffer(LogisticsData& data) {
    const auto offers = data.careerOffers();
    REQUIRE_FALSE(offers.empty());
    REQUIRE(acceptContract(data, offers.front()).empty());
    REQUIRE(data.career.phase == cr::Phase::ready);
    REQUIRE(data.launchCareerContract().empty());
    REQUIRE(data.career.phase == cr::Phase::deployed);
}
}

TEST_CASE("S01 campaign order: a fresh company's board offers the opening mission with an empty roster") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::campaign).empty());
    CHECK(data.career.phase == cr::Phase::board);
    CHECK(H::inventorySize() == 0);   // the opening mission quickstarts its authored units
    const auto offers = data.careerOffers();
    REQUIRE_FALSE(offers.empty());
    CHECK(offers.front().source.mission == cr::openingMission);
    CHECK(boardEntry(data));   // campaign order has nothing to grant
    CHECK(H::inventorySize() == 0);
}

TEST_CASE("S02 campaign order: the opening mission can be accepted, launched and left (cancel) with an empty roster") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::campaign).empty());
    const auto offers = data.careerOffers();
    REQUIRE_FALSE(offers.empty());
    REQUIRE(acceptContract(data, offers.front()).empty());
    REQUIRE(cancelContract(data).empty());
    CHECK(data.career.phase == cr::Phase::board);
    REQUIRE(acceptContract(data, firstOffer(data)).empty());
    CHECK(data.launchCareerContract().empty());
    CHECK(data.career.phase == cr::Phase::deployed);
    CHECK(data.getCurrentMission() == std::string(cr::openingMission));
}

TEST_CASE("S03 random order: a fresh company owns a deployable lance flown by living pilots of the stock list") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    const auto roster = data.careerRoster();
    CHECK(cr::rosterDeployable(roster));
    CHECK(H::inventorySize() >= 1);
    CHECK(H::inventorySize() <= cr::starterLanceSize);
    CHECK(H::seatedMechs() == H::inventorySize());   // every mech has its pilot
    CHECK(H::forceGroupSize() == H::inventorySize());   // and sits in the force group
    CHECK(H::deadSeated() == 0);
    CHECK(H::allHired());   // the pilots came from the company's own default pilots, not from the campaign's (empty) purchase file
}

TEST_CASE("S04 premise: the real opening purchase file lists no pilot and no mech") {
    SCENARIO_WORLD();
    (void)data;
    FitIniFile file;
    REQUIRE(file.open("data/missions/purchase_carver_pre.fit") == NO_ERR);
    char name[128];
    file.seekBlock("Pilots");
    CHECK(file.readIdString("Pilot0", name, 127) != NO_ERR);
    file.seekBlock("Mechs");
    CHECK(file.readIdString("Mech0", name, 127) != NO_ERR);
}

TEST_CASE("S05 random order: the board offers contracts and never the opening mission") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    const auto offers = data.careerOffers();
    CHECK_FALSE(offers.empty());
    for (const auto& offer : offers) CHECK(offer.source.mission != cr::openingMission);
}

TEST_CASE("S06 random order: a contract naming the opening mission is refused at accept and at launch") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    cr::Contract forged = firstOffer(data);
    forged.source = cr::qualifyMountedMission(data.careerGround(), cr::openingMission).source;
    forged.id = data.career.nextId;
    CHECK_FALSE(acceptContract(data, forged).empty());
    CHECK(data.career.phase == cr::Phase::board);
    // A restored frozen contract (a save from before the rule, or edited) never launches either.
    data.career.contract = forged;
    data.career.phase = cr::Phase::ready;
    CHECK_FALSE(data.launchCareerContract().empty());
    CHECK(data.career.phase == cr::Phase::ready);
}

TEST_CASE("S07 random order: repeated board visits never grow the inventory") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    const auto before = H::inventorySize();
    for (int visit = 0; visit < 500; ++visit) {
        CHECK(boardEntry(data));
        CHECK(boardEntry(data));
    }
    CHECK(H::inventorySize() == before);
    CHECK(H::seatedMechs() == before);
}

TEST_CASE("S08 random order: dead pilots are never seated; a company with none changes nothing and offers nothing") {
    SCENARIO_WORLD();
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    H::killPilots(10);
    REQUIRE(data.career.start("Dead Company", data.getCBills(), cr::Order::random));
    REQUIRE(boardEntry(data));
    CHECK(H::deadSeated() == 0);
    CHECK(H::inventorySize() >= 1);
    // Now nobody is alive at all.
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    H::killAllPilots();
    REQUIRE(data.career.start("Dead Company", data.getCBills(), cr::Order::random));
    for (int visit = 0; visit < 500; ++visit) CHECK_FALSE(boardEntry(data));
    CHECK(H::inventorySize() == 0);
    CHECK(data.careerOffers().empty());
}

TEST_CASE("S09 random order: a company that could not be granted is granted once the facts change, on any later board") {
    SCENARIO_WORLD();
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    REQUIRE(data.career.start("Late Company", data.getCBills(), cr::Order::random));
    H::hideAllVariants(true);   // nothing to build a lance from yet
    for (int visit = 0; visit < 200; ++visit) CHECK_FALSE(boardEntry(data));
    CHECK(H::inventorySize() == 0);
    H::hideAllVariants(false);  // a chassis became available (a purchase, a win)
    CHECK(boardEntry(data));   // retried because the facts changed, not because the phase did
    CHECK(H::inventorySize() >= 1);
    CHECK(cr::rosterDeployable(data.careerRoster()));
    // After the first win the board is the 'settled' board: the same check still runs there.
    data.career.phase = cr::Phase::settled;
    CHECK(boardEntry(data));
}

TEST_CASE("S10 random order: nothing is offered while the roster cannot deploy it") {
    SCENARIO_WORLD();
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    H::killAllPilots();
    REQUIRE(data.career.start("Empty Company", data.getCBills(), cr::Order::random));
    CHECK(data.careerOffers().empty());
}

TEST_CASE("S11 start -> quit -> load keeps the company and its starter lance (both orders)") {
    SCENARIO_WORLD();
    for (const auto order : {cr::Order::random, cr::Order::campaign}) {
        REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
        REQUIRE(startCompany(data, order, "Saved Company").empty());   // the start itself is the only save
        const auto roster = data.careerRoster();
        CHECK((order == cr::Order::campaign) == roster.mechs.empty());   // random: the starter lance is in the saved company; campaign: the authored opening supplies it
        quitAndLoad(data);
        CHECK(data.career.phase == cr::Phase::board);
        CHECK(data.career.company == "Saved Company");
        CHECK(data.career.order == order);
        CHECK(data.careerRoster().mechs == roster.mechs);
        CHECK(data.careerRoster().pilots == roster.pilots);
        CHECK(cr::loadReachesHub() == true);
    }
}

TEST_CASE("S12 accept -> quit -> load keeps the frozen contract; cancel -> quit -> load stays cancelled") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    const auto offer = firstOffer(data);
    REQUIRE(acceptContract(data, offer).empty());
    quitAndLoad(data);
    REQUIRE(data.career.phase == cr::Phase::ready);
    REQUIRE(data.career.contract.has_value());
    CHECK(data.career.contract->source.mission == offer.source.mission);
    CHECK(cancelContract(data).empty());
    quitAndLoad(data);
    CHECK(data.career.phase == cr::Phase::board);
    CHECK_FALSE(data.career.contract.has_value());
    CHECK(data.career.nextId == offer.id);   // the same board is offered again
}

TEST_CASE("S13 deployed -> debrief -> quit -> load reaches the hub in debrief and settles; the next contract works") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    deployFirstOffer(data);
    missionEnd(data, true);
    REQUIRE(data.career.phase == cr::Phase::debrief);
    REQUIRE(data.autosaveCareerHub());   // MissionResults::end writes this save
    quitAndLoad(data);
    CHECK(data.career.phase == cr::Phase::debrief);
    CHECK(cr::loadReachesHub());
    CHECK(settleContract(data).empty());
    CHECK(data.career.phase == cr::Phase::settled);
    quitAndLoad(data);   // settle saved itself
    CHECK(data.career.phase == cr::Phase::settled);
    CHECK_FALSE(data.career.completed.empty());
}

TEST_CASE("S14 settle -> contract -> settle: the company stays deployable and nothing is granted twice") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    for (int round = 0; round < 2; ++round) {
        deployFirstOffer(data);
        missionEnd(data, round == 0);   // a win, then a loss (a lost contract keeps the roster)
        REQUIRE(data.career.phase == cr::Phase::debrief);
        REQUIRE(settleContract(data).empty());
        CHECK(boardEntry(data));
        CHECK(cr::rosterDeployable(data.careerRoster()));
        CHECK_FALSE(data.careerOffers().empty());
    }
    CHECK(H::inventorySize() <= cr::starterLanceSize);
}

TEST_CASE("S15 hub transactions after a load save themselves: jump, settle and sale survive the next quit") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    quitAndLoad(data);   // a loaded career: lastMissionName is gone
    REQUIRE(data.getLastMission().empty());
    CHECK(travel(data, "glassmere").empty());
    CHECK_FALSE(saveFailed(data));
    quitAndLoad(data);
    CHECK(data.career.location == "glassmere");
    H::addSparePilotMech();
    const long before = data.getCBills();
    const auto spares = data.careerSpareMechs();
    REQUIRE_FALSE(spares.empty());
    CHECK(sellMech(data, spares.front()->getName()).empty());
    CHECK(data.getCBills() > before);
    const long after = data.getCBills();
    quitAndLoad(data);
    CHECK(data.getCBills() == after);
    CHECK(data.career.funds == after);
}

TEST_CASE("S16 save/load round trip at every phase reproduces the phase, the contract and the money") {
    SCENARIO_WORLD();
    for (const auto order : {cr::Order::random, cr::Order::campaign}) {
        REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
        REQUIRE(startCompany(data, order, "Phase Company").empty());
        auto roundTrip = [&](cr::Phase phase) {
            REQUIRE(data.autosaveCareerHub());
            const auto contract = data.career.contract;
            const long cbills = data.getCBills(), day = data.career.day;
            quitAndLoad(data);
            CHECK(data.career.phase == phase);
            CHECK(data.career.contract.has_value() == contract.has_value());
            if (contract) CHECK(data.career.contract->id == contract->id);
            CHECK(data.getCBills() == cbills);
            CHECK(data.career.day == day);
        };
        roundTrip(cr::Phase::board);
        REQUIRE(acceptContract(data, firstOffer(data)).empty());
        roundTrip(cr::Phase::ready);
        REQUIRE(data.launchCareerContract().empty());
        roundTrip(cr::Phase::deployed);
        missionEnd(data, true);
        roundTrip(cr::Phase::debrief);
        REQUIRE(settleContract(data).empty());
        roundTrip(cr::Phase::settled);
    }
}

TEST_CASE("S17 a failed hub save is reported, the transaction stands in memory") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    char saved[sizeof savePath];
    std::strcpy(saved, savePath);
    std::strcpy(savePath, "Q:/mc2-no-such-drive/saves/");
    const long before = data.getCBills();
    CHECK(travel(data, "glassmere").empty());
    CHECK(saveFailed(data));
    CHECK(data.career.location == "glassmere");
    CHECK(data.getCBills() <= before);
    std::strcpy(savePath, saved);
    CHECK(travel(data, "ember_quay").empty());
    CHECK_FALSE(saveFailed(data));
}

TEST_CASE("S18 a random launch keeps the roster and flies the owned force group") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    const auto before = data.careerRoster();
    deployFirstOffer(data);
    const auto after = data.careerRoster();
    CHECK(cr::rosterKept(before, after));
    CHECK(H::forceGroupSize() >= 1);
    CHECK(data.getCurrentMission() == data.career.contract->source.mission);
    CHECK(data.career.contract->source.mission != cr::openingMission);
}

TEST_CASE("S19 an active career keeps its window when the preview preference is off") {
    SCENARIO_WORLD();
    mc2::options::runtimePreferences().careerPreview = false;
    data.startNewCampaign(std::string(cr::carverCampaign).c_str());   // wipes the company: no career
    CHECK_FALSE(cr::previewEnabled());
    REQUIRE(startCompany(data, cr::Order::campaign).empty());
    CHECK(cr::previewEnabled());   // the settlement window of a saved career is never hidden
}

TEST_CASE("S20 a lost debrief is saved at the debrief itself: quit -> load shows the result before the first win and after a load") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    CHECK(data.getLastMission().empty());   // before the first win MissionResults::end has nothing to save under
    deployFirstOffer(data);
    missionEnd(data, false);   // no explicit save: the debrief transition saves
    REQUIRE(data.career.phase == cr::Phase::debrief);
    const long fees = data.career.result.fees;
    quitAndLoad(data);
    CHECK(data.career.phase == cr::Phase::debrief);
    CHECK_FALSE(data.career.result.won);
    CHECK(data.career.result.fees == fees);
    REQUIRE(settleContract(data).empty());
    CHECK(boardEntry(data));
    CHECK(data.getLastMission().empty());   // a loaded career has no last mission either
    deployFirstOffer(data);
    missionEnd(data, false);
    REQUIRE(data.career.phase == cr::Phase::debrief);
    quitAndLoad(data);
    CHECK(data.career.phase == cr::Phase::debrief);
    CHECK_FALSE(data.career.result.won);
}

TEST_CASE("S21 campaign order: a completed career never reoffers the mission it won, before or after a reload") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::campaign).empty());
    const auto has = [&](const char* mission) {
        const auto offers = data.careerOffers();
        return std::any_of(offers.begin(), offers.end(), [&](const cr::Contract& c) { return c.source.mission == mission; });
    };
    REQUIRE(has(cr::openingMission.data()));
    data.career.completed.push_back(std::string(cr::openingMission));
    CHECK_FALSE(has(cr::openingMission.data()));
    REQUIRE(data.autosaveCareerHub());
    quitAndLoad(data);
    CHECK_FALSE(data.career.completed.empty());
    CHECK_FALSE(has(cr::openingMission.data()));
}

TEST_CASE("S22 the won debrief is saved after the mission end's pay: quit -> load keeps the objective pay and the completion") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    deployFirstOffer(data);
    data.careerDebrief(true);
    H::completeMission(data);
    data.addCBills(7000);   // the objectives' pay setMissionCompleted adds after the debrief
    data.careerDebriefSave();
    REQUIRE(data.career.phase == cr::Phase::debrief);
    const int cbills = data.getCBills();
    quitAndLoad(data);
    CHECK(data.career.phase == cr::Phase::debrief);
    CHECK(data.getCBills() == cbills);   // the save is the settled mission end, not the instant of the debrief
    REQUIRE(settleContract(data).empty());
    CHECK(data.getCBills() >= cbills);
}

TEST_CASE("S23 a career at debrief is settled with the preview preference off: one predicate for the hub and the mission end") {
    SCENARIO_WORLD();
    mc2::options::runtimePreferences().careerPreview = false;
    data.startNewCampaign(std::string(cr::carverCampaign).c_str());
    CHECK_FALSE(cr::settleReachable());   // no company: stock campaign flow
    REQUIRE(startCompany(data, cr::Order::random).empty());
    deployFirstOffer(data);
    CHECK(cr::previewEnabled());
    CHECK(cr::settleReachable());         // logistics.cpp debriefs on this predicate
    missionEnd(data, false);
    CHECK(data.career.phase == cr::Phase::debrief);
}

// S24..S27 drive the window's own logic (code/career_preview.h: what the dialog shows, hides and does on each button) through the same
// calls code/career_dialog.cpp makes, so a hidden or missing button fails here, which the adapter rows above cannot show.
namespace {
// What CareerDialog::refresh() computes.
struct Window { std::string primary, cancel, order; };
// START as the main menu answers it: the window asks, the menu starts the company on what is mounted (the layer switch is the menu's own).
std::string pressStart(LogisticsData& data) {
    REQUIRE(cr::previewPrimary() == cr::Action::start);
    const std::string why = data.startCareer(std::string(cr::newCompany), rules, cr::previewOrder());
    cr::previewStarted(why);
    return why;
}
Window refreshWindow() {
    cr::previewEnter();
    Window w;
    w.primary = cr::previewPrimaryLabel();
    w.cancel = cr::previewCancelLabel();
    w.order = cr::previewOrderLabel();
    return w;
}
}

TEST_CASE("S24 dialog: a random company with no deployable mech but available pilots and variants is recovered when the window opens") {
    SCENARIO_WORLD();
    cr::previewNotice().clear();
    REQUIRE(data.career.start("Depleted Company", data.getCBills(), cr::Order::random));
    H::hideAllVariants(true);    // the company reaches the board with nothing to build a lance from ...
    CHECK_FALSE(boardEntry(data));
    H::hideAllVariants(false);   // ... then a chassis is available again: the grant is owed, nobody has asked for it yet
    REQUIRE_FALSE(cr::rosterDeployable(data.careerRoster()));
    CHECK(data.careerOffers().empty());   // the very state that hid PICK
    const Window win = refreshWindow();
    CHECK(cr::rosterDeployable(data.careerRoster()));   // board entry ran before the offers were worked out
    CHECK(win.primary == "PICK");                          // so the button the player needs is shown
    CHECK_FALSE(data.careerOffers().empty());
}

TEST_CASE("S25 dialog: the settings selector starts a campaign company or an ALL MAPS one, which never runs under a campaign mod") {
    SCENARIO_WORLD();
    cr::previewOrder() = cr::Order::campaign;
    REQUIRE(data.career.phase == cr::Phase::inactive);
    CHECK(refreshWindow().order == "ORDER: CAMPAIGN");
    CHECK(pressStart(data).empty());
    CHECK(data.career.order == cr::Order::campaign);   // the player-facing action carried the selection
    cr::previewOrderPress();
    CHECK(cr::previewOrder() == cr::Order::campaign);  // a press with a company changes no order
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    cr::previewOrderPress();
    CHECK(refreshWindow().order == "ORDER: ALL MAPS");
    CHECK_FALSE(pressStart(data).empty());             // this world has the Carver V mod mounted: only the menu can take it down
    CHECK(data.career.phase == cr::Phase::inactive);
    CHECK_FALSE(cr::previewNotice().empty());
    cr::previewOrder() = cr::Order::campaign;
}

TEST_CASE("S26 dialog: a frozen contract whose launch is refused is dropped by CANCEL and the board is offered again") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::random).empty());
    CHECK(refreshWindow().cancel.empty());            // nothing frozen yet: no CANCEL
    REQUIRE(acceptContract(data, firstOffer(data)).empty());
    CHECK(refreshWindow().cancel == "CANCEL");
    // the frozen contract names the opening mission, which a random company never launches: LAUNCH is refused for good
    data.career.contract->source.mission = std::string(cr::openingMission);
    CHECK(cr::previewPrimary() == cr::Action::none);
    CHECK(data.career.phase == cr::Phase::ready);
    CHECK_FALSE(cr::previewNotice().empty());
    cr::previewCancelPress();
    CHECK(data.career.phase == cr::Phase::board);
    CHECK_FALSE(data.career.contract.has_value());
    const Window win = refreshWindow();
    CHECK(win.cancel.empty());
    CHECK(win.primary == "PICK");
    quitAndLoad(data);                                // the cancel was saved
    CHECK(data.career.phase == cr::Phase::board);
}

TEST_CASE("S27 fresh process, preview off: a loaded active career reaches the hub window with its buttons") {
    SCENARIO_WORLD();
    mc2::options::runtimePreferences().careerPreview = false;
    REQUIRE(startCompany(data, cr::Order::random).empty());
    REQUIRE(acceptContract(data, firstOffer(data)).empty());
    quitAndLoad(data);                                // the wipe a fresh process has, then the load
    CHECK(cr::loadReachesHub());                      // mainmenu opens the dialog on this (openCareerHub), not only previewOpen
    CHECK(cr::previewEnabled());                      // the window is drawn with the preference off
    const Window win = refreshWindow();
    CHECK(win.primary == "LAUNCH");
    CHECK(win.cancel == "CANCEL");
}

TEST_CASE("S28 a running company's header shows its saved order, after a save and a load") {
    SCENARIO_WORLD();
    cr::previewOrder() = cr::Order::campaign;          // the selector's own state is not the company's
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    REQUIRE(startCompany(data, cr::Order::random, "Order Company").empty());
    CHECK(cr::previewLines()[1] == cr::previewDescription(cr::Order::random));
    if (const char* keep = std::getenv("CAREER_SCENARIO_KEEP_SAVE"))   // proof hook: the between-missions save the real-start proof (MC2_BOOT_LOAD_SAVE) loads
        std::filesystem::copy_file(saveFile(data), keep, std::filesystem::copy_options::overwrite_existing);
    quitAndLoad(data);
    REQUIRE(data.career.order == cr::Order::random);
    CHECK(cr::previewLines()[1] == cr::previewDescription(cr::Order::random));
    CHECK(cr::previewLines()[1] != cr::previewDescription(cr::Order::campaign));
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    REQUIRE(startCompany(data, cr::Order::campaign, "Campaign Company").empty());
    quitAndLoad(data);
    CHECK(cr::previewLines()[1] == cr::previewDescription(cr::Order::campaign));
}

// S29..S31: a campaign company keeps its board after the opening is won, whatever it lost; the next mission plays logistics (the stock mech bay).
namespace {
void winOpening(LogisticsData& data) {
    REQUIRE(startCompany(data, cr::Order::campaign).empty());
    deployFirstOffer(data);
    REQUIRE(data.getCurrentMission() == std::string(cr::openingMission));
    missionEnd(data, true);
    REQUIRE(settleContract(data).empty());
    REQUIRE(cr::hasWon(data.career, cr::openingMission));
}
void checkNextContractLaunches(LogisticsData& data) {
    cr::previewNotice().clear();
    const auto offers = data.careerOffers();
    REQUIRE_FALSE(offers.empty());
    CHECK(std::none_of(offers.begin(), offers.end(), [](const cr::Contract& c) { return c.source.mission == cr::openingMission; }));
    CHECK(refreshWindow().primary == "PICK");
    CHECK(cr::previewPrimary() == cr::Action::none);   // PICK freezes the contract
    REQUIRE(data.career.phase == cr::Phase::ready);
    CHECK(cr::previewPrimary() == cr::Action::launch);  // LAUNCH is not refused for want of mechs
    CHECK_FALSE(data.skipLogistics());                        // the mission opens the logistics screens, where a lance is bought
}
}

TEST_CASE("S29 campaign order: a company that won the opening and lost every mech is still offered its next contract") {
    SCENARIO_WORLD();
    winOpening(data);
    H::emptyInventory();
    REQUIRE(H::inventorySize() == 0);
    REQUIRE_FALSE(cr::rosterDeployable(data.careerRoster()));
    CHECK(boardEntry(data));   // campaign order grants nothing and does not block
    checkNextContractLaunches(data);
    CHECK(data.getCurrentMission() == std::string("acb_carver_02"));
    CHECK(data.skipPurchasing());   // stock parity: BUY is off for 02-04 (PlayPurchasing = FALSE), the stock campaign is no better off
}

TEST_CASE("S30 campaign order: a company that won the opening with mechs but no pilot who can fly is still offered its next contract") {
    SCENARIO_WORLD();
    winOpening(data);
    H::emptyInventory();
    H::addSparePilotMech();
    H::killAllPilots();
    REQUIRE(H::inventorySize() == 1);
    REQUIRE_FALSE(cr::rosterDeployable(data.careerRoster()));
    checkNextContractLaunches(data);
}

TEST_CASE("S31 campaign order: before the opening is won an empty roster is offered the opening only") {
    SCENARIO_WORLD();
    REQUIRE(startCompany(data, cr::Order::campaign).empty());
    const auto openingOnly = [&] {
        REQUIRE_FALSE(cr::rosterDeployable(data.careerRoster()));
        const auto offers = data.careerOffers();
        REQUIRE_FALSE(offers.empty());
        CHECK(std::all_of(offers.begin(), offers.end(), [](const cr::Contract& c) { return c.source.mission == cr::openingMission; }));
    };
    REQUIRE(H::inventorySize() == 0);   // no mech at all
    openingOnly();
    H::addSparePilotMech();             // a mech, but no pilot who can fly
    H::killAllPilots();
    openingOnly();
}

TEST_CASE("S32 campaign order: a save past the opening whose won list is empty (an older save) still offers the next contract to an empty roster") {
    SCENARIO_WORLD();
    winOpening(data);
    H::emptyInventory();
    data.career.completed.clear();   // the campaign moved on, the company's won list does not say so
    REQUIRE(data.autosaveCareerHub());
    quitAndLoad(data);
    REQUIRE(data.career.completed.empty());
    REQUIRE_FALSE(data.getMissionAvailable(std::string(cr::openingMission).c_str()));
    REQUIRE_FALSE(cr::rosterDeployable(data.careerRoster()));
    checkNextContractLaunches(data);
}

TEST_CASE("S33 campaign order: a company whose won list is empty finishes the campaign in-session: no offer, no PICK, the board is still drawn") {
    SCENARIO_WORLD();
    winOpening(data);
    data.career.completed.clear();   // an older save: the won list never named the opening
    for (int guard = 0; guard < 400 && !data.campaignOver(); ++guard) {   // win every remaining mission, no reload (the stage runs past the last group)
        const char* names[64];
        long count = 64;
        REQUIRE(data.getAvailableMissions(names, count) == 0);
        REQUIRE(count > 0);
        REQUIRE(data.setCurrentMission(names[0]).has_value());
        H::completeMission(data);
    }
    REQUIRE(data.campaignOver());
    H::emptyInventory();
    CHECK(data.careerOffers().empty());
    CHECK(std::string(refreshWindow().primary).empty());
}

// S34: a v1 career (no Completed list) saved after the last campaign mission has Group past the last group; load() clamps it, and the last mission
// must stay won.
namespace {
void finishCampaign(LogisticsData& data) {
    for (int guard = 0; guard < 400 && !data.campaignOver(); ++guard) {
        const char* names[64];
        long count = 64;
        REQUIRE(data.getAvailableMissions(names, count) == 0);
        REQUIRE(count > 0);
        REQUIRE(data.setCurrentMission(names[0]).has_value());
        H::completeMission(data);
    }
    REQUIRE(data.campaignOver());
}

// Save the company as an archive of version 1: no Completed list, no Order.
void saveAsV1(LogisticsData& data) {
    data.career.completed.clear();
    REQUIRE(data.autosaveCareerHub());
    const std::string file = saveFile(data);
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const auto block = text.find("[Career]");
    REQUIRE(block != std::string::npos);
    const auto version = text.find("l Version = 3", block);
    REQUIRE(version != std::string::npos);
    text[version + std::string("l Version = ").size()] = '1';
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}
}

TEST_CASE("S34 campaign order: a finished v1 career stays finished after a load, empty roster or full, and after a v2 save") {
    for (const bool full : {false, true}) {
        SCENARIO_WORLD();
        winOpening(data);
        finishCampaign(data);
        if (full) H::addSparePilotMech(); else H::emptyInventory();
        saveAsV1(data);
        quitAndLoad(data);
        REQUIRE(data.career.active());
        CHECK(data.career.completed.size() > 0);
        CHECK(data.careerOffers().empty());
        CHECK(std::string(refreshWindow().primary).empty());
        REQUIRE(data.autosaveCareerHub());   // now a v2 save with the list
        quitAndLoad(data);
        CHECK(data.careerOffers().empty());
        CHECK(std::string(refreshWindow().primary).empty());
    }
}

TEST_CASE("S34 campaign order: a v1 career one mission before the end still gets exactly one offer") {
    SCENARIO_WORLD();
    winOpening(data);
    const auto last = H::lastGroupMissions();
    REQUIRE_FALSE(last.empty());
    for (int guard = 0; guard < 400; ++guard) {
        const char* names[64];
        long count = 64;
        REQUIRE(data.getAvailableMissions(names, count) == 0);
        REQUIRE(count > 0);
        if (count == 1 && std::ranges::any_of(last, [&](const std::string& m) { return mc2::str::iequals(m, names[0]); })) break;
        REQUIRE(data.setCurrentMission(names[0]).has_value());
        H::completeMission(data);
    }
    H::addSparePilotMech();
    saveAsV1(data);
    quitAndLoad(data);
    CHECK(data.careerOffers().size() == 1);
}

TEST_CASE("S34 stock campaign: a save of a finished campaign without a career loads as before") {
    SCENARIO_WORLD();
    finishCampaign(data);
    std::filesystem::create_directories(savePath);
    const std::string file = std::string(savePath) + "s34_stock.fit";
    {
        FitIniFile out;
        REQUIRE(out.createWithCase(file.c_str()) == NO_ERR);
        REQUIRE(data.save(out) == NO_ERR);
        out.close();
    }
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    FitIniFile in;
    REQUIRE(in.open(file.c_str(), READ, 50, true) == NO_ERR);
    REQUIRE(data.load(in).has_value());
    in.close();
    std::filesystem::remove(file);
    CHECK_FALSE(data.career.active());
    CHECK(data.career.completed.empty());
    CHECK_FALSE(data.campaignOver());   // load() clamps the group, as on origin/main
}

TEST_CASE("1789 playthrough: a campaign save keeps its id and a legacy save gets a fresh one with its first after-mission save") {
    SCENARIO_WORLD();
    const std::string first = mc2::campaignPlaythrough;
    std::filesystem::create_directories(savePath);
    const std::string withId = std::string(savePath) + "s1789_with.fit", withoutId = std::string(savePath) + "s1789_without.fit";
    const auto write = [&](const std::string& file) {
        FitIniFile out;
        REQUIRE(out.createWithCase(file.c_str()) == NO_ERR);
        REQUIRE(data.save(out) == NO_ERR);
        out.close();
    };
    const auto read = [&](const std::string& file) {
        FitIniFile in;
        REQUIRE(in.open(file.c_str(), READ, 50, true) == NO_ERR);
        REQUIRE(data.load(in).has_value());
        in.close();
    };
    write(withId);
    mc2::campaignPlaythrough.clear();   // as a build from before the key wrote it
    write(withoutId);

    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    const std::string second = mc2::campaignPlaythrough;
    CHECK(second != first);   // a second start is its own playthrough
    read(withId);
    CHECK(mc2::campaignPlaythrough == first);
    REQUIRE(data.startNewCampaign(std::string(cr::carverCampaign).c_str()));
    REQUIRE_FALSE(mc2::campaignPlaythrough.empty());
    const auto previous = mc2::campaignPlaythrough;
    read(withoutId);
    CHECK(mc2::campaignPlaythrough.empty());   // loading alone adds nothing to the next save
    const auto fresh = mc2::playthroughForAutosave();
    CHECK_FALSE(fresh.empty());
    CHECK(fresh != previous);
    CHECK(fresh != first);
    CHECK(mc2::playthroughForAutosave() == fresh);
    std::filesystem::remove(withId);
    std::filesystem::remove(withoutId);
}

TEST_CASE("S35 random order: hidden foot infantry is no unit, no spare mech and no sale; a company holding only it still gets the starter lance, and it stays in the save") {
    SCENARIO_WORLD();
    LogisticsVariant* infantry = H::hiddenFoot();
    if (!infantry) { FAIL("the install holds no foot infantry the Carver V campaign leaves hidden"); }
    data.addMechToInventory(infantry, nullptr, 0);
    H::stockpile(infantry->getName());
    auto elemental = H::hiddenMechFoot();   // the same on a mech chassis: not a vehicle unit, hidden by footHidden alone
    if (!elemental.variant) { FAIL("the install holds no mech chassis the Carver V campaign does not sell"); }
    REQUIRE(data.footHidden(elemental.variant));
    data.addMechToInventory(elemental.variant, nullptr, 0);
    REQUIRE(H::hiddenInInventory() == 2);
    REQUIRE(data.career.start("Hidden Company", data.getCBills(), cr::Order::random));
    data.career.phase = cr::Phase::board;
    CHECK(data.careerRoster().mechs.empty());   // not listed
    CHECK_FALSE(cr::rosterDeployable(data.careerRoster()));
    CHECK(data.careerSpareMechs().empty());   // not offered for sale as a mech
    CHECK(data.careerVehicleSales().empty());   // nor as a stockpiled vehicle
    REQUIRE(boardEntry(data));   // the starter lance is granted
    CHECK(cr::rosterDeployable(data.careerRoster()));
    CHECK(H::inventorySize() >= 2);
    CHECK(H::hiddenInInventory() == 2);   // the hidden units and their stock stay as they were
    CHECK(H::stockpiled() == 1);
}

TEST_CASE("S36 random order: the starter lance never grants an available variant that is hidden foot infantry") {
    SCENARIO_WORLD();
    H::hideAllVariants(true);
    auto elemental = H::availableMechFoot();   // a foot unit on a mech chassis the campaign does not sell, available through an unlock at mission 1, like an MCO Elemental
    if (!elemental.variant) { FAIL("the install holds no mech chassis the Carver V campaign does not sell and can offer"); }
    LogisticsVariant* plain = H::otherMech(elemental.variant);
    if (!plain) { FAIL("the install holds no other mech variant"); }
    plain->setAvailable(true);
    REQUIRE(elemental.variant->isAvailable());
    REQUIRE(data.footHidden(elemental.variant));
    REQUIRE(data.career.start("Elemental Company", data.getCBills(), cr::Order::random));
    data.career.phase = cr::Phase::board;
    REQUIRE(boardEntry(data));
    CHECK(H::hiddenInInventory() == 0);   // the lance holds no hidden unit
    CHECK(cr::rosterDeployable(data.careerRoster()));
}

TEST_CASE("solo: a Purchase All catalog rebuild keeps the second map and its rules") {
    SCENARIO_WORLD_NO_MOD();
    mc2::rules::GameRules solo;
    data.setSingleMission("mc2_01", &solo);
    H::omitCompatChassis();
    const auto generation = data.catalogGeneration();
    solo.mods = "@purchase-all";
    data.setSingleMission("mc2_02", &solo);
    REQUIRE(data.catalogGeneration() != generation);
    CHECK(data.startedAsSolo());
    CHECK(data.getCurrentMission() == "mc2_02");
    CHECK(data.rules().mods == solo.mods);
}

TEST_CASE("campaign: a fresh roster inherits no paid pilots") {
    SCENARIO_WORLD_NO_MOD();
    data.hiredPilots.insert("previous_hire");
    REQUIRE(data.startNewCampaign(std::string(cr::stockCampaign).c_str()));
    CHECK_FALSE(data.hiredPilots.contains("previous_hire"));
}

// Item 1060. S37..S40 play with no campaign mod mounted; S43 is what START reads before it switches layers.
namespace {
// Save, quit, load: the phase, the money, the contract and the roster are what they were.
void reloadSame(LogisticsData& data, cr::Phase phase) {
    CAPTURE(static_cast<long>(phase));
    REQUIRE(data.career.phase == phase);
    REQUIRE(data.autosaveCareerHub());
    const long cbills = data.getCBills();
    const auto roster = data.careerRoster();
    const auto contract = data.career.contract;
    quitAndLoad(data);
    CHECK(data.career.phase == phase);
    CHECK(data.getCBills() == cbills);
    CHECK(data.careerRoster().mechs == roster.mechs);
    CHECK(data.careerRoster().pilots == roster.pilots);
    REQUIRE(data.career.contract.has_value() == contract.has_value());
    if (contract) CHECK(data.career.contract->source.mission == contract->source.mission);
}
}

TEST_CASE("ALL MAPS: PICK cannot substitute another offer with the same contract id") {
    SCENARIO_WORLD_NO_MOD();
    REQUIRE(startCompany(data, cr::Order::allMaps, "Board Company").empty());
    cr::previewOffer() = 0;
    cr::previewLines();
    REQUIRE_FALSE(cr::displayedOffer.source.mission.empty());
    cr::displayedOffer.source.mission += "_old";
    cr::previewPrimary();
    CHECK(data.career.phase == cr::Phase::board);
}

TEST_CASE("S37 no mod, ALL MAPS: a company starts, wins a map, loses a map and keeps roster and money through a save and load in every phase") {
    SCENARIO_WORLD_NO_MOD();
    REQUIRE(startCompany(data, cr::Order::allMaps, "Stock Company").empty());
    CHECK(data.isHomeCampaign());
    CHECK(cr::rosterDeployable(data.careerRoster()));
    CHECK(cr::baseMaps().listed.size() >= 24);
    CHECK(data.careerOffers().size() == static_cast<std::size_t>(cr::offersPerBoard));
    reloadSame(data, cr::Phase::board);
    CHECK(data.isHomeCampaign());
    const auto offer = firstOffer(data);
    REQUIRE(acceptContract(data, offer).empty());
    reloadSame(data, cr::Phase::ready);
    const auto roster = data.careerRoster();
    const long before = data.getCBills();
    REQUIRE(data.launchCareerContract().empty());
    CHECK(data.getCurrentMission() == offer.source.mission);
    CHECK(data.careerRoster().mechs == roster.mechs);
    CHECK(data.getCBills() == before);                 // the map's own stipend is not paid at launch
    reloadSame(data, cr::Phase::deployed);
    CHECK(data.getCurrentMission() == offer.source.mission);
    missionEnd(data, true);
    reloadSame(data, cr::Phase::debrief);
    REQUIRE(settleContract(data).empty());
    CHECK(data.getCBills() == before + offer.source.payout);
    CHECK(data.career.completed == std::vector<std::string>{offer.source.mission});
    reloadSame(data, cr::Phase::settled);
    for (const auto& next : data.careerOffers()) CHECK(next.source.mission != offer.source.mission);
    deployFirstOffer(data);
    const long unpaid = data.getCBills();
    missionEnd(data, false);
    reloadSame(data, cr::Phase::debrief);
    REQUIRE(settleContract(data).empty());
    CHECK(data.getCBills() == unpaid);
    CHECK(data.career.completed.size() == 1);
    CHECK(cr::rosterDeployable(data.careerRoster()));
}

// S41, S42: a contract on the map of a pack that is not mounted; the install's pack is Carver V. The host does what code/mainmenu.cpp does.
namespace {
cr::TripHost tripHost(LogisticsData& data, bool loads = true) {
    return {[&data](const PlayerFrontEnd::ModLayers& layers) { mountMod(layers.mod); data.reloadForModLayers(); },
            [&data, loads](FitIniFile& file) {
                if (!loads) return false;
                mountMod("");
                data.reloadForModLayers();
                return data.load(file).has_value();
            }};
}
cr::Contract packOffer(LogisticsData& data) {
    cr::Contract offer = firstOffer(data);
    for (const auto& map : cr::packMaps(true).listed) {
        offer.source = cr::qualifyPackMap(map.pack, map.mission).source;
        offer.source.payout = 50000;
        if (offer.source.approved) return offer;
    }
    FAIL("no map of the scenario install's pack can be played alone");
    return offer;
}
std::string fileBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("S41 no mod, the map of a pack: the company stays in its save, comes back as it left and is paid once") {
    SCENARIO_WORLD_NO_MOD();
    REQUIRE(startCompany(data, cr::Order::allMaps, "Trip Company").empty());
    const auto offer = packOffer(data);
    REQUIRE(acceptContract(data, offer).empty());
    const auto roster = data.careerRoster();
    const std::string home = saveFile(data);
    const bool companyPurchaseAll = mc2::mods::selected(data.rules().mods, "@purchase-all");
    const auto optionsRules = prefs.gameRules;
    prefs.gameRules.mods = companyPurchaseAll ? "" : "@purchase-all";   // options.cfg disagrees with the company on Purchase All
    REQUIRE(cr::leaveHome(data, tripHost(data)).empty());
    prefs.gameRules = optionsRules;
    CHECK(mc2::mods::selected(mc2::rules::current().mods, "@purchase-all") == companyPurchaseAll);   // the trip's shop is built under the company's rules
    const std::string left = fileBytes(home);
    CHECK(PlayerFrontEnd::activeModId() == offer.source.mod);
    CHECK(data.isSingleMission());
    CHECK(data.getCurrentMission() == offer.source.mission);
    CHECK_FALSE(data.career.active());
    CHECK_FALSE(data.autosaveCareerHub());             // nothing can write the company's save now
    data.careerDebrief(true);
    REQUIRE(cr::noteEnd(data.careerTrip, PlayerFrontEnd::activeModId(), data.getCurrentMission(), true));
    CHECK(fileBytes(home) == left);
    CHECK_FALSE(cr::returnHome(data, tripHost(data)).empty());
    CHECK_FALSE(data.careerTrip.has_value());
    CHECK(PlayerFrontEnd::activeModId().empty());
    REQUIRE(data.career.phase == cr::Phase::debrief);
    CHECK(data.careerRoster().mechs == roster.mechs);
    CHECK(data.careerRoster().pilots == roster.pilots);
    CHECK(data.getCBills() == roster.cbills);
    reloadSame(data, cr::Phase::debrief);
    REQUIRE(settleContract(data).empty());
    CHECK(data.getCBills() == roster.cbills + offer.source.payout);
    CHECK(data.career.completed == std::vector<std::string>{offer.source.mod + "/" + offer.source.mission});
}

TEST_CASE("S42 no mod, the map of a pack: a refused launch, a save that does not load and a mission left early never cost the company") {
    SCENARIO_WORLD_NO_MOD();
    REQUIRE(startCompany(data, cr::Order::allMaps, "Stay Company").empty());
    auto offer = packOffer(data);
    const std::string print = offer.source.fingerprint;
    offer.source.fingerprint = "cv1-changed";          // the pack was updated after PICK
    REQUIRE(acceptContract(data, offer).empty());
    CHECK_FALSE(cr::leaveHome(data, tripHost(data)).empty());
    CHECK(data.career.phase == cr::Phase::ready);
    CHECK(PlayerFrontEnd::activeModId().empty());
    REQUIRE(cancelContract(data).empty());
    offer.source.fingerprint = print;
    REQUIRE(acceptContract(data, offer).empty());
    const auto roster = data.careerRoster();
    REQUIRE(cr::leaveHome(data, tripHost(data)).empty());
    CHECK_FALSE(cr::returnHome(data, tripHost(data, false)).empty());
    REQUIRE(data.careerTrip.has_value());              // the trip is kept, and no empty company took its place
    CHECK(data.careerTrip->failed);
    CHECK_FALSE(data.career.active());
    CHECK_FALSE(cr::returnHome(data, tripHost(data)).empty());
    CHECK_FALSE(data.careerTrip.has_value());
    CHECK(data.career.phase == cr::Phase::ready);      // left before its end: nothing booked
    CHECK(data.careerRoster().mechs == roster.mechs);
    CHECK(data.getCBills() == roster.cbills);
    REQUIRE(cr::leaveHome(data, tripHost(data)).empty());
    mountMod("");
    data.reloadForModLayers();
    REQUIRE(data.startNewCampaign(std::string(cr::stockCampaign).c_str()));
    CHECK_FALSE(data.careerTrip.has_value());          // the player started something else
}

TEST_CASE("S44 no mod, ALL MAPS: a company that lost every mech is offered nothing until the board entry grants a lance, then three maps") {
    SCENARIO_WORLD_NO_MOD();
    REQUIRE(startCompany(data, cr::Order::allMaps, "Broke Company").empty());
    H::emptyInventory();
    CHECK(data.careerOffers().empty());      // the read offers nothing it cannot deploy
    CHECK((boardEntry(data) && cr::rosterDeployable(data.careerRoster()) && !data.careerOffers().empty()));   // the board entry grants the lance
}
TEST_CASE("S45 no mod, ALL MAPS: a company whose only unit is a vehicle is still offered its maps") {
    SCENARIO_WORLD_NO_MOD();
    REQUIRE((startCompany(data, cr::Order::allMaps, "Tank Company").empty() && H::onlyAVehicle()));
    const auto offers = data.careerOffers();   // the weight limit has no mech to compare with: a map of the base game is on the board
    CHECK(std::any_of(offers.begin(), offers.end(), [](const cr::Contract& c) { return c.source.mod.empty(); }));
}
