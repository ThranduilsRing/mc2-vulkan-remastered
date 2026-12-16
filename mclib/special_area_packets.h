// WHAT: the two packets MOVE_saveData appends to the move data, the count of special-area footprints and the footprint records, read safely.
// WHY: mission paks and saves are untrusted input. The count packet was read straight into a long and the footprint packet into a buffer
// the count alone sized, so a packet of another size overflowed the count or left records uninitialised. Every size is checked here
// before a byte is read into anything or allocated; a malformed pair logs one line and loads no special areas instead of stopping the
// mission.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>

#include "logistics_save_version.h"
#include "../GameOS/gameos/utils/mc2log.h"

namespace mc2::special_areas
{
// GameObjectFootPrint (mclib/move.h) is four shorts followed by MAX_GAME_OBJECT_CELLS pairs of shorts, all 16-bit, so it has no padding.
inline constexpr std::size_t kFootprintHeaderBytes = 4 * sizeof(std::int16_t);
inline constexpr std::size_t kCellPairBytes = 2 * sizeof(std::int16_t);
constexpr std::size_t recordBytes (std::size_t cells) { return kFootprintHeaderBytes + cells * kCellPairBytes; }

// This build's record holds 64 cells. mc2_10 and other large maps were saved with 128 cells per record. A file of either kind is accepted
// as it always was. A 128-cell file is not converted: its records are still consumed at this build's 264-byte stride (code/objmgr.cpp).
inline constexpr std::size_t kNativeCells = 64;
inline constexpr std::size_t kWideCells = 128;
inline constexpr std::size_t kNativeRecordBytes = recordBytes(kNativeCells);   // 264
inline constexpr std::size_t kWideRecordBytes = recordBytes(kWideCells);       // 520

inline constexpr std::int64_t kMaxCount = mc2::logistics_save::kMaxSavedSpecialAreas;
// The largest buffer a footprint packet can ask for: the count cap times the widest supported record.
inline constexpr std::size_t kMaxFootprintBytes = static_cast<std::size_t>(kMaxCount) * kWideRecordBytes;
static_assert(kMaxCount > 0);

// MOVE_saveData writes the count as one `long`: 4 bytes on Windows, where every shipped pak was written and where a count of zero is
// followed by a same-sized filler packet, and 8 bytes on an LP64 build. A packet of any other size is not a count packet.
inline constexpr long kWindowsCountBytes = 4;
inline constexpr std::size_t kOwnCountBytes = sizeof(long);
inline constexpr bool kOneCountPacketSize = kOwnCountBytes == static_cast<std::size_t>(kWindowsCountBytes);
inline constexpr const char* kCountPacketSizes = kOneCountPacketSize ? "4" : "4 or 8";

inline bool isCountPacketSize (long bytes)
{
	return bytes == kWindowsCountBytes || bytes == static_cast<long>(kOwnCountBytes);
}

// A validated (count packet, count, footprint packet) triple.
struct FootprintPacketPlan
{
	bool ok = false;                 // the three agree
	std::size_t recordSize = 0;      // the layout the footprint packet holds; 0 for a count of zero
	std::size_t allocBytes = 0;      // the buffer to allocate and read the footprint packet into: the whole packet, at most kMaxFootprintBytes
};

// Pure. `countPacketBytes` and `footprintPacketBytes` are the two packets' decoded sizes and `count` the value read from the count packet.
// ok only when the count packet has a size the writer writes, the count is in 0..kMaxCount and the footprint packet is exactly `count`
// records of one supported layout. A count of zero is the writer's pair of same-sized packets: valid when the second is as long as the first.
inline FootprintPacketPlan validateSpecialAreaPackets (long countPacketBytes, std::int64_t count, long footprintPacketBytes)
{
	FootprintPacketPlan plan;
	if (!isCountPacketSize(countPacketBytes) || count < 0 || count > kMaxCount || footprintPacketBytes < 0)
		return plan;
	if (count == 0)
	{
		plan.ok = footprintPacketBytes == countPacketBytes;
		return plan;
	}
	const std::size_t bytes = static_cast<std::size_t>(footprintPacketBytes);
	for (const std::size_t record : {kNativeRecordBytes, kWideRecordBytes})
	{
		const std::size_t expected = static_cast<std::size_t>(count) * record;
		if (bytes == expected)
			return FootprintPacketPlan{true, record, bytes};
	}
	return plan;
}

// What the reader keeps for the move data: the count and the footprint buffer. The buffer is C memory; the engine releases it with std::free.
struct SpecialAreaLoad
{
	long count = 0;
	unsigned char* footprints = nullptr;
};

// Where readSpecialAreaPackets stopped. Every value past `loaded` means one log line names the packet, `state` is left empty and the
// load `state` held on entry has been released.
enum class SpecialAreaRead
{
	loaded,
	countPacketMissing,
	countPacketSize,
	countPacketUnread,
	countValue,
	footprintPacketMissing,
	footprintPacketSize,
	footprintMemory,
	footprintPacketUnread
};

// C memory for the footprint buffer. A test passes its own to count what the seam asks for.
struct SpecialAreaHeap
{
	static unsigned char* allocate (std::size_t bytes) { return static_cast<unsigned char*>(std::malloc(bytes)); }
	static void release (unsigned char* block) { std::free(block); }
};

// What PacketFile::seekPacket returns for a selected packet (NO_ERR); mclib/move.cpp pins the two equal.
inline constexpr int kPacketSelected = 0;

// The decoded size of packet `index`, or nullopt when the file has no such packet or cannot select it. The range is checked before
// seekPacket, so a missing packet never reaches seekPacket's out-of-range STOP.
template <class Reader>
std::optional<long> selectPacket (Reader& file, long index)
{
	if (index < 0 || index >= file.getNumPackets())
		return std::nullopt;
	if (file.seekPacket(static_cast<int>(index)) != kPacketSelected)
		return std::nullopt;
	return static_cast<long>(file.getPacketSize());
}

// Reads the packets MOVE_saveData writes at `countPacket` (the count) and `footprintPacket` (the records, or the filler for a count of
// zero) into `state`, releasing the load `state` holds on entry. A consistent pair fills `state` exactly as the reader always did.
// Anything else (a packet of a size the writer never writes, a count out of range, a read that returns another number of bytes, a refused
// allocation) logs one line and leaves `state` empty. Nothing is Fatal, and nothing is read into or allocated before its size is checked.
template <class Reader, class Heap = SpecialAreaHeap>
SpecialAreaRead readSpecialAreaPackets (Reader& file, long countPacket, long footprintPacket, SpecialAreaLoad& state, Heap heap = {})
{
	heap.release(state.footprints);
	state = SpecialAreaLoad{};
	const std::optional<long> countBytes = selectPacket(file, countPacket);
	if (!countBytes)
	{
		MC2_LOG(Io, Error, "move: special area count packet {} is missing; reading no special areas", countPacket);
		return SpecialAreaRead::countPacketMissing;
	}
	if (!isCountPacketSize(*countBytes))
	{
		MC2_LOG(Io, Error, "move: special area count packet {} is {} bytes, expected {} bytes; reading no special areas", countPacket, *countBytes, kCountPacketSizes);
		return SpecialAreaRead::countPacketSize;
	}
	unsigned char raw[sizeof(long)] = {};
	if (static_cast<long>(file.readPacket(static_cast<int>(countPacket), raw)) != *countBytes)
	{
		MC2_LOG(Io, Error, "move: special area count packet {} did not decode to {} bytes; reading no special areas", countPacket, *countBytes);
		return SpecialAreaRead::countPacketUnread;
	}
	// The writer's little-endian `long`, sign-extended from whatever width the packet has.
	std::int64_t count = (raw[*countBytes - 1] & 0x80) != 0 ? -1 : 0;
	for (long at = *countBytes - 1; at >= 0; --at)
		count = (count << 8) | raw[at];
	if (count < 0 || count > kMaxCount)
	{
		MC2_LOG(Io, Error, "move: special area count {} is outside 0..{}; reading no special areas", count, kMaxCount);
		return SpecialAreaRead::countValue;
	}
	if (count == 0)
		return SpecialAreaRead::loaded;   // the writer's filler packet is left alone, as the reader always has
	const std::optional<long> footprintBytes = selectPacket(file, footprintPacket);
	if (!footprintBytes)
	{
		MC2_LOG(Io, Error, "move: special area footprint packet {} is missing; reading no special areas", footprintPacket);
		return SpecialAreaRead::footprintPacketMissing;
	}
	const FootprintPacketPlan plan = validateSpecialAreaPackets(*countBytes, count, *footprintBytes);
	if (!plan.ok)
	{
		const std::size_t records = static_cast<std::size_t>(count);
		MC2_LOG(Io, Error, "move: special area footprint packet {} is {} bytes for {} records, expected {} or {}; reading no special areas",
			footprintPacket, *footprintBytes, count, records * kNativeRecordBytes, records * kWideRecordBytes);
		return SpecialAreaRead::footprintPacketSize;
	}
	unsigned char* const block = heap.allocate(plan.allocBytes);
	if (!block)
	{
		MC2_LOG(Io, Error, "move: special area footprints need {} bytes and the allocation was refused; reading no special areas", plan.allocBytes);
		return SpecialAreaRead::footprintMemory;
	}
	std::memset(block, 0, plan.allocBytes);
	if (static_cast<long>(file.readPacket(static_cast<int>(footprintPacket), block)) != static_cast<long>(plan.allocBytes))
	{
		heap.release(block);
		MC2_LOG(Io, Error, "move: special area footprint packet {} did not decode to {} bytes; reading no special areas", footprintPacket, plan.allocBytes);
		return SpecialAreaRead::footprintPacketUnread;
	}
	state.count = static_cast<long>(count);
	state.footprints = block;
	return SpecialAreaRead::loaded;
}
} // namespace mc2::special_areas
