// tests/unit/test_replace_file.cpp
//
// WHAT: mc2::cache::replace / copy (mclib/tga_scratch.h), how a terrain cache file (.txm tile, mission .lst, .tga) reaches the disk.
// WHY: lane installs hard link those files to the seed's. A write in place changes every name of the file; a replace must not.

#include "doctest.h"

#include "tga_scratch.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
namespace fs = std::filesystem;

struct Folder
{
	fs::path path;
	Folder ()
	{
		static int counter = 0;
		path = fs::temp_directory_path() / ("mc2-replace-test-" + std::to_string(++counter) + "-" + std::to_string(reinterpret_cast<std::uintptr_t>(this) & 0xffffff));
		fs::remove_all(path);
		fs::create_directories(path);
	}
	~Folder () { std::error_code ec; fs::remove_all(path, ec); }
};

void put (const fs::path& p, const std::string& text)
{
	std::ofstream out(p, std::ios::binary | std::ios::trunc);
	out << text;
}

std::string get (const fs::path& p)
{
	std::ifstream in(p, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool linkTo (const fs::path& from, const fs::path& to)
{
	std::error_code ec;
	fs::create_hard_link(from, to, ec);
	return !ec;
}

bool noTemporary (const fs::path& dir)
{
	for (const auto& entry : fs::directory_iterator(dir))
		if (entry.path().extension() == ".tmp")
			return false;
	return true;
}

// One check per kind of file the game and the editor write under data/textures.
void replaceKeepsOtherName (const char* name)
{
	Folder dir;
	const fs::path file = dir.path / name;
	const fs::path other = dir.path / (std::string("seed_") + name);
	put(file, "old bytes");
	REQUIRE(linkTo(file, other));

	const std::string fresh = "new bytes, longer than the old ones";
	CHECK(mc2::cache::replace(file, fresh.data(), fresh.size(), 4242) == mc2::cache::Failure::None);

	CHECK(get(file) == fresh);
	CHECK(get(other) == "old bytes");
	CHECK(noTemporary(dir.path));
}
}

TEST_CASE("replace: a linked tile keeps the other name's bytes")   { replaceKeepsOtherName("mc2_01.0.1.txm"); }
TEST_CASE("replace: a linked list keeps the other name's bytes")   { replaceKeepsOtherName("mc2_01.lst"); }
TEST_CASE("replace: a linked tga keeps the other name's bytes")    { replaceKeepsOtherName("mc2_01.burnin.tga"); }

TEST_CASE("replace: blocks are written in order under one name")
{
	Folder dir;
	const fs::path file = dir.path / "a.tga";
	const std::string head = "HEAD", body = "BODYBODY";
	CHECK(mc2::cache::replace(file, 7, {{head.data(), head.size()}, {body.data(), body.size()}}) == mc2::cache::Failure::None);
	CHECK(get(file) == "HEADBODYBODY");
	CHECK(noTemporary(dir.path));
}

TEST_CASE("replace: a name that does not exist yet is created")
{
	Folder dir;
	const fs::path file = dir.path / "fresh.txm";
	CHECK(mc2::cache::replace(file, "x", 1, 1) == mc2::cache::Failure::None);
	CHECK(get(file) == "x");
}

TEST_CASE("replace: a stale temporary file of the same pid is replaced, not written through")
{
	Folder dir;
	const fs::path file = dir.path / "t.txm";
	const fs::path shared = dir.path / "shared.txm";
	put(file, "old");
	put(shared, "shared bytes");
	const fs::path temporary = mc2::cache::temporaryName(file, 99);
	REQUIRE(linkTo(shared, temporary));
	CHECK(mc2::cache::replace(file, "new", 3, 99) == mc2::cache::Failure::None);
	CHECK(get(shared) == "shared bytes");
	CHECK(get(file) == "new");
	CHECK(noTemporary(dir.path));
}

TEST_CASE("replace: the target is a folder, the rename fails, the old thing stays and no .tmp is left")
{
	Folder dir;
	const fs::path file = dir.path / "taken.txm";
	fs::create_directories(file);
	CHECK(mc2::cache::replace(file, "new", 3, 5) != mc2::cache::Failure::None);
	CHECK(fs::is_directory(file));
	CHECK(noTemporary(dir.path));
}

#ifdef _WIN32
TEST_CASE("replace: a target held open leaves the old bytes and no .tmp behind")
{
	Folder dir;
	const fs::path file = dir.path / "held.txm";
	const fs::path other = dir.path / "seed_held.txm";
	put(file, "old bytes");
	REQUIRE(linkTo(file, other));
	HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	REQUIRE(held != INVALID_HANDLE_VALUE);
	const auto failed = mc2::cache::replace(file, "new bytes", 9, 6);
	CloseHandle(held);
	CHECK(failed == mc2::cache::Failure::Rename);
	CHECK(get(file) == "old bytes");
	CHECK(get(other) == "old bytes");
	CHECK(noTemporary(dir.path));
}
#endif

TEST_CASE("replace: a reader sees the old file or the new one, never a part")
{
	Folder dir;
	const fs::path file = dir.path / "r.txm";
	const std::string a(4096, 'a'), b(9000, 'b');
	put(file, a);
	std::atomic<bool> done{false};
	std::atomic<int> torn{0}, reads{0};
	std::thread reader([&] {
		while (!done)
		{
			std::ifstream in(file, std::ios::binary);
			if (!in) continue;   // held for a moment by the rename: not a part of a file
			const std::string seen((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			++reads;
			if (seen != a && seen != b) ++torn;
		}
	});
	for (int i = 0; i < 200; ++i)
	{
		const std::string& next = (i & 1) ? a : b;
		mc2::cache::replace(file, next.data(), next.size(), 11);   // a rename refused while the reader holds the file is allowed
	}
	done = true;
	reader.join();
	CHECK(torn == 0);
	CHECK(reads > 0);
	CHECK(noTemporary(dir.path));
}

TEST_CASE("replace: a read-only name with one link is replaced")
{
	Folder dir;
	const fs::path file = dir.path / "ro.tga";
	put(file, "old");
	fs::permissions(file, fs::perms::owner_write, fs::perm_options::remove);
	CHECK(mc2::cache::replace(file, "new", 3, 8) == mc2::cache::Failure::None);
	CHECK(get(file) == "new");
}

TEST_CASE("replace: a read-only name that is a link keeps the other name's bytes")
{
	Folder dir;
	const fs::path file = dir.path / "ro2.tga";
	const fs::path other = dir.path / "seed_ro2.tga";
	put(file, "old");
	REQUIRE(linkTo(file, other));
	fs::permissions(file, fs::perms::owner_write, fs::perm_options::remove);
	// POSIX lets a rename over a read-only file through; Windows refuses it (the attribute is not cleared on a link). Either way the other name keeps its bytes.
	mc2::cache::replace(file, "new", 3, 9);
	CHECK(get(other) == "old");
	CHECK(noTemporary(dir.path));
}

TEST_CASE("copy: a linked name keeps its bytes, the copy lands under the name")
{
	Folder dir;
	const fs::path source = dir.path / "src.tga";
	const fs::path file = dir.path / "dst.tga";
	const fs::path other = dir.path / "seed_dst.tga";
	put(source, "burn-in");
	put(file, "old");
	REQUIRE(linkTo(file, other));
	CHECK(mc2::cache::copy(source, file, 3) == mc2::cache::Failure::None);
	CHECK(get(file) == "burn-in");
	CHECK(get(other) == "old");
	CHECK(noTemporary(dir.path));
	CHECK(mc2::cache::copy(dir.path / "missing.tga", file, 3) == mc2::cache::Failure::Create);
	CHECK(get(file) == "burn-in");
}
