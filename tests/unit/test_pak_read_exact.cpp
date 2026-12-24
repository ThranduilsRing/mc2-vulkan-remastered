// tests/unit/test_pak_read_exact.cpp
//
// WHAT: mc2::pak::readExact, the size-checked packet read of the mission map and global move maps.
// WHY: those paks are mod content. A malformed one (a packet of the wrong size, or a missing packet) must be rejected with one
// log line and leave the caller's field untouched, never be copied whole into a fixed-size field and never STOP.

#include "doctest.h"

#include "packet.h"
#include "packet_exact.h"

#include "../../GameOS/gameos/utils/mc2log.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>

extern bool g_mc2TestStopFatal;   // tests/unit/heap_shim.cpp: STOP counts and continues instead of aborting
extern int  g_mc2TestStopCount;

namespace
{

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

size_t countOf (const std::string& text, const char* needle)
{
	size_t count = 0;
	for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
		++count;
	return count;
}

// Restores the process-wide test switches this case changes, so a failed REQUIRE cannot leak them into later cases.
struct TestStateGuard
{
	std::FILE* capture = nullptr;
	std::string path;
	~TestStateGuard ()
	{
		mc2::log::setStreamOverrideForTest(mc2::log::Stream::Err, nullptr);
		if (capture)
			std::fclose(capture);
		g_mc2TestStopFatal = true;
		if (!path.empty())
			std::remove(path.c_str());
	}
};

} // namespace

TEST_CASE("readExact accepts an exact packet and rejects a wrong-size or missing one with one log line each")
{
	TestStateGuard guard;
	guard.path = (std::filesystem::temp_directory_path() / "mc2_pak_read_exact_scratch.pak").string();
	const std::string& path = guard.path;
	{
		PacketFile out;
		REQUIRE(out.create(path.c_str()) == NO_ERR);
		out.reserve(3);
		int32_t height = 120;
		unsigned char shortPacket[2] = {7, 7};
		unsigned char packed[8] = {1, 2, 3, 4, 1, 2, 3, 4};
		REQUIRE(out.writePacket(0, reinterpret_cast<MemoryPtr>(&height), sizeof(height)) > 0);
		REQUIRE(out.writePacket(1, shortPacket, sizeof(shortPacket)) > 0);
		REQUIRE(out.writePacket(2, packed, sizeof(packed), STORAGE_TYPE_ZLIB) > 0);
		out.close();
	}

	g_mc2TestStopFatal = false;
	g_mc2TestStopCount = 0;
	std::FILE* capture = std::tmpfile();
	REQUIRE(capture != nullptr);
	guard.capture = capture;
	mc2::log::setSpec("*:info");
	mc2::log::setStreamOverrideForTest(mc2::log::Stream::Err, capture);

	PacketFile in;
	REQUIRE(in.open(path.c_str()) == NO_ERR);

	int32_t value = -1;
	CHECK(mc2::pak::readExact(in, 0, &value, sizeof(value), "height"));
	CHECK(value == 120);

	value = -1;
	CHECK_FALSE(mc2::pak::readExact(in, 1, &value, sizeof(value), "width"));   // 2 bytes where 4 are expected
	CHECK(value == -1);

	CHECK_FALSE(mc2::pak::readExact(in, 3, &value, sizeof(value), "planet"));  // the file holds packets 0 to 2 only
	CHECK_FALSE(mc2::pak::readExact(in, -1, &value, sizeof(value), "planet"));
	CHECK(value == -1);

	// A compressed packet is decoded and size-checked like a raw one.
	int64_t wide = 0;
	CHECK(mc2::pak::readExact(in, 2, &wide, sizeof(wide), "packed"));
	CHECK(wide != 0);
	CHECK_FALSE(mc2::pak::readExact(in, 2, &value, sizeof(value), "packed4"));
	in.close();

	const std::string logged = captured(capture);
	CHECK(g_mc2TestStopCount == 0);

	CHECK(countOf(logged, "width packet 1 is 2 bytes, expected 4") == 1);
	CHECK(countOf(logged, "planet packet 3 is -1 bytes") == 1);
	CHECK(countOf(logged, "planet packet -1 is -1 bytes") == 1);
	CHECK(countOf(logged, "packed4 packet 2 is 8 bytes, expected 4") == 1);
	CHECK(countOf(logged, "height packet") == 0);
	CHECK(countOf(logged, "packed packet") == 0);
}

TEST_CASE("PacketFile round trip: raw, zlib, checksum, in-place overwrite and cursor stepping")
{
	TestStateGuard guard;
	guard.path = (std::filesystem::temp_directory_path() / "mc2_pak_roundtrip_scratch.pak").string();
	const std::string& path = guard.path;

	unsigned char rawBytes[5] = {9, 8, 7, 6, 5};
	unsigned char repeated[64];
	for (auto& b : repeated)
		b = 0x41;
	unsigned char repeatedCopy[64];
	std::copy(std::begin(repeated), std::end(repeated), repeatedCopy);

	{
		PacketFile out;
		REQUIRE(out.create(path.c_str()) == NO_ERR);
		out.reserve(4, true);
		REQUIRE(out.writePacket(0, rawBytes, sizeof(rawBytes)) == static_cast<int>(sizeof(rawBytes)));
		REQUIRE(out.writePacket(1, repeated, sizeof(repeated), STORAGE_TYPE_ZLIB) > 0);
		// packet 2 is left unwritten (a null entry); packet 3 follows it
		REQUIRE(out.writePacket(3, rawBytes, 3) == 3);

		// in-place overwrite: same size works on a raw packet, a compressed one refuses
		unsigned char changed[5] = {1, 1, 2, 3, 5};
		CHECK(out.writePacket(0, changed) == NO_ERR);
		CHECK(out.writePacket(1, changed) == PACKET_WRONG_SIZE);
		CHECK(out.writePacket(-1, changed) == 0);
		CHECK(out.writePacket(4, changed) == 0);
		std::copy(changed, changed + 5, rawBytes);
		out.close();
	}

	PacketFile in;
	REQUIRE(in.open(path.c_str()) == NO_ERR);
	CHECK(in.getNumPackets() == 4);

	unsigned char got[64] = {};
	REQUIRE(in.seekPacket(0) == NO_ERR);
	CHECK(in.getStorageType() == STORAGE_TYPE_RAW);
	CHECK(in.getPacketSize() == 5);
	CHECK(in.readPacket(0, got) == 5);
	CHECK(std::equal(rawBytes, rawBytes + 5, got));

	REQUIRE(in.seekPacket(1) == NO_ERR);
	CHECK(in.getStorageType() == STORAGE_TYPE_ZLIB);
	CHECK(in.getPacketSize() == 64);
	CHECK(in.getPackedPacketSize() < 64);
	CHECK(in.readPacket(1, got) == 64);
	CHECK(std::equal(repeatedCopy, repeatedCopy + 64, got));
	CHECK(in.getCurrentPacket() == 1);

	REQUIRE(in.seekPacket(2) == NO_ERR);
	CHECK(in.getStorageType() == STORAGE_TYPE_NUL);
	CHECK(in.getPacketSize() == 0);

	CHECK(in.readPacket(3, got) == 3);
	CHECK(in.seekPacket(-1) == PACKET_OUT_OF_RANGE);

	// stepping clamps at both ends
	++in;
	CHECK(in.getCurrentPacket() == 3);
	--in;
	--in;
	--in;
	--in;
	CHECK(in.getCurrentPacket() == 0);
	in.close();

	// a header-only file with a bad packet count is rejected
	{
		std::FILE* f = std::fopen(path.c_str(), "wb");
		REQUIRE(f != nullptr);
		const unsigned int header[2] = {PACKET_FILE_VERSION, 0x7FFFFF00u};
		std::fwrite(header, sizeof(header), 1, f);
		std::fclose(f);
	}
	g_mc2TestStopFatal = false;
	PacketFile bad;
	CHECK(bad.open(path.c_str()) == PACKET_OUT_OF_RANGE);
	CHECK(bad.getNumPackets() == 0);
}

// The value overload of writePacket: the packet is as wide as the value's type, and the caller's variable is left alone.
TEST_CASE("PacketFile value packets keep the width of the value and never touch the caller's copy")
{
	TestStateGuard guard;
	guard.path = (std::filesystem::temp_directory_path() / "mc2_pak_value_scratch.pak").string();
	struct Block { unsigned char bytes[64]; };
	{
		PacketFile out;
		REQUIRE(out.create(guard.path.c_str()) == NO_ERR);
		out.reserve(5);
		const int32_t height = 120;
		const int64_t wide = -1;
		const Block block{};
		CHECK(out.writePacket(0, height) == 4);
		CHECK(out.writePacket(1, 0) == 4);			// a literal 0 is a value, not a null buffer
		CHECK(out.writePacket(2, block) == 12);		// the payload alone, without the length word in front of it
		CHECK(out.writePacket(3, block, STORAGE_TYPE_RAW) == 64);
		CHECK(out.writePacket(4, wide) == 8);
		CHECK(height == 120);
		CHECK(wide == -1);
		CHECK(std::count(std::begin(block.bytes), std::end(block.bytes), 0) == 64);
		out.close();
	}

	PacketFile in;
	REQUIRE(in.open(guard.path.c_str()) == NO_ERR);
	REQUIRE(in.getNumPackets() == 5);
	CHECK(in.getCurrentPacket() == -1);				// nothing is selected yet

	const struct { int type, size, stored; } packets[] = {
		{STORAGE_TYPE_RAW, 4, 4}, {STORAGE_TYPE_RAW, 4, 4}, {STORAGE_TYPE_ZLIB, 64, 16}, {STORAGE_TYPE_RAW, 64, 64}, {STORAGE_TYPE_RAW, 8, 8},
	};
	for (int i = 0; i < 5; ++i)
	{
		CAPTURE(i);
		REQUIRE(in.seekPacket(i) == NO_ERR);
		CHECK(in.getStorageType() == packets[i].type);
		CHECK(in.getPacketSize() == packets[i].size);
		CHECK(in.getPackedPacketSize() == packets[i].stored);
	}

	int32_t height = 0, zero = -1;
	int64_t wide = 0;
	CHECK(in.readPacket(0, reinterpret_cast<unsigned char*>(&height)) == 4);
	CHECK(height == 120);
	CHECK(in.readPacket(1, reinterpret_cast<unsigned char*>(&zero)) == 4);
	CHECK(zero == 0);
	for (const int packet : {2, 3})
	{
		Block block;
		std::fill(std::begin(block.bytes), std::end(block.bytes), static_cast<unsigned char>(0xA5));
		CHECK(in.readPacket(packet, block.bytes) == 64);
		CHECK(std::count(std::begin(block.bytes), std::end(block.bytes), 0) == 64);
	}
	CHECK(in.readPacket(4, reinterpret_cast<unsigned char*>(&wide)) == 8);
	CHECK(wide == -1);

	// Index -1 reads the selected packet.
	height = 0;
	REQUIRE(in.seekPacket(0) == NO_ERR);
	CHECK(in.readPacket(-1, reinterpret_cast<unsigned char*>(&height)) == 4);
	CHECK(height == 120);
	in.close();
}

TEST_CASE("PacketFile checksum: a changed payload byte keeps the file from opening")
{
	TestStateGuard guard;
	guard.path = (std::filesystem::temp_directory_path() / "mc2_pak_checksum_scratch.pak").string();
	{
		PacketFile out;
		REQUIRE(out.create(guard.path.c_str()) == NO_ERR);
		out.reserve(2, true);
		CHECK(out.writePacket(0, 1) == 4);
		CHECK(out.writePacket(1, 2) == 4);
		out.close();
	}
	{
		PacketFile intact;
		CHECK(intact.open(guard.path.c_str()) == NO_ERR);
		CHECK(intact.getNumPackets() == 2);
		intact.close();
	}
	std::FILE* file = std::fopen(guard.path.c_str(), "r+b");
	REQUIRE(file != nullptr);
	CHECK(std::fseek(file, -1, SEEK_END) == 0);
	CHECK(std::fputc(0x55, file) == 0x55);			// the last byte of packet 1, which was 0
	std::fclose(file);
	PacketFile changed;
	CHECK(changed.open(guard.path.c_str()) == PACKET_OUT_OF_RANGE);
}

TEST_CASE("PacketFile::reserve sets a file up only once")
{
	TestStateGuard guard;
	guard.path = (std::filesystem::temp_directory_path() / "mc2_pak_reserve_scratch.pak").string();
	{
		PacketFile out;
		REQUIRE(out.create(guard.path.c_str()) == NO_ERR);
		out.reserve(3);
		out.reserve(3);
		CHECK(out.getNumPackets() == 3);
		out.close();
	}
	PacketFile in;
	REQUIRE(in.open(guard.path.c_str()) == NO_ERR);
	CHECK(in.getNumPackets() == 3);
	in.close();
}
