#include "mc2_czstring.h"
#include "tga_scratch.h"
#include "content_error.h"

#include "Platform/NativeFile.hpp"
#include "file.h"
#include "tgainfo.h"
#include "vfs.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include <filesystem>

namespace mc2::tga
{
bool loadTga (File& file, std::vector<unsigned char>& bytes, TGAFileHeader& info, mc2::czstring what)
{
	bytes = readAllBytes(file, std::move(bytes)).value_or(std::vector<unsigned char>{});
	if (const auto header = readHeader<TGAFileHeader>(bytes)) {
		info = *header;
		return true;
	}
	MC2_LOG(Io, Error, "terrain: {} is empty, unreadable or shorter than a TGA header; it is not loaded", what);
	const char* path = file.getFilename();
	content::error(content::Kind::Texture, path && path[0] ? path : what, "empty, unreadable or truncated TGA header");
	return false;
}

bool tgaPixelsPresent (const std::vector<unsigned char>& bytes, const TGAFileHeader& info, mc2::czstring what)
{
	if (bodyFits(bytes.size(), sizeof(TGAFileHeader), info.width, info.height, info.pixel_depth))
		return true;
	MC2_LOG(Io, Error, "terrain: {} is truncated ({} bytes for {}x{} at {} bits); it is not loaded", what, bytes.size(),
		static_cast<int>(info.width), static_cast<int>(info.height), static_cast<int>(info.pixel_depth));
	content::error(content::Kind::Texture, what, "truncated TGA pixels");
	return false;
}
}

namespace mc2::cache
{
namespace
{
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
	const Failure failed = cache::replace(std::filesystem::path(path), mc2::platform::ProcessId(), blocks);
	if (failed == Failure::None)
		mc2::vfs::noteWrite(path);
	else
		MC2_LOG_ONCE(Io, Error, "terrain: cache file {} was not replaced ({}); it keeps its old bytes", path, failureText(failed));
	return failed == Failure::None;
}

bool copyFile (mc2::czstring from, mc2::czstring to)
{
	const Failure failed = cache::copy(std::filesystem::path(from), std::filesystem::path(to), mc2::platform::ProcessId());
	if (failed != Failure::None)
		MC2_LOG_ONCE(Io, Error, "terrain: cache file {} was not replaced with a copy of {} ({}); it keeps its old bytes", to, from, failureText(failed));
	return failed == Failure::None;
}
}
