#include "doctest.h"
#include "path_work.h"
#include "mission.h"
#include "mech.h"
#include "pilot_drive_core.h"
#include "movemgr.h"
#include "objtype.h"
#include "heap.h"
#include "mapdata.h"
#include "team.h"
#include "gvehicl.h"
#include "gate.h"
#include "weaponfx.h"
#include <algorithm>
#include "bldng.h"
#include "turret.h"
#include "quad.h"
#include "move_internal.h"
#include "mover_internal.h"
#include "comndr.h"
#include "objective.h"
#include "camera.h"
#include "afont.h"
#include "inifile.h"
#include "timing.h"
#include "packet.h"
#include "tacmap.h"
#include "Gates/gate_cold.h"
#include "GameOS/gameos/diagnostic_trace.h"
#include "gamesound.h"
#include "logisticsdata.h"
#include "paths.h"
#include "mc2video.h"
#include "mech3d.h"
#include "gosfx/gosfxheaders.hpp"
#include "Gates/preferences_legacy.h"
#include "multplyr.h"
#include "save_fix_section.h"
#include <chrono>
#include <fstream>
#include <thread>

#include <array>
#include <cstring>
#include <cmath>
#include <functional>
#include <memory>
#include <type_traits>
#include <vector>
#include <cstdlib>
#include <cstdio>
#include "platform_io.h"
#include <filesystem>

extern long LastMoveCalcErr;

TEST_CASE("CarbonSmoke/negative levels retain the normal effect start") {
    struct ProbeEffect : gosFX::Effect {
        int starts = 0;
        ProbeEffect() : Effect(DefaultData, nullptr, 0) {}
        void Start(ExecuteInfo*) override { ++starts; }
    };
    struct ProbeMech : Mech3DAppearance {
        void bind(gosFX::Effect* effect) { (void)smokeEffect.release(); smokeEffect.reset(effect); isSmoking = -1; }
        ~ProbeMech() { (void)smokeEffect.release(); }
        glm::vec3 getNodePosition(long) override { return {}; }
    };
    const bool previous = useNonWeaponEffects;
    const bool previousPresentation = simPresentationPass;
    useNonWeaponEffects = true;
    simPresentationPass = true; // startSmoking only starts effects in the presentation pass (10c86136e)
    {
        ProbeEffect effect;
        ProbeMech mech;
        mech.bind(&effect);
        mech.startSmoking(-2);
        CHECK(effect.starts == 1);
        mech.bind(nullptr);
        CHECK_NOTHROW(mech.startSmoking(-2));
    }
    useNonWeaponEffects = previous;
    simPresentationPass = previousPresentation;
}

struct ObjectiveObservationFixture {
    std::unique_ptr<aFont> previous = std::move(CObjective::s_markerFont);
    ObjectiveObservationFixture() { CObjective::s_markerFont = std::make_unique<aFont>(); }
    ~ObjectiveObservationFixture() { CObjective::s_markerFont = std::move(previous); }
};

TEST_CASE("Objective transition polling preserves the opposite outcome") {
    ObjectiveObservationFixture fixture;
    CObjective success(0), failure(0);
    success.IsActive(true);
    failure.IsActive(true);
    success.Status(OS_SUCCESSFUL);
    failure.Status(OS_FAILED);
    SUBCASE("success first") {
        CHECK_FALSE(failure.StatusChangedSuccess());
        CHECK(success.StatusChangedSuccess());
        CHECK(failure.StatusChangedFailed());
    }
    SUBCASE("failure first") {
        CHECK_FALSE(success.StatusChangedFailed());
        CHECK(failure.StatusChangedFailed());
        CHECK(success.StatusChangedSuccess());
    }
    CHECK_FALSE(success.StatusChangedSuccess());
    CHECK_FALSE(failure.StatusChangedFailed());
}

TEST_CASE("ObjectiveObservation/replay preserves causes; decoded frames emit once; stale movies and completed availability emit nothing") {
    struct CountedCondition : CObjectiveCondition {
        int& count;
        explicit CountedCondition(int& value) : CObjectiveCondition(0), count(value) {}
        condition_species_type Species() override { return ELAPSED_MISSION_TIME; }
        bool Save(FitIniFile*) override { return true; }
        objective_status_type Status() override { ++count; return OS_SUCCESSFUL; }
    };
    struct SinkAction : CObjectiveAction {
        bool movie;
        VideoObjectiveReceipt receipt;
        explicit SinkAction(bool value) : CObjectiveAction(0), movie(value) {
            observationOrdinal = movie ? 5 : 4;
            observationPayload = movie ? "\"briefing.bik\"" : "\"ready\"";
        }
        action_species_type Species() override { return movie ? PLAY_BIK : DISPLAY_TEXT_MESSAGE; }
        bool Init() override { return true; }
        bool Read(FitIniFile*) override { return true; }
        bool Save(FitIniFile*) override { return true; }
        int Execute() override {
            if (movie) { receipt.capture("./briefing.mp4"); }
            objectiveObservationSink(movie ? "movie" : "chat", movie ? "gui" : "stored",
                                     movie ? "boot_to_bay" : "accepted", movie ? "./briefing.bik" : "ready");
            return true;
        }
    };
    const std::string fitText =
        "FITini\r\n[Objectives Version]\r\nul Version = 3\r\n"
        "[Team0Objectives]\r\nul NumObjectives = 2\r\n"
        "[Team0BooleanFlags]\r\nst BooleanString0 = \"ready\"\r\nb BooleanValue0 = true\r\n"
        "[Team0Objective0]\r\nst Title = \"malformed\"\r\nb DisplayMarker = false\r\n"
        "[Team0Objective1]\r\nst Title = \"fixture\"\r\nb DisplayMarker = false\r\n"
        "b HiddenTrigger = true\r\nb ActivateOnFlag = true\r\nst ActivateFlagID = \"ready\"\r\n"
        "ul NumConditions = 0\r\nul NumActions = 4\r\n"
        "[Team0Objective1Action0]\r\nst ActionSpeciesString = \"PlayWAV\"\r\n"
        "[Team0Objective1Action1]\r\nst ActionSpeciesString = \"SetBooleanFlag\"\r\n"
        "st FlagID = \"signal\"\r\nb Value = true\r\n"
        "[Team0Objective1Action2]\r\nst ActionSpeciesString = \"PlayWAV\"\r\n"
        "st WAVFileName = \"unavailable.wav\"\r\n"
        "[Team0Objective1Action3]\r\nst ActionSpeciesString = \"MakeNewTechnologyAvailable\"\r\n"
        "st PurchaseFileName = \"mvh_scratch_objective_bonus.fit\"\r\nFITend\r\n";
    const std::string stem = "mvh_scratch_objective_observation";
    { std::ofstream fit(stem + ".fit", std::ios::binary); fit << fitText; REQUIRE(fit.good()); }
    { std::ofstream pak(stem + ".pak", std::ios::binary); pak << "controlled-pak"; REQUIRE(pak.good()); }
    { std::ofstream bonus("mvh_scratch_objective_bonus.fit", std::ios::binary);
      bonus << "FITini\r\n[Components]\r\n[Mechs]\r\n[Pilots]\r\nFITend\r\n"; REQUIRE(bonus.good()); }
    const auto scratch = std::filesystem::absolute(stem + "_logistics");
    std::filesystem::create_directories(scratch / "data/campaign");
    { std::ofstream campaign(scratch / "data/campaign/campaign.fit", std::ios::binary);
      campaign << "FITini\r\n[Campaign]\r\nst CampaignName = \"fixture\"\r\nl GroupCount = 1\r\nl CBills = 100\r\n"
                  "[Group0]\r\nl MissionCount = 1\r\nst Video = \"\"\r\n"
                  "[Group0Mission0]\r\nst FileName = \"mission\"\r\nst PurchaseFile = \"purchase\"\r\nFITend\r\n";
      REQUIRE(campaign.good()); }
    { std::ofstream missionFile(scratch / "mission.fit", std::ios::binary);
      missionFile << "FITini\r\n[MissionSettings]\r\nst MissionName = \"fixture\"\r\nst Blurb2 = \"fixture\"\r\nFITend\r\n";
      REQUIRE(missionFile.good()); }
    { std::ofstream purchase(scratch / "purchase.fit", std::ios::binary);
      purchase << "FITini\r\n[Components]\r\nb AllComponents = false\r\n[Mechs]\r\n[Pilots]\r\nFITend\r\n";
      REQUIRE(purchase.good()); }
    mc2::gate::ScopedOverride<"MC2_DIAG_TAGS"> tags("OBJECTIVES");
    const auto diagnostic = "debug_state/objective-observation-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".jsonl";
    mc2::gate::ScopedOverride<"MC2_DIAGNOSTIC_TRACE_FILE"> trace(diagnostic.c_str());
    mc2_diag::init("objective-observation", 0);
    REQUIRE(mc2_diag::tagEnabled("OBJECTIVES"));

    auto run = [&](bool enabled) {
        mc2::gate::ScopedOverride<"MC2_DIAG_TAGS"> mode(enabled ? "OBJECTIVES" : "none");
        auto* previousTeam = Team::teams[0];
        const auto previousTeamCount = Team::numTeams;
        const auto previousTurn = turn;
        turn = 40;
        struct Restore {
            Team* team;
            long count, frame;
            GameSoundSystem* sound;
            bool audio;
            LogisticsData* logistics;
            std::string path = missionPath;
            std::filesystem::path cwd = std::filesystem::current_path();
            ~Restore() {
                Team::teams[0] = team; Team::numTeams = count; turn = frame;
                soundSystem = sound; useSound = audio;
                LogisticsData::instance = logistics;
                std::strcpy(missionPath, path.c_str());
                std::filesystem::current_path(cwd);
            }
        } restore{previousTeam, previousTeamCount, previousTurn, soundSystem, useSound,
                  LogisticsData::instance};
        ObjectiveObservationFixture marker;
        GameSoundSystem controlledSound;
        soundSystem = &controlledSound;
        useSound = false;
        Team team;
        Team::teams[0] = &team;
        team.objectives.Alignment(0);
        LogisticsData::instance = nullptr;
        LogisticsData logistics;
        std::strcpy(missionPath, (scratch.generic_string() + "/").c_str());
        std::filesystem::current_path(scratch);
        logistics.initFast();
        std::filesystem::current_path(restore.cwd);
        FitIniFile file;
        REQUIRE(file.open((stem + ".fit").c_str()) == NO_ERR);
        REQUIRE(team.objectives.Read(&file));
        REQUIRE(team.objectives.Count() == 1);
        auto* objective = *team.objectives.begin();
        REQUIRE(objective->m_actionList.Count() == 3);
        CHECK((*objective->m_actionList.begin())->observationOrdinal == 1);
        objective->m_actionList.Append(new SinkAction(false));
        auto* movie = new SinkAction(true);
        objective->m_actionList.Append(movie);
        int evaluations = 0;
        objective->m_conditionList.Append(new CountedCondition(evaluations));
        CHECK_FALSE(objective->IsActive());
        objective->IsActive(true);
        CHECK(evaluations == 0);
        CHECK(team.objectives.Status() == OS_SUCCESSFUL);
        CHECK(team.objectives.Status() == OS_SUCCESSFUL);
        CHECK(evaluations == 1);
        CHECK(team.objectives.boolFlags.getElementValue("signal"));
        objective->Status(OS_UNDETERMINED);
        CHECK(objective->Status(team.objectives) == OS_SUCCESSFUL);
        CHECK(evaluations == 2);
        auto& observation = team.objectives.observation;
        CHECK(observation.sequence == (enabled ? 24 : 0));
        objective->ObserveCBills(100, 350);
        CHECK(movie->receipt.cause == (enabled ? 23 : 0));
        CHECK(movie->receipt.path.empty() == !enabled);
        VideoObjectiveReceipt unrelated;
        unrelated.capture("./unrelated.mp4");
        unrelated.decoded();
        auto stale = movie->receipt;
        stale.missionHash = "different-mission";
        stale.decoded();
        CHECK(observation.sequence == (enabled ? 25 : 0));
        movie->receipt.decoded();
        movie->receipt.decoded();
        CHECK(observation.sequence == (enabled ? 26 : 0));
        if (enabled) {
            observation.finalResult = 5;
            observation.Finish();
            CHECK(observation.sequence == 26);
            CHECK_FALSE(observation.completed);
            observation.settled = true;
            CHECK(logistics.updateAvailability() == 0);
            CHECK(observation.sequence == 29);
            CHECK(observation.completed);
            observation.Finish();
            CHECK(logistics.updateAvailability() == 0);
            CHECK(observation.sequence == 29);
        }
        file.close();
        return evaluations;
    };
    const int disabledEvaluations = run(false);
    CHECK(disabledEvaluations == run(true));
    mc2_diag::flush();
    std::ifstream input(diagnostic);
    std::vector<std::string> records;
    for (std::string line; std::getline(input, line);) {
        if (line.find("\"tag\":\"OBJECTIVES\"") == std::string::npos) { continue; }
        auto start = line.find("\"data\":");
        REQUIRE(start != std::string::npos);
        records.push_back(line.substr(start + 7, line.size() - start - 8));
    }
    // The sink boundary is controlled; the technology queue and availability pass are production code.
    struct Expected { const char* kind; const char* cause; const char* data; };
    const std::vector<Expected> expected = {
        {"activate", "null", R"({"team":0,"objective":1,"old":0,"new":1,"traversal":0,"source":"write"})"},
        {"resolve", "\"o1\"", R"({"team":0,"objective":1,"old":0,"new":1,"traversal":1,"source":"team"})"},
        {"dispatch", "\"o2\"", R"({"team":0,"objective":1,"list":"success","entry":1,"species":"SetBooleanFlag","payload":{"FlagID":"signal","Value":true},"result":1})"},
        {"sink", "\"o3\"", R"({"sink":"flag","stage":"written","result":"true","payload":"signal"})"},
        {"dispatch", "\"o2\"", R"({"team":0,"objective":1,"list":"success","entry":2,"species":"PlayWAV","payload":"unavailable.wav","result":1})"},
        {"sink", "\"o5\"", R"({"sink":"wav","stage":"resource_channel","result":"disabled","payload":{"requested":"./unavailable.wav","resource":"","channel":18,"resourceAccepted":false,"channelAssigned":false}})"},
        {"dispatch", "\"o2\"", R"({"team":0,"objective":1,"list":"success","entry":3,"species":"MakeNewTechnologyAvailable","payload":"mvh_scratch_objective_bonus.fit","result":1})"},
        {"sink", "\"o7\"", R"({"sink":"technology","stage":"queued","result":"accepted","payload":"mvh_scratch_objective_bonus.fit"})"},
        {"dispatch", "\"o2\"", R"({"team":0,"objective":1,"list":"success","entry":4,"species":"DisplayTextMessage","payload":"ready","result":1})"},
        {"sink", "\"o9\"", R"({"sink":"chat","stage":"stored","result":"accepted","payload":"ready"})"},
        {"dispatch", "\"o2\"", R"({"team":0,"objective":1,"list":"success","entry":5,"species":"PlayBIK","payload":"briefing.bik","result":1})"},
        {"sink", "\"o11\"", R"({"sink":"movie","stage":"gui","result":"boot_to_bay","payload":"./briefing.bik"})"},
        {"reset", "\"o2\"", R"({"team":0,"objective":1,"old":1,"new":0,"traversal":0,"source":"write"})"},
        {"resolve", "\"o13\"", R"({"team":0,"objective":1,"old":0,"new":1,"traversal":3,"source":"context"})"},
        {"dispatch", "\"o14\"", R"({"team":0,"objective":1,"list":"success","entry":1,"species":"SetBooleanFlag","payload":{"FlagID":"signal","Value":true},"result":1})"},
        {"sink", "\"o15\"", R"({"sink":"flag","stage":"written","result":"true","payload":"signal"})"},
        {"dispatch", "\"o14\"", R"({"team":0,"objective":1,"list":"success","entry":2,"species":"PlayWAV","payload":"unavailable.wav","result":1})"},
        {"sink", "\"o17\"", R"({"sink":"wav","stage":"resource_channel","result":"disabled","payload":{"requested":"./unavailable.wav","resource":"","channel":18,"resourceAccepted":false,"channelAssigned":false}})"},
        {"dispatch", "\"o14\"", R"({"team":0,"objective":1,"list":"success","entry":3,"species":"MakeNewTechnologyAvailable","payload":"mvh_scratch_objective_bonus.fit","result":1})"},
        {"sink", "\"o19\"", R"({"sink":"technology","stage":"queued","result":"accepted","payload":"mvh_scratch_objective_bonus.fit"})"},
        {"dispatch", "\"o14\"", R"({"team":0,"objective":1,"list":"success","entry":4,"species":"DisplayTextMessage","payload":"ready","result":1})"},
        {"sink", "\"o21\"", R"({"sink":"chat","stage":"stored","result":"accepted","payload":"ready"})"},
        {"dispatch", "\"o14\"", R"({"team":0,"objective":1,"list":"success","entry":5,"species":"PlayBIK","payload":"briefing.bik","result":1})"},
        {"sink", "\"o23\"", R"({"sink":"movie","stage":"gui","result":"boot_to_bay","payload":"./briefing.bik"})"},
        {"resolve", "\"o14\"", R"({"scope":"cbills","team":0,"objective":1,"old":100,"new":350})"},
        {"sink", "\"o23\"", R"({"sink":"movie","stage":"decoded_frame","result":"accepted","payload":"./briefing.mp4"})"},
        {"sink", "\"o7\"", R"({"sink":"technology","stage":"purchase_file","result":"opened","payload":"mvh_scratch_objective_bonus.fit"})"},
        {"sink", "\"o19\"", R"({"sink":"technology","stage":"purchase_file","result":"opened","payload":"mvh_scratch_objective_bonus.fit"})"},
        {"complete", "null", R"({"count":28,"result":5})"},
    };
    REQUIRE(records.size() == expected.size());
    std::ofstream extracted(stem + ".trace", std::ios::binary);
    for (size_t i = 0; i < records.size(); ++i) {
        const auto number = std::to_string(i + 1);
        const std::string record = "{\"mission\":\"67b93cd668baabf9c46c9eca87f8acc510346e5910b7361b1e08f2237f32346d\",\"seq\":" + number +
            ",\"id\":\"o" + number + "\",\"frame\":40,\"time\":0,\"kind\":\"" + expected[i].kind +
            "\",\"cause\":" + expected[i].cause + ",\"data\":" + expected[i].data + "}";
        CHECK(records[i] == record);
        extracted << "OBJECTIVES/1 " << records[i] << '\n';
    }
    CHECK(extracted.good());
}


namespace {
// Bare pose for the gate fixtures: Mover::setPosition needs the trigger-area manager, which this world does not build.
template <class T> void place972(T& obj, glm::vec3 p) { static_cast<GameObject&>(obj).GameObject::setPosition(p, false); }
struct SavedGlobals {
    std::vector<std::function<void()>> restorers;
    template<class T> void keep(T& value) {
        if constexpr (std::is_array_v<T>) {
            static_assert(std::is_trivially_copyable_v<T>);
            std::array<std::byte, sizeof(T)> bytes;
            std::memcpy(bytes.data(), &value, sizeof(T));
            restorers.emplace_back([slot = &value, bytes] { std::memcpy(slot, bytes.data(), bytes.size()); });
        } else {
            restorers.emplace_back([slot = &value, copy = value] { *slot = copy; });
        }
    }
    ~SavedGlobals() {
        for (auto it = restorers.rbegin(); it != restorers.rend(); ++it) (*it)();
    }
};

// CPU height samples suffice for pathing; texture transitions require a renderer.
struct FlatMesh : MapData {
    std::vector<PostcompVertex> vertices{60 * 60};
    FlatMesh() { blocks = vertices.data(); }
    ~FlatMesh() {
        if (Terrain::mapData == this) Terrain::mapData = nullptr;
        blocks = nullptr;
    }
};
struct Watches : GameObjectManager {
    GameObject* entries[4]{};
    Watches() { watchList = entries; nextWatchID = 4; collisionSystem = nullptr; moverLineOfSightTable = nullptr; }
    // Room for watch IDs to be handed out; give it back before the list goes away.
    void widen(GameObject** list, long mechs) { watchList = list; maxMechs = mechs; }
    void narrow() { watchList = entries; maxMechs = 0; nextWatchID = 4; }
};
struct MovingMech : BattleMech {
    void detachPilot() { pilot = nullptr; }
    void dropWatchID() { watchID = 0; }
    void attach(MechWarrior& warrior) {
        pilot = &warrior;
        watchID = 1;
        setExists(true);
        maxMoveSpeed = 10.0f;
        moveLevel = 0;
        pathLocks = false;
        commanderId = 7;
        teamId = 0;
    }
    void nextSegment() { char throttle = -1; long gesture = -1; setNextMovePath(throttle, gesture); }
};
struct MovingPilot : MechWarrior {
    void deferTactics() { movementUpdate = scenarioTime + 1000.0f; }
    void attackGround(const glm::vec3& point) {
        clearMoveOrders();
        curTacOrder.init(ORDER_ORIGIN_PLAYER, TACTICAL_ORDER_ATTACK_POINT);
        curTacOrder.attackParams.method = ATTACKMETHOD_RANGED;
        curTacOrder.attackParams.pursue = true;
        curTacOrder.attackParams.tactic = TACTIC_STOP_AND_FIRE;
        curTacOrder.moveParams.keepMoving = false;
        setAttackTargetPoint(point);
        weaponsStatusResult = 0;
        weaponsStatus[0] = WEAPON_STATUS_NOT_READY;
        movementUpdate = scenarioTime;
    }

    void activate() {
        teamId = 0;
        brainUpdate = combatUpdate = movementUpdate = scenarioTime + 1000.0f;
        useGoalPlan = false;
        status = WARRIOR_STATUS_NORMAL;
    }
    void finishGlobalPath() { moveOrders.curGlobalStep = moveOrders.numGlobalSteps - 1; }
    bool generalReceived() const { return newTacOrderReceived[ORDERSTATE_GENERAL]; }
};

struct MovementWorld {
    SavedGlobals saved;
    std::unique_ptr<Terrain> terrain;
    std::unique_ptr<FlatMesh> mesh;
    std::unique_ptr<MissionMap> cells;
    std::unique_ptr<GlobalMap> areas;
    std::unique_ptr<TriggerAreaManager> triggers;
    std::unique_ptr<Watches> objects;
    std::unique_ptr<MovingPilot> pilot;
    std::unique_ptr<MovingMech> mech;
    std::unique_ptr<MovePathManager> queue;

    MovementWorld() {
        REQUIRE(Terrain::terrainTextures == nullptr);
        REQUIRE(Terrain::terrainTextures2 == nullptr);
        REQUIRE(Terrain::objBlockInfo == nullptr);
        saved.keep(land);
        saved.keep(GameMap); saved.keep(GlobalMoveMap); saved.keep(PathFindMap);
        saved.keep(PathManager); saved.keep(ObjectManager);
        saved.keep(Mover::triggerAreaMgr);
        saved.keep(GameObject::initialize); saved.keep(Mover::holdFireIconHandle);
        saved.keep(Mover::numMovers); saved.keep(MechWarrior::numWarriors);
        saved.keep(MechWarrior::warriorList);
        saved.keep(Team::numTeams); saved.keep(Commander::numCommanders);
        saved.keep(scenarioTime); saved.keep(SimpleMovePathRange);
        saved.keep(MovePathManager::numPaths); saved.keep(MovePathManager::peakPaths);
        saved.keep(MovePathManager::sourceTally);
        saved.keep(GlobalMap::log); saved.keep(GlobalMap::logEnabled);
        saved.keep(GlobalMap::minRow); saved.keep(GlobalMap::maxRow);
        saved.keep(GlobalMap::minCol); saved.keep(GlobalMap::maxCol);
        saved.keep(Terrain::mapData);
        saved.keep(Terrain::realVerticesMapSide); saved.keep(Terrain::halfVerticesMapSide);
        saved.keep(Terrain::blocksMapSide); saved.keep(Terrain::visibleVerticesPerSide);
        saved.keep(Terrain::worldUnitsMapSide); saved.keep(Terrain::mapTopLeft3d);
        saved.keep(Terrain::recalcLight); saved.keep(Terrain::recalcShadows);
        saved.keep(Terrain::numObjBlocks);
        saved.keep(Terrain::objBlockInfo);
        saved.keep(TerrainQuad::rainLightLevel); saved.keep(TerrainQuad::lighteningLevel);
        saved.keep(TerrainQuad::mineTextureHandle); saved.keep(TerrainQuad::blownTextureHandle);
        saved.keep(Terrain::tileRowToWorldCoord); saved.keep(Terrain::tileColToWorldCoord);
        saved.keep(Terrain::cellRowToWorldCoord); saved.keep(Terrain::cellColToWorldCoord);
        saved.keep(Terrain::cellToWorldCoord);
        saved.keep(MapData::shallowDepth); saved.keep(MapData::waterDepth);
        saved.keep(MapData::alphaDepth); saved.keep(MapData::WaterTXMData);
        saved.keep(cellShiftDistance); saved.keep(tileMulMAPCELL_DIM);
        saved.keep(VerticesMapSideDivTwo); saved.keep(MetersMapSideDivTwo);
        saved.keep(MapCellDiagonal); saved.keep(HalfMapCell);
        saved.keep(ClearBridgeTiles);
        saved.keep(DebugMovePathType); saved.keep(RamObjectWID); saved.keep(LastMoveCalcErr);
        saved.keep(goalMap); saved.keep(goalMapRowStart); saved.keep(goalMapRowCol);
        GameObject::initialize = true;
        Mover::holdFireIconHandle = 1;
        scenarioTime = 1.0f;
        terrain = std::make_unique<Terrain>();
        land = terrain.get();
        Terrain::realVerticesMapSide = 60;
        Terrain::halfVerticesMapSide = 30;
        Terrain::blocksMapSide = 3;
        Terrain::worldUnitsMapSide = 60 * Terrain::worldUnitsPerVertex;
        Terrain::mapTopLeft3d = glm::vec3(-Terrain::worldUnitsMapSide / 2, Terrain::worldUnitsMapSide / 2, 0);
        Terrain::tileRowToWorldCoord = Terrain::tileColToWorldCoord = nullptr;
        Terrain::cellRowToWorldCoord = Terrain::cellColToWorldCoord = Terrain::cellToWorldCoord = nullptr;
        terrain->initMapCellArrays();
        mesh = std::make_unique<FlatMesh>();
        Terrain::mapData = mesh.get();
        cells = std::make_unique<MissionMap>();
        GameMap = cells.get();
        // One-cell doors make every calculated destination deterministic across four sectors.
        cells->init(180, 180);
        for (int col = 35; col <= 145; ++col) cells->setPassable(90, col, true);
        PathFindMap[0] = PathFindMap[1] = nullptr;
        GlobalMoveMap[0] = GlobalMoveMap[1] = GlobalMoveMap[2] = nullptr;
        Terrain::objBlockInfo = static_cast<ObjBlockInfo*>(std::malloc(9 * sizeof(ObjBlockInfo)));
        objects = std::make_unique<Watches>();
        ObjectManager = objects.get();
        pilot = std::make_unique<MovingPilot>();
        mech = std::make_unique<MovingMech>();
        mech->attach(*pilot);
        objects->entries[1] = mech.get();
        pilot->setVehicle(mech.get());
        pilot->deferTactics();
        queue = std::make_unique<MovePathManager>();
        PathManager = queue.get();
        triggers = std::make_unique<TriggerAreaManager>();
        Mover::triggerAreaMgr = triggers.get();
    }
    ~MovementWorld() {
        if (queue && pilot) queue->remove(pilot.get());
    }
    glm::vec3 point(int col) const {
        glm::vec3 result;
        land->cellToWorld(90, col, result);
        return result;
    }
    bool ready() const {
        return GameMap && !GameMap->map.empty() && land && Terrain::mapData && Terrain::mapData->getBlocks() &&
            ObjectManager && pilot->getVehicle() == mech.get() &&
            PathManager && PathFindMap[0] && PathFindMap[1] &&
            GlobalMoveMap[0] && GlobalMoveMap[0]->areas && GlobalMoveMap[0]->doors;
    }
    void provisionPaths() {
        MOVE_init(21);
        // PathFindMap[] is owned by move.cpp (MOVE_acquirePathFindMap); the fixture only observes it.
        areas = std::make_unique<GlobalMap>();
        GlobalMoveMap[0] = areas.get();
        areas->isGateDisabledCallback = [](int) { return false; };
        areas->isGateOpenCallback = [](int) { return true; };
        REQUIRE(areas->build(nullptr) == NO_ERR);
        for (int row = 0; row < 180; ++row)
            for (int col = 0; col < 180; ++col)
                for (int level = 0; level < NUM_MOVE_LEVELS; ++level) cells->setPathlock(level, row, col, false);
        REQUIRE(ready());
        auto start = point(40);
        mech->setPosition(start);
    }
};

// Only active steps have defined contents in a legacy path buffer.
struct BufferSnapshot {
    MovePath* identity;
    long steps, pausedSteps, cursor, globalStep, cost;
    bool marked;
    glm::vec3 goal;
    std::vector<std::array<int, 2>> cells;
    std::vector<std::array<float, 3>> destinations;
    std::vector<std::array<int, 2>> directionsAndAreas;
    std::vector<float> distances;
    explicit BufferSnapshot(MovePath* path) : identity(path), steps(path->numSteps),
        pausedSteps(path->numStepsWhenNotPaused), cursor(path->curStep), globalStep(path->globalStep),
        cost(path->cost), marked(path->marked), goal(path->goal) {
        for (long i = 0; i < pausedSteps; ++i) {
            const auto& step = path->stepList[i];
            cells.push_back({step.cell[0], step.cell[1]});
            destinations.push_back({step.destination.x, step.destination.y, step.destination.z});
            directionsAndAreas.push_back({step.direction, step.area});
            distances.push_back(step.distanceToGoal);
        }
    }
    bool operator==(const BufferSnapshot& rhs) const {
        return identity == rhs.identity && steps == rhs.steps && pausedSteps == rhs.pausedSteps &&
            cursor == rhs.cursor && globalStep == rhs.globalStep && cost == rhs.cost && marked == rhs.marked &&
            goal.x == rhs.goal.x && goal.y == rhs.goal.y && goal.z == rhs.goal.z && cells == rhs.cells &&
            destinations == rhs.destinations && directionsAndAreas == rhs.directionsAndAreas && distances == rhs.distances;
    }
};
struct Calculation {
    std::array<BufferSnapshot, 2> before, after;
    long previousGlobalCursor, globalCursor, globalSteps, pathType, source;
    unsigned long flags;
    bool drained;
};
std::array<BufferSnapshot, 2> buffers(MechWarrior& pilot) {
    return {BufferSnapshot(pilot.getMovePath(0)), BufferSnapshot(pilot.getMovePath(1))};
}

bool calculated(const Calculation& evidence, int buffer, int startCol, int endCol, int globalStep, const MovementWorld& world) {
    const auto& path = evidence.after[buffer];
    const auto cursor = globalStep == 3 ? 2 : globalStep;
    const auto goal = world.point(globalStep == 3 ? endCol : endCol + 30);
    if (evidence.pathType != MOVEPATH_COMPLEX || evidence.globalSteps != 4 || evidence.globalCursor != cursor ||
        evidence.previousGlobalCursor != (cursor == 0 ? 0 : cursor - 1) || !evidence.drained ||
        evidence.source != (cursor == 0 ? 21 : 5) ||
        evidence.flags != (MOVEPARAM_FACE_TARGET | (cursor == 0 ? MOVEPARAM_INIT : 0)) ||
        std::abs(path.goal.x - goal.x) > 0.001f || std::abs(path.goal.y - goal.y) > 0.001f || path.goal.z != goal.z) return false;
    if (evidence.before[buffer].pausedSteps != 0 || path.identity != evidence.before[buffer].identity || path.steps != endCol - startCol ||
        path.pausedSteps != path.steps || path.cursor != 0 || path.globalStep != globalStep ||
        path.cells.size() != static_cast<size_t>(path.steps) || evidence.after[1-buffer] != evidence.before[1-buffer]) return false;
    for (int i = 0; i < path.steps; ++i) {
        const auto point = world.point(startCol + i + 1);
        if (path.cells[i] != std::array<int, 2>{90, startCol + i + 1} ||
            std::abs(path.destinations[i][0] - point.x) > 0.001f ||
            std::abs(path.destinations[i][1] - point.y) > 0.001f || path.destinations[i][2] != point.z) return false;
    }
    return true;
}
Calculation service(MovementWorld& world, bool runQueue) {
    REQUIRE(world.ready());
    REQUIRE(world.pilot->getMovePathRequest() == world.queue->queueFront);
    REQUIRE(world.queue->queueFront != nullptr);
    auto before = buffers(*world.pilot);
    const auto request = *world.queue->queueFront;
    const auto previousCursor = world.pilot->getMoveCurGlobalStep();
    if (runQueue) world.queue->calcPath();
    return {before, buffers(*world.pilot), previousCursor, world.pilot->getMoveCurGlobalStep(),
        world.pilot->getMoveNumGlobalSteps(), world.pilot->getMovePathType(), request.num, request.moveParams,
        !world.pilot->getMovePathRequest() && !world.queue->queueFront};
}
void pointOrder(MovementWorld& world) {
    REQUIRE(world.ready());
    auto& order = *world.pilot->getCurTacOrder();
    order.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_MOVETO_POINT, false);
    order.setWayPoint(0, world.point(140));
    long message;
    CHECK(order.execute(world.pilot.get(), message) == TACORDER_FAILURE);
    REQUIRE(world.queue->queueFront);
    CHECK(world.queue->queueFront->num == 21);
    CHECK((world.queue->queueFront->moveParams & MOVEPARAM_INIT) != 0);
}
void consumeActive(MovementWorld& world, std::vector<int>& visited) {
    auto* path = world.pilot->getMovePath(0);
    REQUIRE(path->numStepsWhenNotPaused > 0);
    for (; path->curStep < path->numStepsWhenNotPaused; ++path->curStep) {
        auto destination = path->stepList[path->curStep].destination;
        world.mech->setPosition(destination);
        int row, col;
        world.mech->getCellPosition(row, col);
        CHECK(row == 90);
        CHECK(col == path->stepList[path->curStep].cell[1]);
        visited.push_back(col);
    }
    world.pilot->clearMovePath(0);
    world.pilot->getMovePath();
}
std::array<const void*, 16> bindings() {
    return {land, GameMap, GlobalMoveMap[0], GlobalMoveMap[1], GlobalMoveMap[2],
        PathFindMap[0], PathFindMap[1], ObjectManager, PathManager,
        Terrain::mapData, Terrain::tileRowToWorldCoord, Terrain::tileColToWorldCoord,
        Terrain::cellRowToWorldCoord, Terrain::cellColToWorldCoord, Terrain::objBlockInfo, Mover::triggerAreaMgr};
}

struct RouteMission : Mission {
    Part roster[2]{};
    RouteMission() { parts = roster; numParts = 1; roster[1].objectWID = 1; }
    using Mission::authoredRoutes;
    using Mission::routeExecutions;
    void release() {
        std::destroy_at(&orderFixtureReceipt); std::destroy_at(&authoredDiagnostics);
        std::destroy_at(&authoredRoutes); std::destroy_at(&routeExecutions);
        std::destroy_at(&rejectedRouteSignals); std::destroy_at(&authoredOpordPilots);
        std::destroy_at(&authoredMissionText); std::destroy_at(&orderRecipients);
        std::destroy_at(&orderIngress);
    }
};
// Mission's production destructor also shuts down the renderer and ABL globals.
union RouteMissionStorage {
    RouteMission owner;
    RouteMissionStorage() : owner() {}
    ~RouteMissionStorage() { owner.release(); }
};
struct RouteTeam : Team { RouteTeam() { id = 0; } };
TEST_CASE("StatusRatingProduction/pilotless mechs are safe to inspect") {
    MovementWorld world;
    world.mech->detachPilot();
    CHECK(world.mech->getPilot() == nullptr);
    CHECK(world.mech->getStatusRating() == 0.0f);
}

struct StandingRouteWorld : MovementWorld {
    RouteTeam team;
    Commander commander;
    RouteMissionStorage storage;
    mc2::sim::RouteExecution snapshot;
    bool disconnected = false;
    StandingRouteWorld() {
        saved.keep(mission); saved.keep(Team::home); saved.keep(Team::teams);
        saved.keep(Commander::home); saved.keep(Commander::commanders);
        saved.keep(MechWarrior::brainsEnabled);
        Team::home = Team::teams[0] = &team;
        commander.setId(0); Commander::home = &commander;
        MechWarrior::warriorList[7] = pilot.get();
        MechWarrior::brainsEnabled[0] = true;
        pilot->activate();
        mission = &storage.owner;
        storage.owner.resetOrderIngress();
        storage.owner.bindOrderRecipients();
    }
    void install(mc2::sim::OrderKind kind = mc2::sim::OrderKind::PatrolPath, int firstCol = 70) {
        mc2::sim::AuthoredRoute route;
        route.originalPart = route.selectedPart = 1; route.pilot = 7; route.kind = kind;
        for (int col : {firstCol, 100, 130}) {
            auto p = point(col);
            route.path.points.push_back({p.x, p.y, p.z});
            route.path.mode.push_back(col == 100 ? mc2::sim::TravelMode::Fast : mc2::sim::TravelMode::Slow);
        }
        storage.owner.authoredRoutes.push_back(route);
        storage.owner.admitAuthoredRoutes();
        storage.owner.beginOrderSimulationTick(); storage.owner.completeOrderSimulationTick();
        REQUIRE(storage.owner.authoredExecutions().size() == 1);
        snapshot = storage.owner.authoredExecutions().front();
        disconnected = std::getenv("AUTHORED_SEAM_DISCONNECT_EXECUTION") != nullptr;
        if (disconnected) storage.owner.routeExecutions.clear();
        pilot->mainDecisionTree();
    }
    const mc2::sim::RouteExecution& execution() const {
        return disconnected ? snapshot : storage.owner.authoredExecutions().front();
    }
    void poll() { storage.owner.beginOrderSimulationTick(); storage.owner.completeOrderSimulationTick(); }
    bool segment() {
        const auto cursor = execution().path.curPoint;
        if (!queue->queueFront) return false;
        CHECK(pilot->getMoveRun() == (execution().path.mode[cursor] == mc2::sim::TravelMode::Fast));
        const auto sequence = execution().eventSequence;
        glm::vec3 query;
        CHECK(pilot->getNextWayPoint(query, false));
        CHECK(query.x == execution().path.points[cursor].x);
        CHECK(execution().eventSequence == sequence);
        CHECK(execution().path.curPoint == cursor);
        const bool reinit = execution().pendingSegment && execution().pendingSegment->reinit;
        const auto flags = queue->queueFront->moveParams;
        CHECK(((flags & MOVEPARAM_INIT) != 0 || reinit));
        queue->calcPath();
        CHECK(pilot->getMoveCurGlobalStep() == 0);
        CHECK(pilot->getMovePath(0)->numStepsWhenNotPaused > 0);
        CHECK_FALSE(execution().pendingSegment);
        std::vector<int> visited;
        for (int i = 0; i < 12; ++i) {
            pilot->movementDecisionTree();
            if (queue->queueFront) queue->calcPath();
            if (pilot->getMovePath(0)->numStepsWhenNotPaused) consumeActive(*this, visited);
            else break;
        }
        const auto p = execution().path.points[cursor];
        const auto pos = mech->getPosition();
        CHECK(pos.x == doctest::Approx(p.x)); CHECK(pos.y == doctest::Approx(p.y));
        CHECK_FALSE(visited.empty());
        mech->nextSegment();
        return std::abs(pos.x - p.x) < 0.001f && std::abs(pos.y - p.y) < 0.001f;
    }
    void alarm() {
        TacticalOrder order;
        order.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_WAIT, false);
        order.delayedTime = scenarioTime + 1000;
        pilot->setAlarmTacOrder(order, 100);
        pilot->mainDecisionTree();
    }
};
struct RouteLog {
    FILE* file = nullptr;
    int previous = -1;
    RouteLog() {
        std::filesystem::create_directories(".scratch");
        file = std::fopen(".scratch/s4b2b1w-events.log", "w+");
        REQUIRE(file);
        std::fflush(stderr); previous = _dup(_fileno(stderr)); _dup2(_fileno(file), _fileno(stderr));
    }
    std::string finish() {
        std::fflush(stderr); _dup2(previous, _fileno(stderr)); _close(previous); previous = -1;
        std::rewind(file);
        std::string result;
        char buffer[1024];
        while (auto count = std::fread(buffer, 1, sizeof(buffer), file)) result.append(buffer, count);
        return result;
    }
    ~RouteLog() {
        if (previous != -1) { std::fflush(stderr); _dup2(previous, _fileno(stderr)); _close(previous); }
        if (file) std::fclose(file);
    }
};
size_t occurrences(const std::string& text, const std::string& token) {
    size_t count = 0, offset = 0;
    while ((offset = text.find(token, offset)) != text.npos) { ++count; offset += token.size(); }
    return count;
}
}

TEST_CASE("AuthoredOrderProduction/BattleMech queued point move calculates complex buffers") {
    const auto previous = bindings();
    {
        MovementWorld world;
        // Missing PathFindMaps are a fixture precondition, not legacy deferral/recovery.
        CHECK_FALSE(world.ready());
        CHECK(world.cells->getPassable(90, 40));
        CHECK(world.pilot->getVehicle() == world.mech.get());
        world.provisionPaths();
        REQUIRE(world.ready());
        REQUIRE(world.areas->numAreas == 4);
        REQUIRE(world.areas->numDoors == 3);
        pointOrder(world);
        const auto first = service(world, true);
        INFO("first steps=" << first.after[0].steps << " global=" << first.after[0].globalStep << " goal=" << first.after[0].goal.x);
        CHECK(world.pilot->getMovePathType() == MOVEPATH_COMPLEX);
        CHECK(world.pilot->getMoveNumGlobalSteps() == 4);
        CHECK(first.globalCursor == 0);
        CHECK(calculated(first, 0, 40, 60, 0, world));
        CHECK(world.pilot->movementDecisionTree());
        REQUIRE(world.queue->queueFront);
        CHECK(world.queue->queueFront->num == 5);
        const auto second = service(world, true);
        INFO("second steps=" << second.after[1].steps << " global=" << second.after[1].globalStep << " goal=" << second.after[1].goal.x);
        CHECK(second.globalCursor == 1);
        CHECK(calculated(second, 1, 60, 90, 1, world));
        std::vector<int> visited;
        consumeActive(world, visited);
        CHECK(world.pilot->movementDecisionTree());
        const auto third = service(world, true);
        INFO("third steps=" << third.after[1].steps << " global=" << third.after[1].globalStep << " goal=" << third.after[1].goal.x);
        CHECK(calculated(third, 1, 90, 140, 3, world));
        CHECK(third.after[0].identity == second.after[1].identity);
        CHECK(third.after[1].identity == first.after[0].identity);
        consumeActive(world, visited);
        consumeActive(world, visited);
        REQUIRE(visited.size() == 100);
        for (int i = 0; i < 100; ++i) CHECK(visited[i] == 41 + i);
        CHECK(world.pilot->getCurTacOrder()->status(world.pilot.get()) == TACORDER_SUCCESS);
    }
    CHECK(bindings() == previous);
}

TEST_CASE("AuthoredOrderProduction/omitting queue service fails the same complex buffer proof") {
    const auto previous = bindings();
    {
        MovementWorld world;
        world.provisionPaths();
        pointOrder(world);
        const auto omitted = service(world, false);
        CHECK_FALSE(calculated(omitted, 0, 40, 60, 0, world));
        CHECK(omitted.after == omitted.before);
        CHECK(world.pilot->getMovePathType() == MOVEPATH_UNDEFINED);
        CHECK(world.pilot->getMovePathRequest() != nullptr);
    }
    CHECK(bindings() == previous);
}

TEST_CASE("AuthoredOrderProduction/standing route moves and survives general writes") {
    using namespace mc2::sim;
    StandingRouteWorld world;
    world.provisionPaths();
    RouteLog log;
    world.install();
    std::vector<unsigned> cursors;
    bool moved = true;
    for (int i = 0; i < 6; ++i) {
        cursors.push_back(world.execution().path.curPoint);
        moved = world.segment() && moved;
    }
    const bool cursor_sequence = moved && cursors == std::vector<unsigned>{0, 1, 2, 0, 1, 2};
    CHECK(cursor_sequence);
    CHECK(world.execution().path.curPoint == 0);
    CHECK(world.segment());
    const auto sequence = world.execution().eventSequence;
    ::TacticalOrder replacement;
    replacement.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_STOP, false);
    for (int i = 0; i < 25; ++i) world.pilot->setGeneralTacOrder(replacement);
    CHECK(world.execution().eventSequence == sequence);
    CHECK_FALSE(world.pilot->generalReceived());
    world.alarm();
    const auto suspended = world.execution().eventSequence;
    for (int i = 0; i < 25; ++i) world.pilot->setGeneralTacOrder(replacement);
    const bool general_slot_authored = world.pilot->getTacOrder(ORDERSTATE_GENERAL)->code == TACTICAL_ORDER_PATROL_PATH;
    CHECK(general_slot_authored);
    CHECK(world.execution().eventSequence == suspended);
    CHECK_FALSE(world.pilot->generalReceived());
    CHECK(world.execution().state == RouteState::Suspended);
    world.pilot->clearCurTacOrder();
    CHECK(world.execution().state == RouteState::Active);
    CHECK(world.execution().path.curPoint == 1);
    CHECK(world.pilot->getCurTacOrder()->moveParams.wayPath.curPoint == 1);
    CHECK(world.segment());
    const auto output = log.finish();
    CHECK(occurrences(output, "general_write_absorbed") == 1);
    CHECK(occurrences(output, "event=0 reason=0") == 1);
    CHECK(output.find("rejected") == output.npos);
}

TEST_CASE("AuthoredOrderProduction/traverse completes only after real final arrival") {
    StandingRouteWorld world;
    world.provisionPaths();
    world.install(mc2::sim::OrderKind::TraversePath);
    for (int i = 0; i < 3; ++i) CHECK(world.segment());
    CHECK(world.execution().state == mc2::sim::RouteState::Completed);
    CHECK(world.pilot->getCurTacOrder()->status(world.pilot.get()) == TACORDER_SUCCESS);
    CHECK(world.queue->queueFront == nullptr);
}

TEST_CASE("AuthoredOrderProduction/ABL movement reissues cannot steer active or suspended routes") {
    StandingRouteWorld world;
    world.provisionPaths(); world.install();
    auto path = world.pilot->getTacOrder(ORDERSTATE_GENERAL)->moveParams.wayPath;
    for (bool suspended : {false, true}) {
        if (suspended) world.alarm();
        std::array<std::byte, sizeof(*world.pilot->getMoveOrders())> before;
        std::memcpy(before.data(), world.pilot->getMoveOrders(), before.size());
        const auto position = world.mech->getPosition();
        const auto first = BufferSnapshot(world.pilot->getMovePath(0));
        const auto second = BufferSnapshot(world.pilot->getMovePath(1));
        const auto* request = world.queue->queueFront;
        const auto paths = MovePathManager::numPaths;
        for (int tick = 0; tick < 5; ++tick) {
            scenarioTime += 1.0f;
            world.pilot->orderMoveToPoint(false, true, ORDER_ORIGIN_COMMANDER, world.point(140), -1, TACORDER_PARAM_RUN);
            world.pilot->orderMoveToObject(false, true, ORDER_ORIGIN_COMMANDER, world.mech.get(), -1, -1, 0);
            world.pilot->orderTraversePath(false, true, ORDER_ORIGIN_COMMANDER, &path, 0);
            world.pilot->orderPatrolPath(false, true, ORDER_ORIGIN_COMMANDER, &path);
            CHECK(std::memcmp(before.data(), world.pilot->getMoveOrders(), before.size()) == 0);
            CHECK(world.queue->queueFront == request);
            CHECK(MovePathManager::numPaths == paths);
            CHECK(BufferSnapshot(world.pilot->getMovePath(0)) == first);
            CHECK(BufferSnapshot(world.pilot->getMovePath(1)) == second);
            CHECK(world.mech->getPosition() == position);
        }
    }
}

TEST_CASE("AuthoredOrderProduction/terminal routes cancel movement and cannot fall back to legacy paths") {
    using namespace mc2::sim;
    for (auto action : {RouteAction::Removed, RouteAction::PlayerOrder, RouteAction::Arrived}) {
        StandingRouteWorld world;
        world.provisionPaths(); world.install(OrderKind::TraversePath);
        world.queue->calcPath();
        REQUIRE(world.pilot->getMovePath(0)->numStepsWhenNotPaused > 0);
        world.pilot->requestMovePath(-1, MOVEPARAM_INIT, 17);
        REQUIRE(world.queue->queueFront);
        auto& route = world.storage.owner.routeExecutions.front();
        if (action == RouteAction::Arrived) route.path.curPoint = 2;
        world.storage.owner.signalRoute(route, action);
        REQUIRE(route.terminal());
        CHECK_FALSE(route.pendingSegment);
        CHECK(world.queue->queueFront == nullptr);
        CHECK(world.pilot->getMovePathRequest() == nullptr);
        CHECK(world.pilot->getMoveOrders()->numWayPts == 0);
        const auto position = world.mech->getPosition();
        for (int tick = 0; tick < 3; ++tick) {
            glm::vec3 next;
            CHECK_FALSE(world.pilot->getNextWayPoint(next, true));
            LastMoveCalcErr = 12345;
            CHECK(world.pilot->calcMovePath(-1, MOVEPARAM_INIT) == NO_ERR);
            CHECK(LastMoveCalcErr == 12345);
            CHECK(world.pilot->getMovePath(0)->numStepsWhenNotPaused == 0);
            CHECK(world.pilot->getMovePath(1)->numStepsWhenNotPaused == 0);
            CHECK(world.mech->getPosition() == position);
        }
    }
}

TEST_CASE("Camera/mission load clears a skipped solo intro") {
    SavedGlobals saved;
    saved.keep(Camera::inMovieMode);
    saved.keep(Camera::forceMovieEnd);
    Camera camera;
    Camera::inMovieMode = false;
    camera.setMovieMode();
    camera.forceMovieToEnd();
    REQUIRE(Camera::forceMovieEnd);

    Camera::resetMovieModeForMissionLoad();
    CHECK_FALSE(Camera::inMovieMode);
    CHECK_FALSE(Camera::forceMovieEnd);
    camera.setMovieMode();
    CHECK(Camera::inMovieMode);
    CHECK_FALSE(Camera::forceMovieEnd);
    camera.forceMovieToEnd();
    CHECK(Camera::forceMovieEnd);
}

TEST_CASE("CampaignCompletion/outro can end before the first letterbox update") {
    SavedGlobals saved;
    saved.keep(Camera::inMovieMode);
    saved.keep(frameLength);
    Camera::inMovieMode = false;
    frameLength = 1.0f / 30.0f;

    Camera camera;
    camera.setMovieMode();
    REQUIRE(Camera::inMovieMode);
    camera.endMovieMode();
    camera.updateLetterboxAndFade();
    CHECK_FALSE(Camera::inMovieMode);
}

TEST_CASE("ObjectiveProtection/friendly target only fails after incapacitation") {
    struct ProtectedUnit : CDestroySpecificEnemyUnit {
        ProtectedUnit() : CDestroySpecificEnemyUnit(0) { m_pUnitWID = 1; }
    };
    struct Pending : CObjectiveCondition {
        Pending() : CObjectiveCondition(0) {}
        condition_species_type Species() override { return DESTROY_ALL_ENEMY_UNITS; }
        objective_status_type Status() override { return OS_UNDETERMINED; }
    };
    MovementWorld world;
    CObjective objective(0);
    objective.IsHiddenTrigger(true);
    objective.m_conditionList.Append(new Pending);
    auto* protectedUnit = new ProtectedUnit;
    objective.m_failureConditionList.Append(protectedUnit);

    CHECK(protectedUnit->Status() == OS_SUCCESSFUL);
    CHECK(objective.Status() == OS_UNDETERMINED);
    world.pilot->setStatus(WARRIOR_STATUS_EJECTED);
    CHECK(objective.Status() == OS_FAILED);
}

TEST_CASE("VehicleCapture/approaching capturer does not crush its target") {
    struct CommandVehicle : GroundVehicle {
        void attach(MechWarrior& warrior) {
            pilot = &warrior;
            watchID = 2;
            teamId = 1;
            pathLocks = false;
            setFlag(OBJECT_FLAG_CAPTURABLE, true);
        }
        void setCollisionFreeFromWID(GameObjectWatchID) override {
            FAIL("Capture approach entered the collision damage path");
        }
    };
    MovementWorld world;
    MovingPilot vehiclePilot;
    CommandVehicle vehicle;
    vehicle.attach(vehiclePilot);
    REQUIRE(vehicle.isCaptureable(world.mech->getTeamId()));
    auto order = *world.pilot->getCurTacOrder();
    order.code = TACTICAL_ORDER_CAPTURE;
    order.targetWID = vehicle.getWatchID(false);
    world.pilot->setCurTacOrder(order);

    GroundVehicleType type;
    type.handleCollision(&vehicle, world.mech.get());
}

// The real BattleMech::resolveVehicleContacts (what BattleMech::update runs on every step) against real GroundVehicles in the object manager.
namespace vehicle_contact_test {
struct StubAppearance : Appearance {
    void setObjectParameters(const glm::vec3&, float, long, long, long) override {}
};
struct VehiclePilot : MovingPilot {
    VehiclePilot() { for (auto& path : moveOrders.path) path = new MovePath; }   // handleOwnVehicleIncapacitation resets them
};
struct RecordingMechType : BattleMechType {
    int hits = 0;
    bool handleCollision(GameObjectPtr, GameObjectPtr) override { ++hits; return false; }
};
struct SizedMech : MovingMech {
    RecordingMechType type;
    float tons = 95.0f, extent = 12.0f;
    float getTonnage() override { return tons; }
    float getExtentRadius() override { return extent; }
    ObjectTypePtr getObjectType() override { return &type; }
};
struct SizedVehicle : GroundVehicle {
    GroundVehicleType type;
    float tons = 20.0f, extent = 20.0f;
    float getTonnage() override { return tons; }
    float getExtentRadius() override { return extent; }
    ObjectTypePtr getObjectType() override { return &type; }
    void attach(MechWarrior& warrior, GameObjectWatchID wid, float x, float y) {
        pilot = &warrior;
        watchID = wid;
        teamId = 1;
        pathLocks = false;
        setExists(true);
        setTangible(true);
        for (long i = 0; i < NUM_GROUNDVEHICLE_LOCATIONS; ++i) {
            armor[i].maxArmor = armor[i].curArmor = 255;
            body[i].maxInternalStructure = 255;
            body[i].curInternalStructure = 255;
            body[i].damageState = IS_DAMAGE_NONE;
        }
        adoptAppearance(std::make_unique<StubAppearance>());
        glm::vec3 at(x, y, 0.0f);
        setPosition(at);
    }
    ~SizedVehicle() { releaseAppearance(); }
};
// A mech at the origin facing a vehicle `gap` wu ahead along +x, taking a 2 wu step toward it.
struct Contact : StandingRouteWorld {
    SizedMech mech;
    SizedVehicle vehicle;
    VehiclePilot vehiclePilot;
    Contact(float vehicleX) {
        mech.attach(*pilot);
        glm::vec3 origin(0.0f, 0.0f, 0.0f);
        mech.setPosition(origin);
        vehicle.attach(vehiclePilot, 2, vehicleX, 0.0f);
        vehiclePilot.setVehicle(&vehicle);
        objects->entries[1] = &mech;
        objects->entries[2] = &vehicle;
        objects->moverList[0] = &vehicle;
        objects->numMovers = 1;
    }
    ~Contact() { objects->entries[1] = nullptr; objects->entries[2] = nullptr; objects->numMovers = 0; }
    // One step of 2 wu toward the vehicle; true when the mech was stopped.
    bool step(bool piloted) {
        glm::vec3 next(2.0f, 0.0f, 0.0f), vel(2.0f, 0.0f, 0.0f);
        mech.resolveVehicleContacts(next, vel, piloted);
        return next.x == 0.0f;
    }
};
}

TEST_CASE("VehicleContact/a piloted mech crushes a light vehicle it touches, wreck left, and walks on") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);   // 10 wu ahead: inside the 32 wu radius sum, and not in the mech's map cell necessarily
    CHECK_FALSE(world.step(true));
    CHECK(world.vehicle.isDestroyed());
    CHECK(world.vehicle.deadByCrushed);
    CHECK(world.vehicle.getExists());   // the wreck stays
}

TEST_CASE("VehicleContact/a vehicle with 255 armor and 255 structure is still crushed (no weapon scale decides it)") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    world.mech.tons = 100.0f;
    world.vehicle.tons = 50.0f;   // exactly half
    CHECK_FALSE(world.step(true));
    CHECK(world.vehicle.isDestroyed());
}

TEST_CASE("VehicleContact/a vehicle heavier than half blocks the piloted mech and is not harmed") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    world.vehicle.tons = 50.0f;   // 100 > 95
    CHECK(world.step(true));
    CHECK_FALSE(world.vehicle.isDestroyed());
    CHECK_FALSE(world.vehicle.deadByCrushed);
}

TEST_CASE("VehicleContact/a heavy hovercraft blocks a ground mech, an airborne one is passed over") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    world.mech.tons = 35.0f; world.vehicle.tons = 60.0f;
    world.vehicle.moveLevel = 1;
    CHECK(world.step(true));
    world.vehicle.moveLevel = 2;
    CHECK_FALSE(world.step(true));
}

TEST_CASE("VehicleContact/a crush that the vehicle's team refuses (no pain) leaves it alive and blocking, with no crush flag") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    RouteTeam vehicleTeam;
    world.saved.keep(Team::noPain[1]);
    Team::teams[1] = &vehicleTeam;
    Team::noPain[1] = true;
    CHECK(world.step(true));
    CHECK_FALSE(world.vehicle.isDestroyed());
    CHECK_FALSE(world.vehicle.deadByCrushed);
    for (long i = 0; i < NUM_GROUNDVEHICLE_LOCATIONS; ++i)
        CHECK(world.vehicle.armor[i].curArmor == 255);   // a hit that cannot land strips nothing
}

TEST_CASE("VehicleContact/an AI mech passes a parked heavy vehicle on the diagonal cell (the planner allows it), the player's mech is stopped by it") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    glm::vec3 mechAt, vehicleAt;
    land->cellToWorld(90, 90, mechAt);
    land->cellToWorld(91, 91, vehicleAt);   // diagonal neighbour, about 60 wu away
    world.mech.setPosition(mechAt);
    world.vehicle.setPosition(vehicleAt);
    world.vehicle.tons = 50.0f;
    world.vehicle.extent = 50.0f;   // 12 + 50 = 62 > the 60 wu between the centres: inside the radius sum, in a different cell
    glm::vec3 dir = vehicleAt - mechAt; dir.z = 0.0f; dir = glm::normalize(dir) * 2.0f;
    auto stepToward = [&](bool piloted) {
        glm::vec3 next = mechAt + dir, vel = dir;
        world.mech.resolveVehicleContacts(next, vel, piloted);
        return next == mechAt;
    };
    CHECK_FALSE(stepToward(false));
    CHECK(stepToward(true));
    // The same vehicle in the mech's own cell, 10 wu ahead: a live one stops the AI mech, a disabled hulk (the planner's path runs through it) does not.
    glm::vec3 ahead = mechAt; ahead.x += 10.0f;
    world.vehicle.setPosition(ahead);
    dir = glm::vec3(2.0f, 0.0f, 0.0f);
    CHECK(stepToward(false));
    world.vehicle.setStatus(OBJECT_STATUS_DISABLED);
    CHECK_FALSE(stepToward(false));
    CHECK(stepToward(true));   // the player's mech does not walk through a hulk
}

TEST_CASE("VehicleContact/a vehicle withdrawn from the map (not tangible) is passed through") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    world.vehicle.tons = 50.0f;
    world.vehicle.setTangible(false);
    CHECK_FALSE(world.step(true));
}

TEST_CASE("VehicleContact/a ram order against a vehicle that blocks hits it at the boundary and does not pass through") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    RouteTeam vehicleTeam;
    world.saved.keep(Team::teams);
    Team::teams[1] = &vehicleTeam;
    world.vehicle.tons = 60.0f;   // heavier than half the mech: blocks
    auto order = *world.pilot->getCurTacOrder();
    order.code = TACTICAL_ORDER_ATTACK_OBJECT;
    order.attackParams.method = ATTACKMETHOD_RAMMING;
    order.targetWID = world.vehicle.getWatchID(false);
    world.pilot->setCurTacOrder(order);
    REQUIRE(world.pilot->getCurTacOrder()->getRamTarget() == &world.vehicle);
    CHECK(world.step(true));   // stopped short: the mech does not enter the vehicle
    CHECK(world.mech.type.hits == 1);   // the mech's side of the hit
    CHECK(world.vehicle.getCollisionFreeFromWID() == world.mech.getWatchID(false));   // the vehicle's side: its handleCollision took the ram branch (the shot's damage scales to 0 without the difficulty tables)
    CHECK_FALSE(world.vehicle.isDestroyed());
}

TEST_CASE("VehicleContact/on a multiplayer client a contact kills nothing and rams nothing: the server owns the damage") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    world.saved.keep(MPlayer);
    MPlayer = reinterpret_cast<MultiPlayer*>(&world.mech);   // only the pointer is read: isServer() is false without a session
    REQUIRE_FALSE(MPlayer->isServer());
    CHECK_FALSE(world.step(true));   // a light vehicle: the client's mech walks on and waits for the server's kill
    CHECK_FALSE(world.vehicle.isDestroyed());
    CHECK_FALSE(world.vehicle.crushedBy(&world.mech));
    CHECK_FALSE(world.vehicle.deadByCrushed);
    CHECK(world.vehicle.armor[GROUNDVEHICLE_LOCATION_FRONT].curArmor == 255);

    world.vehicle.tons = 60.0f;   // heavier than half the mech: still blocks on the client, but its ram order deals nothing here
    auto order = *world.pilot->getCurTacOrder();
    order.code = TACTICAL_ORDER_ATTACK_OBJECT;
    order.attackParams.method = ATTACKMETHOD_RAMMING;
    order.targetWID = world.vehicle.getWatchID(false);
    world.pilot->setCurTacOrder(order);
    CHECK(world.step(true));
    CHECK(world.mech.type.hits == 0);
}

TEST_CASE("VehicleContact/the same blocked mech without a ram order stops and deals nothing") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);
    world.vehicle.tons = 60.0f;
    CHECK(world.step(true));
    CHECK(world.mech.type.hits == 0);
    CHECK_FALSE(world.vehicle.isDestroyed());
}

TEST_CASE("VehicleContact/the cell-based net crushes a light vehicle the mech overlaps") {
    using namespace vehicle_contact_test;
    Contact world(10.0f);   // inside the 32 wu radius sum
    RouteTeam vehicleTeam;
    world.saved.keep(Team::teams);
    Team::teams[1] = &vehicleTeam;
    world.vehicle.type.handleCollision(&world.vehicle, &world.mech);
    CHECK(world.vehicle.isDestroyed());
}

TEST_CASE("VehicleContact/the cell-based net spares a light vehicle in the mech's cell that the mech does not overlap") {
    using namespace vehicle_contact_test;
    Contact world(45.0f);   // the same map cell, past the radius sum: not touched, so it lives
    RouteTeam vehicleTeam;
    world.saved.keep(Team::teams);
    Team::teams[1] = &vehicleTeam;
    world.vehicle.type.handleCollision(&world.vehicle, &world.mech);
    CHECK_FALSE(world.vehicle.isDestroyed());
    CHECK_FALSE(world.vehicle.deadByCrushed);
}

TEST_CASE("TorsoLimit/updateDynamics clamps a mech whose saved limit is garbage to the default limit") {
    using namespace vehicle_contact_test;
    struct DynMech : SizedMech {
        void drive(float rate) { control.settings.mech.rotateTorso = rate; updateDynamics(); }
    };
    StandingRouteWorld world;
    DynMech mech;
    mech.attach(*world.pilot);
    mech.dynamics.max.mech.torsoYaw = 1100000000;   // what a save written before the memset carried
    mech.dynamics.max.mech.torsoYawRate = 360;
    for (int i = 0; i < 20; ++i) mech.drive(30.0f);
    CHECK(mech.torsoRotation <= mc2::pilot::kDefaultTorsoLimitDeg + 0.01f);
    CHECK(mech.torsoRotation >= -mc2::pilot::kDefaultTorsoLimitDeg - 0.01f);
    mech.dynamics.max.mech.torsoYaw = 120;   // a real limit is kept
    for (int i = 0; i < 20; ++i) mech.drive(30.0f);
    CHECK(mech.torsoRotation == doctest::Approx(120.0f));
}

TEST_CASE("AuthoredOrderProduction/unready maps recover without rejected signals or duplicate start") {
    for (bool queued : {false, true}) {
        StandingRouteWorld world;
        if (queued) world.provisionPaths();
        RouteLog log;
        world.install();
        if (queued) {
            auto* map = PathFindMap[SECTOR_PATHMAP];
            PathFindMap[SECTOR_PATHMAP] = nullptr;
            world.queue->calcPath();
            CHECK(world.execution().pendingSegment.has_value());
            CHECK(world.execution().eventSequence == 1);
            PathFindMap[SECTOR_PATHMAP] = map;
        } else {
            for (int i = 0; i < 3; ++i) world.poll();
            CHECK(world.execution().state == mc2::sim::RouteState::Pending);
            CHECK(world.execution().eventSequence == 0);
            CHECK(world.queue->queueFront == nullptr);
            world.provisionPaths();
        }
        world.poll();
        CHECK(world.segment());
        const auto output = log.finish();
        CHECK(occurrences(output, "event=0 reason=0") == 1);
        CHECK(output.find("rejected") == output.npos);
    }
}

TEST_CASE("AuthoredOrderProduction/player cancellation and dead pilots cannot emit later progress") {
    using namespace mc2::sim;
    for (int ending : {0, 1, 2}) {
        StandingRouteWorld world;
        world.provisionPaths(); world.install();
        RouteLog log;
        if (ending == 2) world.alarm();
        if (ending == 0) {
            ::TacticalOrder player;
            player.init(ORDER_ORIGIN_PLAYER, TACTICAL_ORDER_WAIT, false);
            world.pilot->setPlayerTacOrder(player, false);
        } else world.pilot->setStatus(WARRIOR_STATUS_DEAD);
        if (world.queue->queueFront) world.queue->calcPath();
        if (ending == 0) world.pilot->mainDecisionTree();
        world.poll();
        const auto sequence = world.execution().eventSequence;
        CHECK(world.execution().state == RouteState::Interrupted);
        if (ending == 2) world.pilot->clearCurTacOrder();
        glm::vec3 point;
        world.pilot->getNextWayPoint(point, true);
        world.poll();
        CHECK(world.execution().eventSequence == sequence);
        CHECK(world.execution().path.curPoint == 0);
        const auto output = log.finish();
        CHECK(occurrences(output, ending == 0 ? "event=6 reason=1" : "event=6 reason=2") == 1);
        CHECK(output.find("event=8") == output.npos);
        CHECK(output.find("event=1") == output.npos);
    }
}

TEST_CASE("AuthoredOrderProduction/ABL temporaries and alarm PATH remain stock with a standing route") {
    StandingRouteWorld world;
    world.provisionPaths(); world.install();
    auto path = world.pilot->getTacOrder(ORDERSTATE_GENERAL)->moveParams.wayPath;
    auto* request = world.queue->queueFront;
    CHECK(world.pilot->orderPatrolPath(false, true, ORDER_ORIGIN_SELF, &path) == TACORDER_SUCCESS);
    CHECK(world.pilot->orderTraversePath(false, true, ORDER_ORIGIN_SELF, &path, 0) == TACORDER_SUCCESS);
    CHECK(world.queue->queueFront == request);
    TacticalOrder alarm;
    alarm.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_PATROL_PATH, false);
    alarm.moveParams.wayPath = path;
    world.pilot->setAlarmTacOrder(alarm, 100); world.pilot->mainDecisionTree();
    CHECK(world.execution().state == mc2::sim::RouteState::Suspended);
    CHECK(world.queue->queueFront == nullptr);
    CHECK(world.pilot->getCurTacOrder()->status(world.pilot.get()) == TACORDER_SUCCESS);
}

TEST_CASE("AuthoredOrderProduction/unserviced route queue cannot claim path acceptance") {
    StandingRouteWorld world;
    world.provisionPaths(); world.install();
    const auto sequence = world.execution().eventSequence;
    world.poll();
    CHECK(world.queue->queueFront != nullptr);
    CHECK(world.pilot->getMovePath(0)->numStepsWhenNotPaused == 0);
    CHECK(world.execution().eventSequence == sequence);
    CHECK(world.execution().pendingSegment.has_value());
}

TEST_CASE("AuthoredOrderProduction/brain and general-slot purges release ownership at the next poll") {
    for (bool disabled : {false, true}) {
        StandingRouteWorld world;
        world.provisionPaths(); world.install();
        if (disabled) {
            MechWarrior::brainsEnabled[0] = false;
            world.pilot->mainDecisionTree();
        } else world.pilot->getTacOrder(ORDERSTATE_GENERAL)->init();
        CHECK(world.execution().state == mc2::sim::RouteState::Active);
        world.poll();
        CHECK(world.execution().state == mc2::sim::RouteState::Interrupted);
        const auto sequence = world.execution().eventSequence;
        world.poll();
        CHECK(world.execution().eventSequence == sequence);
    }
}

TEST_CASE("AuthoredOrderProduction/blank MOVE initializes passability before building areas") {
    MovementWorld world;
    MOVE_init(21);
    MOVE_buildData(180, 180, nullptr, 0, nullptr);
    REQUIRE(GameMap != nullptr);
    CHECK(GameMap->getPassable(90, 90));
    for (int level : {0, 1}) {
        REQUIRE(GlobalMoveMap[level] != nullptr);
        GlobalMoveMap[level]->isGateDisabledCallback = [](int) { return false; };
        GlobalMoveMap[level]->isGateOpenCallback = [](int) { return true; };
        const long start = GlobalMoveMap[level]->calcArea(90, 40);
        const long goal = GlobalMoveMap[level]->calcArea(90, 140);
        INFO("level=" << level << " areas=" << GlobalMoveMap[level]->numAreas);
        CHECK(start >= 0);
        CHECK(goal >= 0);
        if (start < 0 || goal < 0) continue;
        GlobalPathStep path[MAX_GLOBAL_PATH];
        CHECK(GlobalMoveMap[level]->calcPath(start, goal, path, 90, 40, 90, 140) > 0);
    }
}

TEST_CASE("AuthoredOrderProduction/MOVE layer revisions move only with their own layer") {
    MovementWorld world;
    MOVE_init(21);
    MOVE_buildData(180, 180, nullptr, 0, nullptr);
    REQUIRE(GameMap != nullptr);
    const MoveLayerRevisions r0 = GameMap->rev;
    GameMap->setMover(90, 90, true);
    CHECK(GameMap->rev.mover == r0.mover + 1);
    GameMap->setPathlock(0, 90, 90, true);
    CHECK(GameMap->rev.pathlock == r0.pathlock + 1);
    GameMap->setGate(90, 91, 1);
    CHECK(GameMap->rev.gate == r0.gate + 1);
    GameMap->setMine(90, 92, 1);
    CHECK(GameMap->rev.mine == r0.mine + 1);
    GameMap->setPreserved(90, 93, true);
    CHECK(GameMap->rev.preserved == r0.preserved + 1);
    CHECK(GameMap->rev.statics == r0.statics);
    GameMap->setPassable(90, 94, false);
    CHECK(GameMap->rev.statics == r0.statics + 1);
    GameMap->setMover(-5, -5, true);  // off-map is a no-op
    CHECK(GameMap->rev.mover == r0.mover + 1);
}

TEST_CASE("AuthoredOrderProduction/MOVE revisions see runtime footprint and spread writes") {
    MovementWorld world;
    MOVE_init(21);
    MOVE_buildData(180, 180, nullptr, 0, nullptr);
    REQUIRE(GameMap != nullptr);
    MoveLayerRevisions r = GameMap->rev;
    char footPrint[] = {0, 0, 2, -1, -1, -1};   // one run of two cells (terrain-object destroy)
    GameMap->setPassable(90, 90, footPrint, true);
    CHECK(GameMap->rev.statics == r.statics + 1);
    r = GameMap->rev;
    GameMap->spreadState(100, 100, 1);          // per-frame mover placement
    const uint32_t first = GameMap->rev.preserved;
    CHECK(first > r.preserved);
    GameMap->spreadState(100, 100, 1);          // tile already preserved: the passable write must still count
    CHECK(GameMap->rev.preserved > first);
}

TEST_CASE("AuthoredOrderProduction/path scratch is private to its worker and retained") {
    MovementWorld world;
    MOVE_init(21);
    auto* mainScratch = PathFindMap[SIMPLE_PATHMAP];
    mainScratch->map[0].parent = 11;
    mainScratch->placeStationaryMoversCallback = [](MoveMapPtr) {};
    MOVE_configurePathFindMaps();
    MoveMapPtr workerScratch = nullptr;
    bool initiallyEmpty = false, retained = false, prepared = false, configured = false;
    std::thread worker([&] {
        initiallyEmpty = PathFindMap[SIMPLE_PATHMAP] == nullptr;
        MOVE_bindPathFindMaps(1);
        prepared = PathFindMap[SIMPLE_PATHMAP] && PathFindMap[SIMPLE_PATHMAP]->map.size() == 43 * 43;
        workerScratch = MOVE_acquirePathFindMap(SIMPLE_PATHMAP);
        const auto allocations = workerScratch->solverScratch.openHeap.allocations();
        configured = workerScratch->placeStationaryMoversCallback == mainScratch->placeStationaryMoversCallback;
        workerScratch->map[0].parent = 17;
        MOVE_bindPathFindMaps(1);
        retained = MOVE_acquirePathFindMap(SIMPLE_PATHMAP) == workerScratch &&
                   workerScratch->solverScratch.openHeap.allocations() == allocations;
    });
    worker.join();
    CHECK(initiallyEmpty);
    CHECK(prepared);
    CHECK(configured);
    CHECK(retained);
    CHECK(workerScratch != mainScratch);
    CHECK(PathFindMap[SIMPLE_PATHMAP] == mainScratch);
    CHECK(mainScratch->map[0].parent == 11);
}

TEST_CASE("AuthoredOrderProduction/path scratch rejects changed inputs and rebakes without allocations") {
    MovementWorld world;
    MOVE_init(21);
    MOVE_buildData(180, 180, nullptr, 0, nullptr);
    auto* scratch = PathFindMap[SIMPLE_PATHMAP];
    auto prepare = [&] {
        auto start = world.point(90);
        REQUIRE(scratch->setUp(70, 70, 43, 43, 0, &start, 90, 90,
                              world.point(95), 20, 25, 50, 0, 8) == NO_ERR);
        REQUIRE(scratch->inputRevisionsValid());
    };
    prepare();
    const auto allocations = scratch->solverScratch.openHeap.allocations();
    MovePath path;
    int goalCell[2]{};
    const mc2_move::PathQuery query;
    REQUIRE(scratch->calcPath(query, scratch->solverScratch, &path, nullptr, goalCell) > 0);
    const auto expectedPath = mc2_path_trace::hashMovePath(&path);
    {
        // Reentrancy: the same query on a freshly prepared grid gives the identical path whichever
        // scratch the solver is handed, and a scratch left dirty by another solve changes nothing.
        mc2_move::SolverScratch otherScratch;
        for (auto* use : {&otherScratch, &scratch->solverScratch, &otherScratch}) {
            prepare();
            MovePath again;
            int againCell[2]{};
            REQUIRE(scratch->calcPath(query, *use, &again, nullptr, againCell) > 0);
            CHECK(mc2_path_trace::hashMovePath(&again) == expectedPath);
            CHECK(againCell[0] == goalCell[0]);
            CHECK(againCell[1] == goalCell[1]);
        }
        prepare();
    }
    using Mutation = void (*)(MissionMap&);
    const Mutation mutations[] = {
        [](MissionMap& m) { m.setTerrain(1, 1, 1); },
        [](MissionMap& m) { m.setOverlay(1, 1, 1); },
        [](MissionMap& m) { m.setLocalHeight(1, 1, 1); },
        [](MissionMap& m) { m.setPassable(1, 1, false); },
        [](MissionMap& m) { m.setRoad(1, 1, true); },
        [](MissionMap& m) { m.setWall(1, 1, true); },
        [](MissionMap& m) { m.setShallowWater(1, 1, true); },
        [](MissionMap& m) { m.setDeepWater(1, 1, true); },
        [](MissionMap& m) { m.setBuildGate(1, 1, true); },
        [](MissionMap& m) { m.setBuildWall(1, 1, true); },
        [](MissionMap& m) { m.setBuildLandBridge(1, 1, true); },
        [](MissionMap& m) { m.setBuildNotSet(1, 1, true); },
        [](MissionMap& m) { m.setForest(1, 1, true); },
        [](MissionMap& m) { m.setOffMap(1, 1, true); },
        [](MissionMap& m) { m.setMover(1, 1, true); },
        [](MissionMap& m) { m.setGate(1, 1, true); },
        [](MissionMap& m) { m.setMine(1, 1, 1); },
        [](MissionMap& m) { m.setPathlock(0, 1, 1, true); },
        [](MissionMap& m) { m.setPreserved(1, 1, true); },
        [](MissionMap& m) { m.preserveCell(1, 2); },
    };
    for (auto mutate : mutations) {
        mutate(*GameMap);
        CHECK_FALSE(scratch->inputRevisionsValid());
        CHECK(scratch->calcPath(query, scratch->solverScratch, &path, nullptr, nullptr) == 0);
        CHECK(scratch->calcPathJUMP(query, scratch->solverScratch, &path, nullptr, nullptr) == 0);
        CHECK(scratch->calcEscapePath(query, scratch->solverScratch, &path, nullptr, nullptr) == 0);
        CHECK(path.numSteps == 0);
        CHECK(path.numStepsWhenNotPaused == 0);
        prepare();
        REQUIRE(scratch->calcPath(query, scratch->solverScratch, &path, nullptr, goalCell) > 0);
        CHECK(mc2_path_trace::hashMovePath(&path) == expectedPath);
        CHECK(scratch->solverScratch.openHeap.allocations() == allocations);
    }
    const auto revision = GameMap->rev.statics;
    GameMap->init(180, 180);
    CHECK(GameMap->rev.statics == revision + 1);
    CHECK_FALSE(scratch->inputRevisionsValid());
    CHECK(scratch->calcPath(query, scratch->solverScratch, &path, nullptr, nullptr) == 0);
}

TEST_CASE("AuthoredOrderProduction/classification uses the requested buffer and retries a ready zero-step path") {
    using namespace mc2::sim;
    for (bool zeroSteps : {false, true}) {
        StandingRouteWorld world;
        world.provisionPaths(); world.install(OrderKind::PatrolPath, 140);
        world.queue->calcPath();
        CHECK(world.pilot->getMovePath(0)->numStepsWhenNotPaused > 0);
        world.pilot->movementDecisionTree();
        REQUIRE(world.queue->queueFront);
        auto& route = world.storage.owner.routeExecutions.front();
        // A correlated continuation must classify its own buffer despite an older active path.
        route.pendingSegment = {route.path.curPoint, route.revision, false};
        auto goal = world.point(140);
        world.pilot->setMoveGoal(MOVEGOAL_LOCATION, &goal);
        if (zeroSteps) world.pilot->finishGlobalPath();
        const auto sequence = route.eventSequence;
        const auto evidence = service(world, true);
        CHECK(evidence.before[0].pausedSteps > 0);
        CHECK(evidence.after[0] == evidence.before[0]);
        CHECK((evidence.after[1].pausedSteps == 0) == zeroSteps);
        CHECK(route.eventSequence == sequence + 1);
        CHECK_FALSE(route.pendingSegment);
        CHECK(route.retryPending == zeroSteps);
        CHECK(route.retriesRemaining == routeRetryBudget - (zeroSteps ? 1 : 0));
        if (zeroSteps) {
            world.poll();
            CHECK(world.queue->queueFront != nullptr);
            CHECK(world.segment());
        }
    }
}

TEST_CASE("MovementCollision/non-ground blockage defines the path end output") {
    MovementWorld world;
    for (long level : {1, 2}) {
        world.mech->setMoveLevel(level);
        for (bool initial : {false, true}) {
            bool reachedEnd = initial;
            CHECK_FALSE(world.mech->getPathRangeBlocked(1, &reachedEnd));
            CHECK_FALSE(reachedEnd);
        }
        CHECK_FALSE(world.mech->getPathRangeBlocked(1, nullptr));
    }
}

TEST_CASE("JumpBackoff/production admission and active FIX1 restore use simulation ticks") {
    Team home;
    MovementWorld world;
    world.saved.keep(Team::home);
    world.saved.keep(MPlayer);
    Team::home = &home;
    home.id = 1; // Fixture mover is team zero: single-player AI.
    MPlayer = nullptr;
    world.pilot->getCurTacOrder()->init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_MOVETO_POINT, false);
    auto goal = world.point(140);
    world.pilot->setMoveGoal(MOVEGOAL_LOCATION, &goal);
    auto admitted = [&] {
        REQUIRE(world.queue->queueFront == nullptr);
        world.pilot->requestMovePath(0, MOVEPARAM_NONE, 1);
        const bool queued = world.queue->queueFront != nullptr;
        CHECK((world.pilot->getMovePathRequest() != nullptr) == queued);
        world.queue->remove(world.pilot.get());
        return queued;
    };
    CHECK_FALSE(world.pilot->getJumpBackoff());
    CHECK(admitted()); // No stamp.
    world.pilot->noteJumpPathFailed();
    REQUIRE(world.pilot->getJumpBackoff());
    CHECK(world.pilot->getJumpBackoff()->age == 0);
    CHECK_FALSE(admitted());
    auto changed = world.point(139);
    world.pilot->setMoveGoal(MOVEGOAL_LOCATION, &changed);
    CHECK(admitted());
    world.pilot->setMoveGoal(MOVEGOAL_LOCATION, &goal);
    for (int tick = 0; tick < 44; ++tick) world.queue->update();
    REQUIRE(world.pilot->getJumpBackoff());
    CHECK(world.pilot->getJumpBackoff()->age == 44);
    CHECK_FALSE(admitted());

    // Persist a LIVE production stamp through FIX1, then restore at a different
    // clock origin. This must still suppress a real request, not just decode.
    const auto active = *world.pilot->getJumpBackoff();
    mc2::save::FixSection fix;
    fix.backoffs.push_back({0, active.goalR, active.goalC, active.age});
    const auto bytes = mc2::save::encodeFixSection(fix);
    const auto decoded = mc2::save::decodeValidFixSection(mc2::save::fixSectionVersion, bytes, MAX_WARRIORS, 1);
    REQUIRE(decoded);
    REQUIRE(decoded->backoffs.size() == 1);
    world.queue->update(); // Age 45: expires exactly here.
    CHECK_FALSE(world.pilot->getJumpBackoff());
    CHECK(admitted());
    for (int tick = 0; tick < 100; ++tick) world.queue->update();
    const auto& restored = decoded->backoffs.front();
    world.pilot->setJumpBackoff(restored.goalR, restored.goalC, restored.age);
    REQUIRE(world.pilot->getJumpBackoff());
    CHECK(world.pilot->getJumpBackoff()->age == 44);
    CHECK_FALSE(admitted());
    home.id = 0; // Ownership change after stamp/restore: player bypasses.
    CHECK(admitted());
    home.id = 1;
    world.pilot->getCurTacOrder()->origin = ORDER_ORIGIN_PLAYER;
    CHECK(admitted());
    world.pilot->getCurTacOrder()->origin = ORDER_ORIGIN_SELF;
    // Only pointer presence is consulted: no multiplayer service may be used.
    MPlayer = reinterpret_cast<MultiPlayer*>(world.mech.get());
    CHECK(admitted());
    MPlayer = nullptr;
    CHECK_FALSE(admitted());
    world.queue->update();
    CHECK_FALSE(world.pilot->getJumpBackoff());
    CHECK(admitted());

    // Protected owners never create a new stamp either.
    home.id = 0;
    world.pilot->noteJumpPathFailed();
    CHECK_FALSE(world.pilot->getJumpBackoff());
    home.id = 1;
    MPlayer = reinterpret_cast<MultiPlayer*>(world.mech.get());
    world.pilot->noteJumpPathFailed();
    MPlayer = nullptr;
    CHECK_FALSE(world.pilot->getJumpBackoff());
    world.pilot->getCurTacOrder()->origin = ORDER_ORIGIN_PLAYER;
    world.pilot->noteJumpPathFailed();
    CHECK_FALSE(world.pilot->getJumpBackoff());
}

TEST_CASE("PathWorkProduction/jump paths reach the first row and column") {
    MovementWorld world;
    MOVE_init(21);
    MOVE_buildData(180, 180, nullptr, 0, nullptr);
    auto* map = PathFindMap[SIMPLE_PATHMAP];
    const mc2_move::PathQuery query;
    for (const auto goalCell : {std::array{0, 25}, std::array{20, 0}}) {
        auto start = world.point(90);
        REQUIRE(map->setUp(70, 70, 43, 43, 0, &start, 90, 90,
                           world.point(95), goalCell[0], goalCell[1], 50, 50, 32) == NO_ERR);
        MovePath path;
        int goal[2]{};
        REQUIRE(map->calcPathJUMP(query, map->solverScratch, &path, nullptr, goal) > 0);
        CHECK(goal[0] == goalCell[0]);
        CHECK(goal[1] == goalCell[1]);
    }
}

TEST_CASE("PathWorkProduction/all four solver loops count successful and exhausted searches") {
    MovementWorld world;
    MOVE_init(21);
    MOVE_buildData(180, 180, nullptr, 0, nullptr);
    auto* map = PathFindMap[SIMPLE_PATHMAP];
    const mc2_move::PathQuery query;
    for (int solver = 0; solver < 3; ++solver) {
        for (bool exhausted : {false, true}) {
            INFO("solver=" << solver << " exhausted=" << exhausted);
            auto start = world.point(90);
            REQUIRE(map->setUp(70, 70, 43, 43, 0, &start, 90, 90,
                                world.point(95), 20, 25, 50, 0, 8) == NO_ERR);
            if (exhausted) {
                // Leave the start insert intact but no legal successors/goals.
                for (auto& cell : map->map) {
                    cell.cost = COST_BLOCKED;
                    cell.clearFlag(MOVEFLAG_GOAL);
                }
            }
            MovePath path;
            int goal[2]{};
            long escapeGoal[2]{};
            const auto before = mc2::path_work::expansions;
            long result = 0;
            if (solver == 0)
                result = map->calcPath(query, map->solverScratch, &path, nullptr, goal);
            else if (solver == 1)
                result = map->calcPathJUMP(query, map->solverScratch, &path, nullptr, goal);
            else
                result = map->calcEscapePath(query, map->solverScratch, &path, nullptr, escapeGoal);
            CHECK(mc2::path_work::expansions > before);
            if (exhausted) CHECK(result == 0);
            else if (solver == 2) {
                // Release escape search reaches the goal but initializes the
                // path length only inside _DEBUG (legacy behavior). Pin the
                // goal-reaching branch without fixing that unrelated defect.
                CHECK(escapeGoal[0] == 20);
                CHECK(escapeGoal[1] == 25);
                CHECK(path.cost > 0);
            }
            else CHECK(result > 0);
        }
    }
    auto* global = GlobalMoveMap[0];
    global->isGateDisabledCallback = [](int) { return false; };
    global->isGateOpenCallback = [](int) { return true; };
    const auto start = global->calcArea(90, 40);
    const auto goal = global->calcArea(90, 140);
    REQUIRE(start >= 0);
    REQUIRE(goal >= 0);
    REQUIRE(start != goal);
    GlobalPathStep path[MAX_GLOBAL_PATH];
    auto before = mc2::path_work::expansions;
    REQUIRE(global->calcPath(start, goal, path, 90, 40, 90, 140) > 0);
    CHECK(mc2::path_work::expansions > before);
    global->useClosedAreas = false;
    for (long door = 0; door < global->numDoors; ++door)
        global->doors[door].open = false;
    before = mc2::path_work::expansions;
    CHECK(global->calcPath(start, goal, path, 90, 40, 90, 140) == 0);
    CHECK(mc2::path_work::expansions > before);
}

TEST_CASE("PathWorkProduction/replacement retains age position and source accounting") {
    MovementWorld world;
    auto& queue = *world.queue;
    queue.request(world.pilot.get(), 1, MOVEPARAM_INIT, 16);
    auto* original = queue.queueFront;
    original->enqueueFrame = MovePathManager_getFrameCounter() - 2;
    MovingPilot second;
    queue.request(&second, 2, MOVEPARAM_INIT, 17);
    queue.request(world.pilot.get(), 3, MOVEPARAM_JUMP, 18);
    CHECK(queue.queueFront == original);
    CHECK(queue.queueEnd == second.getMovePathRequest());
    CHECK(original->enqueueFrame == MovePathManager_getFrameCounter() - 2);
    CHECK(original->selectionIndex == 3);
    CHECK(original->moveParams == MOVEPARAM_JUMP);
    CHECK(MovePathManager::numPaths == 2);
    CHECK(MovePathManager::sourceTally[16] == 0);
    CHECK(MovePathManager::sourceTally[17] == 1);
    CHECK(MovePathManager::sourceTally[18] == 1);
    queue.remove(&second);
}

TEST_CASE("PathWorkProduction/empty and zero expansion requests reset each update") {
    MovementWorld world;
    auto& queue = *world.queue;
    const auto frame = MovePathManager_getFrameCounter();
    const auto before = mc2::path_work::expansions;
    queue.update();
    CHECK(MovePathManager_getFrameCounter() == frame + 1);
    std::array<MovingPilot, 9> pilots;
    for (auto& pilot : pilots) queue.request(&pilot, 0, MOVEPARAM_INIT, 16);
    CHECK(MovePathManager::numPaths == 9);
    queue.update(); // null vehicles cost zero expansions, but one tick solves at most kMaxSolvesPerTick (c08b3456d)
    CHECK(MovePathManager::numPaths == 9 - mc2::path_work::kMaxSolvesPerTick);
    queue.update(); // the remainder drains on the next tick
    CHECK(MovePathManager::numPaths == 0);
    CHECK(queue.queueFront == nullptr);
    CHECK(queue.queueEnd == nullptr);
    CHECK(mc2::path_work::expansions == before);
    queue.request(&pilots[0], 0, MOVEPARAM_INIT, 16);
    queue.update();
    CHECK(MovePathManager::numPaths == 0);
    CHECK(MovePathManager_getFrameCounter() == frame + 4);
}


TEST_CASE("State972/ground attack with no move goal requests a path only for a hidden point") {
    struct PointVehicle : GroundVehicle {
        bool visible = false;
        int pointQueries = 0, objectQueries = 0;
        glm::vec3 queried{0};
        bool lineOfSight(glm::vec3 point) override {
            ++pointQueries; queried = point; return visible;
        }
        bool lineOfSight(GameObjectPtr target, float = 0) override {
            ++objectQueries; return target && visible;
        }
        float getOrderedFireRange(long* = nullptr) override { return 0.0f; }
        void attach(MechWarrior& warrior) {
            pilot = &warrior; watchID = 1; teamId = 0; pathLocks = false;
            numWeapons = 1; attackRange = FIRERANGE_OPTIMAL;
        }
        ~PointVehicle() { pilot = nullptr; }
    };
    for (bool visible : {true, false}) {
        MovementWorld world;
        world.provisionPaths();
        PointVehicle vehicle;
        vehicle.attach(*world.pilot);
        glm::vec3 start = world.point(40);
        vehicle.setPosition(start);
        vehicle.visible = visible;
        world.objects->entries[1] = &vehicle;
        world.pilot->setVehicle(&vehicle);
        const auto point = world.point(42);
        world.pilot->attackGround(point);
        REQUIRE(world.pilot->getCurrentTarget() == nullptr);
        REQUIRE(world.pilot->getMoveGoal() == MOVEGOAL_NONE);
        REQUIRE(world.pilot->getMovePathRequest() == nullptr);
        CHECK(world.pilot->movementDecisionTree());
        CHECK(vehicle.pointQueries == 1);
        CHECK(vehicle.objectQueries == 0);
        CHECK(vehicle.queried == point);
        CHECK((world.pilot->getMovePathRequest() != nullptr) == !visible);
        CHECK(world.pilot->getMoveGoal() == (visible ? MOVEGOAL_NONE : MOVEGOAL_LOCATION));
        world.queue->remove(world.pilot.get());
        world.objects->entries[1] = world.mech.get();
        world.pilot->setVehicle(world.mech.get());
    }
}

namespace {
struct GateMover972 : GroundVehicle {
    GroundVehicleType type;
    bool jumping = false;
    int hits = 0;
    GateMover972() {
        teamId = 1; pilot = nullptr; pathLocks = false;
        type.setExtentRadius(1);
    }
    ObjectTypePtr getObjectType() override { return &type; }
    bool isJumping(glm::vec3* = nullptr) override { return jumping; }
    long calcHitLocation(GameObjectPtr, long, long, long) override { return 0; }
    long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override {
        CHECK(shot->damage == 250.0f); ++hits; return NO_ERR;
    }
};
struct ClosingAppearance972 : Appearance {
    long gesture = 3;
    void setObjectParameters(const glm::vec3&, float, long, long, long) override {}
    long getCurrentGestureId() override { return gesture; }
    void setGesture(unsigned long value) override { gesture = value; }
    bool getInTransition() override { return false; }
};
struct Gate972 : Gate {
    GateType type;
    float closingDamage = 0;
    Gate972() {
        teamId = 0; typeHandle = 1;
        numSubAreas0 = numSubAreas1 = 0;
        type.openRadius = 10; type.littleExtent = 10;
        setFlag(OBJECT_FLAG_JUSTCREATED, false);
        adoptAppearance(std::make_unique<ClosingAppearance972>());
    }
    ~Gate972() { releaseAppearance(); }
    ObjectTypePtr getObjectType() override { return &type; }
    long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override {
        closingDamage += shot->damage;
        return Gate::handleWeaponHit(shot, false);
    }
};
}

// Trigger paths: mclib/terrain.h, mclib/move.*, mclib/tacmap.cpp, mclib/msl.h.
namespace {
// Read before any mission code can change it.
const int32_t forestCostAtStart = MoveMap::forestCost;

struct GridPosition {
    int row = 0, col = 0;
    bool operator==(const GridPosition&) const = default;
};
GridPosition cellAt(float x, float y) {
    GridPosition cell;
    land->worldToCell(glm::vec3(x, y, 0.0f), cell.row, cell.col);
    return cell;
}
GridPosition tileAt(float x, float y) {
    GridPosition tile;
    land->worldToTile(glm::vec3(x, y, 0.0f), tile.row, tile.col);
    return tile;
}
glm::vec3 cellCentre(int row, int col) {
    glm::vec3 centre(7.0f, 8.0f, 9.0f);
    land->cellToWorld(row, col, centre);
    return centre;
}
bool closeTo(const glm::vec3& a, const glm::vec3& b, float tolerance) {
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}
constexpr float kLeft = -3840.0f, kTop = 3840.0f; // corner of cell (0,0) in MovementWorld

// A multi-shape whose records are plain nodes; the centre of node i is (i+1, i+1, i+1).
struct ShapeList : TG_MultiShape {
    std::vector<std::unique_ptr<TG_TypeNode>> types;
    TG_Animation animation;

    explicit ShapeList(const std::vector<const char*>& names) {
        std::vector<TG_ShapeRec>(names.size()).swap(shapeRecStore);
        listOfShapes = shapeRecStore.data();
        numTG_Shapes = static_cast<int>(names.size());
        for (int i = 0; i < numTG_Shapes; ++i) {
            auto& type = *types.emplace_back(std::make_unique<TG_TypeNode>());
            type.InitContentNode(names[i], "", glm::vec3(i + 1.0f), glm::vec3(0.0f));
            listOfShapes[i].node = type.CreateFrom();
            listOfShapes[i].parentNode = nullptr;
            listOfShapes[i].currentAnimation = &animation;
        }
    }
    ~ShapeList() { destroy(); } // the nodes go before the types they point to
    void setParent(int child, int parent) { listOfShapes[child].parentNode = &listOfShapes[parent]; }
    TG_Shape& node(int i) const { return *GetShapeRec(i)->node; }
};

struct RecordingNode : TG_TypeNode {
    bool alphaTest = false, filter = true;
    std::array<DWORD, 3> lights{};
    void SetAlphaTest(bool flag) override { alphaTest = flag; }
    void SetFilter(bool flag) override { filter = flag; }
    void SetLightRGBs(DWORD pink, DWORD green, DWORD yellow) override { lights = {pink, green, yellow}; }
};
struct TypeList : TG_TypeMultiShape {
    std::vector<RecordingNode*> nodes;
    explicit TypeList(int count) {
        bindTypeNodes(count);
        numTG_TypeShapes = count;
        for (int i = 0; i < count; ++i) {
            auto node = std::make_unique<RecordingNode>();
            node->init();
            nodes.push_back(node.get());
            adoptTypeNode(i, std::move(node));
        }
    }
};
}

TEST_CASE("State972/gate keeps the nearest living grounded collider in every order") {
    MovementWorld world;
    Gate972 gate;
    place972(gate, world.point(40));
    std::array<GateMover972, 3> movers;
    for (size_t i = 0; i != movers.size(); ++i)
        place972(movers[i], gate.getPosition() + glm::vec3(2.0f + 2.0f * i, 0, 0));
    std::array<int, 3> order{0, 1, 2};
    do {
        gate.closestObject = nullptr;
        for (int index : order) gate.type.handleCollision(&gate, &movers[index]);
        CHECK(gate.closestObject == &movers[0]);
    } while (std::next_permutation(order.begin(), order.end()));
    // Equal XY distance retains collision order, independent of altitude.
    place972(movers[1], gate.getPosition() + glm::vec3(-2, 0, 500));
    gate.closestObject = &movers[0];
    gate.type.handleCollision(&gate, &movers[1]);
    CHECK(gate.closestObject == &movers[0]);
    place972(movers[1], gate.getPosition() + glm::vec3(4, 0, 0));
    for (long status : {OBJECT_STATUS_DISABLED, OBJECT_STATUS_DESTROYED}) {
        movers[0].setStatus(status, true);
        gate.closestObject = &movers[0];
        gate.type.handleCollision(&gate, &movers[1]);
        CHECK(gate.closestObject == &movers[1]);
        gate.type.handleCollision(&gate, &movers[0]);
        CHECK(gate.closestObject == &movers[1]);
        movers[0].setStatus(OBJECT_STATUS_NORMAL, true);
    }
    movers[0].jumping = true;
    gate.closestObject = &movers[0];
    gate.type.handleCollision(&gate, &movers[1]);
    CHECK(gate.closestObject == &movers[1]);
    gate.type.handleCollision(&gate, &movers[0]);
    CHECK(gate.closestObject == &movers[1]);
}

TEST_CASE("State972/gate consumes the previous collision winner before clearing it") {
    MovementWorld world;
    world.saved.keep(turn); world.saved.keep(Team::home); world.saved.keep(MPlayer);
    world.saved.keep(weaponEffects);
    WeaponEffects effects; // no visual explosion resource in this CPU fixture
    weaponEffects = &effects;
    MPlayer = nullptr;
    turn = 1; // no terrain footprint writes needed for this closing transition
    RouteTeam team;
    Team::home = &team;
    Gate972 gate;
    place972(gate, world.point(40));
    // placed before the type table swap: Mover::setPosition looks its own type up
    GateMover972 nearer, farther;
    place972(nearer, gate.getPosition() + glm::vec3(2, 0, 0));
    place972(farther, gate.getPosition() + glm::vec3(20, 0, 0));
    ObjectTypeManager types;
    types.numObjectTypes = 2;
    types.tableStore = {nullptr, &gate.type};
    types.table = types.tableStore.data();
    world.objects->objTypeManager = &types;
    gate.type.handleCollision(&gate, &nearer);
    gate.type.handleCollision(&gate, &farther);
    gate.lockedClose = true;
    REQUIRE(gate.update());
    CHECK(nearer.hits == 10);
    CHECK(farther.hits == 0);
    CHECK(gate.closingDamage == gate.type.getDamageLvl() + 5);
    CHECK(gate.isDestroyed());
    CHECK(gate.closestObject == nullptr);
    ++turn;
    gate.update();
    CHECK(nearer.hits == 10);
    CHECK(gate.closestObject == nullptr);
    world.objects->objTypeManager = nullptr;
}

namespace {
// The load path: a fresh manager (Mission::load), then the TRIG payload the save wrote.
void reloadTriggerAreas(MovementWorld& world, const mc2::save::Bytes& bytes) {
    world.triggers = std::make_unique<TriggerAreaManager>();
    Mover::triggerAreaMgr = world.triggers.get();
    REQUIRE(world.triggers->restoreSection(bytes, TriggerAreaManager::kSectionVersion));
}
}  // namespace

TEST_CASE("TriggerAreaSave/areas a script added answer for a real mech after a load") {
    const auto previous = bindings();
    {
        MovementWorld world;
        world.provisionPaths();
        auto& saved = *world.triggers;
        const long team0 = saved.add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_TEAM), 0);
        const long anyMover = saved.add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_MOVER), 0);
        const long watch1 = saved.add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_MOVER), 1);
        const long commander7 = saved.add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_COMMANDER), 7);
        const long team1 = saved.add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_TEAM), 1);
        REQUIRE(team1 == 5);
        reloadTriggerAreas(world, saved.saveSection());
        auto& loaded = *Mover::triggerAreaMgr;
        for (long area : {team0, anyMover, watch1, commander7, team1}) CHECK_FALSE(loaded.isHit(area));
        auto inside = world.point(105);
        world.mech->setPosition(inside);
        CHECK(loaded.isHit(team0));
        CHECK(loaded.isHit(anyMover));
        CHECK(loaded.isHit(watch1));
        CHECK(loaded.isHit(commander7));
        CHECK_FALSE(loaded.isHit(team1));
    }
    CHECK(bindings() == previous);
}

TEST_CASE("TriggerAreaSave/a hit latched before the save answers after a load without a move") {
    const auto previous = bindings();
    {
        MovementWorld world;
        world.provisionPaths();
        const long area = world.triggers->add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_TEAM), 0);
        auto inside = world.point(105);
        world.mech->setPosition(inside);
        auto outside = world.point(40);
        world.mech->setPosition(outside);
        REQUIRE(world.triggers->isHit(area));
        reloadTriggerAreas(world, world.triggers->saveSection());
        CHECK(Mover::triggerAreaMgr->isHit(area));
    }
    CHECK(bindings() == previous);
}

TEST_CASE("TriggerAreaSave/the hit log line hands out no watch ID") {
    const auto previous = bindings();
    {
        std::array<GameObject*, 8> list{};
        MovementWorld world;
        world.provisionPaths();
        REQUIRE(world.objects->getMaxObjects() == 0);
        list[1] = world.mech.get();
        world.objects->widen(list.data(), 4);
        world.mech->dropWatchID();   // a mover that never reached addToRoster
        const long area = world.triggers->add(84, 100, 96, 110, std::to_underlying(TRIGGER_AREA_TEAM), 0);
        auto inside = world.point(105);
        world.mech->setPosition(inside);
        CHECK(world.triggers->isHit(area));
        CHECK(world.mech->getWatchID(false) == 0);
        CHECK(list[2] == nullptr);
        world.objects->narrow();
    }
    CHECK(bindings() == previous);
}

TEST_CASE("g10 cell outputs, distances and position calculation") {
    MovementWorld world;
    GameObject object, other;
    object.cellPositionRow = 90;
    object.cellPositionCol = 90;
    int row = -1, col = -1;
    object.getCellPosition(row, col);
    CHECK(row == 90); CHECK(col == 90);
    for (auto offset : std::array<std::array<int, 2>, 5>{{{0,0}, {3,5}, {5,3}, {-3,-5}, {-5,-3}}}) {
        glm::vec3 point;
        land->cellToWorld(90 + offset[0], 90 + offset[1], point);
        other.setPosition(point);
        const long expected = offset[0] == 0 ? 0 : 5;
        CHECK(object.cellDistanceFrom(point) == expected);
        CHECK(object.cellDistanceFrom(&other) == expected);
        point.z += 400;
        CHECK(object.cellDistanceFrom(point) == expected);
    }
    for (int column : {60, 100}) {
        auto point = world.point(column);
        object.setPosition(point);
        land->worldToCell(point, row, col);
        CHECK(object.cellPositionRow == row); CHECK(object.cellPositionCol == col);
        int tr, tc, cr, cc;
        land->worldToTileCell(point, tr, tc, cr, cc);
        CHECK(object.d_vertexNum == tr * Terrain::realVerticesMapSide + tc);
    }
    const auto vertex = object.d_vertexNum;
    object.setPosition(world.point(40), false);
    CHECK(object.cellPositionRow == row); CHECK(object.cellPositionCol == col);
    CHECK(object.d_vertexNum == vertex);
    CHECK(object.getPosition().x == world.point(40).x);
    object.cellPositionRow = 7; object.cellPositionCol = 11;
    object.getCellPosition(row, col);
    CHECK(row == 7); CHECK(col == 11);
}

TEST_CASE("g10 base block coordinates and empty contacts") {
    MovementWorld world;
    GameObject object;
    struct Sample { float x, y; int block, vertex; };
    for (auto s : {Sample{0,0,4,190}, Sample{-0.5f,-0.5f,4,190},
                   Sample{-128,128,4,169}, Sample{1280,0,5,180}}) {
        object.setPosition(glm::vec3(s.x, s.y, 0), false);
        int block = -1, vertex = -1;
        object.getBlockAndVertexNumber(block, vertex);
        CHECK(block == s.block); CHECK(vertex == s.vertex);
    }
    int contacts[] = {37, 37, 37};
    CHECK(object.getContacts(contacts, 0, 0) == 0);
    for (int contact : contacts) CHECK(contact == 37);
}

TEST_CASE("g10 vehicle inherits GUI state and exposes its interface name") {
    MovementWorld world;
    GroundVehicle vehicle;
    GameObject* object = &vehicle;
    object->setOnGUI(true); CHECK(object->isOnGUI());
    object->setOnGUI(false); CHECK_FALSE(object->isOnGUI());
    std::strcpy(vehicle.longName, "g10 vehicle");
    Mover* mover = &vehicle;
    CHECK(std::strcmp(mover->getIfaceName(), "g10 vehicle") == 0);
}
TEST_CASE("g10 terrain subclasses dispatch to stored block and vertex") {
    MovementWorld world;
    TerrainObject terrain;
    Building building;
    Gate gate;
    auto turret = std::make_unique<Turret>(); // match the engine's zero-filled allocation (lightId is not set by init)
    for (TerrainObject* object : std::array<TerrainObject*, 4>{&terrain, &building, &gate, turret.get()}) {
        object->blockNumber = 4; object->vertexNumber = 9;
        object->setPosition(glm::vec3(0, 0, 0), false);
        GameObject* base = object;
        int block = -1, vertex = -1;
        base->getBlockAndVertexNumber(block, vertex);
        CHECK(block == 4); CHECK(vertex == 9);
    }
}

TEST_CASE("g10 special building classification uses both alarm settings") {
    MovementWorld world;
    struct TestBuilding : Building {
        BuildingType type;
        ObjectTypePtr getObjectType() override { return &type; }
    } object;
    object.type.perimeterAlarmRange = object.type.perimeterAlarmTimer = 0;
    object.type.lookoutTowerRange = object.type.sensorRange = 0;
    CHECK_FALSE(object.isSpecialBuilding());
    object.type.perimeterAlarmRange = 1;
    CHECK_FALSE(object.isSpecialBuilding());
    object.type.perimeterAlarmTimer = 1;
    CHECK(object.isSpecialBuilding());
    object.type.perimeterAlarmRange = 0;
    CHECK_FALSE(object.isSpecialBuilding());
    object.type.perimeterAlarmTimer = 0;
    object.type.lookoutTowerRange = 1;
    CHECK(object.isSpecialBuilding());
    object.type.lookoutTowerRange = 0;
    object.type.sensorRange = 1;
    CHECK(object.isSpecialBuilding());
}

TEST_CASE("TerrainGrid/world positions map to cells and tiles, truncated toward zero and without a limit") {
    MovementWorld world;
    CHECK(cellAt(kLeft, kTop) == GridPosition{0, 0});
    CHECK(cellAt(kLeft + 42, kTop - 42) == GridPosition{0, 0});
    CHECK(cellAt(kLeft + 43, kTop - 43) == GridPosition{1, 1});
    CHECK(cellAt(kLeft + 43, kTop) == GridPosition{0, 1});
    CHECK(cellAt(kLeft - 42, kTop + 42) == GridPosition{0, 0});
    CHECK(cellAt(kLeft - 43, kTop + 43) == GridPosition{-1, -1});
    CHECK(cellAt(0, 0) == GridPosition{90, 90});
    CHECK(cellAt(kLeft + 7679, kTop - 7679) == GridPosition{179, 179});
    CHECK(cellAt(kLeft + 7680, kTop - 7680) == GridPosition{180, 180});

    CHECK(tileAt(kLeft + 127, kTop - 127) == GridPosition{0, 0});
    CHECK(tileAt(kLeft + 128, kTop - 128) == GridPosition{1, 1});
    CHECK(tileAt(kLeft + 128, kTop) == GridPosition{0, 1});
    CHECK(tileAt(kLeft - 127, kTop + 127) == GridPosition{0, 0});
    CHECK(tileAt(kLeft - 128, kTop + 128) == GridPosition{-1, -1});
    CHECK(tileAt(0, 0) == GridPosition{30, 30});
    CHECK(tileAt(kLeft + 7680, kTop - 7680) == GridPosition{60, 60});
}

TEST_CASE("TerrainGrid/cells map to the world position of their centre") {
    MovementWorld world;
    CHECK(closeTo(cellCentre(0, 0), {-3818.667f, 3818.667f, 0.0f}, 0.01f));
    CHECK(closeTo(cellCentre(90, 90), {21.333f, -21.333f, 0.0f}, 0.01f));
    for (const auto& [row, col] : {std::pair{-1, 0}, std::pair{0, -1}, std::pair{180, 0}, std::pair{0, 180}})
        CHECK(cellCentre(row, col) == glm::vec3(0.0f));
    int wrong = 0;
    for (int row = 0; row < 180; ++row)
        for (int col = 0; col < 180; ++col) {
            const auto centre = cellCentre(row, col);
            wrong += !(cellAt(centre.x, centre.y) == GridPosition{row, col});
        }
    CHECK(wrong == 0);

    glm::vec3 position(7.0f, 8.0f, 9.0f);
    land->tileCellToWorld(30, 30, 2, 2, position);
    CHECK(closeTo(position, {106.667f, -106.667f, 0.0f}, 0.01f));
#ifndef _DEBUG // a debug build stops at a bad index
    for (const auto& bad : {std::array{-1, 0, 0, 0}, std::array{0, 60, 0, 0}, std::array{0, 0, -1, 0}, std::array{0, 0, 0, 3}}) {
        position = glm::vec3(7.0f, 8.0f, 9.0f);
        land->tileCellToWorld(bad[0], bad[1], bad[2], bad[3], position);
        CHECK(position == glm::vec3(7.0f, 8.0f, 9.0f));
    }
#endif
}

TEST_CASE("TerrainGrid/tactical map positions stay inside the map rectangle") {
    MovementWorld world;
    auto mapped = [](float x, float y) {
        glm::vec3 position(x, y, 0.0f);
        gos_VERTEX vertex{};
        TacMap::worldToTacMap(position, 10, 20, 200, 100, vertex);
        return glm::vec3(vertex.x, vertex.y, 0.0f);
    };
    CHECK(closeTo(mapped(kLeft, kTop), {10.0f, 20.0f, 0.0f}, 0.001f));
    CHECK(closeTo(mapped(0, 0), {110.0f, 70.0f, 0.0f}, 0.001f));
    CHECK(closeTo(mapped(-20000, 20000), {10.0f, 20.0f, 0.0f}, 0.001f));
    CHECK(closeTo(mapped(20000, -20000), {210.0f, 120.0f, 0.0f}, 0.001f));
}

TEST_CASE("MissionMapCells/passability by position, false off the map") {
    MovementWorld world;
    CHECK(GameMap->getPassable(cellCentre(90, 90)));
    CHECK_FALSE(GameMap->getPassable(cellCentre(91, 90)));
    CHECK_FALSE(GameMap->getPassable(glm::vec3(kLeft - 10000, 0.0f, 0.0f)));
    CHECK_FALSE(GameMap->getPassable(glm::vec3(0.0f, kTop + 10000, 0.0f)));
}

TEST_CASE("MissionMapCells/placeObject blocks a box that grows with the radius") {
    MovementWorld world;
    auto blockedBy = [](const glm::vec3& position, float radius) {
        MissionMap map;
        map.init(20, 20);
        for (long row = 0; row < 20; ++row)
            for (long col = 0; col < 20; ++col) map.setPassable(row, col, true);
        CHECK(map.placeObject(position, radius) == NO_ERR);
        int blocked = 0;
        for (long row = 0; row < 20; ++row)
            for (long col = 0; col < 20; ++col) blocked += !map.getPassable(row, col);
        return blocked;
    };
    const auto middle = cellCentre(10, 10);
    CHECK(blockedBy(middle, 4.0f) == 0); // less than half a cell
    CHECK(blockedBy(middle, 5.0f) == 1);
    CHECK(blockedBy(middle, 8.6f) == 1);
    CHECK(blockedBy(middle, 17.1f) == 9);
    CHECK(blockedBy(cellCentre(0, 0), 17.1f) == 4);
    CHECK(blockedBy(glm::vec3(10000.0f, 10000.0f, 0.0f), 17.1f) == 0);
}

TEST_CASE("RelativePosition/the ray stops at the first cell of the other kind") {
    MovementWorld world;
    const auto start = cellCentre(90, 90);
    auto from = [&](float angle, float metres, unsigned long flags) {
        const auto result = relativePositionToPoint(start, angle, metres, flags);
        CHECK(result.z == land->getTerrainElevation(glm::vec3(result.x, result.y, 0.0f)));
        return result;
    };
    auto distance = [&](const glm::vec3& point) { return std::hypot(point.x - start.x, point.y - start.y); };

    // Row 90 is the passable strip: along it the ray gets as far as the last step before the target.
    const auto oneWay = from(90.0f, 20.0f, RELPOS_FLAG_PASSABLE_START);
    const auto otherWay = from(-90.0f, 20.0f, RELPOS_FLAG_PASSABLE_START);
    for (const auto& result : {oneWay, otherWay}) {
        CHECK(cellAt(result.x, result.y).row == 90);
        CHECK(distance(result) > 78.0f);
        CHECK(distance(result) < 101.0f);
    }
    CHECK((oneWay.x - start.x) * (otherWay.x - start.x) < 0.0f);
    CHECK(distance(from(0.0f, 20.0f, RELPOS_FLAG_PASSABLE_START)) <= 21.4f);

    // Without the flag the ray comes back from the target: a passable target is the answer itself.
    CHECK(distance(from(90.0f, 20.0f, 0)) == doctest::Approx(100.2f).epsilon(0.0001));
    // A blocked one gives the last blocked sample before the strip.
    const auto blocked = from(0.0f, 40.0f, 0);
    CHECK(distance(blocked) == doctest::Approx(29.73f).epsilon(0.005));
    CHECK(cellAt(blocked.x, blocked.y) == GridPosition{91, 90});

    for (const unsigned long flags : {0ul, static_cast<unsigned long>(RELPOS_FLAG_PASSABLE_START)}) {
        const auto same = from(45.0f, 0.0f, flags);
        CHECK(same.x == start.x);
        CHECK(same.y == start.y);
    }
}

TEST_CASE("RelativePosition/a result at the border moves one tile into the map") {
    MovementWorld world;
    GameMap->setPassable(0, 90, true);
    GameMap->setPassable(1, 90, true);
    const auto border = relativePositionToPoint(cellCentre(1, 90), 180.0f, 100.0f, RELPOS_FLAG_PASSABLE_START);
    CHECK(border.y == 3712.0f);
    const auto outside = relativePositionToPoint(cellCentre(90, 90), 90.0f, 2000.0f, 0);
    CHECK(std::abs(outside.x) <= 3712.0f);
    CHECK(std::abs(outside.y) <= 3712.0f);
}

TEST_CASE("MoveMapForestCost/starts at 50 and is shared by all maps") {
    CHECK(forestCostAtStart == 50);
    SavedGlobals saved;
    saved.keep(MoveMap::forestCost);
    const auto first = std::make_unique<MoveMap>(), second = std::make_unique<MoveMap>();
    first->forestCost = 77;
    CHECK(second->forestCost == 77);
}

TEST_CASE("MissionMapPackets/three 4-byte values and the cells, read back by init") {
    MovementWorld world;
    MissionMap map;
    CHECK(map.write(nullptr) == 4);
    map.init(5, 7);
    map.planet = 3;
    map.setPassable(0, 0, true);
    map.setPassable(4, 6, true);
    map.setLocalHeight(2, 3, 5);
    bool tagged = false;
    SUBCASE("raw cells") {}
    SUBCASE("tagged cells") { tagged = true; }

    struct Scratch {
        std::string path = (std::filesystem::temp_directory_path() / "mc2_missionmap_packets_scratch.pak").string();
        ~Scratch() { std::remove(path.c_str()); }
    } scratch;
    {
        PacketFile out;
        REQUIRE(out.create(scratch.path.c_str()) == NO_ERR);
        out.reserve(6);
        unsigned char unrelated[4]{};
        for (int packet = 0; packet < 2; ++packet) REQUIRE(out.writePacket(packet, unrelated, sizeof(unrelated)) > 0);
        CHECK(map.write(&out, 2, tagged) == 4);
        out.close();
    }
    PacketFile in;
    REQUIRE(in.open(scratch.path.c_str()) == NO_ERR);
    auto packetBytes = [&](int packet) {
        REQUIRE(in.seekPacket(packet) == NO_ERR);
        std::vector<unsigned char> bytes(in.getPacketSize());
        in.readPacket(packet, bytes.data());
        return bytes;
    };
    CHECK(packetBytes(2) == std::vector<unsigned char>{5, 0, 0, 0});
    CHECK(packetBytes(3) == std::vector<unsigned char>{7, 0, 0, 0});
    CHECK(packetBytes(4) == std::vector<unsigned char>{3, 0, 0, 0});
    CHECK(packetBytes(5).size() == (tagged ? 12u : 0u) + 4u * 35u);

    MissionMap loaded;
    REQUIRE(loaded.init(&in, 2, tagged) == 4);
    CHECK(loaded.height == 5);
    CHECK(loaded.width == 7);
    CHECK(loaded.planet == 3);
    for (long row = 0; row < 5; ++row)
        for (long col = 0; col < 7; ++col) CHECK(loaded.getCell(row, col)->data == map.getCell(row, col)->data);
}

TEST_CASE("ShapeLoops/an empty multi-shape accepts every call") {
    ShapeList none(std::vector<const char*>{});
    none.ScaleShape(2.0f);
    none.ClearAnimation();
    none.SetARGBHighLight(0xff112233);
    none.SetLightsOut(true);
    CHECK(none.GetRootNodeCenter() == glm::vec3(0.0f));
    CHECK(none.GetNodeNameId("Hip") == -1);
    TypeList noTypes(0);
    noTypes.SetAlphaTest(true);
    noTypes.SetFilter(false);
    noTypes.SetLightRGBs(1, 2, 3);
    CHECK(noTypes.GetNumShapes() == 0);
}

TEST_CASE("ShapeLoops/setters reach every node") {
    ShapeList shapes(std::vector<const char*>{"Hip", "hitnode", "HITNODE"});
    auto scales = [&] {
        return std::array{shapes.node(0).GetShapeScalarValue(), shapes.node(1).GetShapeScalarValue(),
                          shapes.node(2).GetShapeScalarValue()};
    };
    shapes.ScaleShape(2.0f);
    CHECK(scales() == std::array{2.0f, 2.0f, 2.0f});
    shapes.ScaleShape(-1.0f);
    shapes.ScaleShape(std::nanf(""));
    CHECK(scales() == std::array{2.0f, 2.0f, 2.0f});
    shapes.ScaleShape(0.0f);
    CHECK(scales() == std::array{0.0f, 0.0f, 0.0f});

    shapes.SetARGBHighLight(0xff112233);
    shapes.SetLightsOut(true);
    for (int i = 0; i < 3; ++i) {
        CHECK(shapes.node(i).GetARGBHighlight() == 0xff112233);
        CHECK(shapes.node(i).GetLightsOut());
        CHECK(shapes.GetShapeRec(i)->currentAnimation == &shapes.animation);
    }
    shapes.ClearAnimation();
    for (int i = 0; i < 3; ++i) CHECK(shapes.GetShapeRec(i)->currentAnimation == nullptr);

    TypeList types(3);
    types.SetAlphaTest(true);
    types.SetFilter(false);
    types.SetLightRGBs(1, 2, 3);
    for (const auto* node : types.nodes) {
        CHECK(node->alphaTest);
        CHECK_FALSE(node->filter);
        CHECK(node->lights == std::array<DWORD, 3>{1, 2, 3});
    }
}

TEST_CASE("ShapeLoops/the last root gives the centre and the first name match gives the index") {
    ShapeList shapes(std::vector<const char*>{"Hip", "hitnode", "HITNODE"});
    shapes.setParent(1, 0);
    CHECK(shapes.GetRootNodeCenter() == glm::vec3(3.0f));
    shapes.setParent(2, 0);
    CHECK(shapes.GetRootNodeCenter() == glm::vec3(1.0f));
    CHECK(shapes.GetNodeNameId("HitNode") == 1);
    CHECK(shapes.GetNodeNameId("Hip") == 0);
    CHECK(shapes.GetNodeNameId("torso") == -1);
    CHECK(shapes.GetNodeNameId("") == -1);
}
