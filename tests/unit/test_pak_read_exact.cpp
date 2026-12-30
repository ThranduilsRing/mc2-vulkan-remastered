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

TEST_CASE("PacketFile save: a sparse sequential write reads back whole, the caller's buffer stays as it was, packed data decodes")
{
	TestStateGuard guard;
	guard.path = (std::filesystem::temp_directory_path() / "mc2_pak_sparse_scratch.pak").string();
	const std::string& path = guard.path;

	unsigned char zeros[64] = {};
	unsigned char counted[40];
	for (int i = 0; i < 40; ++i)
		counted[i] = static_cast<unsigned char>(i);
	unsigned char keep[64] = {};
	{
		PacketFile out;
		REQUIRE(out.create(path.c_str()) == NO_ERR);
		out.reserve(6);
		REQUIRE(out.writePacket(0, counted, sizeof(counted), STORAGE_TYPE_RAW) > 0);
		REQUIRE(out.writePacket(2, zeros, sizeof(zeros), STORAGE_TYPE_ZLIB) > 0);   // packet 1 stays empty
		REQUIRE(out.writePacket(4, counted, sizeof(counted), STORAGE_TYPE_ZLIB) > 0);
		CHECK(std::equal(zeros, zeros + 64, keep));   // the compression did not decode into the input
		out.close();
	}

	PacketFile in;
	REQUIRE(in.open(path.c_str()) == NO_ERR);
	REQUIRE(in.seekPacket(0) == NO_ERR);
	CHECK(in.getPacketSize() == 40);
	unsigned char back[64] = {};
	REQUIRE(in.seekPacket(2) == NO_ERR);
	REQUIRE(in.getPacketSize() == 64);
	CHECK(in.readPacket(2, back) == 64);
	CHECK(std::equal(zeros, zeros + 64, back));
	REQUIRE(in.seekPacket(4) == NO_ERR);
	CHECK(in.readPacket(4, back) == 40);
	CHECK(std::equal(counted, counted + 40, back));
	// The empty packets and the one after the last keep an end of zero bytes, not a neighbour's payload.
	for (int empty : {1, 3, 5})
	{
		REQUIRE(in.seekPacket(empty) == NO_ERR);
		CHECK(in.getPacketSize() == 0);
	}
	in.close();
}
