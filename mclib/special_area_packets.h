// mclib/special_area_packets.h
//
// SAVE-SPECIAL-AREA-PACKETS-1216: load-time validation of the two special-area packets that follow the
// global move maps (written by MOVE_saveData: a sizeof(long) count, then count * GameObjectFootPrint, or a
// sizeof(long) filler when the count is 0). Header-only and free of engine types so unit tests reach the
// production read path through a fake packet reader.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace mc2::special_area_packets {

// The writer stores `long tempNumSpecialAreas` with sizeof(long) (4 bytes on Windows, the shipped format).
inline constexpr size_t kCountPacketBytes = sizeof(long);
// GameObjectFootPrint = 4 shorts + cells[MAX_GAME_OBJECT_CELLS][2] shorts: 8 + 4 * cells bytes.
inline constexpr size_t kRecordBytes64 = 264;   // current layout, MAX_GAME_OBJECT_CELLS = 64
inline constexpr size_t kRecordBytes128 = 520;  // large-map mods, MAX_GAME_OBJECT_CELLS = 128
inline constexpr long kMaxCount = 65536;        // mirrors logistics_save::kMaxSavedSpecialAreas

struct Validation {
	bool ok = false;
	size_t recordSize = 0;
	size_t allocBytes = 0;
};

// count packet size, decoded count, footprint packet size. A zero count needs no footprint packet.
inline Validation validate(size_t countPacketSize, long count, size_t footprintPacketSize) {
	Validation v;
	if (countPacketSize != kCountPacketBytes || count < 0 || count > kMaxCount)
		return v;
	if (count == 0) {
		v.ok = true;
		return v;
	}
	const size_t n = static_cast<size_t>(count);
	for (const size_t rec : {kRecordBytes64, kRecordBytes128}) {
		if (footprintPacketSize == n * rec) {
			v.ok = true;
			v.recordSize = rec;
			v.allocBytes = footprintPacketSize;
			return v;
		}
	}
	return v;
}

// Reader concept (PacketFile adapter in move.cpp): int select(int pkt) returns 0 on success; int size() is the
// selected packet's unpacked size; int read(int pkt, unsigned char*) returns the byte count read.
// On success `footprints` is a zero-filled malloc block (null for count 0). On any failure count = 0 and
// footprints = nullptr, nothing is read past a bad size, and nothing is fatal.
//
// SAVE-SPECIAL-AREA-STRIDE-1216 (Fable save review M1): `footprints` is ALWAYS count records of kRecordBytes64 (the in-memory
// GameObjectFootPrint layout), so record i is at i * 264 whatever the packet held. A 128-cell (520-byte) packet is converted per
// record (header + the first 64 cells; numCells above 64 is clamped and counted in `clampedRecords`), and its original bytes are
// kept in `raw` (rawBytes = count * 520) so the next save writes back the format that was read (saveForm below).
struct Loaded {
	bool ok = false;
	long count = 0;
	void* footprints = nullptr;      // count * kRecordBytes64, calloc'd; caller frees
	size_t recordSize = 0;           // the packet's record size (264 or 520); 0 for an empty or failed load
	void* raw = nullptr;             // the packet as read when recordSize != 264, else null; caller frees
	size_t rawBytes = 0;
	long clampedRecords = 0;         // 128-cell records whose numCells did not fit in 64 cells
};

inline constexpr size_t kHeaderBytes = 8;   // cellPositionRow, cellPositionCol, preNumCells, numCells (shorts)
inline constexpr size_t kNumCellsOffset = 6;
inline constexpr short kMaxCells64 = static_cast<short>((kRecordBytes64 - kHeaderBytes) / 4);

// Re-strides `count` records of `recordSize` bytes into `out` (count * kRecordBytes64 bytes). Returns how many records had
// numCells > 64 (clamped to 64: the in-memory record cannot hold more cells).
inline long toRecords64(const unsigned char* src, size_t recordSize, long count, unsigned char* out) {
	long clamped = 0;
	const size_t cellBytes = std::min(recordSize, kRecordBytes64) - kHeaderBytes;
	for (long i = 0; i < count; ++i) {
		const unsigned char* from = src + static_cast<size_t>(i) * recordSize;
		unsigned char* to = out + static_cast<size_t>(i) * kRecordBytes64;
		std::memcpy(to, from, kHeaderBytes + cellBytes);
		short numCells = 0;
		std::memcpy(&numCells, to + kNumCellsOffset, sizeof(numCells));
		const short fitted = std::min(numCells, kMaxCells64);
		if (fitted != numCells) {
			std::memcpy(to + kNumCellsOffset, &fitted, sizeof(fitted));
			++clamped;
		}
	}
	return clamped;
}

// What MOVE_saveData writes for the footprint packet: the kept original packet when it belongs to the live records (same
// pointer, same count), else count * kRecordBytes64 from the live records.
struct SavedForm {
	const void* data = nullptr;
	size_t bytes = 0;
};
inline SavedForm saveForm(const void* records64, long count, const void* raw, size_t rawBytes, const void* rawOwner, long rawCount) {
	if (count <= 0 || !records64)
		return {};
	if (raw && rawOwner == records64 && rawCount == count && rawBytes % static_cast<size_t>(count) == 0)
		return {raw, rawBytes};
	return {records64, static_cast<size_t>(count) * kRecordBytes64};
}

template <class Reader>
Loaded read(Reader& r, int countPkt, int footprintPkt) {
	if (r.select(countPkt) != 0 || r.size() != static_cast<int>(kCountPacketBytes))
		return {};
	unsigned char countBuf[kCountPacketBytes] = {};
	if (r.read(countPkt, countBuf) != static_cast<int>(kCountPacketBytes))
		return {};
	long decoded = 0;
	std::memcpy(&decoded, countBuf, sizeof(decoded));
	if (decoded < 0 || decoded > kMaxCount)
		return {};
	if (decoded == 0)
		return {true, 0, nullptr};
	if (r.select(footprintPkt) != 0 || r.size() < 0)
		return {};
	const Validation v = validate(kCountPacketBytes, decoded, static_cast<size_t>(r.size()));
	if (!v.ok)
		return {};
	void* mem = std::calloc(1, v.allocBytes);
	if (!mem)
		return {};
	if (r.read(footprintPkt, static_cast<unsigned char*>(mem)) != static_cast<int>(v.allocBytes)) {
		std::free(mem);
		return {};
	}
	if (v.recordSize == kRecordBytes64)
		return {true, decoded, mem, kRecordBytes64};
	void* records = std::calloc(static_cast<size_t>(decoded), kRecordBytes64);
	if (!records) {
		std::free(mem);
		return {};
	}
	Loaded out{true, decoded, records, v.recordSize, mem, v.allocBytes};
	out.clampedRecords = toRecords64(static_cast<const unsigned char*>(mem), v.recordSize, decoded, static_cast<unsigned char*>(records));
	return out;
}

}  // namespace mc2::special_area_packets
