// The structural check of the object packets of an in-mission save.
// A save written by an older build holds records of other sizes; the check must refuse it with a reason
// instead of letting the loader walk off unfilled arrays.
#include "doctest.h"
#include "saved_objects_check.h"
#include "file.h"
#include "packet.h"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

TEST_CASE("saved objects: home identities reject malformed tagged and legacy fixtures") {
    struct Packets {
        std::vector<mc2::save::Bytes> data;
        long cursor = 0;
        long getNumPackets() const { return static_cast<long>(data.size()); }
        int seekPacket(long p) { cursor = p; return 0; }
        size_t getPacketSize() const { return data[cursor].size(); }
        size_t readPacket(long p, unsigned char* out) {
            std::memcpy(out, data[p].data(), data[p].size());
            return data[p].size();
        }
    } file;
    for (bool tagged : {false, true}) {
        auto bytes = [tagged](auto value, uint32_t tag) {
            if (tagged) return mc2::save::encodeTaggedRecord(value, tag);
            const auto* p = reinterpret_cast<const uint8_t*>(&value);
            return mc2::save::Bytes(p, p + sizeof(value));
        };
        TeamStaticData teams{};
        teams.numTeams = 1;
        teams.homeTeamId = 6; // Present sparse ID, greater than the loaded count.
        TeamData team{};
        team.id = 6;
        StaticCommanderData commanders{1, 7};
        CommanderData commander{};
        commander.id = 7;
        commander.teamId = 6;
        auto fixture = [&] {
            file.data = {bytes(teams, mc2::save::teamStaticTag), bytes(team, mc2::save::teamDataTag), {},
                         bytes(commanders, mc2::save::commanderStaticTag), bytes(commander, mc2::save::commanderDataTag)};
        };
        auto valid = [&] { return mc2_saved_objects::checkHomes(file, 2, 3, tagged, tagged); };
        fixture();
        CHECK(valid());
        teams.homeTeamId = 5;
        fixture();
        CHECK_FALSE(valid());
        teams.homeTeamId = 6;
        commanders.homeCommanderId = 5;
        fixture();
        CHECK_FALSE(valid());
        commanders.homeCommanderId = 7;
        commander.teamId = 5;
        fixture();
        CHECK_FALSE(valid());
        commander.teamId = 6;
        fixture();
        file.data.back().pop_back();
        CHECK_FALSE(valid());
    }
}
#include <string_view>
#include <vector>

using namespace mc2_saved_objects;

namespace {

RecordSizes sizes() {
	RecordSizes r = {};
	const uint32_t s[kClassCount] = { 101, 102, 103, 104, 105, 106, 107, 108, 109 };
	for (int c = 0; c < kClassCount; ++c)
		r.byClass[c] = s[c];
	r.pureObject = 50;
	r.pureMover = 51;
	return r;
}

// A file of `prefix` unrelated packets, then the header, slot 0 (always empty), one slot per object and the watch table.
struct SaveImage {
	std::vector<uint32_t> packets;
	uint32_t headerIndex = 0;
	HeaderCounts counts = {};
};

SaveImage makeSave(const std::vector<int>& slotClasses, uint32_t prefix = 7) {
	SaveImage img;
	const RecordSizes r = sizes();
	img.packets.assign(prefix, 999);
	img.headerIndex = static_cast<uint32_t>(img.packets.size());
	img.packets.push_back(60);
	for (int c : slotClasses) {
		img.packets.push_back(r.byClass[c]);
		++img.counts.byClass[c];
	}
	// Slot 0 is the NULL handle and is always empty.
	img.packets.insert(img.packets.begin() + img.headerIndex + 1, 0u);
	const int64_t slots = slotCount(img.counts) + 1;
	img.packets.push_back(static_cast<uint32_t>(sizeof(int32_t) * slots));
	img.packets.push_back(4);   // the trailing mission number / END packets
	return img;
}

std::optional<std::string_view> check(const SaveImage& img) {
	return checkRun(img.counts, sizes(), img.headerIndex, static_cast<uint32_t>(img.packets.size()),
	                [&img](uint32_t i) { return img.packets[i]; });
}

} // namespace

TEST_CASE("saved objects: a sound run passes") {
	const SaveImage img = makeSave({ kTerrain, kTerrain, kBuilding, kTurret, kMech, kMech, kVehicle, kBolt });
	CHECK(plausibleHeader(img.counts));
	CHECK_FALSE(check(img).has_value());
}

TEST_CASE("saved objects: active mover counts must fit capacity and the mover list") {
	// The header fields are the same decoded values for legacy and tagged saves.
	CHECK(moverCountsConsistent(0, 0, 0, 0, 1024));
	CHECK(moverCountsConsistent(5, 3, 5, 3, 1024));       // full capacity passes
	CHECK(moverCountsConsistent(2, 1, 8, 8, 1024));       // partially active passes
	CHECK(moverCountsConsistent(512, 512, 600, 600, 1024)); // exactly MAX_MOVERS passes
	CHECK_FALSE(moverCountsConsistent(6, 0, 5, 3, 1024)); // mechs above capacity
	CHECK_FALSE(moverCountsConsistent(0, 4, 5, 3, 1024)); // vehicles above capacity
	CHECK_FALSE(moverCountsConsistent(-1, 0, 5, 3, 1024)); // negative active count
	CHECK_FALSE(moverCountsConsistent(0, -1, 5, 3, 1024));
	CHECK_FALSE(moverCountsConsistent(0, 0, -1, 3, 1024)); // negative capacity
	CHECK_FALSE(moverCountsConsistent(513, 512, 600, 600, 1024)); // total above MAX_MOVERS
	CHECK_FALSE(moverCountsConsistent(INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX, 1024)); // no overflow wrap
}

TEST_CASE("saved objects: tagged classes ignore native sizes and enforce counts") {
    auto img = makeSave({kTerrain, kMech, kBolt});
    // Even a length that aliases a forbidden native base record is a tag.
    for (uint32_t i = 1; i <= 3; ++i)
        img.packets[img.headerIndex + 1 + i] = sizes().pureObject;
    auto sizeAt = [&](uint32_t p) { return img.packets[p]; };
    auto classAt = [](uint32_t, uint32_t slot) -> std::optional<int> {
        constexpr int classes[]{kTerrain, kMech, kBolt};
        return classes[slot - 1];
    };
    CHECK_FALSE(checkRun(img.counts, sizes(), img.headerIndex,
        static_cast<uint32_t>(img.packets.size()), sizeAt, false, classAt));
    ++img.counts.byClass[kMech];
    --img.counts.byClass[kBolt];
    CHECK(checkRun(img.counts, sizes(), img.headerIndex,
        static_cast<uint32_t>(img.packets.size()), sizeAt, false, classAt) == "object_count_mismatch");
    auto badClass = [](uint32_t, uint32_t) -> std::optional<int> { return std::nullopt; };
    CHECK(checkRun(img.counts, sizes(), img.headerIndex,
        static_cast<uint32_t>(img.packets.size()), sizeAt, false, badClass) == "invalid_object_slot");
}

TEST_CASE("saved objects: an older build's record size is refused, not read") {
	SaveImage img = makeSave({ kBuilding, kTurret, kTurret, kMech });
	// The turret record grew between builds: both turret packets now have a size no class owns.
	for (uint32_t& p : img.packets)
		if (p == 103)
			p = 99;
	const auto why = check(img);
	REQUIRE(why.has_value());
	CHECK((*why == "unknown_record_size"));
}

TEST_CASE("saved objects: a class missing from the run is a count mismatch") {
	SaveImage img = makeSave({ kBuilding, kTurret, kMech });
	--img.counts.byClass[kTurret];     // the header says a mech where the run holds a turret
	++img.counts.byClass[kMech];
	const auto why = check(img);
	REQUIRE(why.has_value());
	CHECK((*why == "object_count_mismatch"));
}

TEST_CASE("saved objects: a base record in a slot is refused") {
	SaveImage img = makeSave({ kBuilding, kMech });
	img.packets[img.headerIndex + 2] = sizes().pureMover;
	const auto why = check(img);
	REQUIRE(why.has_value());
	CHECK((*why == "base_record_saved"));
}

TEST_CASE("saved objects: a file cut short is refused") {
	SaveImage img = makeSave({ kBuilding, kTurret, kMech });
	img.packets.resize(img.packets.size() - 3);
	const auto why = check(img);
	REQUIRE(why.has_value());
	CHECK((*why == "truncated"));
}

TEST_CASE("saved objects: the watch table must have one id per slot") {
	SaveImage img = makeSave({ kBuilding, kMech });
	img.packets[img.packets.size() - 2] = 13;
	const auto why = check(img);
	REQUIRE(why.has_value());
	CHECK((*why == "bad_watch_table"));
}

TEST_CASE("saved objects: classes the loader has no branch for are refused") {
	SaveImage img = makeSave({ kBuilding, kMech });
	img.counts.lights = 1;
	CHECK((check(img) == "unsupported_object_class"));
	img.counts.lights = 0;
	img.counts.elementals = 2;
	CHECK((check(img) == "unsupported_object_class"));
}

TEST_CASE("saved objects: implausible headers are not candidates") {
	HeaderCounts h = {};
	CHECK_FALSE(plausibleHeader(h));            // no objects at all
	h.byClass[kMech] = -1;
	h.byClass[kBuilding] = 5;
	CHECK_FALSE(plausibleHeader(h));            // a negative count
	h.byClass[kMech] = 1 << 22;
	CHECK_FALSE(plausibleHeader(h));            // more slots than any mission has
	h.byClass[kMech] = 3;
	CHECK(plausibleHeader(h));
}

TEST_CASE("saved objects: the first matching class wins, base records are named") {
	RecordSizes r = sizes();
	CHECK(classOfSize(r, 101) == kTerrain);
	CHECK(classOfSize(r, 109) == kBolt);
	CHECK(isBaseRecord(r, 50));
	CHECK(isBaseRecord(r, 51));
	CHECK_FALSE(isBaseRecord(r, 101));
	CHECK_FALSE(classOfSize(r, 50).has_value());
	CHECK_FALSE(classOfSize(r, 7).has_value());
	r.byClass[kGate] = r.byClass[kTurret];      // two classes of one size: the loader's order decides
	CHECK(classOfSize(r, 103) == kTurret);
}

// The real packet container, written the way GameObjectManager::Save writes it (an unwritten slot, a zlib
// watch table): the sizes the check reads back must be the sizes it was written with.
TEST_CASE("saved objects: sizes read back from a real PacketFile drive the check") {
	const std::string path = "saved_objects_check_scratch.ims";
	const RecordSizes r = sizes();
	const int classes[] = { kBuilding, kTurret, kMech, kMech };
	const int n = static_cast<int>(sizeof(classes) / sizeof(classes[0]));
	HeaderCounts h = {};
	for (int c : classes)
		++h.byClass[c];
	const int slots = n + 1;

	std::vector<unsigned char> blob(1024, 0xAB);
	{
		PacketFile out;
		REQUIRE(out.create(path.c_str()) == NO_ERR);
		out.reserve(3 + slots + 2);
		int packet = 0;
		out.writePacket(packet++, blob.data(), 4, STORAGE_TYPE_RAW);            // an unrelated packet
		out.writePacket(packet++, blob.data(), 60, STORAGE_TYPE_RAW);           // the header
		packet++;                                                               // slot 0: never written
		for (int c : classes)
			out.writePacket(packet++, blob.data(), r.byClass[c], STORAGE_TYPE_RAW);
		out.writePacket(packet++, blob.data(), static_cast<unsigned>(sizeof(int32_t) * slots), STORAGE_TYPE_ZLIB);
		out.writePacket(packet++, blob.data(), 4, STORAGE_TYPE_RAW);            // END
		out.close();
	}
	{
		PacketFile in;
		REQUIRE(in.open(path.c_str()) == NO_ERR);
		auto sizeAt = [&in](uint32_t i) { in.seekPacket(static_cast<int>(i)); return static_cast<uint32_t>(in.getPacketSize()); };
		const uint32_t numPackets = static_cast<uint32_t>(in.getNumPackets());
		CHECK(sizeAt(2) == 0u);
		CHECK_FALSE(checkRun(h, r, 1, numPackets, sizeAt).has_value());

		HeaderCounts wrong = h;
		--wrong.byClass[kTurret];
		++wrong.byClass[kMech];
		const auto why = checkRun(wrong, r, 1, numPackets, sizeAt);
		REQUIRE(why.has_value());
		CHECK((*why == "object_count_mismatch"));
		in.close();
	}
	remove(path.c_str());
}

TEST_CASE("saved objects: team roster beyond the prefix needs a matching extended roster (Astra #150)") {
    struct Packets {
        std::vector<mc2::save::Bytes> data;
        long cursor = 0;
        long getNumPackets() const { return static_cast<long>(data.size()); }
        int seekPacket(long p) { cursor = p; return 0; }
        size_t getPacketSize() const { return data[cursor].size(); }
        size_t readPacket(long p, unsigned char* out) {
            std::memcpy(out, data[p].data(), data[p].size());
            return data[p].size();
        }
    } file;
    for (bool tagged : {false, true}) {
        auto bytes = [tagged](auto value, uint32_t tag) {
            if (tagged) return mc2::save::encodeTaggedRecord(value, tag);
            const auto* p = reinterpret_cast<const uint8_t*>(&value);
            return mc2::save::Bytes(p, p + sizeof(value));
        };
        TeamStaticData teams{};
        teams.numTeams = 1;
        teams.homeTeamId = 6;
        TeamData team{};
        team.id = 6;
        StaticCommanderData commanders{1, 7};
        CommanderData commander{};
        commander.id = 7;
        commander.teamId = 6;
        auto fixture = [&](const mc2::save::Bytes& extra) {
            auto t = bytes(team, mc2::save::teamDataTag);
            t.insert(t.end(), extra.begin(), extra.end());
            file.data = {bytes(teams, mc2::save::teamStaticTag), t, {},
                         bytes(commanders, mc2::save::commanderStaticTag), bytes(commander, mc2::save::commanderDataTag)};
        };
        auto valid = [&] { return mc2_saved_objects::checkHomes(file, 2, 3, tagged, tagged); };
        team.rosterSize = 121;
        fixture({});
        CHECK_FALSE(valid()); // oversize roster with no extended part
        fixture({1, 2, 3});
        CHECK_FALSE(valid()); // malformed extended part
        team.rosterSize = 120;
        fixture({});
        CHECK(valid());
        // A list longer than the prefix: the counted roster must agree with rosterSize (refused before teardown).
        std::vector<uint32_t> roster(130, 5u);
        mc2::save::Archive archive;
        archive.sequence(roster, MAX_MOVERS_PER_TEAM);
        REQUIRE(archive.good());
        team.rosterSize = 130;
        fixture(archive.bytes());
        CHECK(valid());
        team.rosterSize = 125; // wrong unit count
        fixture(archive.bytes());
        CHECK_FALSE(valid());
    }
}

TEST_CASE("saved objects: gate control append is refused at capacity (Astra #131)") {
    CHECK(mc2_saved_objects::canAppendGateControl(0, 50));
    CHECK(mc2_saved_objects::canAppendGateControl(49, 50));
    CHECK_FALSE(mc2_saved_objects::canAppendGateControl(50, 50));
    CHECK_FALSE(mc2_saved_objects::canAppendGateControl(-1, 50));
    // The 51st gate control building, the 201st special building and the 51st power generator are skipped.
    CHECK_FALSE(mc2_saved_objects::listHasRoom(200, 200));
    CHECK(mc2_saved_objects::listHasRoom(199, 200));
    CHECK_FALSE(mc2_saved_objects::listHasRoom(50, 50));
}

TEST_CASE("saved objects: watch restore covers the last valid id (Astra #130)") {
    CHECK(mc2_saved_objects::watchRestoreCount(10) == 11);
}

namespace {
struct FakePackets {
    std::vector<std::vector<unsigned char>> data;
    long cursor = 0;
    int seekPacket(long p) { if (p < 0 || p >= static_cast<long>(data.size())) return 1; cursor = p; return 0; }
    int getPacketSize() const { return static_cast<int>(data[cursor].size()); }
    int readPacket(long p, unsigned char* out) {
        std::memcpy(out, data[p].data(), data[p].size());
        return static_cast<int>(data[p].size());
    }
};
}

TEST_CASE("saved objects: current-mission packet larger than a long is read safely (Astra #152)") {
    FakePackets f;
    f.data = {{7, 0, 0, 0, 9, 9, 9, 9, 9, 9, 9, 9}};
    CHECK(mc2_saved_objects::readCurrentMissionNum(f, 0) == 7);
    f.data = {{1, 2}};
    CHECK(mc2_saved_objects::readCurrentMissionNum(f, 0) == 0);
    CHECK(mc2_saved_objects::readCurrentMissionNum(f, 5) == 0);
}

TEST_CASE("saved objects: a mover class of a placed type reserves no handle") {
    for (auto c : {TERRAINOBJECT, TREE, TURRET, GATE, KLIEG_LIGHT, BUILDING, TREEBUILDING, BRIDGE})
        CHECK(mc2_saved_objects::isPlacedClass(c));
    for (auto c : {BATTLEMECH, GROUNDVEHICLE, ELEMENTAL, ARTILLERY, WEAPONBOLT, MINE, BASEOBJECT, INVALID})
        CHECK_FALSE(mc2_saved_objects::isPlacedClass(c));
}

TEST_CASE("saved objects: the warrior packets end at the team packet and are checked before teardown") {
    struct Packets {
        std::vector<mc2::save::Bytes> data;
        long cursor = 0;
        long getNumPackets() const { return static_cast<long>(data.size()); }
        int seekPacket(long p) { if (p < 0 || p >= getNumPackets()) return 1; cursor = p; return 0; }
        size_t getPacketSize() const { return data[cursor].size(); }
        size_t readPacket(long p, unsigned char* out) {
            std::memcpy(out, data[p].data(), data[p].size());
            return data[p].size();
        }
    } file;
    for (bool tagged : {false, true}) {
        StaticMechWarriorData statics{};
        statics.numWarriors = 2;
        auto staticBytes = [&] {
            if (tagged) return mc2::save::encodeTaggedRecord(mc2::save::WarriorStaticRecord{statics}, mc2::save::warriorStaticTag);
            const auto* p = reinterpret_cast<const uint8_t*>(&statics);
            return mc2::save::Bytes(p, p + sizeof(statics));
        };
        const mc2::save::Bytes pilot(sizeof(MechWarriorData), 0);
        auto fixture = [&] { file.data = {staticBytes(), pilot, pilot, {1}}; };   // static, two pilots, team packet at 3
        auto valid = [&] { return mc2_saved_objects::checkWarriors(file, 0, 3, tagged, false); };
        fixture();
        CHECK(valid());
        statics.numWarriors = 3;                               // count plus one: the team packet would be read as a pilot
        fixture();
        CHECK_FALSE(valid());
        statics.numWarriors = MAX_WARRIORS + 1;
        fixture();
        CHECK_FALSE(valid());
        statics.numWarriors = 2;
        fixture();
        file.data[0].pop_back();                               // short static packet
        CHECK_FALSE(valid());
        fixture();
        file.data[2].clear();                                  // a pilot packet of size 0
        CHECK_FALSE(valid());
        if (tagged) {
            fixture();
            file.data[0][0] ^= 0xff;                           // wrong tag
            CHECK_FALSE(valid());
        }
        // A legacy pilot the loader refuses after teardown: a queue cursor past its queue, or a wider packet with no valid targets.
        fixture();
        file.data[2][offsetof(MechWarriorData, numTacOrdersQueued)] = 1;
        const int32_t cursor = 5;
        std::memcpy(file.data[2].data() + offsetof(MechWarriorData, tacOrderQueueIndex), &cursor, sizeof(cursor));
        CHECK_FALSE(valid());
        fixture();
        file.data[1].insert(file.data[1].end(), {1, 2, 3});
        CHECK_FALSE(valid());
    }
}
