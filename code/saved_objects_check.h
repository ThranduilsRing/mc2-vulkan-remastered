//============================================================================
// saved_objects_check.h -- structural check of the object packets of an in-mission save.
//
// WHAT: a save stores one packet per object slot; GameObjectManager::Load tells the object class
// from the packet's byte size and sizes its per-class arrays from the header counts. This header is
// the pure rule for "does the packet run agree with its header": every slot's size is empty or one
// known class size, the per-class totals equal the header counts, and the run is complete.
// WHY: a save written by an older build has different struct sizes, so a class is not recognised and
// its array stays unfilled; the loader then dereferenced the empty slots and crashed. The check runs
// BEFORE the running mission is torn down so a bad save is refused and the game carries on.
// Header-only, no engine types, so the doctest can drive it with synthetic sizes.
//============================================================================
#ifndef SAVED_OBJECTS_CHECK_H
#define SAVED_OBJECTS_CHECK_H

#include <cstdint>
#include <cstddef>
#include <concepts>
#include <optional>
#include <string_view>
#include <cstring>
#include <vector>
#include <array>
#include <span>
#include "team_save_data.h"
#include "commander_save_data.h"
#include "dobjclass.h"
#include "warrior_pilot_codec.h"
#include "warrior_value_codec.h"

namespace mc2_saved_objects {

// Validate home membership before teardown; sparse legacy IDs remain valid. `teamPacketOut` gets the team static packet.
template<class File>
bool checkHomes(File& file, long objectPacket, long commanderPacket, bool teamValues, bool commanderValues, long* teamPacketOut = nullptr) {
    auto read = [&]<class T>(long packet, T& value, bool tagged, uint32_t tag, bool prefix = false, mc2::save::Bytes* keep = nullptr) {
        if (packet < 0 || packet >= file.getNumPackets() || file.seekPacket(packet) != 0) return false;
        const auto size = file.getPacketSize();
        const auto expected = tagged ? mc2::save::encodeTaggedRecord(T{}, tag).size() : sizeof(T);
        if (size < expected || (!prefix && size != expected) || size > expected + 4 + 1024 * 4) return false;
        mc2::save::Bytes bytes(size);
        if (file.readPacket(packet, bytes.data()) != size) return false;
        if (keep) *keep = bytes;
        if (tagged) return mc2::save::decodeTaggedRecord(std::span(bytes).first(expected), value, tag);
        std::memcpy(&value, bytes.data(), sizeof(T));
        return true;
    };
    TeamStaticData teams{};
    long teamPacket = -1;
    for (long count = 1; count <= MAX_TEAMS; ++count) {
        const long candidate = objectPacket - count - 1;
        if (read(candidate, teams, teamValues, mc2::save::teamStaticTag) && teams.numTeams == count) {
            teamPacket = candidate;
            break;
        }
    }
    if (teamPacket < 0 || teams.homeTeamId < 0 || teams.homeTeamId >= MAX_TEAMS) return false;
    if (teamPacketOut) *teamPacketOut = teamPacket;
    bool homeTeam = false;
    std::array<bool, MAX_TEAMS> teamIds{};
    for (long i = 0; i < teams.numTeams; ++i) {
        TeamData team{};
        mc2::save::Bytes bytes;
        if (!read(teamPacket + 1 + i, team, teamValues, mc2::save::teamDataTag, true, &bytes) ||
            team.id < 0 || team.id >= MAX_TEAMS || teamIds[team.id]) return false;
        // Team::Load Fatals on a roster it cannot read, after teardown: refuse it here instead.
        const size_t rosterPrefix = teamValues ? mc2::save::encodeTaggedRecord(TeamData{}, mc2::save::teamDataTag).size() : sizeof(TeamData);
        if (bytes.size() > rosterPrefix) {
            std::vector<uint32_t> roster;
            mc2::save::Archive archive(std::span(bytes).subspan(rosterPrefix));
            archive.sequence(roster, MAX_MOVERS_PER_TEAM);
            if (!archive.finish() || roster.size() != static_cast<size_t>(team.rosterSize)) return false;
        } else if (team.rosterSize > 120) return false;
        teamIds[team.id] = true;
        homeTeam |= team.id == teams.homeTeamId;
    }
    StaticCommanderData commanders{};
    if (!homeTeam || !read(commanderPacket, commanders, commanderValues, mc2::save::commanderStaticTag) ||
        commanders.numCommanders < 1 || commanders.numCommanders > MAX_COMMANDERS ||
        commanders.homeCommanderId < 0 || commanders.homeCommanderId >= MAX_COMMANDERS) return false;
    bool homeCommander = false;
    std::array<bool, MAX_COMMANDERS> commanderIds{};
    for (long i = 0; i < commanders.numCommanders; ++i) {
        CommanderData commander{};
        if (!read(commanderPacket + 1 + i, commander, commanderValues, mc2::save::commanderDataTag) ||
            commander.id < 0 || commander.id >= MAX_COMMANDERS || commanderIds[commander.id] ||
            commander.teamId < 0 || commander.teamId >= MAX_TEAMS || !teamIds[commander.teamId]) return false;
        commanderIds[commander.id] = true;
        homeCommander |= commander.id == commanders.homeCommanderId;
    }
    return homeCommander;
}

// The warrior packets before teardown, with the size, tag and count rules of MechWarrior::Load and ::load: the static packet at
// `firstPacket`, then numWarriors pilot packets, and the team static packet must follow at `teamPacket` (the packets the team
// and commander loaders read are found by the running index, so a wrong count would shift them).
template<class File>
bool checkWarriors(File& file, long firstPacket, long teamPacket, bool staticValues, bool values) {
    if (firstPacket < 0 || firstPacket >= file.getNumPackets() || file.seekPacket(firstPacket) != 0) return false;
    const auto size = file.getPacketSize();
    if (size <= 0 || size > sizeof(StaticMechWarriorData) + 8) return false;
    mc2::save::Bytes bytes(size);
    if (file.readPacket(firstPacket, bytes.data()) != size) return false;
    StaticMechWarriorData staticData{};
    if (staticValues) {
        mc2::save::WarriorStaticRecord record;
        if (!mc2::save::decodeTaggedRecord(bytes, record, mc2::save::warriorStaticTag)) return false;
        staticData = record.value;
    } else {
        if (size != sizeof(staticData)) return false;
        std::memcpy(&staticData, bytes.data(), sizeof(staticData));
    }
    if (staticData.numWarriors < 0 || staticData.numWarriors > MAX_WARRIORS ||
        firstPacket + 1 + staticData.numWarriors != teamPacket) return false;
    for (long i = 0; i < staticData.numWarriors; ++i) {
        const long packet = firstPacket + 1 + i;
        if (file.seekPacket(packet) != 0) return false;
        const auto pilotSize = file.getPacketSize();
        if (pilotSize <= 0 || pilotSize > sizeof(MechWarriorData) + 16 * 1024) return false;
        mc2::save::Bytes pilot(pilotSize);
        // Decoded into a scratch record that is dropped unread; its destructor is never run (MovePath::destroy is the engine's).
        union Scratch { Scratch() { std::memset(static_cast<void*>(this), 0, sizeof(*this)); } ~Scratch() {} MechWarriorData data; } scratch;
        SavedQueueTargets targets;
        if (file.readPacket(packet, pilot.data()) != pilotSize) return false;
        // The rules of MechWarrior::load: the value record, or the legacy image plus its queue targets when the packet is wider.
        if (values) {
            if (!mc2::save::decodeWarriorRecord(pilot, scratch.data, targets)) return false;
        } else {
            if (pilotSize < sizeof(MechWarriorData)) return false;
            std::memcpy(static_cast<void*>(&scratch.data), pilot.data(), sizeof(MechWarriorData));
            if (pilotSize > sizeof(MechWarriorData) &&
                (!mc2::save::decodeRecord(std::span(pilot).subspan(sizeof(MechWarriorData)), targets) ||
                 targets.targets.size() != static_cast<size_t>(scratch.data.numTacOrdersQueued))) return false;
        }
        const auto& w = scratch.data;
        if (w.numTacOrdersQueued < 0 || w.numTacOrdersQueued > MAX_QUEUED_TACORDERS_PER_WARRIOR ||
            w.tacOrderQueueIndex < 0 || (w.numTacOrdersQueued && w.tacOrderQueueIndex >= w.numTacOrdersQueued) ||
            !mc2::save::warriorCountsInRange(w)) return false;
    }
    return true;
}

// The classes a map may place: the ones GameObjectManager::countObject counts and addObject creates (klieg lights are counted
// as buildings). Any other class of a placed type is skipped before a handle is reserved for it.
constexpr bool isPlacedClass(ObjectClass c) {
    switch (c) {
        case TERRAINOBJECT: case TREE: case TURRET: case GATE: case KLIEG_LIGHT:
        case BUILDING: case TREEBUILDING: case BRIDGE:
            return true;
        default:
            return false;
    }
}

// A building list is a fixed array: refuse an append when it is full (Astra #131; gate controls, special buildings, power generators).
inline bool listHasRoom(long count, long capacity) {
    return count >= 0 && count < capacity;
}
inline bool canAppendGateControl(long numGateControls, long capacity) { return listHasRoom(numGateControls, capacity); }

// Number of watch-list slots a load restores: the ids 0..maxObjects, the same range Save writes (Astra #130).
inline long watchRestoreCount(long maxObjects) { return maxObjects + 1; }

// The current-mission number packet: read into a buffer sized from the packet, never into the 4-byte target
// directly. A packet shorter than 4 bytes or unreadable yields 0 (Astra #152).
template<class File>
long readCurrentMissionNum(File& file, long packet) {
    if (file.seekPacket(packet) != 0) return 0;
    const auto size = file.getPacketSize();
    if (size < static_cast<decltype(size)>(sizeof(int32_t))) return 0;
    std::vector<unsigned char> buffer(static_cast<size_t>(size));
    if (file.readPacket(packet, buffer.data()) != size) return 0;
    int32_t value = 0;
    std::memcpy(&value, buffer.data(), sizeof(value));
    return value;
}

// Order matters: the loader tests the sizes in this order and the first match wins.
constexpr int kTerrain = 0;
constexpr int kBuilding = 1;
constexpr int kTurret = 2;
constexpr int kGate = 3;
constexpr int kArtillery = 4;
constexpr int kCarnage = 5;
constexpr int kMech = 6;
constexpr int kVehicle = 7;
constexpr int kBolt = 8;
constexpr int kClassCount = 9;

// sizeof() of each packed object record of the running build, plus the two base records that must
// never be saved on their own.
struct RecordSizes {
	uint32_t byClass[kClassCount];
	uint32_t pureObject;
	uint32_t pureMover;
};

// The counts of the saved header. Elementals and lights have no loader branch in the engine, so a
// save that holds any is refused instead of being half read.
struct HeaderCounts {
	int32_t byClass[kClassCount];
	int32_t elementals;
	int32_t lights;
};

// A header counts as a candidate only when every count is non-negative and the slot total is sane.
// A 60-byte packet elsewhere in the file must not be mistaken for the header.
constexpr int64_t kMaxSlots = 1 << 20;

inline int64_t slotCount(const HeaderCounts& h)
{
	int64_t total = static_cast<int64_t>(h.elementals) + h.lights;
	for (const auto byClassElem : h.byClass)
		total += byClassElem;
	return total;
}

inline bool plausibleHeader(const HeaderCounts& h)
{
	if (h.elementals < 0 || h.lights < 0)
		return false;
	for (const auto byClassElem : h.byClass)
		if (byClassElem < 0)
			return false;
	const int64_t total = slotCount(h);
	return total > 0 && total < kMaxSlots;
}

// Active mover counts against the declared pool capacities and the global mover list. The loader's
// buildMoverLists() indexes the pools by the active counts and appends numMechs + numVehicles entries
// to fixed MAX_MOVERS lists, so an inconsistent header must be refused before teardown.
inline bool moverCountsConsistent(int32_t numMechs, int32_t numVehicles, int32_t maxMechs, int32_t maxVehicles, int64_t maxMovers)
{
	if (numMechs < 0 || numVehicles < 0 || maxMechs < 0 || maxVehicles < 0)
		return false;
	if (numMechs > maxMechs || numVehicles > maxVehicles)
		return false;
	return static_cast<int64_t>(numMechs) + numVehicles <= maxMovers;
}

// A packet of this size is a base record, which must never be saved on its own.
inline bool isBaseRecord(const RecordSizes& r, uint32_t size)
{
	return size == r.pureObject || size == r.pureMover;
}

// The class of a packet of `size` bytes, if one owns that size.
inline std::optional<int> classOfSize(const RecordSizes& r, uint32_t size)
{
	for (int c = 0; c < kClassCount; ++c)
		if (size == r.byClass[c])
			return c;
	return std::nullopt;
}

// Check the run that follows the header at packet `headerIndex`: slots 0..maxObjects, then the watch
// table of maxObjects+1 ids. `sizeAt(i)` is the byte size of packet i. -> nothing when the run is
// sound, else a short reason tag.
template <class SizeAt, class ClassAt = std::nullptr_t>
inline std::optional<std::string_view> checkRun(const HeaderCounts& h, const RecordSizes& r, uint32_t headerIndex,
                                               uint32_t numPackets, SizeAt sizeAt, bool watchValues = false, ClassAt classAt = nullptr)
{
	if (h.elementals != 0 || h.lights != 0)
		return "unsupported_object_class";
	const int64_t slots = slotCount(h) + 1;
	const int64_t first = static_cast<int64_t>(headerIndex) + 1;
	if (first + slots + 1 > static_cast<int64_t>(numPackets))
		return "truncated";

	int64_t seen[kClassCount] = {};
	for (int64_t i = 0; i < slots; ++i) {
		const uint32_t size = sizeAt(static_cast<uint32_t>(first + i));
		if (size == 0)
			continue;
		std::optional<int> c;
		if constexpr (std::same_as<ClassAt, std::nullptr_t>) {
			if (isBaseRecord(r, size)) return "base_record_saved";
			c = classOfSize(r, size);
			if (!c) return "unknown_record_size";
		} else {
			c = classAt(static_cast<uint32_t>(first + i), static_cast<uint32_t>(i));
			if (!c || *c < 0 || *c >= kClassCount) return "invalid_object_slot";
		}
		++seen[*c];
	}
	for (int c = 0; c < kClassCount; ++c)
		if (seen[c] != h.byClass[c])
			return "object_count_mismatch";

	if (sizeAt(static_cast<uint32_t>(first + slots)) != static_cast<uint32_t>(sizeof(int32_t) * slots + (watchValues ? 12 : 0)))
		return "bad_watch_table";
	return std::nullopt;
}

} // namespace mc2_saved_objects

#endif
