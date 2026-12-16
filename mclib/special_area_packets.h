// mclib/special_area_packets.h
//
// SAVE-SPECIAL-AREA-PACKETS-1216: load-time validation of the two special-area packets that follow the
// global move maps (written by MOVE_saveData: a sizeof(long) count, then count * GameObjectFootPrint, or a
// sizeof(long) filler when the count is 0). Header-only and free of engine types so unit tests reach the
// production read path through a fake packet reader.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <cstring>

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
template <class Reader>
bool read(Reader& r, int countPkt, int footprintPkt, long& count, void*& footprints) {
	count = 0;
	footprints = nullptr;
	if (r.select(countPkt) != 0 || r.size() != static_cast<int>(kCountPacketBytes))
		return false;
	unsigned char countBuf[kCountPacketBytes] = {};
	if (r.read(countPkt, countBuf) != static_cast<int>(kCountPacketBytes))
		return false;
	long decoded = 0;
	std::memcpy(&decoded, countBuf, sizeof(decoded));
	if (decoded < 0 || decoded > kMaxCount)
		return false;
	if (decoded == 0)
		return true;
	if (r.select(footprintPkt) != 0 || r.size() < 0)
		return false;
	const Validation v = validate(kCountPacketBytes, decoded, static_cast<size_t>(r.size()));
	if (!v.ok)
		return false;
	void* mem = std::calloc(1, v.allocBytes);
	if (!mem)
		return false;
	if (r.read(footprintPkt, static_cast<unsigned char*>(mem)) != static_cast<int>(v.allocBytes)) {
		std::free(mem);
		return false;
	}
	count = decoded;
	footprints = mem;
	return true;
}

}  // namespace mc2::special_area_packets
