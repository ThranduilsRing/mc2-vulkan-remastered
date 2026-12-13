// PlaytestBridge.h -- header-only, std-only kernel for the editor playtest's single-mission
// copy bridge (EditorPlaytest.cpp). Finding 043-C4: the bridge used CopyFileA(..., FALSE)
// into <install>\data\missions, so playtesting a mission whose stem matched a stock mission
// silently replaced the stock file. Contract here: the bridge never destroys a file it did not
// create. An existing, different destination is moved to "<dst>.playtest-stock.bak" first and
// put back by Restore() when the playtest ends (finish, cancel or launch failure); a
// destination the bridge created is removed again. RecoverStale() puts back backups left by a
// crashed editor before the next bridge.
#pragma once

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace PlaytestBridge
{
namespace fs = std::filesystem;

struct Record
{
	fs::path dst;
	fs::path bak;
	bool     hadOriginal = false;
};

inline fs::path BackupPathFor(const fs::path& dst)
{
	return fs::path(dst.string() + ".playtest-stock.bak");
}

inline bool SameBytes(const fs::path& a, const fs::path& b)
{
	std::error_code ec1, ec2;
	auto sa = fs::file_size(a, ec1);
	auto sb = fs::file_size(b, ec2);
	if (ec1 || ec2 || sa != sb)
		return false;
	std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
	if (!fa || !fb)
		return false;
	static thread_local char ba[65536], bb[65536];
	while (fa && fb)
	{
		fa.read(ba, sizeof(ba));
		fb.read(bb, sizeof(bb));
		if (fa.gcount() != fb.gcount() || memcmp(ba, bb, (size_t)fa.gcount()) != 0)
			return false;
	}
	return true;
}

// Put back any backup a previous (crashed) run left next to dst.
inline void RecoverStale(const fs::path& dst)
{
	std::error_code ec;
	fs::path bak = BackupPathFor(dst);
	if (!fs::exists(bak, ec))
		return;
	fs::remove(dst, ec);
	fs::rename(bak, dst, ec);
}

// Bridge src -> dst without ever destroying a file this bridge did not create.
inline bool BridgeFile(const fs::path& src, const fs::path& dst, std::vector<Record>& records, std::string& err)
{
	std::error_code ec;
	if (fs::exists(dst, ec) && fs::equivalent(src, dst, ec))
		return true;                       // already in place
	RecoverStale(dst);
	Record r;
	r.dst = dst;
	r.bak = BackupPathFor(dst);
	if (fs::exists(dst, ec))
	{
		if (SameBytes(src, dst))
			return true;                   // identical: nothing to change, nothing to restore
		fs::rename(dst, r.bak, ec);
		if (ec)
		{
			err = "cannot back up existing " + dst.string() + ": " + ec.message();
			return false;
		}
		r.hadOriginal = true;
	}
	fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
	if (ec)
	{
		err = "cannot copy " + src.string() + " -> " + dst.string() + ": " + ec.message();
		if (r.hadOriginal)
			fs::rename(r.bak, dst, ec);
		return false;
	}
	records.push_back(r);
	return true;
}

// Undo every BridgeFile in reverse order and clear the list.
inline void Restore(std::vector<Record>& records)
{
	std::error_code ec;
	for (size_t i = records.size(); i-- > 0;)
	{
		const Record& r = records[i];
		fs::remove(r.dst, ec);
		if (r.hadOriginal)
			fs::rename(r.bak, r.dst, ec);
	}
	records.clear();
}

} // namespace PlaytestBridge
