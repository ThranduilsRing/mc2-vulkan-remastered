#include "doctest.h"
#include <type_traits>
#include "mission.h"
#include "game_rules.h"
#include "weaponbolt.h"
#include <cstring>
#include <memory>
#include <new>

TEST_CASE("weapon bolt master id is bounded above and below before indexing the master list")
{
    CHECK(weaponBoltMasterIdInRange(0, 5));
    CHECK(weaponBoltMasterIdInRange(4, 5));
    CHECK_FALSE(weaponBoltMasterIdInRange(5, 5));
    CHECK_FALSE(weaponBoltMasterIdInRange(-1, 5));
    CHECK_FALSE(weaponBoltMasterIdInRange(2147483647, 5));
    CHECK_FALSE(weaponBoltMasterIdInRange(0, 0)); // offline decoders: empty master list
}

TEST_CASE("an object constructed after a load starts with no view and no threat") {
    // A load leaves initialize off, so GameObject::init skips its view and threat reset: the members must start clean on their own.
    struct RestoreInitialize {
        bool previous = GameObject::initialize;
        ~RestoreInitialize() { GameObject::initialize = previous; }
    } restore;
    GameObject::setInitialize(false);
    alignas(WeaponBolt) unsigned char storage[sizeof(WeaponBolt)];
    std::memset(storage, 0xCD, sizeof(storage));
    auto* bolt = ::new (static_cast<void*>(storage)) WeaponBolt;
    CHECK(bolt->appearance == nullptr);
    CHECK(bolt->threatRating == 0);
    std::destroy_at(bolt);
}
#include "carnage.h"
#include "game_rules.h"
#include "test_repo_root.h"
#include "collsn.h"
#include "weaponfx.h"
#include "heap.h"
#include "team.h"
#include "comndr.h"
#include "mission_load_frame.h"
#include "combat_clock_archive.h"
#include "watch_list_save_data.h"
#include "object_slot_codec.h"
#include "logisticsdialog.h"
#include "logisticsdata.h"
#include "mech.h"
#include "contact.h"
#include "fx_packet_derive.h"
#include "missile_model_core.h"
#include "warrior.h"
#include <bit>
#include <array>
#include <cstdlib>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <process.h>

extern "C" void mc2FreezeMoversSet(int, long);
extern bool renderObjects;
extern char TeamRelations[MAX_TEAMS][MAX_TEAMS];
extern char versionStamp[];

// MasterComponent keeps form/health private; the explicit-instantiation access trick (no layout or ODR change) lets fixtures seed them.
template <class Tag, auto Member> struct ComponentPeek { friend constexpr decltype(Member) peek(Tag) { return Member; } };
struct PeekForm { friend constexpr ComponentFormType MasterComponent::* peek(PeekForm); };
struct PeekHealth { friend constexpr char MasterComponent::* peek(PeekHealth); };
using ComponentName = char[MAXLEN_COMPONENT_NAME];
struct PeekName { friend constexpr ComponentName MasterComponent::* peek(PeekName); };
template struct ComponentPeek<PeekForm, &MasterComponent::form>;
template struct ComponentPeek<PeekName, &MasterComponent::name>;
template struct ComponentPeek<PeekHealth, &MasterComponent::health>;

TEST_CASE("heat production/real mech Save and Load preserve heat on reused objects and clear legacy state") {
    using namespace mc2::save;
    struct Mech : BattleMech {
        BattleMechType type;
        Mech() { type.setAppearanceTypeName("heat-save-test-missing"); }
        ObjectTypePtr getObjectType() override { return &type; }
    };
    const bool oldInitialize = GameObject::initialize;
    GameObject::initialize = true;
    auto oldSensors = std::move(SensorManager);
    SensorManager = std::make_unique<SensorSystemManager>();
    SensorManager->init(false);
    auto* oldComponents = MasterComponent::masterList;
    MasterComponent component;
    component.setSensorRange(0);
    MasterComponent::masterList = &component;
    auto* oldPilot = MechWarrior::warriorList[0];
    MechWarrior pilot;
    MechWarrior::warriorList[0] = &pilot;
    const auto path = (std::filesystem::temp_directory_path() / "heat-mech-save.ims").string();
    {
        Mech mech;
        MechRecord seed;
        seed.value.teamId = -1;
        seed.value.screenPos = Stuff::Vector4D(0, 0, 0, 0);
        seed.load(mech);
        auto releaseSensor = [&] { SensorManager->freeSensor(mech.sensorSystem); mech.sensorSystem = nullptr; };
        releaseSensor();
        mech.heatState.heatMilli = 12345;
        mech.heatState.alphaMask.set(64); mech.heatState.alphaMask.set(71);
        mech.heatState.alphaExpireTick = 777;
        mech.chassisHeatPoints = 30; mech.heatSinkAdjustmentPoints = 12; // lab sinks the legacy inventory omits; this fixture has no logistics
        mech.weaponsMountedByLocation = true;
        PacketFile file;
        REQUIRE(file.create(path.c_str()) == NO_ERR);
        file.reserve(1); mech.Save(&file, 0); file.close();
        REQUIRE(file.open(path.c_str()) == NO_ERR);
        file.seekPacket(0);
        Bytes bytes(file.getPacketSize());
        REQUIRE(file.readPacket(0, bytes.data()) == bytes.size());
        file.close();
        MechRecord saved;
        REQUIRE(decodeTaggedRecord(bytes, saved, mechTag));
        REQUIRE(saved.version == 3);
        for (int repeat = 0; repeat < 2; ++repeat) {
            mech.heatState.heatMilli = 99999; mech.heatState.alphaMask.set();
            mech.chassisHeatPoints = mech.heatSinkAdjustmentPoints = 0;
            mech.weaponsMountedByLocation = false;
            saved.load(mech);
            CHECK(mech.weaponsMountedByLocation);
            CHECK(mech.heatState.heatMilli == 12345);
            CHECK(mech.heatState.alphaMask == saved.heat.alphaMask);
            CHECK(mech.heatState.alphaExpireTick == 777);
            CHECK(mech.heatSinkAdjustmentPoints == 12); CHECK(mech.heatState.capacity == 42000);
            releaseSensor();
        }
        saved.version = 1;
        REQUIRE(decodeTaggedRecord(encodeTaggedRecord(saved, mechTag), saved, mechTag));
        mech.heatState.heatMilli = 123; mech.heatState.alphaMask.set();
        saved.load(mech);
        CHECK_FALSE(mech.weaponsMountedByLocation);
        CHECK(mech.heatState.heatMilli == 0); CHECK(mech.heatState.alphaMask.none());
        CHECK(mech.heatState.alphaExpireTick == 0);
        CHECK(mech.heatSinkAdjustmentPoints == 0); // legacy records re-derive
        releaseSensor();
        MechData native = saved.value; // native legacy ABI, without an extension
        // Bins are relinked only on a mech and Load takes the class from the record, which a saved mech always carries; this fixture never ran init().
        native.objectClass = BATTLEMECH;
        mech.heatState.heatMilli = 123; mech.heatState.alphaMask.set(); mech.heatState.alphaExpireTick = 9;
        native.moveLevel = 3;
        native.numArmorLocations = MAX_MOVER_ARMOR_LOCATIONS + 1;
        native.numAmmos = native.numAmmoTypes = 1;
        native.inventory[0].masterID = native.ammoTypeTotal[0].masterId = 0;
        native.inventory[0].amount = 2;
        native.inventory[0].ammoIndex = -1;
        mech.Load(&native);
        CHECK(mech.getMoveLevel() == 0);
        CHECK(mech.numArmorLocations == MAX_MOVER_ARMOR_LOCATIONS);
        CHECK(mech.inventory[0].ammoIndex == 0);
        CHECK(mech.heatState.heatMilli == 0); CHECK(mech.heatState.alphaMask.none());
        CHECK(mech.heatState.alphaExpireTick == 0);
        native.nullSignature = 64; // a 0.2.0 save of a script-hidden mech
        mech.Load(&native);
        CHECK(mech.sensorHiddenByScript());
        mech.setSensorVisible(true);
        CHECK(mech.nullSignature == 255);
        releaseSensor();
    }
    std::filesystem::remove(path);
    MechWarrior::warriorList[0] = oldPilot;
    MasterComponent::masterList = oldComponents;
    SensorManager = std::move(oldSensors);
    GameObject::initialize = oldInitialize;
}

TEST_CASE("heat production/capacity re-derive keeps heat and tracks sink loss and recovery") {
    using namespace mc2::save;
    struct Mech : BattleMech {
        BattleMechType type;
        Mech() { type.setAppearanceTypeName("heat-capacity-test-missing"); }
        ObjectTypePtr getObjectType() override { return &type; }
    };
    const bool oldInitialize = GameObject::initialize;
    GameObject::initialize = true;
    auto oldSensors = std::move(SensorManager);
    SensorManager = std::make_unique<SensorSystemManager>();
    SensorManager->init(false);
    auto* oldComponents = MasterComponent::masterList;
    MasterComponent components[2];
    components[0].setSensorRange(0);
    components[1].*peek(PeekForm{}) = COMPONENT_FORM_HEATSINK;
    components[1].*peek(PeekHealth{}) = 1;
    components[1].setHeatDissipation(3.0f);
    MasterComponent::masterList = components;
    auto* oldPilot = MechWarrior::warriorList[0];
    MechWarrior pilot;
    MechWarrior::warriorList[0] = &pilot;
    {
        Mech mech;
        MechRecord seed;
        seed.value.teamId = -1;
        seed.value.screenPos = Stuff::Vector4D(0, 0, 0, 0);
        seed.load(mech);
        SensorManager->freeSensor(mech.sensorSystem); mech.sensorSystem = nullptr;
        mech.numOther = 1;
        mech.inventory[0].masterID = 1;
        mech.inventory[0].health = 1;
        mech.inventory[0].disabled = false;
        mech.rederiveHeatCapacity();
        const auto full = mech.heatState.capacity;
        CHECK(full > 0);
        mech.heatState.heatMilli = 555; mech.heatState.alphaMask.set(3); mech.heatState.alphaExpireTick = 42;
        mech.inventory[0].disabled = true; // sink destroyed
        mech.recomputeHeatCapacity();
        CHECK(mech.heatState.capacity < full);
        mech.inventory[0].disabled = false; // Mover::recover / repairAll restore it
        mech.recomputeHeatCapacity();
        CHECK(mech.heatState.capacity == full);
        mech.rederiveHeatCapacity(); // post-logistics save-load pass
        CHECK(mech.heatState.capacity == full);
        CHECK(mech.heatState.heatMilli == 555);
        CHECK(mech.heatState.alphaMask.test(3));
        CHECK(mech.heatState.alphaExpireTick == 42);
        mech.restoreHeatCapacity(); // object restore path still starts cold
        CHECK(mech.heatState.heatMilli == 0);
        CHECK(mech.heatState.capacity == full);
    }
    MechWarrior::warriorList[0] = oldPilot;
    MasterComponent::masterList = oldComponents;
    SensorManager = std::move(oldSensors);
    GameObject::initialize = oldInitialize;
}

struct CombatRetirementSeam {
    static bool rejects(Mission& owner, const char* path) {
        MissionLoadFrame frame{};
        frame.loadFileName = path;
        return owner.openSaveFile(frame);
    }
    static bool rejectsVersion(Mission& owner, const char* path) {
        MissionLoadFrame frame{};
        frame.loadFileName = path;
        return owner.openSaveFile(frame) && frame.incompatibleSave;
    }
    static bool reportsOpenFailure(Mission& owner, const char* path) {
        MissionLoadFrame frame{};
        frame.loadFileName = path;
        return owner.openSaveFile(frame) && frame.openFailed && !frame.incompatibleSave;
    }
    static void loadMovement(Mission& owner, MissionLoadFrame& frame) { owner.loadMovement(frame); }
    static void runMission(Mission& owner, const char* name) { std::snprintf(owner.missionFileName, sizeof(owner.missionFileName), "%s", name); }
    static void update(Mission& owner) { owner.updateObjectManager(); }
    static void complete(Mission& owner) { owner.completeOrderSimulationTick(); }
    static void reinit(Mission& owner) { owner.initTeamRelations(MissionLoadType::MISSION_LOAD_SP_QUICKSTART); }
    // Mission teardown also shuts down ABL and the renderer, absent in this fixture.
    union Storage {
        Mission owner;
        Storage() : owner() {}
        ~Storage() { CombatRetirementSeam::release(owner); }
    };
    static void release(Mission& owner) {
        std::destroy_at(&owner.orderIngress); std::destroy_at(&owner.orderRecipients);
        std::destroy_at(&owner.authoredMissionText); std::destroy_at(&owner.authoredOpordPilots);
        std::destroy_at(&owner.authoredRoutes); std::destroy_at(&owner.routeExecutions);
        std::destroy_at(&owner.rejectedRouteSignals); std::destroy_at(&owner.authoredDiagnostics);
        std::destroy_at(&owner.orderFixtureReceipt);
    }
};

TEST_CASE("Quick Load reports a missing file separately from a version mismatch") {
    CombatRetirementSeam::Storage storage;
    CHECK(CombatRetirementSeam::reportsOpenFailure(storage.owner, "tests/fixtures/saves/missing-quicksave.ims"));
}

TEST_CASE("save fixtures: shipped legacy mod saves refuse before teardown") {
    CombatRetirementSeam::Storage storage;
    CHECK(CombatRetirementSeam::rejectsVersion(storage.owner,
        "tests/fixtures/saves/omnitech-testgame.ims"));
    for (int index : {1, 2, 3, 4, 5, 7}) {
        auto path = std::format("tests/fixtures/saves/after_mc2_{:02}.fit", index);
        REQUIRE(std::filesystem::is_regular_file(path));
        CHECK_FALSE(isCorrectVersionCampaignSave(path));
    }
}

// A refused saved move map abandons the load (STOP only logs): no null GlobalMoveMap dereference, the frame is incompatible.
TEST_CASE("save load: a refused saved move map marks the save incompatible instead of dereferencing null maps") {
    CombatRetirementSeam::Storage storage;
    const auto path = (std::filesystem::temp_directory_path() / "mc2_refused_move_save.pak").string();
    {
        PacketFile out; REQUIRE(out.create(path.c_str()) == NO_ERR); out.reserve(1);
        const char junk[8] = {};
        REQUIRE(out.writePacket(0, reinterpret_cast<MemoryPtr>(const_cast<char*>(junk)), sizeof(junk)) > 0);
    }
    auto frame = std::make_unique<MissionLoadFrame>();
    REQUIRE(frame->loadFile.open(path.c_str()) == NO_ERR);
    frame->currentPacket = 0;
    CombatRetirementSeam::loadMovement(storage.owner, *frame);
    CHECK(frame->incompatibleSave);
    CHECK(GameMap == nullptr);
    CHECK(GlobalMoveMap[0] == nullptr);
    frame->loadFile.close();
    std::remove(path.c_str());
}

TEST_CASE("save list: all rows beyond the old 128 limit can be selected") {
    aListBox list;
    for (int i = 0; i < 130; ++i) CHECK(list.AddItem(std::make_unique<aListItem>()) == i);
    CHECK(list.GetItem(129) != nullptr);
    list.removeAllItems(true);
}

// LOAD FROM FILE: the load-by-path entry takes the known-good save and refuses damaged copies before any teardown.
TEST_CASE("load from file: validateSaveFileForLoad accepts a generated good save, rejects junk, missing, truncated and over-long paths") {
    const auto dir = std::filesystem::temp_directory_path() / "mc2_load_from_file_test";
    std::filesystem::create_directories(dir);
    // Junk and missing never depend on a fixture save.
    const auto junk = dir / "junk.fit";
    { std::ofstream(junk) << "not a save"; }
    CHECK_FALSE(validateSaveFileForLoad(junk.string()));
    CHECK_FALSE(validateSaveFileForLoad((dir / "missing.fit").string()));
    // The known-good save is generated here: version stamp, a General block and the FITend terminator.
    const auto good = dir / "good.fit";
    { std::ofstream(good) << "FITini\n\n[Version]\nl VersionNumber = 10004\n\n[General]\nst Name = \"fixture\"\nl Funds = 100\n\nFITend\n"; }
    CHECK(validateSaveFileForLoad(good.string()));
    const auto roster = dir / "roster.fit";
    const std::string prefix = "FITini\n[Version]\nl VersionNumber = 10005\n[General]\nl InventoryCount = 2\n[Inventory0]\nst Variant = \"X\"\n";
    for (const auto* tail : {"FITend\n", "[Inventory1]\nst Variant = \"FITend\"\n", "[Inventory1]\nFITend\njunk"}) {
        std::ofstream(roster) << prefix << tail;
        CHECK_FALSE(validateSaveFileForLoad(roster.string()));
    }
    std::ofstream(roster) << prefix << "[Inventory1]\nst Variant = \"Y\"\nFITend \n";
    CHECK(validateSaveFileForLoad(roster.string()));
    const auto unicode = dir / u8"Jos\u00e9-\u4fdd\u5b58.fit";
    std::filesystem::copy_file(good, unicode, std::filesystem::copy_options::overwrite_existing);
    const auto utf8 = unicode.u8string();
    CHECK(validateSaveFileForLoad(std::string(utf8.begin(), utf8.end())));
    const auto size = std::filesystem::file_size(good);
    for (const auto keep : {size - 8, size / 2, std::uintmax_t{3}}) {
        const auto cut = dir / "cut.fit";
        std::filesystem::copy_file(good, cut, std::filesystem::copy_options::overwrite_existing);
        std::filesystem::resize_file(cut, keep);
        CHECK_FALSE(validateSaveFileForLoad(cut.string()));
    }
    CHECK_FALSE(validateSaveFileForLoad(std::string(1024, 'a')));
    CHECK_FALSE(validateSaveFileForLoad(good.string() + std::string(1024, ' ')));
    std::filesystem::remove_all(dir);
}

#include "file_pick_state.h"
TEST_CASE("load from file: a pick never survives the menu that asked for it") {
    mc2::ui::FilePickState pick;
    pick.finish("closed.fit");                       // arrives before any menu opened: ignored
    pick.arm();
    CHECK_FALSE(pick.take().has_value());
    REQUIRE(pick.start());
    pick.finish("a.fit");
    pick.arm();                                   // menu reopened: the leftover answer is drained
    CHECK_FALSE(pick.take().has_value());
    REQUIRE(pick.start());
    pick.finish("b.fit");
    REQUIRE(pick.take().has_value());
    CHECK_FALSE(pick.take().has_value());         // consumed once
    REQUIRE(pick.start());
    pick.finish("c.fit");
    pick.disarm();                                // menu closed with an answer pending
    CHECK_FALSE(pick.take().has_value());
    pick.arm();
    REQUIRE(pick.start());
    pick.disarm();
    pick.arm();
    CHECK_FALSE(pick.start());
    pick.finish("old-menu.fit");
    CHECK_FALSE(pick.take().has_value());
    REQUIRE(pick.start());
    pick.finish(nullptr);
    REQUIRE(pick.start());
    pick.disarm();
    pick.finish("late.fit");                         // dialog answers after close: ignored
    pick.arm();
    CHECK_FALSE(pick.take().has_value());
}

TEST_CASE("save fixtures: W86 W87 commander and team production value cutover") {
    // These two archived files share the packet positions pinned in manifest.json.
    // Keep the live static registries isolated even when a REQUIRE aborts the case.
    struct Registries {
        decltype(std::to_array(Team::teams)) teams = std::to_array(Team::teams);
        decltype(std::to_array(Commander::commanders)) commanders = std::to_array(Commander::commanders);
        Team* homeTeam = Team::home;
        Commander* homeCommander = Commander::home;
        long teamCount = Team::numTeams, commanderCount = Commander::numCommanders;
        decltype(Team::relations) relations;
        decltype(Team::noPain) noPain;
        Registries() {
            std::memcpy(relations, Team::relations, sizeof(relations));
            std::memcpy(noPain, Team::noPain, sizeof(noPain));
            std::fill(std::begin(Team::teams), std::end(Team::teams), nullptr);
            std::fill(std::begin(Commander::commanders), std::end(Commander::commanders), nullptr);
            Team::numTeams = Commander::numCommanders = 0;
            Team::home = nullptr; Commander::home = nullptr;
        }
        void clear() {
            for (auto*& commander : Commander::commanders) { delete commander; commander = nullptr; }
            for (auto*& team : Team::teams) { delete team; team = nullptr; }
            Team::numTeams = Commander::numCommanders = 0;
            Team::home = nullptr; Commander::home = nullptr;
        }
        ~Registries() {
            clear();
            std::copy(teams.begin(), teams.end(), Team::teams);
            std::copy(commanders.begin(), commanders.end(), Commander::commanders);
            Team::home = homeTeam; Commander::home = homeCommander;
            Team::numTeams = teamCount; Commander::numCommanders = commanderCount;
            std::memcpy(Team::relations, relations, sizeof(relations));
            std::memcpy(Team::noPain, noPain, sizeof(noPain));
        }
    } registries;
    CombatRetirementSeam::Storage storage;
    // openSaveFile probes the saved campaign (00d11f26b) and the saved bytes name data/campaign/campaign.fit: provide a stub.
    struct CampaignStub {
        bool created;
        bool createdData = !std::filesystem::exists("data");
        bool createdCampaign = !std::filesystem::exists("data/campaign");
        CampaignStub() {
            std::filesystem::create_directories("data/campaign");
            created = !std::filesystem::exists("data/campaign/campaign.fit");
            if (created) {
                std::ofstream f("data/campaign/campaign.fit", std::ios::binary);
                f << "FITini\r\n[Campaign]\r\nst CampaignName = \"fixture\"\r\nl GroupCount = 1\r\nl CBills = 100\r\n"
                     "[Group0]\r\nl MissionCount = 0\r\nst Video = \"\"\r\nFITend\r\n";
            }
        }
        ~CampaignStub() {
            std::error_code ec;   // remove() only deletes an empty directory, so a dir another run filled is left alone
            if (created) std::filesystem::remove("data/campaign/campaign.fit", ec);
            if (createdCampaign) std::filesystem::remove("data/campaign", ec);
            if (createdData) std::filesystem::remove("data", ec);
        }
    } campaignStub;
    for (const char* fixture : {"w86-mc2_03.ims", "w87-mc2_03.ims"}) {
        const auto path = std::string("tests/fixtures/saves/") + fixture;
        // A quick load resumes only in the mission that wrote the save, and both files name mc2_03.
        CombatRetirementSeam::runMission(storage.owner, "mc2_03");
        REQUIRE_FALSE(CombatRetirementSeam::rejects(storage.owner, path.c_str()));
        PacketFile legacy;
        REQUIRE(legacy.open(path.c_str()) == NO_ERR);
        long header = -1;
        REQUIRE_FALSE(GameObjectManager::checkSavedObjects(&legacy, &header, true));
        REQUIRE(header > 0);
        ObjectManagerData manager{};
        REQUIRE(legacy.readPacket(header, reinterpret_cast<MemoryPtr>(&manager)) == sizeof(manager));
        const long watch = header + manager.maxObjects + 2;
        const auto taggedPath = (std::filesystem::temp_directory_path() /
            std::format("mc2-manager-values-{}.pak", _getpid())).string();
        PacketFile tagged;
        REQUIRE(tagged.create(taggedPath.c_str()) == NO_ERR);
        tagged.reserve(legacy.getNumPackets());
        for (int packet = 0; packet < legacy.getNumPackets(); ++packet) {
            legacy.seekPacket(packet);
            const auto size = legacy.getPacketSize();
            if (!size) continue;
            mc2::save::Bytes bytes(size);
            REQUIRE(legacy.readPacket(packet, bytes.data()) == size);
            if (packet == header)
                bytes = mc2::save::encodeTaggedRecord(manager, mc2::save::objectManagerTag);
            if (packet == watch) {
                mc2::save::SavedWatchList watches;
                watches.indices.resize(manager.maxObjects + 1);
                REQUIRE(bytes.size() == watches.indices.size() * 4);
                std::memcpy(watches.indices.data(), bytes.data(), bytes.size());
                bytes = mc2::save::encodeTaggedRecord(watches, mc2::save::watchListTag);
            }
            if (packet > header && packet < watch) {
                auto encode = [&]<class Record, class Data>(int c) {
                    Data value{};
                    REQUIRE(bytes.size() == sizeof(value));
                    std::memcpy(&value, bytes.data(), sizeof(value));
                    bytes = mc2::save::encodeTaggedRecord(Record{value}, mc2::save::objectSlotTags[c]);
                    REQUIRE_FALSE(bytes.empty());
                    CHECK(mc2::save::validObjectSlot(bytes, c, packet - header - 1));
                };
                using namespace mc2::save;
                using namespace mc2_saved_objects;
                if (size == sizeof(TerrainObjectData)) encode.operator()<TerrainRecord, TerrainObjectData>(kTerrain);
                else if (size == sizeof(BuildingData)) encode.operator()<BuildingRecord, BuildingData>(kBuilding);
                else if (size == sizeof(TurretData)) encode.operator()<TurretRecord, TurretData>(kTurret);
                else if (size == sizeof(GateData)) encode.operator()<GateRecord, GateData>(kGate);
                else if (size == sizeof(ArtilleryData)) encode.operator()<ArtilleryRecord, ArtilleryData>(kArtillery);
                else if (size == sizeof(CarnageData)) encode.operator()<CarnageRecord, CarnageData>(kCarnage);
                else if (size == sizeof(MechData)) encode.operator()<MechRecord, MechData>(kMech);
                else if (size == sizeof(GroundVehicleData)) encode.operator()<VehicleRecord, GroundVehicleData>(kVehicle);
                else if (size == sizeof(WeaponBoltData)) encode.operator()<WeaponBoltRecord, WeaponBoltData>(kBolt);
                else FAIL("unknown archived object record");
            }
            tagged.writePacket(packet, bytes.data(), static_cast<unsigned int>(bytes.size()), STORAGE_TYPE_ZLIB);
        }
        tagged.close();
        REQUIRE(tagged.open(taggedPath.c_str()) == NO_ERR);
        long found = -1;
        REQUIRE_FALSE(GameObjectManager::checkSavedObjects(&tagged, &found, true, true, true, true));
        CHECK(found == header);
        // The native-size probe must refuse a tagged run without its section opt-in.
        CHECK(GameObjectManager::checkSavedObjects(&tagged, nullptr, true).has_value());
        tagged.close();
        std::filesystem::remove(taggedPath);
        CHECK(Team::Load(&legacy, 3373) == 3376);
        CHECK(Commander::Load(&legacy, 6513) == 6516);
        REQUIRE(Team::home != nullptr);
        REQUIRE(Commander::home != nullptr);
        CHECK(Team::numTeams == 2);
        CHECK(Commander::numCommanders == 2);
        // Exercise the production >120 roster path as well as every native field.
        Team::home->rosterSize = 257;
        for (long i = 0; i < 257; ++i) Team::home->roster[i] = i + 1;
        const auto temporary = (std::filesystem::temp_directory_path() /
            std::format("mc2-command-values-{}.pak", _getpid())).string();
        PacketFile values;
        REQUIRE(values.create(temporary.c_str()) == NO_ERR);
        values.reserve(16);
        const auto teamsEnd = Team::Save(&values, 0);
        const auto end = Commander::Save(&values, teamsEnd);
        values.close();
        registries.clear();
        REQUIRE(values.open(temporary.c_str()) == NO_ERR);
        CHECK(Team::Load(&values, 0, true) == teamsEnd);
        CHECK(Commander::Load(&values, teamsEnd, true) == end);
        REQUIRE(Team::home != nullptr);
        CHECK(Team::home->rosterSize == 257);
        for (long i = 0; i < 257; ++i) CHECK(Team::home->roster[i] == i + 1);
        REQUIRE(Commander::home != nullptr);
        CHECK(Commander::home->getTeam() == Team::home);
        values.close();
        std::filesystem::remove(temporary);
        registries.clear();
    }
}

namespace {
struct World {
    Mission* oldMission = mission;
    GameObjectManager* oldObjects = ObjectManager;
    bool oldInitialize = GameObject::initialize;
    bool oldRender = renderObjects;
    float oldFrame = frameLength;
    long oldTurn = turn;
    decltype(Team::relations) oldRelations;
    decltype(TeamRelations) oldNetworkRelations;
    decltype(MPlayer) oldMultiplayer = MPlayer;
    CombatRetirementSeam::Storage storage;
    struct Watches : GameObjectManager {
        GameObject* entries[2]{};
        Watches() {
            watchList = entries; nextWatchID = 2;
            collisionSystem = nullptr; moverLineOfSightTable = nullptr;
            maxMechs = maxVehicles = maxMovers = 0;
        }
    };
    std::unique_ptr<Watches> objects;
    ObjectTypeManager* ownedTypes = nullptr;
    std::array<WeaponBoltType*, 3> ownedPolicies{};
    World() {
        std::memcpy(oldRelations, Team::relations, sizeof(oldRelations));
        std::memcpy(oldNetworkRelations, TeamRelations, sizeof(oldNetworkRelations));
        objects = std::make_unique<Watches>();
        GameObject::initialize = true;
        mission = &storage.owner;
        ObjectManager = objects.get();
        MPlayer = nullptr;
        renderObjects = false;
        mc2FreezeMoversSet(0, -1);
    }
    ~World() {
        if (ownedTypes) objects->objTypeManager = nullptr;
        objects.reset();
        for (auto* policy : ownedPolicies) delete policy;
        if (ownedTypes) {
            std::free(ownedTypes->table);
            ownedTypes->table = nullptr;
            auto* oldFile = ObjectTypeManager::objectFile;
            ObjectTypeManager::objectFile = nullptr;
            delete ownedTypes;
            ObjectTypeManager::objectFile = oldFile;
        }
        std::memcpy(Team::relations, oldRelations, sizeof(oldRelations));
        std::memcpy(TeamRelations, oldNetworkRelations, sizeof(oldNetworkRelations));
        turn = oldTurn;
        mc2FreezeMoversSet(0, -1);
        frameLength = oldFrame; renderObjects = oldRender; MPlayer = oldMultiplayer;
        ObjectManager = oldObjects; mission = oldMission;
        GameObject::initialize = oldInitialize;
        }
};
struct Bolt : WeaponBolt {
    WeaponBoltType* type;
    explicit Bolt(WeaponBoltType& value) : type(&value) {}
    ObjectTypePtr getObjectType() override { return type; }
    void textureHandles(DWORD mc, DWORD gos) { mcTextureHandle = mc; gosTextureHandle = gos; }
    DWORD textureHandle() const { return mcTextureHandle; }
    WeaponShotInfo& savedShot() { return weaponShot; }
    void splashShot() { weaponShot.init(0, -1, 10, 0, 0); }
    void aimAt(GameObjectWatchID wid, bool impacted) { targetWID = wid; hitTarget = impacted; setExists(true); }
};

void loadType(WeaponBoltType& type, std::string_view afterHit, bool beam = false) {
    type.destroy();
    type.init();
    type.setObjTypeNum(42);
    std::string text = "FITini\n";
    text += beam ? "[BeamProjectileData]\nb IsBeam = true\n" :
        "[BoltProjectileData]\nf ProjectileLength = 1\nf BulgeLength = 1\nf BulgeWidth = 1\n"
        "f Velocity = 1\nl HitEffect = 0\nl MissEffect = 0\nl FiringSoundFX = 0\n"
        "ul FrontRGB = 0\nul MidEdgeRGB = 0\nul MiddleRGB = 0\nul BackRGB = 0\n"
        "uc EdgeAlpha = 0\nuc BoltAlpha = 0\n";
    text += afterHit;
    text += "\n[ObjectType]\nl ExplosionObject = 0\nl DestroyedObject = 0\n\nFITend\n";
    const auto path = std::filesystem::temp_directory_path() /
        std::format("mc2-combat-retirement-seam-{}.fit", _getpid());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output.write(text.data(), static_cast<std::streamsize>(text.size())).good());
    output.close();
    File source;
    REQUIRE(source.open(path.string().c_str(), READ) == NO_ERR);
    REQUIRE(type.init(&source, static_cast<unsigned long>(text.size())) == NO_ERR);
}
}

TEST_CASE("CombatRetirementProduction/texture allocation order never enters bolt saves") {
    World world;
    WeaponBoltType type;
    loadType(type, "");
    Bolt bolt(type);
    WeaponBoltData classic{}, remastered{};
    bolt.textureHandles(1125, 900);
    bolt.CopyTo(&classic);
    bolt.textureHandles(1121, 901);
    bolt.CopyTo(&remastered);
    CHECK(std::memcmp(&classic, &remastered, sizeof(classic)) == 0);
    CHECK(classic.mcTextureHandle == 0);
    CHECK(classic.gosTextureHandle == 0);
    // The unchanged versioned record reader must ignore nonzero slots from old saves.
    classic.mcTextureHandle = 1125;
    classic.gosTextureHandle = 900;
    bolt.Load(&classic);
    CHECK(bolt.textureHandle() == 1121);
    WeaponBoltData resaved{};
    bolt.CopyTo(&resaved);
    CHECK(std::memcmp(&resaved, &remastered, sizeof(resaved)) == 0);
}

TEST_CASE("a delayed rocket leaves the rack as drawn at the frame it first shows, whatever the shooter does") {
    World world;
    struct RepoRoot {   // the packet names a rocket only when its stock model loads
        std::filesystem::path before = std::filesystem::current_path();
        ~RepoRoot() { std::filesystem::current_path(before); }
    } root;
    std::filesystem::current_path(MC2_REPO_ROOT);
    struct Rack {
        MasterComponent parts[1]; MasterComponent* list = MasterComponent::masterList; long count = MasterComponent::numComponents;
        Rack() { parts[0].*peek(PeekForm{}) = COMPONENT_FORM_WEAPON_MISSILE; std::strcpy(parts[0].*peek(PeekName{}), "LRM 20"); MasterComponent::masterList = parts; MasterComponent::numComponents = 1; }
        ~Rack() { MasterComponent::masterList = list; MasterComponent::numComponents = count; }
    } rack;
    struct Shooter : GameObject { glm::vec3 gun{0.0f}; glm::vec3 getPositionFromHS(long) override { return gun; } } shooter;
    world.objects->entries[1] = &shooter;
    WeaponBoltType type; loadType(type, "");
    frameLength = 1.0f / 60.0f;
    type.velocity = 75.0f;   // a missile flies at twice that
    struct Rocket : Bolt {
        using Bolt::Bolt;
        void fire(uint32_t salvo, int place, const glm::vec3& from) {
            init(true, type); setExists(true);
            ownerWID = 1; targetWID = 0; hitTarget = false; weaponShot.masterId = 0;
            salvoId = salvo; salvoPlace = place; salvoSize = salvo ? 20 : 0;
            setTargetPosition(glm::vec3(600, 0, 10));
            if (!salvo) { setFlag(OBJECT_FLAG_JUSTCREATED, false); laserPosition = from; distanceToTarget = 0; }   // as loaded
        }
    } bolt(type);   // one pool slot for every shot: nothing of the last rocket may stay
    const glm::vec3 start(0, 0, 10);
    const auto gunAt = [&](int motion, float t) {   // still, forward, backward, sideways, torso turn
        if (motion == 4) return start + 12.0f * glm::vec3(std::cos(1.5f * t) - 1, std::sin(1.5f * t), 0);
        return start + 30 * t * std::array{glm::vec3(0), glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0)}[motion];
    };
    for (int motion = 0; motion < 5; ++motion)
        for (const int place : {0, 1, 10, 19, -1}) {   // -1: loaded from a save in mid flight, no salvo stamp
            CAPTURE(motion); CAPTURE(place);
            bolt.fire(place < 0 ? 0 : 7, std::max(place, 0), start + glm::vec3(200, 0, 0));
            std::optional<glm::vec3> left;   // the gun at the frame the draw (drawPacket's test) first shows the rocket
            for (int k = 0; k < 120; ++k) {
                const glm::vec3 gun = shooter.gun = gunAt(motion, k / 60.0f);
                REQUIRE(bolt.update()); bolt.updatePresentation();
                mc2::render_view::RenderList list; bolt.extractFxPacket(list);
                const auto& packet = list.fx.at(0);
                REQUIRE(packet.has(mc2::render_view::MissileModels));
                const auto slot = mc2::fx_packet::stampedRocket(packet.salvoPlace, packet.salvoSize, mc2::missile_model::kMaxRockets);
                mc2::missile_model::SalvoInput in; in.launch = packet.missileLaunch; in.aim = in.target = packet.aux[2];
                in.current = packet.aux[0]; in.flight = packet.missileFlight; in.count = slot.count; in.firstRocket = slot.firstRocket;
                mc2::missile_model::Rocket rocket; const bool shows = mc2::missile_model::salvoRockets(in, &rocket, 1) > 0;
                if (shows && !left) left = gun;
                CHECK(shows == left.has_value());   // once out, it stays out
                CHECK(glm::distance(packet.missileLaunch, left.value_or(gun)) < 1e-3f);
            }
            CHECK(left.has_value());
        }
}

// Trigger paths: code/carnage.*, code/weaponbolt*.cpp.
TEST_CASE("CombatRetirementProduction/splash hits all nearby units and buildings once") {
    World world;
    struct Target : GameObject {
        struct Passive : ObjectType { bool handleCollision(GameObjectPtr, GameObjectPtr) override { return false; } } type;
        ObjectTypePtr getObjectType() override { return &type; }
        float getExtentRadius() override { return 0; }
        void identify(int i) { watchID = i + 1; objectClass = i % 2 ? BUILDING : BATTLEMECH; }
        float damage = 0;
        long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override {
            damage += shot->damage; return NO_ERR;
        }
    } targets[5];
    ExplosionType type;
    struct Blast : Carnage {
        ExplosionType* type;
        ObjectTypePtr getObjectType() override { return type; }
    } blast;
    blast.type = &type; blast.effectId = 0;
    blast.init(CARNAGE_EXPLOSION);
    blast.objectClass = EXPLOSION; blast.setExists(true); blast.setPosition(glm::vec3(0), false);
    blast.setExtentRadius(20); blast.setExplDmg(10); blast.info.explosion.chunkSize = 10;
    for (int i = 0; i < 5; ++i) {
        targets[i].setExists(true); targets[i].identify(i);
        targets[i].setPosition(glm::vec3(i * 9, 0, 0), false);
    }
    world.objects->entries[1] = &targets[0];
    WeaponBoltType boltType;
    Bolt bolt(boltType);
    bolt.setAimedTarget(1); bolt.splashShot();
    REQUIRE(bolt.deliverAimedAreaHit(&blast));
    CarnageData saved{}; blast.CopyTo(&saved);
    blast.setCollisionFreeFromWID(0); blast.Load(&saved);
    for (auto& target : targets) CollisionSystem::detectCollision(&blast, &target);
    for (int i = 0; i < 5; ++i) CHECK(targets[i].damage == (i < 3 ? 10 : 0));
    blast.init(CARNAGE_EXPLOSION);
    CHECK(blast.getCollisionFreeFromWID() == 0);
}
TEST_CASE("CombatRetirementProduction/finishNow does not redamage an impacted missile") {
    World world;
    struct Target : GameObject {
        struct Passive : ObjectType { bool handleCollision(GameObjectPtr, GameObjectPtr) override { return false; } } type;
        ObjectTypePtr getObjectType() override { return &type; }
        float getExtentRadius() override { return 0; }
        float damage = 0;
        long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override { damage += shot->damage; return NO_ERR; }
    } target;
    target.watchID = 1; target.objectClass = BATTLEMECH; target.setExists(true);
    world.objects->entries[1] = &target;
    WeaponBoltType boltType;
    Bolt flying(boltType), landed(boltType);
    flying.splashShot(); landed.splashShot();
    // A slot recycled mid-flight still delivers its damage; one that already impacted (alive through its retirement delay) must not.
    landed.aimAt(1, true);
    landed.finishNow();
    CHECK(target.damage == 0);
    flying.aimAt(1, false);
    flying.finishNow();
    CHECK(target.damage == 10);
}

// ACCESS-12 DamageTaken: the assist lands once per delivered hit, and only on a hit by a unit hostile to the player on the player's or an ally's
// unit: direct hits, the located target of an area weapon and that weapon's blast neighbours. Stock (100) changes nothing, bit for bit.
namespace {
struct AssistWorld : World {
    enum { Player, Ally, Enemy, Neutral };
    struct Unit : GameObject {
        struct Passive : ObjectType { bool handleCollision(GameObjectPtr, GameObjectPtr) override { return false; } } type;
        Team* team = nullptr;
        float damage = 0;
        bool transfer = false;   // re-enters with a copy of the hit, as BattleMech's damage transfer does
        ObjectTypePtr getObjectType() override { return &type; }
        float getExtentRadius() override { return 0; }
        TeamPtr getTeam() override { return team; }
        long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override {
            IncomingHitAssist assist(this, shot);   // what every damage-taking production override opens first
            damage += shot->damage;
            if (transfer) { transfer = false; WeaponShotInfo moved = *shot; handleWeaponHit(&moved); }
            return NO_ERR;
        }
        void place(GameObjectWatchID wid, Team* owner) { watchID = wid; team = owner; setExists(true); setPosition(glm::vec3(0), false); }
    };
    struct AssistBolt : Bolt {
        using Bolt::Bolt;
        void shoot(GameObjectWatchID attacker, float dmg) { weaponShot.init(attacker, -1, dmg, 0, 0); }
        const WeaponShotInfo& shot() const { return weaponShot; }
    };
    Team teams[4];
    Commander commander;
    Unit enemyGun, playerGun, located;
    GameObject* watches[4]{};
    Team* oldHome = Team::home;
    Commander* oldCommander = Commander::home;
    mc2::rules::GameRules oldRules = mc2::rules::g_current;
    bool oldPublished = mc2::rules::g_published;
    explicit AssistWorld(long damageTaken) {
        for (int i = 0; i < 4; ++i) {
            teams[i].init(i);
            for (int j = 0; j < 4; ++j) Team::relations[i][j] = RELATION_NEUTRAL;
        }
        const auto relate = [](int a, int b, char r) { Team::relations[a][b] = Team::relations[b][a] = r; };
        relate(Player, Player, RELATION_FRIENDLY); relate(Ally, Ally, RELATION_FRIENDLY); relate(Enemy, Enemy, RELATION_FRIENDLY);
        relate(Player, Ally, RELATION_FRIENDLY); relate(Player, Enemy, RELATION_ENEMY); relate(Ally, Enemy, RELATION_ENEMY);
        Team::home = &teams[Player];
        commander.id = 7;   // no test unit is the player's commander: init applies no difficulty
        Commander::home = &commander;
        auto rules = mc2::rules::GameRules{};
        rules.damageTaken = damageTaken;
        mc2::rules::publish(rules);
        objects->watchList = watches; objects->nextWatchID = 4;
        enemyGun.place(1, &teams[Enemy]); playerGun.place(2, &teams[Player]); located.place(3, &teams[Player]);
        watches[1] = &enemyGun; watches[2] = &playerGun; watches[3] = &located;
    }
    ~AssistWorld() {
        objects->watchList = objects->entries; objects->nextWatchID = 2;
        Team::home = oldHome; Commander::home = oldCommander;
        mc2::rules::g_current = oldRules; mc2::rules::g_published = oldPublished;
    }
    // One direct hit of 10 from the attacker on a fresh unit of the given team (nullptr: no team).
    float directHit(GameObjectWatchID attacker, Team* recipientTeam, bool transfer = false) {
        Unit unit; unit.place(0, recipientTeam); unit.transfer = transfer;
        WeaponShotInfo shot; shot.init(attacker, -1, 10, 0, 0);
        unit.handleWeaponHit(&shot);
        CHECK(shot.damage == 10);   // the caller's shot is never rescaled
        return unit.damage;
    }
};
using AssistUnit = AssistWorld::Unit;

// An area weapon by the attacker: its located target takes the bolt's hit, and a blast of 10 (one chunk) hits the neighbours, as finishNow wires it.
std::array<float, 5> areaHit(AssistWorld& world, GameObjectWatchID attacker) {
    std::array<AssistUnit, 4> neighbours;
    Team* const owners[4] = {&world.teams[AssistWorld::Player], &world.teams[AssistWorld::Ally], &world.teams[AssistWorld::Enemy], &world.teams[AssistWorld::Neutral]};
    for (int i = 0; i < 4; ++i) neighbours[i].place(10 + i, owners[i]);
    world.located.damage = 0;
    ExplosionType type;
    struct Blast : Carnage {
        ExplosionType* type;
        ObjectTypePtr getObjectType() override { return type; }
    } blast;
    blast.type = &type; blast.effectId = 0;
    blast.init(CARNAGE_EXPLOSION);
    blast.objectClass = EXPLOSION; blast.setExists(true); blast.setPosition(glm::vec3(0), false);
    blast.setExtentRadius(20); blast.setExplDmg(10); blast.info.explosion.chunkSize = 10;
    blast.hitAttackerWID = attacker;   // what every weapon bolt area blast records (source check below)
    WeaponBoltType boltType;
    AssistWorld::AssistBolt bolt(boltType);
    bolt.shoot(attacker, 10);
    bolt.setAimedTarget(world.located.getWatchID(false));
    REQUIRE(bolt.deliverAimedAreaHit(&blast));
    CHECK(bolt.shot().damage == 10);
    CollisionSystem::detectCollision(&blast, &world.located);   // excluded: the located target is hit once, by the bolt
    for (auto& unit : neighbours) CollisionSystem::detectCollision(&blast, &unit);
    return {world.located.damage, neighbours[0].damage, neighbours[1].damage, neighbours[2].damage, neighbours[3].damage};
}

std::string assistSource(const char* file) {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / file);
    REQUIRE(in.good());
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::erase_if(text, [](unsigned char c) { return std::isspace(c); });
    return text;
}
}

TEST_CASE("DamageTaken assist/direct hits scale only a hostile attacker's hit on the player's or an ally's unit") {
    AssistWorld world(50);
    CHECK(world.directHit(1, &world.teams[AssistWorld::Player]) == 5);
    CHECK(world.directHit(1, &world.teams[AssistWorld::Ally]) == 5);
    CHECK(world.directHit(1, &world.teams[AssistWorld::Enemy]) == 10);     // enemy-on-enemy: stock
    CHECK(world.directHit(1, &world.teams[AssistWorld::Neutral]) == 10);   // neutral objective: stock
    CHECK(world.directHit(1, nullptr) == 10);
    CHECK(world.directHit(2, &world.teams[AssistWorld::Enemy]) == 10);    // the player's own fire: stock
    CHECK(world.directHit(0, &world.teams[AssistWorld::Player]) == 10);   // no attacker
    CHECK(world.directHit(1, &world.teams[AssistWorld::Player], true) == 10);   // 5, then the transferred 5: scaled once, not again
    WeaponShotInfo shot; shot.init(1, -1, 10, 0, 0);
    CHECK(shot.damage == 10);   // fire time does not know the recipient: no assist in init
}

TEST_CASE("DamageTaken assist/area weapon: located target and blast neighbours each take the assist exactly once") {
    AssistWorld world(50);
    // located (player), neighbours: player, ally, enemy, neutral
    CHECK(areaHit(world, 1) == std::array<float, 5>{5, 5, 5, 10, 10});
    CHECK(areaHit(world, 2) == std::array<float, 5>{10, 10, 10, 10, 10});   // the player's own blast
    CHECK(areaHit(world, 0) == std::array<float, 5>{10, 10, 10, 10, 10});   // a blast with no attacker (mines, deaths)
}

TEST_CASE("DamageTaken assist/stock 100 leaves every hit bit-identical") {
    AssistWorld world(100);
    for (const GameObjectWatchID attacker : {0u, 1u, 2u})
        for (Team* team : {&world.teams[0], &world.teams[1], &world.teams[2], &world.teams[3], static_cast<Team*>(nullptr)}) {
            CHECK(std::bit_cast<std::uint32_t>(world.directHit(attacker, team)) == std::bit_cast<std::uint32_t>(10.0f));
            CHECK(std::bit_cast<std::uint32_t>(world.directHit(attacker, team, true)) == std::bit_cast<std::uint32_t>(20.0f));
        }
    for (const GameObjectWatchID attacker : {0u, 1u, 2u})
        for (const float d : areaHit(world, attacker)) CHECK(std::bit_cast<std::uint32_t>(d) == std::bit_cast<std::uint32_t>(10.0f));
    CHECK(assistedHitDamage(1, &world.located, 7.3f) == 7.3f);
}

TEST_CASE("DamageTaken assist/every damage-taking hit handler and every bolt area blast is wired") {
    for (const char* file : {"code/mech_damage.cpp", "code/gvehicl_weapons.cpp", "code/turret_damage.cpp", "code/bldng.cpp", "code/gate.cpp"}) {
        CAPTURE(file);
        const auto source = assistSource(file);
        const auto handler = source.find("::handleWeaponHit(WeaponShotInfoPtrshotInfo,booladdMultiplayChunk){");
        REQUIRE(handler != std::string::npos);
        const auto hook = source.find("if(!shotInfo)return(NO_ERR);IncomingHitAssistassist(this,shotInfo);", handler);
        CHECK(hook != std::string::npos);
        CHECK(hook - handler < 400);
    }
    const auto count = [](const std::string& s, std::string_view what) {
        std::size_t n = 0;
        for (auto at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
        return n;
    };
    std::size_t blasts = 0, attributed = 0;
    for (const char* file : {"code/weaponbolt.cpp", "code/weaponbolt_update.cpp"}) {
        const auto source = assistSource(file);
        blasts += count(source, "createExplosion((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum,");
        attributed += count(source, "->hitAttackerWID=weaponShot.attackerWID;");
    }
    CHECK(blasts == 5);
    CHECK(attributed == blasts);
}
// A called LRM that keeps its target: the real arrival (update) puts the aimed hit on the chosen part.
TEST_CASE("CombatRetirementProduction/a called missile that keeps its target delivers the aimed hit on arrival") {
    World world;
    auto& objects = *world.objects;
    objects.objTypeManager = world.ownedTypes = new ObjectTypeManager;
    ExplosionType explosion;
    explosion.init();
    objects.objTypeManager->numObjectTypes = 2; objects.objTypeManager->table = static_cast<ObjectTypePtr*>(std::calloc(2, sizeof(ObjectTypePtr)));
    objects.objTypeManager->table[1] = &explosion;
    objects.carnageStore = {new Carnage, new Carnage};
    objects.carnage = objects.carnageStore.data(); objects.numCarnage = 2;
    struct Effects : WeaponEffects {
        WeaponEffects* previous = weaponEffects; EffectData entry{};
        Effects() { effects = &entry; numEffects = 1; std::strcpy(entry.effectName, "NONE"); entry.effectObjNum = 1; weaponEffects = this; }
        ~Effects() { weaponEffects = previous; effects = nullptr; }
    } effects;
    struct Target : GameObject {
        struct Passive : ObjectType { bool handleCollision(GameObjectPtr, GameObjectPtr) override { return false; } } type;
        ObjectTypePtr getObjectType() override { return &type; }  float getExtentRadius() override { return 0; }
        long hits = 0, part = -9;
        long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override { ++hits; part = shot->hitLocation; return NO_ERR; }
    } target;
    target.watchID = 1; target.objectClass = BUILDING; target.setExists(true); world.objects->entries[1] = &target;
    WeaponBoltType boltType;
    boltType.hitEffectObjNum = 1; boltType.areaEffectDmg = 10; boltType.areaEffectRad = 20;
    struct Arriving : Bolt {
        using Bolt::Bolt;
        void arriveAtOrigin() { setFlag(OBJECT_FLAG_JUSTCREATED, false); setTargetPosition(glm::vec3(0)); laserPosition = glm::vec3(0); distanceToTarget = 0; }
    } bolt(boltType);
    bolt.splashShot(); bolt.savedShot().hitLocation = 3; bolt.setAimedTarget(1);
    bolt.aimAt(1, false); bolt.arriveAtOrigin(); bolt.update();
    CHECK((target.hits == 1 && target.part == 3));
}

TEST_CASE("DamageTaken assist/a waiting blast keeps its attacker through a save") {
    AssistWorld world(50);
    struct Blast : Carnage {
        ExplosionType type;
        ObjectTypePtr getObjectType() override { return &type; }
    } blast;
    blast.effectId = 0; blast.init(CARNAGE_EXPLOSION); blast.objectClass = EXPLOSION; blast.setExists(true); blast.setPosition(glm::vec3(0), false);
    blast.setExtentRadius(20); blast.setExplDmg(10); blast.info.explosion.chunkSize = 10;
    for (const GameObjectWatchID attacker : {1u, 0u}) {
        blast.hitAttackerWID = attacker;
        CarnageData data{}; blast.CopyTo(&data);
        const auto bytes = mc2::save::encodeTaggedRecord(mc2::save::CarnageRecord{data, attacker}, mc2::save::carnageTag);
        CarnageData loaded{}; GameObjectWatchID restored = 99;
        REQUIRE(mc2::save::decodeObjectSlot<mc2::save::CarnageRecord>(bytes, loaded, *mc2::save::objectSlotClass(bytes), &restored));
        blast.hitAttackerWID = 0; blast.Load(&loaded, restored);
        AssistUnit unit; unit.place(10, &world.teams[AssistWorld::Player]);
        CollisionSystem::detectCollision(&blast, &unit);
        CHECK((restored == attacker && bytes[4] == (attacker ? 2 : 1) && unit.damage == (attacker ? 5 : 10)));
    }
}

// Without a projectile a rack does hits / rack of its damage, from vehicle, turret and mech (a blast waiting in a save keeps its attacker: above).
TEST_CASE("DamageTaken assist/no-projectile rack damage is the hits' share for vehicle, turret and mech") {
    for (const char* file : {"code/gvehicl_weapons.cpp", "code/mech_weapons.cpp"}) CHECK(assistSource(file).find("if(!weaponFX){//Noprojectiletocarrythesalvo:thetargettakesthedamageofthemissilesthathit.curShotInfo.damage=dmgDone;") != std::string::npos);
    CHECK(assistSource("code/turret_weapons.cpp").find("if(salvo)curShotInfo.damage=curShotInfo.damage*static_cast<float>(salvo->hits)/static_cast<float>(salvo->rack);if(target&&") != std::string::npos);
}
TEST_CASE("CombatRetirementProduction/rejected explosion types leave the carnage pool untouched") {
    World world;
    auto& objects = *world.objects;
    objects.objTypeManager = world.ownedTypes = new ObjectTypeManager;
    auto& types = *objects.objTypeManager;
    types.numObjectTypes = 2;
    types.table = static_cast<ObjectTypePtr*>(std::calloc(2, sizeof(ObjectTypePtr)));
    objects.carnageStore = {new Carnage, new Carnage};
    objects.carnage = objects.carnageStore.data();
    objects.numCarnage = 2;
    objects.currentCarnageIndex = 0;
    struct Effects : WeaponEffects {
        WeaponEffects* previous = weaponEffects;
        EffectData entry{};
        Effects() { effects = &entry; numEffects = 1; std::strcpy(entry.effectName, "NONE"); weaponEffects = this; }
        ~Effects() { weaponEffects = previous; effects = nullptr; }
    } effects;
    glm::vec3 position{1, 2, 3};
    effects.entry.effectObjNum = 0; // FX-only content maps to the reserved null type.
    CHECK(objects.createExplosion(0, nullptr, position, 10, 20) == nullptr);
    CHECK(objects.currentCarnageIndex == 0);
    CHECK(objects.carnage[1]->carnageType == CARNAGE_NONE);
    WeaponBoltType wrongKind;
    types.table[1] = &wrongKind;
    effects.entry.effectObjNum = 1;
    CHECK(objects.createExplosion(0, nullptr, position, 10, 20) == nullptr);
    CHECK(objects.currentCarnageIndex == 0);
    CHECK(objects.carnage[1]->carnageType == CARNAGE_NONE);
}

TEST_CASE("CombatRetirementProduction/object update advances clock and real freeze hook suspends it") {
    World world;
    auto& owner = world.storage.owner;
    const auto originalTurn = turn;
    frameLength = 1.0f / 30;
    for (int i = 0; i < 30; ++i) {
        CombatRetirementSeam::update(owner);
        CombatRetirementSeam::complete(owner);
    }
    CHECK(owner.getCombatClock().ticks == 1000);
    const auto before = owner.getCombatClock().ticks;
    mc2FreezeMoversSet(1, -1);
    // The freeze is honored between ticks (Mission::update and overlapKick do not start one), so a tick that has begun finishes its clock step.
    CombatRetirementSeam::update(owner);
    const auto started = owner.getCombatClock().ticks;
    CHECK(started > before);
    CHECK(turn == originalTurn);
    mc2FreezeMoversSet(0, -1);
    CombatRetirementSeam::update(owner);
    CombatRetirementSeam::complete(owner);
    CHECK(owner.getCombatClock().ticks > started);
}

TEST_CASE("CombatRetirementProduction/mission init reset helper clears the previous epoch") {
    World world;
    auto& owner = world.storage.owner;
    owner.advanceCombatClock(0.00025f);
    REQUIRE(owner.getCombatClock().frac > 0);
    owner.advanceCombatClock(1.0f);
    REQUIRE(owner.getCombatClock().ticks == 1000);
    CombatRetirementSeam::reinit(owner);
    CHECK(owner.getCombatClock().ticks == 0);
    CHECK(owner.getCombatClock().frac == 0);
}

TEST_CASE("CombatRetirementProduction/real type policy and bolt init prevent provenance and reuse errors") {
    World world;
    world.storage.owner.advanceCombatClock(1.0f);
    WeaponBoltType type;
    loadType(type, "");
    CHECK(type.retirePolicy.source == "absent_default");
    CHECK(type.retirePolicy.ticks == 0);
    loadType(type, "f AfterHitTime = 0\n");
    CHECK(type.retirePolicy.source == "AfterHitTime");
    CHECK(type.retirePolicy.ticks == 0);
    loadType(type, "f AfterHitTime = 0.5\n");
    CHECK(type.retirePolicy.source == "AfterHitTime");
    REQUIRE(type.retirePolicy.ticks == 500);
    Bolt bolt(type);
    bolt.init(true, &type);
    bolt.armRetireDeadline();
    CHECK(bolt.retireDeadline.armed);
    CHECK(bolt.retireDeadline.tick == 1500);
    world.storage.owner.advanceCombatClock(1.0f);
    bolt.armRetireDeadline();
    CHECK(bolt.retireDeadline.tick == 1500);
    loadType(type, "f AfterHitTime = nan\n");
    CHECK_FALSE(type.retirePolicy.ticks);
    bolt.init(true, &type);
    CHECK_FALSE(bolt.retireDeadline.attempted);
    bolt.armRetireDeadline();
    CHECK_FALSE(bolt.retireDeadline.armed);
    loadType(type, "f AfterHitTime = nan\n", true);
    CHECK(type.retirePolicy.source == "beam_default");
    CHECK(type.retirePolicy.ticks == 0);
    bolt.init(true, &type);
    bolt.armRetireDeadline();
    CHECK(bolt.retireDeadline.armed);
    CHECK(bolt.retireDeadline.tick == 2000);
}

TEST_CASE("CombatRetirementProduction/native loader preserves absolute deadlines and rejects malformed state before teardown") {
    using namespace mc2::combat;
    World world;
    auto& owner = world.storage.owner;
    auto& objects = *world.objects;
    objects.objTypeManager = world.ownedTypes = new ObjectTypeManager;
    auto& types = *objects.objTypeManager;
    types.numObjectTypes = 64;
    types.table = static_cast<ObjectTypePtr*>(std::malloc(64 * sizeof(ObjectTypePtr)));
    std::memset(types.table, 0, 64 * sizeof(ObjectTypePtr));
    auto* normal = new WeaponBoltType;
    auto* beam = new WeaponBoltType;
    auto* invalid = new WeaponBoltType;
    world.ownedPolicies = {normal, beam, invalid};
    loadType(*normal, "f AfterHitTime = 0.5\n");
    loadType(*beam, "", true);
    loadType(*invalid, "f AfterHitTime = nan\n");
    beam->setObjTypeNum(43); invalid->setObjTypeNum(44);
    types.table[42] = normal; types.table[43] = beam; types.table[44] = invalid;
    owner.restoreCombatClock({1000, 0.875});
    const std::array<RetireDeadline, 8> deadlines{{{}, {1500, true, true, "AfterHitTime"},
        {900, true, true, "AfterHitTime"}, {0, true, true, "AfterHitTime"},
        {1000, true, true, "beam_default"}, {0, false, true, "invalid_policy"},
        {0, false, true, "deadline_overflow"}, {999, true, true, "AfterHitTime"}}};
    const auto path = (std::filesystem::temp_directory_path() /
        std::format("mc2-combat-save-{}.ims", _getpid())).string();
    const auto resavePath = path + ".resave";
    auto write = [&](SavedCombatClock clock, int mutation) {
        PacketFile file;
        REQUIRE(file.create(path.c_str()) == NO_ERR);
        file.reserve(32);
        file.writePacket(0, reinterpret_cast<MemoryPtr>(versionStamp),
            static_cast<unsigned int>(std::strlen(versionStamp) + 1), STORAGE_TYPE_RAW);
        char empty[] = "";
        file.writePacket(1, reinterpret_cast<MemoryPtr>(empty), 1, STORAGE_TYPE_RAW);
        file.writePacket(2, reinterpret_cast<MemoryPtr>(empty), 1, STORAGE_TYPE_RAW);
        file.writePacket(3, reinterpret_cast<MemoryPtr>(&clock), mutation == 4 ? 8 : sizeof(clock), STORAGE_TYPE_RAW);
        ObjectManagerData header{};
        header.numWeapons = static_cast<int>(deadlines.size());
        header.maxObjects = header.numWeapons; // checkSavedObjects requires the slot capacity (022d03da6)
        file.writePacket(4, reinterpret_cast<MemoryPtr>(&header), sizeof(header), STORAGE_TYPE_RAW);
        // Slot 0 stays an unwritten (null) table entry: STORAGE_TYPE_NUL equals ANY_PACKET_TYPE, so writing it stores a packed empty packet.
        for (int i = 0; i < static_cast<int>(deadlines.size()); ++i) {
            auto& type = i == 4 ? *beam : i == 5 ? *invalid : *normal;
            Bolt bolt(type);
            bolt.init(true, &type);
            bolt.setHandle(i + 1);
            bolt.setExists(i != 7);
            bolt.retireDeadline = deadlines[i];
            WeaponBoltData data{};
            bolt.CopyTo(&data);
            data.hitTarget = i != 0;
            if (i == 1 && mutation == 1) data.retireDeadlineState = static_cast<SavedDeadlineState>(255);
            if (i == 1 && mutation == 2) data.retireDeadlineTick = invalidTick;
            if (i == 0 && mutation == 3) data.retireDeadlineTick = 1;
            file.writePacket(6 + i, reinterpret_cast<MemoryPtr>(&data), sizeof(data), STORAGE_TYPE_ZLIB);
        }
        int32_t watches[9]{};
        file.writePacket(14, reinterpret_cast<MemoryPtr>(watches), sizeof(watches), STORAGE_TYPE_RAW);
        file.close();
    };
    write({1000, 0.875}, 0);
    PacketFile file;
    REQUIRE(file.open(path.c_str()) == NO_ERR);
    const auto rejection = GameObjectManager::checkSavedObjects(&file);
    CAPTURE(rejection.value_or("accepted"));
    REQUIRE_FALSE(rejection);
    const auto savedClock = mc2::save::readSavedCombatClock(file, false);
    REQUIRE(savedClock);
    owner.resetCombatClock();
    owner.restoreCombatClock(*savedClock);
    REQUIRE(objects.Load(&file, 4) == 15);
    file.close();
    if (std::getenv("COMBAT_SEAM_MUTATE_RESTORED_DEADLINE")) ++objects.weapons[1]->retireDeadline.tick;
    for (int i = 0; i < static_cast<int>(deadlines.size()); ++i) {
        const auto& actual = objects.weapons[i]->retireDeadline;
        CHECK(actual.tick == deadlines[i].tick);
        CHECK(actual.armed == deadlines[i].armed);
        CHECK(actual.attempted == deadlines[i].attempted);
        CHECK(actual.source == deadlines[i].source);
    }
    CHECK_FALSE(objects.weapons[7]->getExists());
    auto uninterrupted = CombatClock{1000, 0.875};
    for (int i = 0; i < 30; ++i) {
        owner.advanceCombatClock(1.0f / 30);
        uninterrupted.advance(1.0f / 30);
        CHECK(owner.getCombatClock().ticks == uninterrupted.ticks);
        CHECK(std::bit_cast<std::uint64_t>(owner.getCombatClock().frac) == std::bit_cast<std::uint64_t>(uninterrupted.frac));
    }
    PacketFile resave;
    REQUIRE(resave.create(resavePath.c_str()) == NO_ERR);
    resave.reserve(32);
    SavedCombatClock continued{owner.getCombatClock().ticks, owner.getCombatClock().frac};
    resave.writePacket(0, reinterpret_cast<MemoryPtr>(const_cast<char*>(mc2::save::saveStampV2)),
        sizeof(mc2::save::saveStampV2), STORAGE_TYPE_RAW);
    mc2::save::CombatClockValue value{continued.ticks, continued.frac};
    mc2::save::Archive archive;
    archive(value);
    REQUIRE(archive.good());
    resave.writePacket(3, const_cast<MemoryPtr>(archive.bytes().data()),
        static_cast<unsigned int>(archive.bytes().size()), STORAGE_TYPE_RAW);
    objects.Save(&resave, 4);
    resave.close();
    REQUIRE(resave.open(resavePath.c_str()) == NO_ERR);
    for (int i = 0; i < static_cast<int>(deadlines.size()); ++i) {
        resave.seekPacket(6 + i);
        mc2::save::Bytes bytes(resave.getPacketSize());
        REQUIRE(resave.readPacket(6 + i, bytes.data()) == bytes.size());
        const auto restored = mc2::save::decodeWeaponBoltRecord(bytes);
        REQUIRE(restored);
        CHECK(restored->retireDeadlineTick == deadlines[i].tick);
        CHECK(restored->retireDeadlineState == deadlines[i].savedState());
    }
    REQUIRE_FALSE(GameObjectManager::checkSavedObjects(&resave, nullptr, true, true, true, true));
    objects.objTypeManager = nullptr;
    objects.destroy();
    objects.objTypeManager = world.ownedTypes;
    owner.resetCombatClock();
    owner.restoreCombatClock(*mc2::save::readSavedCombatClock(resave, true));
    REQUIRE(objects.Load(&resave, 4, true, true, true) == 15);
    CHECK(owner.getCombatClock().ticks == continued.ticks);
    CHECK(std::bit_cast<std::uint64_t>(owner.getCombatClock().frac) == std::bit_cast<std::uint64_t>(continued.frac));
    for (int i = 0; i < static_cast<int>(deadlines.size()); ++i) {
        CHECK(objects.weapons[i]->retireDeadline.tick == deadlines[i].tick);
        CHECK(objects.weapons[i]->retireDeadline.savedState() == deadlines[i].savedState());
        objects.weapons[i]->armRetireDeadline();
        if (i != 0) CHECK(objects.weapons[i]->retireDeadline.tick == deadlines[i].tick);
        else CHECK(objects.weapons[i]->retireDeadline.tick == continued.ticks + 500);
    }
    resave.close();
    const auto before = owner.getCombatClock();
    auto* liveBolt = objects.weapons[1];
    for (int mutation = 1; mutation <= 4; ++mutation) {
        write({1000, 0.875}, mutation);
        CHECK(CombatRetirementSeam::rejects(owner, path.c_str()));
        CHECK(objects.weapons[1] == liveBolt);
        CHECK(owner.getCombatClock().ticks == before.ticks);
    }
    for (const auto clock : {SavedCombatClock{invalidTick, 0}, {1000, -0.1}, {1000, 1},
            {1000, std::numeric_limits<double>::quiet_NaN()}, {1000, std::numeric_limits<double>::infinity()}}) {
        write(clock, 0);
        CHECK(CombatRetirementSeam::rejects(owner, path.c_str()));
        CHECK(objects.weapons[1] == liveBolt);
        CHECK(owner.getCombatClock().frac == before.frac);
    }
}
TEST_CASE("campaign save validation rejects unsupported versions before loading a roster") {
    struct RestoreLogistics {
        LogisticsData* previous = std::exchange(LogisticsData::instance, nullptr);
        ~RestoreLogistics() { LogisticsData::instance = previous; }
    } restore;
    LogisticsData data;
    data.setResourcePoints(123);
    const auto path = (std::filesystem::temp_directory_path() / "mc2-campaign-save-version.fit").string();
    FitIniFile save;
    REQUIRE(save.create(path.c_str()) == NO_ERR);
    save.writeBlock("Version");
    save.writeIdLong("VersionNumber", -1);
    save.writeBlock("General");
    save.close();
    REQUIRE(save.open(path.c_str()) == NO_ERR);
    CHECK_FALSE(data.load(save).has_value());
    CHECK(data.getResourcePoints() == 123);
    save.close();
    std::filesystem::remove(path);
}

#include "gate.h"
#include "turret.h"
#include "game_rules.h"
#include "Gates/preferences_legacy.h"
#include <stdexcept>
#include <tuple>
#include <algorithm>
extern long globalPlayerWeapons[4];
extern long globalEnemyWeapons[4];

TEST_CASE("CombatRetirementProduction/exact shot CopyTo and Load preserve five fields") {
    World world;
    struct Restore {
        Commander* home = Commander::home;
        long difficulty = GameDifficulty;
        std::array<long, 4> player, enemy;
        mc2::rules::GameRules rules = mc2::rules::current();
        bool published = mc2::rules::g_published;
        Restore() {
            std::copy_n(globalPlayerWeapons, 4, player.begin());
            std::copy_n(globalEnemyWeapons, 4, enemy.begin());
        }
        ~Restore() {
            Commander::home = home; GameDifficulty = difficulty;
            std::copy(player.begin(), player.end(), globalPlayerWeapons);
            std::copy(enemy.begin(), enemy.end(), globalEnemyWeapons);
            mc2::rules::g_current = rules; mc2::rules::g_published = published;
        }
    } restore;
    Commander home; home.id = 0; Commander::home = &home;
    const long player[] = {125,100,75,50}, enemy[] = {50,100,125,150};
    std::copy_n(player, 4, globalPlayerWeapons); std::copy_n(enemy, 4, globalEnemyWeapons);
    struct Attacker : GameObject {
        long commander = 0;
        long getCommanderId() override { return commander; }
    } attacker;
    attacker.objectClass = BATTLEMECH; attacker.watchID = 1;
    world.objects->entries[1] = &attacker;
    WeaponBoltType type;
    Bolt bolt(type);
    auto equal = [](const WeaponShotInfo& a, const WeaponShotInfo& b) {
        CHECK(a.attackerWID == b.attackerWID); CHECK(a.masterId == b.masterId);
        CHECK(std::bit_cast<uint32_t>(a.damage) == std::bit_cast<uint32_t>(b.damage));
        CHECK(a.hitLocation == b.hitLocation);
        CHECK(std::bit_cast<uint32_t>(a.entryAngle) == std::bit_cast<uint32_t>(b.entryAngle));
    };
    for (int scenario = 0; scenario < 4; ++scenario) {
        GameDifficulty = scenario < 2 ? 2 : 1;
        attacker.commander = scenario == 0 ? 1 : 0;
        mc2::rules::GameRules rules{}; rules.damageScale = scenario == 3 ? 150 : 100;
        mc2::rules::publish(rules);
        WeaponShotInfo expected{1, -1, scenario == 2 ? 0.6f : 10.0f, 3, 22.5f};
        // Seed raw fields, without the assignment operator under test.
        std::memcpy(&bolt.savedShot(), &expected, sizeof(expected));
        WeaponBoltData saved{}; bolt.CopyTo(&saved);
        equal(saved.weaponShot, expected);
        std::memcpy(&saved.weaponShot, &expected, sizeof(expected));
        bolt.Load(&saved); equal(bolt.savedShot(), expected);
        WeaponBoltData again{}; bolt.CopyTo(&again);
        equal(again.weaponShot, expected);
        CHECK(std::memcmp(&saved, &again, sizeof(saved)) == 0);
    }
    mc2::rules::publish(mc2::rules::GameRules{}); GameDifficulty = 2;
    for (long commander : {0L, 1L}) {
        attacker.commander = commander;
        WeaponShotInfo launched{}, assigned{};
        launched.init(1, -1, 10, 0, 0); assigned = launched;
        CHECK(assigned.damage == (commander == 0 ? 5.5f : 15.5f));
    }
}

namespace {
template<class Base> struct BlastTarget : Base {
    ObjectType* type = nullptr;
    unsigned hits = 0;
    float damage = 0;
    ObjectTypePtr getObjectType() override { return type; }
    long handleWeaponHit(WeaponShotInfoPtr shot, bool = false) override {
        if (++hits > 30000) throw std::runtime_error("explosion piece limit exceeded");
        damage += shot->damage; return NO_ERR;
    }
};
}
TEST_CASE("CombatRetirementProduction/blast loops bound chunks including restored values and use gate extent") {
    World world;
    world.objects->objTypeManager = world.ownedTypes = new ObjectTypeManager;
    auto& types = *world.ownedTypes;
    types.numObjectTypes = 2;
    types.table = static_cast<ObjectTypePtr*>(std::calloc(2, sizeof(ObjectTypePtr)));
    GateType gateType; gateType.littleExtent = 35; gateType.explDmg = 0;
    gateType.basePixelOffsetX = gateType.basePixelOffsetY = 0;
    TurretType turretType; turretType.littleExtent = 35;
    types.table[1] = &gateType;
    BlastTarget<GameObject> mech;
    BlastTarget<Gate> gate;
    BlastTarget<Turret> turret;
    mech.objectClass = BATTLEMECH;
    gate.objectClass = GATE; gate.typeHandle = 1; gate.type = &gateType;
    turret.objectClass = TURRET; turret.type = &turretType;
    ExplosionType type;
    struct Blast : Carnage {
        ExplosionType* type;
        ObjectTypePtr getObjectType() override { return type; }
    } blast;
    blast.type = &type; blast.effectId = 0; blast.init(CARNAGE_EXPLOSION);
    blast.objectClass = EXPLOSION; blast.setPosition(glm::vec3(0), false);
    blast.setExtentRadius(30);
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    auto exercise = [&](auto& target) {
        target.setPosition(glm::vec3(0), false);
        for (auto [damage, chunk, expected] : std::initializer_list<std::tuple<float,float,unsigned>>{
                {10,0,2}, {10,-1,2}, {10,nan,2}, {10,inf,2}, {10,1e-7f,2},
                {250,0.0001f,50}, {2e8f,5,30000}, {1e9f,5,30000}, {inf,5,0},
                {20,10,2}, {3,0.1f,31}}) {
            CAPTURE(damage);
            CAPTURE(chunk);
            CAPTURE(target.objectClass);
            blast.setExplDmg(damage); blast.info.explosion.chunkSize = chunk;
            target.hits = 0; target.damage = 0;
            CHECK_NOTHROW(type.handleCollision(&blast, &target));
            CHECK(target.hits == expected);
        }
        blast.setExplDmg(10); blast.info.explosion.chunkSize = 0;
        CarnageData saved{}; blast.CopyTo(&saved); blast.Load(&saved);
        target.hits = 0;
        CHECK_NOTHROW(type.handleCollision(&blast, &target)); CHECK(target.hits == 2);
    };
    exercise(mech); exercise(gate); exercise(turret);
    blast.setExplDmg(10); blast.info.explosion.chunkSize = 5;
    gate.setPosition(glm::vec3(50,0,0), false); gate.hits = 0;
    type.handleCollision(&blast, &gate); CHECK(gate.hits == 2);
    gate.setPosition(glm::vec3(70,0,0), false); gate.hits = 0;
    type.handleCollision(&blast, &gate); CHECK(gate.hits == 0);
}

TEST_CASE("g10 fire chunk initializes all fields and uses a 32 bit unsigned wire word") {
    WeaponFireChunk chunk;
    static_assert(sizeof(chunk.data) == 4);
    static_assert(std::is_unsigned_v<decltype(chunk.data)>);
    CHECK(chunk.targetType == 0); CHECK(chunk.targetId == 0);
    CHECK(chunk.targetCell[0] == 0); CHECK(chunk.targetCell[1] == 0);
    CHECK(chunk.specialType == static_cast<char>(-1)); CHECK(chunk.specialId == -1);
    CHECK(chunk.weaponIndex == 0); CHECK_FALSE(chunk.hit);
    CHECK(chunk.entryAngle == 0); CHECK(chunk.numMissiles == 0);
    CHECK(chunk.hitLocation == static_cast<char>(-1)); CHECK(chunk.data == 0);
}

TEST_CASE("a challenger is resolved through the watch list") {
    World world;
    BattleMech victim, challenger;
    challenger.watchID = 1; challenger.setExists(true);
    world.objects->entries[1] = &challenger;
    victim.setChallenger(&challenger);
    CHECK(victim.getChallenger() == &challenger);
}

TEST_CASE("setChallenger with no unit stores challenger 0 instead of dereferencing null") {
    struct Mech : BattleMech { GameObjectWatchID wid() const { return challengerWID; } };
    const bool oldInitialize = GameObject::initialize;
    GameObject::initialize = true;
    {
        Mech mech;
        mech.setChallenger(nullptr);
        CHECK(mech.wid() == 0);
    }
    GameObject::initialize = oldInitialize;
}

TEST_CASE("a vehicle fires from every weapon node of its appearance (indices 2..5 after two smoke nodes), not from a non-node") {
    for (long node = 2; node <= 5; ++node)
        CHECK_FALSE(mc2::rules::vehicleMuzzleRefused(node, 0.0f));
    CHECK(mc2::rules::vehicleMuzzleRefused(3, 1.5f));
    CHECK(mc2::rules::vehicleMuzzleRefused(-1, 0.0f));
    CHECK(mc2::rules::vehicleMuzzleRefused(6, 9999.0f));
}

TEST_CASE("an aimed mech location on a vehicle lands on a side, vehicle locations stay as they are") {
    for (long loc = 0; loc < 5; ++loc)
        CHECK(mc2::rules::vehicleHitSide(loc, 5) == loc);
    for (long loc = 5; loc <= 11; ++loc) {
        const long side = mc2::rules::vehicleHitSide(loc, 5);
        CHECK(side >= 0);
        CHECK(side < 4);
    }
    CHECK(mc2::rules::vehicleHitSide(-1, 5) == -1);
}
