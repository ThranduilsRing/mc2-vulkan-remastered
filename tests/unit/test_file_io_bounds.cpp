// File / FastFile read-write correctness (Astra HIGH 12-19, findings #92 #93 #96 #97 #98 #99), offline.
//   FIO1 #96 a positioned write whose seek fails writes nothing and latches the failure.
//   FIO2 #97 two positioned writes (and reads) at the same offset of a disk file touch the same byte.
//   FIO3 #99 a positioned write with a negative length writes nothing and latches the failure.
//   FIO4 #98 close() detaches a borrowed image: the file reports closed and reads nothing.
//   FIO5 #92 a FastFile header cut inside the entry count is rejected and leaves no half-built table.
//   FIO6 #93 readFast never writes past the capacity its caller passes.
#include "doctest.h"

#include "file.h"
#include "inifile.h"
#include "ffile.h"
#include "fastfile.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{

std::string scratch (const char *name)
{
	return std::string("fio_scratch_") + name;
}

std::string slurp (const std::string &path)
{
	std::ifstream f(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(f), {});
}

void writeRaw (const std::string &path, const std::vector<unsigned char> &bytes)
{
	std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

TEST_SUITE("FileIoBounds")
{

TEST_CASE("FIO1 a positioned write whose seek fails writes nothing and latches the failure")
{
	unsigned char image[] = { 'a', 'b', 'c', 'd' };
	File f;
	REQUIRE(f.openWritable(File::WritableBytes(image)) == NO_ERR);
	unsigned char x = 'Z';
	CHECK(f.write(5, &x, 1) != 1);
	CHECK(f.writeFailed());
	CHECK(memcmp(image, "abcd", 4) == 0);
	f.close();
}

TEST_CASE("FIO2 two positioned writes and reads at the same offset of a disk file touch the same byte")
{
	const std::string path = scratch("positioned.bin");
	std::remove(path.c_str());
	{
		File f;
		REQUIRE(f.create(path.c_str()) == NO_ERR);
		unsigned char a = 'A', b = 'B';
		CHECK(f.write(0, &a, 1) == 1);
		CHECK(f.write(0, &b, 1) == 1);
		// The sequential cursor follows the last positioned transfer.
		unsigned char c = 'C';
		CHECK(f.write(&c, 1) == 1);
		CHECK_FALSE(f.writeFailed());
		f.close();
	}
	CHECK(slurp(path) == "BC");
	{
		// The same holds for positioned reads of a loose file.
		writeRaw(path, { 'X', 'Y', 'Z' });
		File f;
		REQUIRE(f.open(path.c_str()) == NO_ERR);
		unsigned char got[2] = { 0, 0 };
		CHECK(f.read(0, got, 1) == 1);
		CHECK(f.read(0, got + 1, 1) == 1);
		CHECK(got[0] == 'X');
		CHECK(got[1] == 'X');
		CHECK(f.readByte() == 'Y');
		f.close();
	}
	std::remove(path.c_str());
}

TEST_CASE("FIO3 a positioned write with a negative length writes nothing and latches the failure")
{
	unsigned char image[16];
	memset(image, '.', sizeof(image));
	File f;
	REQUIRE(f.openWritable(File::WritableBytes(image)) == NO_ERR);
	unsigned char src[4] = { 'x', 'x', 'x', 'x' };
	CHECK(f.write(1, src, -1) <= 0);
	CHECK(f.writeFailed());
	// A length past the end of the image is refused too, whatever the position.
	CHECK(f.write(14, src, 4) <= 0);
	for (unsigned char ch : image)
		CHECK(ch == '.');
	// In-bounds positioned writes still land.
	CHECK(f.write(12, src, 4) == 4);
	CHECK(memcmp(image + 12, "xxxx", 4) == 0);
	f.close();
}

TEST_CASE("FIO4 close detaches a borrowed image: the file reports closed and reads nothing")
{
	const unsigned char ro[] = { 'r', 'e', 'a', 'd' };
	File r;
	REQUIRE(r.openReadOnly(File::ReadOnlyBytes(ro)) == NO_ERR);
	r.close();
	CHECK_FALSE(r.isOpen());
	unsigned char got[4] = { 0, 0, 0, 0 };
	CHECK(r.read(got, 4) <= 0);
	CHECK(got[0] == 0);

	unsigned char rw[] = { 'w', 'r', 'i', 't' };
	File w;
	REQUIRE(w.openWritable(File::WritableBytes(rw)) == NO_ERR);
	w.close();
	CHECK_FALSE(w.isOpen());
	unsigned char z = 'Z';
	CHECK(w.write(&z, 1) != 1);
	CHECK(memcmp(rw, "writ", 4) == 0);

	// A closed borrow opens again on new bytes.
	REQUIRE(r.openReadOnly(File::ReadOnlyBytes(rw)) == NO_ERR);
	CHECK(r.readByte() == 'w');
	r.close();
}

TEST_CASE("FIO5 a FastFile header cut inside the entry count is rejected and leaves no half-built table")
{
	const std::string path = scratch("truncated.fst");
	const unsigned char version[4] = { 0xAF, 0xEC, 0xDD, 0xCA };	// FASTFILE_VERSION, little-endian
	for (size_t countBytes : { size_t(1), size_t(3) })
	{
		CAPTURE(countBytes);
		std::vector<unsigned char> bytes(std::begin(version), std::end(version));
		bytes.push_back(0x01);
		bytes.resize(4 + countBytes, 0);
		writeRaw(path, bytes);

		// Leaked when the open leaves a count without a table: close() would walk the null table.
		auto *ff = new FastFile;
		errno = 0;	// a short read at EOF need not set errno
		CHECK(ff->open(path.c_str()) != NO_ERR);
		CHECK(ff->getNumFiles() == 0);
		if (ff->getNumFiles() == 0 || ff->getFilesInfo() != nullptr)
			delete ff;
	}
	// A version cut short is an error as well.
	writeRaw(path, { 0xAF, 0xEC });
	{
		FastFile ff;
		errno = 0;
		CHECK(ff.open(path.c_str()) != NO_ERR);
		CHECK(ff.getNumFiles() == 0);
	}
	std::remove(path.c_str());
}

TEST_CASE("FIO6 readFast never writes past the capacity its caller passes")
{
	const std::string path = scratch("capacity.fst");
	const char member[] = "fio_capacity_member.bin";
	std::vector<unsigned char> payload(100);
	for (size_t i = 0; i < payload.size(); ++i)
		payload[i] = static_cast<unsigned char>('A' + i % 26);
	std::remove(path.c_str());
	for (bool compressed : { true, false })
	{
		CAPTURE(compressed);
		{
			FastFile out;
			REQUIRE(out.create(path.c_str(), compressed) == NO_ERR);
			REQUIRE(out.reserve(1) == NO_ERR);
			REQUIRE(out.writeFast(member, payload.data(), static_cast<int>(payload.size())) == NO_ERR);
			out.close();
		}
		FastFile ff;
		REQUIRE(ff.open(path.c_str()) == NO_ERR);
		const long index = ff.openFast(elfHash(member), member);
		REQUIRE(index >= 0);

		std::vector<unsigned char> dst(256, 0xEE);
		CHECK(ff.readFast(static_cast<DWORD>(index), dst.data(), 1) <= 1);
		bool tailIntact = true;
		for (size_t i = 1; i < dst.size(); ++i)
			tailIntact = tailIntact && dst[i] == 0xEE;
		CHECK(tailIntact);

		// A caller with room for the whole member still gets all of it.
		std::vector<unsigned char> whole(payload.size());
		CHECK(ff.readFast(static_cast<DWORD>(index), whole.data(), static_cast<DWORD>(whole.size())) == static_cast<long>(payload.size()));
		CHECK(whole == payload);
		ff.closeFast(static_cast<DWORD>(index));
		ff.close();
		std::remove(path.c_str());
	}
}

// 1100: on macOS and Linux long has 64 bits; an unsigned code came back positive there and every `< 0` test took the failure for success.
TEST_CASE("1100 every file error code is negative as long and as int64_t and keeps its bits")
{
	struct Code { std::int64_t wide; long asLong; std::uint32_t bits; };   // wide = what a 64-bit long holds
	static constexpr auto code = [](auto value, std::uint32_t bits) { return Code{ static_cast<std::int64_t>(value), static_cast<long>(value), bits }; };
	const Code codes[] = {
		code(DISK_FULL_ERR, 0xBADF0001u),
		code(SHARE_ERR, 0xBADF0002u),
		code(FILE_NOT_FOUND_ERR, 0xBADF0003u),
		code(PACKET_OUT_OF_RANGE, 0xBADF0004u),
		code(PACKET_WRONG_SIZE, 0xBADF0005u),
		code(READ_ONLY_ERR, 0xBADF0006u),
		code(TOO_MANY_FILES_ERR, 0xBADF0007u),
		code(READ_PAST_EOF_ERR, 0xBADF0008u),
		code(INVALID_SEEK_ERR, 0xBADF0009u),
		code(BAD_WRITE_ERR, 0xBADF000Au),
		code(BAD_PACKET_VERSION, 0xBADF000Bu),
		code(NO_RAM_FOR_SEEK_TABLE, 0xBADF000Cu),
		code(NO_RAM_FOR_FILENAME, 0xBADF000Du),
		code(PARENT_NULL, 0xBADF000Eu),
		code(TOO_MANY_CHILDREN, 0xBADF000Fu),
		code(FILE_NOT_OPEN, 0xBADF0010u),
		code(CANT_WRITE_TO_CHILD, 0xBADF0011u),
		code(NO_RAM_FOR_CHILD_LIST, 0xBADF0012u),
		code(MAPPED_WRITE_NOT_SUPPORTED, 0xBADF0013u),
		code(COULD_NOT_MAP_FILE, 0xBADF0014u),
		code(FILE_ALREADY_OPEN, 0xBADF0015u),
		code(BLOCK_NOT_FOUND, 0xFADA0000u),
		code(ID_NOT_FOUND, 0xFADA0001u),
		code(DATA_NOT_CORRECT_TYPE, 0xFADA0002u),
		code(BUFFER_TOO_SMALL, 0xFADA0003u),
		code(NOT_A_FITINIFILE, 0xFADA0004u),
		code(NO_RAM_FOR_INI_BLOCKS, 0xFADA0005u),
		code(NO_MORE_BLOCKS, 0xFADA0006u),
		code(TOO_MANY_BLOCKS, 0xFADA0007u),
		code(NOT_ENOUGH_BLOCKS, 0xFADA0008u),
		code(VARIABLE_NOT_FOUND, 0xFADA0009u),
		code(SYNTAX_ERROR, 0xFADA000Au),
		code(NOT_ENOUGH_ELEMENTS_FOR_ARRAY, 0xFADA000Bu),
		code(GET_NEXT_LINE, 0xFADA000Cu),
		code(USER_ARRAY_TOO_SMALL, 0xFADA000Du),
		code(TOO_MANY_ELEMENTS, 0xFADA000Eu),
	};
	for (const Code& c : codes)
	{
		CAPTURE(c.bits);
		CHECK(c.wide < 0);
		CHECK(c.asLong < 0);
		CHECK(c.wide == c.asLong);
		CHECK(static_cast<std::uint32_t>(c.wide) == c.bits);
		CHECK(static_cast<std::uint32_t>(c.asLong) == c.bits);
	}
}

} // TEST_SUITE
