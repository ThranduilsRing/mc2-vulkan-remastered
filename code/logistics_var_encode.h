// OLD-CONTRACT STUB (RED commit only): models today's behaviour, not the fix.
// writeVarFileStaged truncates the final file in place and ignores the writer; encodeVarImage has no size refusals.
#ifndef LOGISTICS_VAR_ENCODE_H
#define LOGISTICS_VAR_ENCODE_H

#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

#include "atomic_text_write.h"
#include "lz.h"
#include "logistics_var_codec.h"
#include <zlib.h>

namespace mc2::logistics_save {

inline std::expected<std::vector<unsigned char>, const char*> encodeVarImage(std::span<const unsigned char> raw) {
    std::vector<unsigned char> zl(raw.size() * 2 + 64), lz(raw.size() * 4 + 256);
    uLongf zlSize = static_cast<uLongf>(zl.size());
    compress2(zl.data(), &zlSize, raw.data(), static_cast<uLong>(raw.size()), 0);
    const size_t lzSize = LZCompress(lz.data(), zl.data(), zlSize);
    std::vector<unsigned char> out(12 + lzSize);
    const int h[3] = {static_cast<int>(lzSize), static_cast<int>(zlSize), static_cast<int>(raw.size())};
    std::memcpy(out.data(), h, 12);
    std::memcpy(out.data() + 12, lz.data(), lzSize);
    return out;
}

inline const char* writeVarFileStaged(const std::filesystem::path& finalPath, std::span<const unsigned char> raw,
                                      mc2::io::StagedWriter = nullptr) {
    auto image = encodeVarImage(raw);
    std::ofstream f(finalPath, std::ios::binary | std::ios::trunc);   // truncate in place, as the old loop did
    if (!f) return "file_create";
    f.write(reinterpret_cast<const char*>(image->data()), static_cast<std::streamsize>(image->size()));
    return nullptr;
}

} // namespace mc2::logistics_save

#endif
