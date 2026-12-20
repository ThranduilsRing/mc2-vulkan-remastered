// File / FastFile read-write correctness (Astra HIGH 12-19, findings #92 #93 #96 #97 #98 #99), offline.
//   FIO1 #96 a positioned write whose seek fails writes nothing and latches the failure.
//   FIO2 #97 two positioned writes (and reads) at the same offset of a disk file touch the same byte.
//   FIO3 #99 a positioned write with a negative length writes nothing and latches the failure.
//   FIO4 #98 close() detaches a borrowed image: the file reports closed and reads nothing.
//   FIO5 #92 a FastFile header cut inside the entry count is rejected and leaves no half-built table.
//   FIO6 #93 readFast never writes past the capacity its caller passes.
#include "doctest.h"

#include "file.h"
#include "ffile.h"
#include "fastfile.h"

#include <cerrno>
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

} // TEST_SUITE
