// tests/unit/test_special_area_packets.cpp
//
// WHAT: the two packets after the move maps, the special-area count and the footprint records (mclib/special_area_packets.h). Every size is
// checked before it is read into anything or allocated, and a malformed pair leaves no special areas behind.
// WHY: those packets are mod content. The count packet was read straight into a long and the footprint packet into a buffer the count alone
// sized, so a larger packet overflowed the count, a shorter one left records uninitialised, and a failed read was Fatal.
// The read cases call the seam MOVE_readData calls, through the four PacketFile calls it makes, so each refusal is proved on production code.
// Against the old reader every refusal case fails (it read first and checked afterwards, kept a partly read buffer and never zeroed one);
// the validator cases fail against a validator that accepts every plan.

#include "doctest.h"

#include "packet.h"
#include "special_area_packets.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <vector>

extern bool g_mc2TestStopFatal;   // tests/unit/heap_shim.cpp: STOP counts and continues instead of aborting
extern int g_mc2TestStopCount;

namespace
{
using mc2::special_areas::FootprintPacketPlan;
using mc2::special_areas::SpecialAreaLoad;
using mc2::special_areas::SpecialAreaRead;
using mc2::special_areas::validateSpecialAreaPackets;

constexpr long kNative = 264;                    // sizeof(GameObjectFootPrint) at MAX_GAME_OBJECT_CELLS = 64
constexpr long kWide = 520;                      // the same record at 128 cells
constexpr std::int64_t kCap = 65536;
constexpr long kCountPacket = 7;
constexpr long kFootprintPacket = 8;
constexpr long kOwnCountBytes = static_cast<long>(sizeof(long));

// One packet as PacketFile presents it: `size` is what getPacketSize reports for it, `bytes` what a read copies.
struct Packet
{
	long size;
	std::vector<unsigned char> bytes;
};

// `width` little-endian bytes of `value`, the way a `long` is stored.
std::vector<unsigned char> littleEndian (std::int64_t value, long width)
{
	std::vector<unsigned char> bytes(static_cast<std::size_t>(width));
	for (long at = 0; at < width; ++at)
		bytes[static_cast<std::size_t>(at)] = static_cast<unsigned char>((value >> (8 * at)) & 0xFF);
	return bytes;
}

Packet countPacket (std::int64_t value, long width)
{
	return Packet{width, littleEndian(value, width)};
}

// A footprint packet of `count` records of `record` bytes, every byte set.
Packet records (long count, long record)
{
	std::vector<unsigned char> bytes(static_cast<std::size_t>(count) * static_cast<std::size_t>(record));
	for (std::size_t at = 0; at < bytes.size(); ++at)
		bytes[at] = static_cast<unsigned char>(at * 7 + at / 31);
	return Packet{static_cast<long>(bytes.size()), bytes};
}

// The four PacketFile calls the seam makes. Every seek and read is recorded, and a read of a packet that is not in the file throws.
struct FakeReader
{
	std::map<long, Packet> packets;
	long numPackets = 64;
	long selected = 0;
	bool copiesBytes = true;      // false: a read reports its size but writes nothing, so a zero-filled buffer shows
	std::vector<long> seeks;
	std::vector<long> reads;

	int getNumPackets () { return static_cast<int>(numPackets); }
	int seekPacket (int index)
	{
		seeks.push_back(index);
		const auto found = packets.find(index);
		if (found == packets.end())
			return 1;                // not NO_ERR: the packet cannot be selected
		selected = found->second.size;
		return 0;                // NO_ERR
	}
	int getPacketSize () { return static_cast<int>(selected); }
	int readPacket (int index, unsigned char* out)
	{
		reads.push_back(index);
		const Packet& packet = packets.at(index);
		if (!copiesBytes)
			return static_cast<int>(packet.size);   // reports its size and writes nothing
		std::copy(packet.bytes.begin(), packet.bytes.end(), out);
		return static_cast<int>(packet.bytes.size());
	}
};

// Counts what the seam asks for. Memory comes back filled, so a zero-filled buffer is something the seam did itself.
struct FakeHeap
{
	static inline int allocations = 0;
	static inline int releases = 0;
	static inline std::size_t lastBytes = 0;
	static inline bool refuse = false;

	static unsigned char* allocate (std::size_t bytes)
	{
		++allocations;
		lastBytes = bytes;
		if (refuse)
			return nullptr;
		unsigned char* const block = static_cast<unsigned char*>(std::malloc(bytes));
		std::memset(block, 0xEE, bytes);
		return block;
	}
	static void release (unsigned char* block)
	{
		if (!block)
			return;
		++releases;
		std::free(block);
	}
};

SpecialAreaRead loadSpecialAreas (FakeReader& reader, SpecialAreaLoad& state)
{
	return mc2::special_areas::readSpecialAreaPackets(reader, kCountPacket, kFootprintPacket, state, FakeHeap{});
}

// The special areas of the mission loaded before this one: a count and a heap block of their own.
SpecialAreaLoad previousLoad ()
{
	SpecialAreaLoad state;
	state.count = 4;
	state.footprints = FakeHeap::allocate(999);
	return state;
}

void checkEmpty (const SpecialAreaLoad& state)
{
	CHECK(state.count == 0);
	CHECK(state.footprints == nullptr);
}

// True when the seam read exactly these packets, in this order; none when no index is given.
bool readExactly (const FakeReader& reader, long first = -1, long second = -1)
{
	std::vector<long> expected;
	if (first >= 0)
		expected.push_back(first);
	if (second >= 0)
		expected.push_back(second);
	return reader.reads == expected;
}

std::string captured (std::FILE* capture)
{
	std::fflush(capture);
	std::rewind(capture);
	std::string text;
	char buf[512];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof buf, capture)) > 0)
		text.append(buf, n);
	return text;
}

std::size_t countOf (const std::string& text, const char* needle)
{
	std::size_t count = 0;
	for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
		++count;
	return count;
}

// Captures the engine log (every refusal writes one line) and restores the process-wide switches this file changes.
struct Guard
{
	std::FILE* capture = std::tmpfile();
	std::string path;

	Guard ()
	{
		FakeHeap::allocations = FakeHeap::releases = 0;
		FakeHeap::lastBytes = 0;
		FakeHeap::refuse = false;
		g_mc2TestStopFatal = false;
		g_mc2TestStopCount = 0;
		mc2::log::setSpec("*:info");
		mc2::log::setStreamOverrideForTest(mc2::log::Stream::Err, capture);
	}
	~Guard ()
	{
		mc2::log::setStreamOverrideForTest(mc2::log::Stream::Err, nullptr);
		if (capture)
			std::fclose(capture);
		g_mc2TestStopFatal = true;
		if (!path.empty())
			std::remove(path.c_str());
	}
};

// What MOVE_saveData writes after the move maps: packet 0 holds the count, packet 1 the records, or the count again as filler when it is zero.
void writeLikeMoveSaveData (const std::string& path, std::vector<unsigned char>& count, std::vector<unsigned char>& payload)
{
	PacketFile out;
	REQUIRE(out.create(path.c_str()) == NO_ERR);
	out.reserve(2);
	REQUIRE(out.writePacket(0, count.data(), static_cast<unsigned int>(count.size())) > 0);
	REQUIRE(out.writePacket(1, payload.data(), static_cast<unsigned int>(payload.size())) > 0);
	out.close();
}

// Loads both packets through PacketFile and the seam. `storage` is the records packet's storage type, for the report.
void loadThroughPacketFile (const std::string& path, SpecialAreaLoad& state, SpecialAreaRead& status, int& storage)
{
	PacketFile in;
	REQUIRE(in.open(path.c_str()) == NO_ERR);
	REQUIRE(in.seekPacket(1) == NO_ERR);
	storage = in.getStorageType();
	status = mc2::special_areas::readSpecialAreaPackets(in, 0, 1, state, FakeHeap{});
	in.close();
}
} // namespace

TEST_CASE("special area packets: the validator accepts a writer-sized count packet, an in-range count and whole records of one layout only")
{
	CHECK(kNative == static_cast<long>(mc2::special_areas::kNativeRecordBytes));
	CHECK(kWide == static_cast<long>(mc2::special_areas::kWideRecordBytes));
	CHECK(kCap == mc2::special_areas::kMaxCount);

	SUBCASE("a 64-cell file: the buffer is the whole packet and the record size is the native layout")
	{
		const FootprintPacketPlan plan = validateSpecialAreaPackets(4, 19, 19 * kNative);
		CHECK(plan.ok);
		CHECK(plan.recordSize == 264);
		CHECK(plan.allocBytes == 19 * 264);
	}
	SUBCASE("a 128-cell file, mc2_10's 19 records: the same with 520-byte records")
	{
		const FootprintPacketPlan plan = validateSpecialAreaPackets(4, 19, 19 * kWide);
		CHECK(plan.ok);
		CHECK(plan.recordSize == 520);
		CHECK(plan.allocBytes == 19 * 520);
	}
	SUBCASE("the count packet is 4 bytes, or this build's sizeof(long): no other size")
	{
		CHECK(validateSpecialAreaPackets(4, 3, 3 * kNative).ok);
		CHECK(validateSpecialAreaPackets(kOwnCountBytes, 3, 3 * kNative).ok);
		for (const long bytes : {-1L, 0L, 1L, 2L, 3L, 5L, 6L, 7L, 9L, 12L, 16L, 64L, 1000L, 1000000L})
		{
			if (bytes == kOwnCountBytes)
				continue;
			CAPTURE(bytes);
			const FootprintPacketPlan plan = validateSpecialAreaPackets(bytes, 3, 3 * kNative);
			CHECK_FALSE(plan.ok);
			CHECK(plan.allocBytes == 0);
		}
	}
	SUBCASE("the count is in 0..cap")
	{
		const long cap = static_cast<long>(kCap);   // both products below still fit a 32-bit long
		CHECK(validateSpecialAreaPackets(4, 1, kNative).ok);
		CHECK(validateSpecialAreaPackets(4, cap, cap * kNative).ok);
		CHECK(validateSpecialAreaPackets(4, cap, cap * kWide).ok);
		const std::int64_t outOfRange[] = {-1, -2000000000, kCap + 1, 2000000000, 0x100000000};
		for (const std::int64_t count : outOfRange)
		{
			CAPTURE(count);
			const FootprintPacketPlan plan = validateSpecialAreaPackets(4, count, kNative);
			CHECK_FALSE(plan.ok);
			CHECK(plan.allocBytes == 0);
		}
	}
	SUBCASE("the footprint packet is exactly count records of one layout: short, odd-sized and oversized packets are refused")
	{
		const long count = 3;   // 792 bytes at 264, 1560 bytes at 520
		CHECK(validateSpecialAreaPackets(4, count, 792).ok);
		CHECK(validateSpecialAreaPackets(4, count, 1560).ok);
		for (const long bytes : {0L, 1L, 263L, 528L, 789L, 791L, 793L, 794L, 800L, 1040L, 1056L, 1559L, 1561L, 1584L, 2080L, 2000000000L, 2147483647L})
		{
			CAPTURE(bytes);
			const FootprintPacketPlan plan = validateSpecialAreaPackets(4, count, bytes);
			CHECK_FALSE(plan.ok);
			CHECK(plan.allocBytes == 0);
		}
		CHECK_FALSE(validateSpecialAreaPackets(4, count, -1).ok);
	}
	SUBCASE("no plan allocates more than cap times 520 bytes")
	{
		const long cap = static_cast<long>(kCap);
		CHECK(mc2::special_areas::kMaxFootprintBytes == static_cast<std::size_t>(cap * kWide));
		const FootprintPacketPlan plan = validateSpecialAreaPackets(4, cap, cap * kWide);
		REQUIRE(plan.ok);
		CHECK(plan.allocBytes == mc2::special_areas::kMaxFootprintBytes);
		CHECK_FALSE(validateSpecialAreaPackets(4, cap, cap * kWide + 1).ok);
		CHECK_FALSE(validateSpecialAreaPackets(4, kCap + 1, cap * kWide).ok);
	}
}

TEST_CASE("special area packets: a count of zero with the writer's same-sized filler packet is a valid file")
{
	// MOVE_saveData writes sizeof(long) bytes of zero for the count and, when it is zero, the same bytes again as the filler.
	for (const long width : {4L, kOwnCountBytes})
	{
		const FootprintPacketPlan plan = validateSpecialAreaPackets(width, 0, width);
		CHECK(plan.ok);
		CHECK(plan.recordSize == 0);
		CHECK(plan.allocBytes == 0);
	}
	for (const long bytes : {0L, 1L, 3L, 264L, 1000000L})
		CHECK_FALSE(validateSpecialAreaPackets(4, 0, bytes).ok);
	CHECK_FALSE(validateSpecialAreaPackets(0, 0, 0).ok);   // no count packet at all
}

TEST_CASE("special area packets: a count packet of a size the writer never writes is refused before it is read")
{
	Guard guard;
	REQUIRE(guard.capture != nullptr);
	long refused = 0;
	for (const long width : {-1L, 0L, 1L, 2L, 3L, 5L, 6L, 7L, 9L, 16L, 64L, 1000L})
	{
		if (width == kOwnCountBytes)
			continue;
		CAPTURE(width);
		FakeReader reader;
		reader.packets[kCountPacket] = Packet{width, littleEndian(19, 8)};   // wider than a long: the bytes that used to overflow it
		reader.packets[kFootprintPacket] = records(19, kWide);
		SpecialAreaLoad state = previousLoad();
		const int allocations = FakeHeap::allocations;
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::countPacketSize);
		CHECK(readExactly(reader));
		CHECK(FakeHeap::allocations == allocations);
		CHECK(FakeHeap::releases == 1);
		checkEmpty(state);
		++refused;
	}
	CHECK(refused >= 11);
	CHECK(countOf(captured(guard.capture), "; reading no special areas") == static_cast<std::size_t>(refused));
	CHECK(g_mc2TestStopCount == 0);
}

TEST_CASE("special area packets: a missing count packet, one that does not decode or a count out of range reads no footprint packet")
{
	Guard guard;
	REQUIRE(guard.capture != nullptr);
	long lines = 1;   // refusals write one log line each

	SUBCASE("the count packet is not in the file")
	{
		FakeReader reader;
		reader.packets[kFootprintPacket] = records(5, kNative);
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::countPacketMissing);
		CHECK(readExactly(reader));
		CHECK(FakeHeap::releases == 1);
		checkEmpty(state);
	}
	SUBCASE("the index is past the end of the file: it never reaches seekPacket")
	{
		FakeReader reader;
		reader.numPackets = kCountPacket;
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::countPacketMissing);
		CHECK(readExactly(reader));
		CHECK(reader.seeks.empty());
		checkEmpty(state);
	}
	SUBCASE("the count packet returns two bytes where it reports four")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = Packet{4, {0x13, 0x00}};
		reader.packets[kFootprintPacket] = records(19, kNative);
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::countPacketUnread);
		CHECK(readExactly(reader, kCountPacket));
		CHECK(FakeHeap::allocations == 1);   // only the previous load's block
		checkEmpty(state);
	}
	SUBCASE("the count is negative or over the cap")
	{
		const std::int64_t outOfRange[] = {-1, -2000000000, kCap + 1, 2000000000, 0xFFFFFFFF};
		lines = static_cast<long>(std::size(outOfRange));
		for (const std::int64_t value : outOfRange)
		{
			CAPTURE(value);
			FakeReader reader;
			reader.packets[kCountPacket] = countPacket(value, 4);
			reader.packets[kFootprintPacket] = records(3, kNative);
			SpecialAreaLoad state = previousLoad();
			CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::countValue);
			CHECK(readExactly(reader, kCountPacket));
			CHECK(FakeHeap::allocations == 1);
			checkEmpty(state);
		}
	}
	SUBCASE("a count of zero is complete: the filler packet is never selected and nothing is allocated")
	{
		lines = 0;
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(0, 4);
		reader.packets[kFootprintPacket] = countPacket(0, 4);
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::loaded);
		CHECK(readExactly(reader, kCountPacket));
		CHECK(FakeHeap::allocations == 1);
		CHECK(FakeHeap::releases == 1);
		checkEmpty(state);
	}
	CHECK(g_mc2TestStopCount == 0);
	CHECK(countOf(captured(guard.capture), "; reading no special areas") == static_cast<std::size_t>(lines));
}

TEST_CASE("special area packets: a footprint packet that is not whole records of one layout is refused before anything is allocated or read")
{
	Guard guard;
	REQUIRE(guard.capture != nullptr);
	const long count = 3;   // 792 bytes at 264, 1560 bytes at 520
	long lines = 1;

	SUBCASE("short, odd-sized, oversized and empty packets")
	{
		const long sizes[] = {0, 1, 263, 528, 789, 791, 793, 794, 800, 1040, 1056, 1559, 1561, 1584, 2000, 100000000};
		lines = static_cast<long>(std::size(sizes));
		for (const long bytes : sizes)
		{
			CAPTURE(bytes);
			FakeReader reader;
			reader.packets[kCountPacket] = countPacket(count, 4);
			reader.packets[kFootprintPacket] = Packet{bytes, records(1, kNative).bytes};
			SpecialAreaLoad state = previousLoad();
			CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::footprintPacketSize);
			CHECK(FakeHeap::allocations == 1);
			CHECK(readExactly(reader, kCountPacket));
			checkEmpty(state);
		}
	}
	SUBCASE("the footprint packet is not in the file")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(count, 4);
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::footprintPacketMissing);
		CHECK(FakeHeap::allocations == 1);
		CHECK(readExactly(reader, kCountPacket));
		checkEmpty(state);
	}
	CHECK(g_mc2TestStopCount == 0);
	CHECK(countOf(captured(guard.capture), "; reading no special areas") == static_cast<std::size_t>(lines));
}

TEST_CASE("special area packets: a consistent file loads byte for byte with 264-byte or 520-byte records, releasing the previous load once")
{
	Guard guard;
	REQUIRE(guard.capture != nullptr);

	SUBCASE("five 64-cell records")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(5, 4);
		reader.packets[kFootprintPacket] = records(5, kNative);
		SpecialAreaLoad state = previousLoad();
		const int allocations = FakeHeap::allocations;
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::loaded);
		CHECK(state.count == 5);
		REQUIRE(state.footprints != nullptr);
		CHECK(FakeHeap::allocations == allocations + 1);
		CHECK(FakeHeap::lastBytes == static_cast<std::size_t>(5 * 264));
		CHECK(FakeHeap::releases == 1);
		CHECK(std::memcmp(state.footprints, reader.packets[kFootprintPacket].bytes.data(), 5 * 264) == 0);
		CHECK(readExactly(reader, kCountPacket, kFootprintPacket));
		FakeHeap::release(state.footprints);
	}
	SUBCASE("mc2_10's nineteen 128-cell records")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(19, 4);
		reader.packets[kFootprintPacket] = records(19, kWide);
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::loaded);
		CHECK(state.count == 19);
		REQUIRE(state.footprints != nullptr);
		CHECK(FakeHeap::lastBytes == static_cast<std::size_t>(9880));
		CHECK(std::memcmp(state.footprints, reader.packets[kFootprintPacket].bytes.data(), 9880) == 0);
		FakeHeap::release(state.footprints);
	}
	SUBCASE("this build's own count packet width")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(2, kOwnCountBytes);
		reader.packets[kFootprintPacket] = records(2, kNative);
		SpecialAreaLoad state;
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::loaded);
		CHECK(state.count == 2);
		REQUIRE(state.footprints != nullptr);
		FakeHeap::release(state.footprints);
	}
	CHECK(countOf(captured(guard.capture), "reading no special areas") == 0);
}

TEST_CASE("special area packets: a footprint read that returns fewer bytes or a refused allocation leaves no special areas and no buffer behind")
{
	Guard guard;
	REQUIRE(guard.capture != nullptr);
	const long count = 3;

	SUBCASE("the file ends after 400 of 792 bytes")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(count, 4);
		reader.packets[kFootprintPacket] = records(count, kNative);
		reader.packets[kFootprintPacket].bytes.resize(400);
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::footprintPacketUnread);
		CHECK(FakeHeap::allocations == 2);
		CHECK(FakeHeap::releases == 2);   // the previous load and the partly filled buffer
		checkEmpty(state);
	}
	SUBCASE("the footprint packet returns nothing")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(count, 4);
		reader.packets[kFootprintPacket] = Packet{792, {}};
		SpecialAreaLoad state = previousLoad();
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::footprintPacketUnread);
		CHECK(FakeHeap::releases == 2);
		checkEmpty(state);
	}
	SUBCASE("the allocation is refused: the footprint packet is not read")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(count, 4);
		reader.packets[kFootprintPacket] = records(count, kNative);
		SpecialAreaLoad state = previousLoad();
		FakeHeap::refuse = true;
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::footprintMemory);
		CHECK(readExactly(reader, kCountPacket));
		CHECK(FakeHeap::releases == 1);
		checkEmpty(state);
	}
	SUBCASE("the buffer is zeroed before the read")
	{
		FakeReader reader;
		reader.packets[kCountPacket] = countPacket(count, 4);
		reader.packets[kFootprintPacket] = Packet{792, {}};
		reader.copiesBytes = false;   // the read reports 792 bytes and writes none of them
		SpecialAreaLoad state;
		CHECK(loadSpecialAreas(reader, state) == SpecialAreaRead::loaded);
		REQUIRE(state.footprints != nullptr);
		bool zeroed = true;
		for (long at = 0; at < 792; ++at)
			zeroed = zeroed && state.footprints[at] == 0;
		CHECK(zeroed);
		FakeHeap::release(state.footprints);
	}
	CHECK(g_mc2TestStopCount == 0);
}

TEST_CASE("special area packets: a pak written the way MOVE_saveData writes it loads back through PacketFile, and a damaged one is refused")
{
	Guard guard;
	REQUIRE(guard.capture != nullptr);
	guard.path = (std::filesystem::temp_directory_path() / "mc2_special_area_packets_scratch.pak").string();
	SpecialAreaLoad state;
	SpecialAreaRead status = SpecialAreaRead::loaded;
	int storage = -1;

	SUBCASE("a 4-byte count and five 64-cell records")
	{
		std::vector<unsigned char> count = littleEndian(5, 4);
		std::vector<unsigned char> payload = records(5, kNative).bytes;
		writeLikeMoveSaveData(guard.path, count, payload);
		loadThroughPacketFile(guard.path, state, status, storage);
		CAPTURE(storage);
		CHECK(status == SpecialAreaRead::loaded);
		CHECK(state.count == 5);
		REQUIRE(state.footprints != nullptr);
		CHECK(FakeHeap::lastBytes == static_cast<std::size_t>(5 * 264));
		CHECK(std::memcmp(state.footprints, payload.data(), payload.size()) == 0);
		FakeHeap::release(state.footprints);
	}
	SUBCASE("a sizeof(long) count and nineteen 128-cell records: what this build's MOVE_saveData writes")
	{
		std::vector<unsigned char> count = littleEndian(19, kOwnCountBytes);
		std::vector<unsigned char> payload = records(19, kWide).bytes;
		writeLikeMoveSaveData(guard.path, count, payload);
		loadThroughPacketFile(guard.path, state, status, storage);
		CAPTURE(storage);
		CHECK(status == SpecialAreaRead::loaded);
		CHECK(state.count == 19);
		REQUIRE(state.footprints != nullptr);
		CHECK(std::memcmp(state.footprints, payload.data(), payload.size()) == 0);
		FakeHeap::release(state.footprints);
	}
	SUBCASE("a count of zero and its filler")
	{
		std::vector<unsigned char> zero = littleEndian(0, kOwnCountBytes);
		std::vector<unsigned char> filler = zero;
		writeLikeMoveSaveData(guard.path, zero, filler);
		loadThroughPacketFile(guard.path, state, status, storage);
		CHECK(status == SpecialAreaRead::loaded);
		checkEmpty(state);
		CHECK(FakeHeap::allocations == 0);
	}
	SUBCASE("a count of five over four records")
	{
		std::vector<unsigned char> count = littleEndian(5, 4);
		std::vector<unsigned char> payload = records(4, kNative).bytes;
		writeLikeMoveSaveData(guard.path, count, payload);
		loadThroughPacketFile(guard.path, state, status, storage);
		CHECK(status == SpecialAreaRead::footprintPacketSize);
		checkEmpty(state);
		CHECK(FakeHeap::allocations == 0);
		CHECK(countOf(captured(guard.capture), "is 1056 bytes for 5 records, expected 1320 or 2600") == 1);
	}
	SUBCASE("an 8-byte count: this build's writer size only where sizeof(long) is 8")
	{
		std::vector<unsigned char> count = littleEndian(5, 8);
		std::vector<unsigned char> payload = records(5, kNative).bytes;
		writeLikeMoveSaveData(guard.path, count, payload);
		loadThroughPacketFile(guard.path, state, status, storage);
		if (kOwnCountBytes == 8)
		{
			CHECK(status == SpecialAreaRead::loaded);
			CHECK(state.count == 5);
			FakeHeap::release(state.footprints);
		}
		else
		{
			CHECK(status == SpecialAreaRead::countPacketSize);
			checkEmpty(state);
			CHECK(countOf(captured(guard.capture), "is 8 bytes, expected 4 bytes") == 1);
		}
	}
	CHECK(g_mc2TestStopCount == 0);
}
