// A save made on Windows reads the same on every system: the expected values below were written once on Windows.
// Pure part only (PacketFile, the tagged record codecs, the archive): no mission. Network: the byte size of each record lockstep sends.
#include "doctest.h"
#include "packet.h"
#include "save_archive.h"
#include "object_slot_codec.h"
#include "carnage_value_codec.h"
#include "artillery_value_codec.h"
#include "weaponbolt_value_codec.h"
#include "gate_value_codec.h"
#include "vehicle_value_codec.h"
#include "building_value_codec.h"
#include "turret_value_codec.h"
#include "mech_value_codec.h"
#include "net/lockstep.h"
#include <filesystem>
#include <fstream>
#include <string>

namespace {
struct SlotFacts { unsigned count, version, handle, objectClass, objectType; };   // the record count and the first record
template<class Record, class Data>
SlotFacts slotFacts(const char* mission, const char* name, int c, bool& found) {
    using namespace mc2::save;
    const auto path = std::filesystem::path(MC2_REPO_ROOT) / "tests/fixtures/saves/object-slots" / (std::string(mission) + "-" + name + ".bin");
    SlotFacts facts{};
    std::ifstream in(path, std::ios::binary);
    found = in.good();
    while (in.good() && in.peek() != std::char_traits<char>::eof()) {
        std::uint32_t slot = 0, length = 0;
        in.read(reinterpret_cast<char*>(&slot), 4);
        in.read(reinterpret_cast<char*>(&length), 4);
        REQUIRE(length < 65536);
        Bytes bytes(length);
        in.read(reinterpret_cast<char*>(bytes.data()), length);
        REQUIRE(in.good());
        Data data{};
        Record record{data};
        Archive a(bytes);
        std::uint32_t tag = 0, version = 0;
        a(tag, version, record);
        REQUIRE(a.finish());
        REQUIRE(objectSlotClass(bytes) == c);
        if (facts.count++ == 0) {
            facts.version = version;
            facts.handle = static_cast<unsigned>(record.value.handle);
            facts.objectClass = static_cast<unsigned>(record.value.objectClass);
            facts.objectType = static_cast<unsigned>(record.value.objectTypeNum);
        }
    }
    return facts;
}
struct SlotRow { const char* mission; const char* name; SlotFacts expect; };
}

TEST_CASE("a Windows save loads here: object slot fixtures give the values read on Windows") {
    static const SlotRow rows[] = {
        {"mc2_10", "TERR", {33, 1, 305, 21, 352}}, {"mc2_10", "BLDG", {54, 1, 441, 16, 206}}, {"mc2_10", "TURR", {4, 1, 391, 30, 175}},
        {"mc2_10", "ARTY", {1, 1, 3084, 9, 0}}, {"mc2_10", "CARN", {2, 1, 3034, 9, 0}}, {"mc2_10", "MECH", {10, 1, 1, 2, 58}},
        {"mc2_10", "VEHI", {9, 1, 148, 3, 219}}, {"mc2_10", "BOLT", {5, 1, 2934, 9, 0}},
        {"mc2_24", "TERR", {34, 1, 327, 21, 210}}, {"mc2_24", "BLDG", {69, 1, 345, 16, 28}}, {"mc2_24", "TURR", {3, 1, 341, 30, 172}},
        {"mc2_24", "GATE", {3, 1, 539, 31, 203}}, {"mc2_24", "ARTY", {1, 1, 3154, 9, 0}}, {"mc2_24", "CARN", {2, 1, 3104, 9, 0}},
        {"mc2_24", "MECH", {14, 1, 1, 2, 52}}, {"mc2_24", "VEHI", {8, 1, 175, 3, 548}}, {"mc2_24", "BOLT", {5, 1, 3004, 9, 0}},
        {"cve-metropolitan", "BLDG", {77, 1, 745, 16, 125}},
    };
    for (const auto& row : rows) {
        bool found = false;
        SlotFacts got{};
        const std::string n = row.name;
        using namespace mc2::save;
        if (n == "TERR") got = slotFacts<TerrainRecord, TerrainObjectData>(row.mission, row.name, mc2_saved_objects::kTerrain, found);
        else if (n == "BLDG") got = slotFacts<BuildingRecord, BuildingData>(row.mission, row.name, mc2_saved_objects::kBuilding, found);
        else if (n == "TURR") got = slotFacts<TurretRecord, TurretData>(row.mission, row.name, mc2_saved_objects::kTurret, found);
        else if (n == "GATE") got = slotFacts<GateRecord, GateData>(row.mission, row.name, mc2_saved_objects::kGate, found);
        else if (n == "ARTY") got = slotFacts<ArtilleryRecord, ArtilleryData>(row.mission, row.name, mc2_saved_objects::kArtillery, found);
        else if (n == "CARN") got = slotFacts<CarnageRecord, CarnageData>(row.mission, row.name, mc2_saved_objects::kCarnage, found);
        else if (n == "MECH") got = slotFacts<MechRecord, MechData>(row.mission, row.name, mc2_saved_objects::kMech, found);
        else if (n == "VEHI") got = slotFacts<VehicleRecord, GroundVehicleData>(row.mission, row.name, mc2_saved_objects::kVehicle, found);
        else if (n == "BOLT") got = slotFacts<WeaponBoltRecord, WeaponBoltData>(row.mission, row.name, mc2_saved_objects::kBolt, found);
        else FAIL("unknown record kind " << n);
        INFO(std::string(row.mission) << " " << std::string(row.name) << " got {" << got.count << ", " << got.version << ", " << got.handle << ", " << got.objectClass << ", " << got.objectType << "}");
        REQUIRE(found);
        CHECK(got.count == row.expect.count);
        CHECK(got.version == row.expect.version);
        CHECK(got.handle == row.expect.handle);
        CHECK(got.objectClass == row.expect.objectClass);
        CHECK(got.objectType == row.expect.objectType);
    }
}

TEST_CASE("a Windows save loads here: packet files give the packet counts and sizes read on Windows") {
    struct Row { const char* file; long packets; long first, last; };
    static const Row rows[] = {
        {"v1_minimal.ims", 5, 13, 19}, {"w86-mc2_03.ims", 20000, 11, 0}, {"w87-mc2_03.ims", 20000, 11, 0}, {"omnitech-testgame.ims", 20000, 7, 0},
    };
    for (const auto& row : rows) {
        PacketFile file;
        REQUIRE(file.open((std::string(MC2_REPO_ROOT) + "/tests/fixtures/saves/" + row.file).c_str()) == NO_ERR);
        REQUIRE(file.getNumPackets() > 0);
        file.seekPacket(0);
        const long first = file.getPacketSize();
        file.seekPacket(file.getNumPackets() - 1);
        const long last = file.getPacketSize();
        INFO(std::string(row.file) << " got {" << file.getNumPackets() << ", " << first << ", " << last << "}");
        CHECK(file.getNumPackets() == row.packets);
        CHECK(first == row.first);
        CHECK(last == row.last);
    }
}

TEST_CASE("a file named the Windows way (backslashes) opens here through the file function the campaign loader uses") {
    // The names are relative, and GitHub starts this program from another folder.
    struct InRepo {
        std::filesystem::path before = std::filesystem::current_path();
        InRepo() { std::filesystem::current_path(MC2_REPO_ROOT); }
        ~InRepo() { std::error_code ignored; std::filesystem::current_path(before, ignored); }
    } inRepo;
    // The loader opens the save's CampaignFile = "data\campaign\main_campaign.fit" with File::open, which folds slashes and case.
    for (const char* name : {"tests\\fixtures\\saves\\v1_minimal.ims", "Tests\\Fixtures\\Saves\\V1_Minimal.ims", "tests/fixtures/saves/v1_minimal.ims"}) {
        PacketFile file;
        INFO(name);
        REQUIRE(file.open(name) == NO_ERR);
        CHECK(file.getNumPackets() == 5);
    }
}

TEST_CASE("network records have the same byte size on every system") {
    using namespace mc2;
    save::Archive hash;
    std::uint32_t kind = 2;
    sim::Tick tick = 7;
    net::StateHash digest{};
    hash(kind, tick, digest);
    CHECK(hash.bytes().size() == 52);
    save::Archive ack;
    kind = 5;
    std::uint64_t received = 9;
    ack(kind, received);
    CHECK(ack.bytes().size() == 12);
    net::Lockstep lockstep(0);
    const auto out = lockstep.takeOutgoing();
    REQUIRE_FALSE(out.empty());
    CHECK(out.front().size() == 20);   // an input batch with no orders: kind 4, step 8, order count 4, skip 4
}
