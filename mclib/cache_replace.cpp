// 1104 r2: the game side of mc2::cache (tga_scratch.h): the write guard and the loose-mount note around the engine-free replace().
// Kept out of tga_scratch.cpp so the unit tests of that file link without the virtual file system.
#include "tga_scratch.h"

#include "vfs.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "Platform/DataPath.hpp"
#include <filesystem>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace mc2::cache
{
namespace
{
long processId ()
{
#ifdef _WIN32
	return static_cast<long>(_getpid());
#else
	return static_cast<long>(getpid());
#endif
}

// The one log line of a failed replace (per process): the file keeps its old bytes, and this run goes on without saving the new ones.
const char* failureText (Failure failed)
{
	return failed == Failure::Create ? "no temporary file could be made"
		: failed == Failure::Write ? "the write stopped early" : "the rename was refused";
}
}

bool write (mc2::czstring path, std::initializer_list<Block> blocks)
{
	mc2::vfs::guardWrite(path);
	const Failure failed = cache::replace(std::filesystem::path(path), processId(), blocks);
	if (failed == Failure::None) {
		mc2::platform::NoteLooseWrite(path);
		mc2::vfs::noteWrite(path);
	}
	else
		MC2_LOG_ONCE(Io, Error, "terrain: cache file {} was not replaced ({}); it keeps its old bytes", path, failureText(failed));
	return failed == Failure::None;
}

bool copyFile (mc2::czstring from, mc2::czstring to)
{
	std::error_code missing;
	if (!std::filesystem::exists(std::filesystem::path(from), missing))
		return false;   // nothing to copy (a map without water files): not a failure to report
	const Failure failed = cache::copy(std::filesystem::path(from), std::filesystem::path(to), processId());
	if (failed != Failure::None)
		MC2_LOG_ONCE(Io, Error, "terrain: cache file {} was not replaced with a copy of {} ({}); it keeps its old bytes", to, from, failureText(failed));
	else
		mc2::platform::NoteLooseWrite(to);
	return failed == Failure::None;
}
}
