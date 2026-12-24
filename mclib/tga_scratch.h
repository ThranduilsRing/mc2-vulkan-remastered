// WHAT: the scratch-buffer helpers of the terrain texture loaders: reading a whole file into owned bytes, checking that an
// uncompressed TGA holds the pixels its header claims, and replacing a terrain cache file as a whole (mc2::cache, below).
// WHY: terrain textures are mod content. A truncated file must be refused with a log line before a decode loop walks past its
// buffer; the checks live here, free of the engine, so a malformed-file test can drive them. A cache file that has a second name (a hard link) must not be rewritten
// in place, it would change the other name: the writers replace the name instead (1104 r2).
#pragma once

#include "mc2_czstring.h"
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

class File;
struct TGAFileHeader;

namespace mc2::tga
{
// No terrain texture comes near this; a larger size is a corrupt directory entry, not an image.
inline constexpr std::size_t kMaxFileBytes = static_cast<std::size_t>(1) << 30;

// RLE packets may span scanlines, but never the image or the supplied byte buffers.
inline bool decodeRle(unsigned char* dest, std::size_t destBytes,
                      const unsigned char* source, std::size_t sourceBytes,
                      std::size_t pixels, int depth)
{
    if (!dest || !source || !pixels || pixels > destBytes / 4 || (depth != 24 && depth != 32))
        return false;
    const std::size_t stride = depth / 8;
    std::size_t in = 0, out = 0;
    while (out < pixels) {
        if (in == sourceBytes) return false;
        const unsigned packet = source[in++];
        const std::size_t count = (packet & 127) + 1;
        const bool repeated = (packet & 128) != 0;
        const std::size_t needed = (repeated ? 1 : count) * stride;
        if (count > pixels - out || needed > sourceBytes - in) return false;
        for (std::size_t i = 0; i < count; ++i) {
            const auto* pixel = source + in + (repeated ? 0 : i * stride);
            auto* target = dest + (out + i) * 4;
            target[0] = pixel[0]; target[1] = pixel[1]; target[2] = pixel[2];
            target[3] = depth == 32 ? pixel[3]
                : (pixel[0] == 255 && pixel[1] == 0 && pixel[2] == 255 ? 0 : 255);
        }
        in += needed;
        out += count;
    }
    return true;
}

// Undefined terrain types have no mip table, rather than a table of empty mips.
template <class PixelT>
PixelT* mipData(PixelT* const* table, std::size_t level)
{
    return table ? table[level] : nullptr;
}

// True when `fileBytes` holds a header of `headerBytes` and width x height pixels at `pixelDepth` bits (24 is packed to three
// bytes per pixel; anything else is read as four).
inline bool bodyFits (std::size_t fileBytes, std::size_t headerBytes, long width, long height, int pixelDepth)
{
	if (width <= 0 || height <= 0 || fileBytes < headerBytes)
		return false;
	const std::size_t bytesPerPixel = pixelDepth == 24 ? 3 : 4;
	return fileBytes - headerBytes >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * bytesPerPixel;
}

// Reuse loaded pixels as RGBA scratch. 32-bit images need no allocation or copy.
// Expand 24-bit pixels backwards so unread pixels survive in-place writes.
inline bool expandPixels(std::vector<unsigned char>& bytes, std::size_t headerBytes,
                         std::size_t pixels, int depth)
{
    if (headerBytes > bytes.size() || pixels > (std::numeric_limits<std::size_t>::max() - headerBytes) / 4)
        return false;
    const std::size_t stride = depth == 24 ? 3 : 4;
    if (pixels > (bytes.size() - headerBytes) / stride) return false;
    if (depth != 24) return true;
    bytes.resize(headerBytes + pixels * 4);
    auto* data = bytes.data() + headerBytes;
    for (std::size_t i = pixels; i-- > 0;) {
        const unsigned char b = data[i * 3], g = data[i * 3 + 1], r = data[i * 3 + 2];
        data[i * 4] = b; data[i * 4 + 1] = g; data[i * 4 + 2] = r; data[i * 4 + 3] = 255;
    }
    return true;
}

// The leading header, absent when the file is shorter than the header.
template <class HeaderT>
std::optional<HeaderT> readHeader (const std::vector<unsigned char>& bytes)
{
	if (bytes.size() < sizeof(HeaderT))
		return std::nullopt;
	HeaderT out;
	std::memcpy(&out, bytes.data(), sizeof(HeaderT));
	return out;
}

// Whole contents of an open file; absent for an empty/oversized file or a short read.
// A caller can move its scratch buffer in to reuse its capacity.
template <class FileT>
std::optional<std::vector<unsigned char>> readAllBytes (FileT& file, std::vector<unsigned char> bytes = {})
{
	const std::size_t size = file.fileSize();
	if (size == 0 || size > kMaxFileBytes)
		return std::nullopt;
	bytes.assign(size, 0);
	if (static_cast<std::size_t>(file.read(bytes.data(), static_cast<long>(size))) != size)
		return std::nullopt;
	return bytes;
}

// Reads a whole TGA file and its header. Terrain textures are mod content, so an empty, unreadable or header-less file is
// refused with a log line instead of being decoded. `what` names the texture in the log line.
bool loadTga (File& file, std::vector<unsigned char>& bytes, TGAFileHeader& info, mc2::czstring what);

// True when the file holds the pixels its header claims; a truncated file is refused with a log line, never walked past its end.
bool tgaPixelsPresent (const std::vector<unsigned char>& bytes, const TGAFileHeader& info, mc2::czstring what);
}

// 1104 r2: how a terrain cache file under data/textures reaches the disk: a baked .txm tile, the mission .lst, a burn-in, detail or water .tga.
// File::create truncates the name, so a file with a second name changed under both names.
// The bytes go to <name>.<pid>.tmp in the same folder and one rename puts them under the name: a reader holds the old file or the new one, never a
// part, and the other names of the old file keep their bytes. Nothing here opens the name itself for writing. replace() and copy() are free of the
// engine (tests/unit/test_replace_file.cpp); write() and copyFile() add what the game needs around them. A failed replace never falls back to
// writing in place: the caller goes on with what it holds in memory.
namespace mc2::cache
{
// The step that failed; None once the name holds the new bytes. A failure leaves the old file as it was and no .tmp behind.
enum class Failure { None, Create, Write, Rename };

// One span of what goes under the name; the blocks are written in order.
struct Block { const void* data; std::size_t size; };

// <name>.<pid>.tmp: the only name a cache write ever opens.
inline std::filesystem::path temporaryName (const std::filesystem::path& path, long pid)
{
	std::filesystem::path temporary = path;
	temporary += "." + std::to_string(pid) + ".tmp";
	return temporary;
}

namespace detail
{
// Moves the finished temporary file under the name; whatever went wrong, no .tmp stays behind.
inline Failure publish (const std::filesystem::path& temporary, const std::filesystem::path& path, bool written)
{
	std::error_code ignored;
	std::error_code renamed;
	if (written)
	{
		std::filesystem::rename(temporary, path, renamed);
		// A read-only name refuses the rename. Its attribute is cleared only when no other name shares the file: on a link the attribute is the seed's.
		if (renamed)
		{
			std::error_code state;
			if (std::filesystem::hard_link_count(path, state) == 1 && !state)
			{
				std::filesystem::permissions(path, std::filesystem::perms::owner_write, std::filesystem::perm_options::add, state);
				renamed.clear();
				std::filesystem::rename(temporary, path, renamed);
			}
		}
	}
	if (!written || renamed)
	{
		std::filesystem::remove(temporary, ignored);
		return written ? Failure::Rename : Failure::Write;
	}
	return Failure::None;
}
}

// Puts `blocks` under `path`. A temporary file left by a former process with this pid is removed first and never opened: it may be a link.
inline Failure replace (const std::filesystem::path& path, long pid, std::initializer_list<Block> blocks)
{
	const std::filesystem::path temporary = temporaryName(path, pid);
	std::error_code ignored;
	std::filesystem::remove(temporary, ignored);
#ifdef _WIN32
	std::FILE* file = _wfopen(temporary.c_str(), L"wbx");   // exclusive: a name that is still taken is refused, never truncated
#else
	std::FILE* file = std::fopen(temporary.c_str(), "wbx");
#endif
	if (!file) return Failure::Create;
	bool written = true;
	for (const Block& block : blocks)
		if (block.size && (!block.data || std::fwrite(block.data, 1, block.size, file) != block.size))
		{
			written = false;
			break;
		}
	if (std::fclose(file) != 0) written = false;
	return detail::publish(temporary, path, written);
}

inline Failure replace (const std::filesystem::path& path, const void* data, std::size_t size, long pid)
{
	return replace(path, pid, {{data, size}});
}

// A copy of `from` under `to`, replaced the same way. Create when `from` cannot be read or the temporary name is taken.
inline Failure copy (const std::filesystem::path& from, const std::filesystem::path& to, long pid)
{
	const std::filesystem::path temporary = temporaryName(to, pid);
	std::error_code ignored;
	std::filesystem::remove(temporary, ignored);
	std::error_code copied;
	std::filesystem::copy_file(from, temporary, std::filesystem::copy_options::none, copied);
	if (copied) return Failure::Create;
	return detail::publish(temporary, to, true);
}

// replace() for a path of the game, under this process's pid: the write guard and the loose-mount note that File::create gave the name, and one
// log line per process when the file is not replaced.
bool write (mc2::czstring path, std::initializer_list<Block> blocks);
bool copyFile (mc2::czstring from, mc2::czstring to);

inline bool write (mc2::czstring path, const void* data, std::size_t size)
{
	return write(path, {{data, size}});
}
}
