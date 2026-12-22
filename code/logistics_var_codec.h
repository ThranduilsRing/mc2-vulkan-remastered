// Multiplayer .var decoder: 3-int header (lzSize, zlibSize, fileSize) + LZ(zlib(raw)) payload.
// Every length is validated before it sizes an allocation; malformed input returns an error, never STOP().
#ifndef LOGISTICS_VAR_CODEC_H
#define LOGISTICS_VAR_CODEC_H

#include <cstddef>
#include <expected>
#include <vector>

#include "file.h"
#include "lz.h"
#include <zlib.h>

namespace mc2::logistics_save {

// Variant .var files are small FIT text (a few KB); 16 MiB leaves ample headroom. Not measured against the
// FST-packed stock files (no loose .var on disk); a stock file over the cap would be a Kill condition.
inline constexpr long kMaxVarImageBytes = 16L * 1024 * 1024;

constexpr bool varLengthsValid(long lzSize, long zlibSize, long fileSize, unsigned long payloadBytes) {
    const auto ok = [](long v) { return v > 0 && v <= kMaxVarImageBytes; };
    return ok(lzSize) && ok(zlibSize) && ok(fileSize) && static_cast<unsigned long>(lzSize) <= payloadBytes;
}

// Reads the whole decoded image from an open File positioned at its start. Returns FILE_NOT_OPEN-style codes on failure.
inline std::expected<std::vector<unsigned char>, long> decodeVarImage(File& dataFile) {
    constexpr unsigned long kHeaderBytes = 3 * sizeof(int);
    const unsigned long total = dataFile.getLength();
    if (total < kHeaderBytes)
        return std::unexpected(static_cast<long>(READ_PAST_EOF_ERR));
    const long lzSize = dataFile.readInt();
    const long zlibSize = dataFile.readInt();
    const long fileSize = dataFile.readInt();
    const unsigned long payload = total - kHeaderBytes;
    if (!varLengthsValid(lzSize, zlibSize, fileSize, payload))
        return std::unexpected(static_cast<long>(READ_PAST_EOF_ERR));

    std::vector<unsigned char> lz(static_cast<size_t>(lzSize));
    std::vector<unsigned char> zlibData(static_cast<size_t>(zlibSize));
    std::vector<unsigned char> raw(static_cast<size_t>(fileSize));

    if (dataFile.read(lz.data(), lzSize) != lzSize)
        return std::unexpected(static_cast<long>(READ_PAST_EOF_ERR));
    if (LZDecomp(zlibData.data(), lz.data(), static_cast<size_t>(lzSize), static_cast<size_t>(zlibSize))
        != static_cast<size_t>(zlibSize))
        return std::unexpected(static_cast<long>(READ_PAST_EOF_ERR));
    uLongf rawSize = static_cast<uLongf>(fileSize);
    if (uncompress(raw.data(), &rawSize, zlibData.data(), static_cast<uLong>(zlibSize)) != Z_OK
        || rawSize != static_cast<uLongf>(fileSize))
        return std::unexpected(static_cast<long>(READ_PAST_EOF_ERR));
    return raw;
}

} // namespace mc2::logistics_save

#endif
