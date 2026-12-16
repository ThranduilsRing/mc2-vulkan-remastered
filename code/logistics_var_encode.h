// Multiplayer .var encoder: the inverse of decodeVarImage (logistics_var_codec.h). 3-int header (lzSize, zlibSize, fileSize) + LZ(zlib level 0).
// Sizing is checked (a failed compress2 or an over-cap image is an error, never an unbounded LZCompress), and the finished image replaces the
// old .var through the staged writer, so a failed or interrupted save keeps the previous file.
#ifndef LOGISTICS_VAR_ENCODE_H
#define LOGISTICS_VAR_ENCODE_H

#include <cstring>
#include <expected>
#include <filesystem>
#include <span>
#include <vector>

#include "atomic_text_write.h"
#include "logistics_var_codec.h"
#include "lz.h"
#include <zlib.h>

namespace mc2::logistics_save {

// Refuses empty raw and any image the decoder would refuse (raw, zlib or lz size over kMaxVarImageBytes). For inputs the old encryptFile
// completed the bytes are identical (same zlib level 0, same LZCompress, same native-int header).
inline std::expected<std::vector<unsigned char>, const char*> encodeVarImage(std::span<const unsigned char> raw) {
    if (raw.empty() || raw.size() > static_cast<size_t>(kMaxVarImageBytes))
        return std::unexpected("var_encode");

    uLongf zlibSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<unsigned char> zlibData(zlibSize);
    if (compress2(zlibData.data(), &zlibSize, raw.data(), static_cast<uLong>(raw.size()), 0) != Z_OK
        || zlibSize == 0 || zlibSize > static_cast<uLongf>(kMaxVarImageBytes))
        return std::unexpected("var_encode");

    // LZCompress is deflate: its worst case is compressBound of its input.
    const size_t lzCapacity = compressBound(static_cast<uLong>(zlibSize));
    std::vector<unsigned char> lzData(lzCapacity);
    const size_t lzSize = LZCompress(lzData.data(), zlibData.data(), zlibSize);
    if (lzSize == 0 || lzSize > lzCapacity || lzSize > static_cast<size_t>(kMaxVarImageBytes))
        return std::unexpected("var_encode");

    const int header[3] = {static_cast<int>(lzSize), static_cast<int>(zlibSize), static_cast<int>(raw.size())};
    std::vector<unsigned char> image(sizeof(header) + lzSize);
    std::memcpy(image.data(), header, sizeof(header));
    std::memcpy(image.data() + sizeof(header), lzData.data(), lzSize);
    return image;
}

// nullptr on success, else the failing step ("var_encode", "file_create", "file_write", "file_flush", "file_replace"). The old file is
// untouched on any failure.
inline const char* writeVarFileStaged(const std::filesystem::path& finalPath, std::span<const unsigned char> raw,
                                      mc2::io::StagedWriter writer = nullptr) {
    auto image = encodeVarImage(raw);
    if (!image)
        return image.error();
    return (writer ? writer : mc2::io::stagedWriter())(finalPath, std::span<const unsigned char>(image->data(), image->size()));
}

} // namespace mc2::logistics_save

#endif
