#include <gos_font.h>
#include "Platform/DataPath.hpp"

#include "mc2fmt.h"
#include "utils/mc2log.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstdio>

// The legacy file stores five 32-bit header fields followed by glyph records.
bool gos_load_glyphs(mc2::czstring glyphFile, gosGlyphInfo& gi) {
    using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
    File file(mc2::platform::OpenData(glyphFile, "rb"), &std::fclose);
    if (!file) {
        MC2_LOG(Core, Debug, "Cannot open legacy glyph file {}", mc2::fmt::safe(glyphFile));
        return false;
    }

    std::array<uint32_t, 5> header{};
    if (std::fread(header.data(), sizeof(header[0]), header.size(), file.get()) != header.size()) {
        MC2_LOG(Core, Debug, "gos_load_glyphs: short header in {}", mc2::fmt::safe(glyphFile));
        return false;
    }

    const auto [count, first, advance, ascent, spacing] = header;

    // Every failure after the header leaves an empty table behind.
    const auto reject = [&gi]() -> bool {
        gi.glyphs_.reset();
        gi.num_glyphs_ = uint32_t{0};
        return false;
    };

    // The record table must be non-empty and fit in the bytes that follow the header; a bogus count
    // would otherwise hand back a zero-length table or throw out of the allocation below.
    const long bodyPos = std::ftell(file.get());
    long endPos = -1;
    if (bodyPos >= 0 && std::fseek(file.get(), 0, SEEK_END) == 0)
        endPos = std::ftell(file.get());
    const bool countFits = count != 0 && endPos >= bodyPos &&
        static_cast<uint64_t>(count) * sizeof(gosGlyphMetrics) <= static_cast<uint64_t>(endPos - bodyPos) &&
        std::fseek(file.get(), bodyPos, SEEK_SET) == 0;
    if (!countFits) {
        MC2_LOG(Core, Debug, "gos_load_glyphs: bad header in {} (num_glyphs {:d})",
                mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(count));
        return reject();
    }

    auto glyphs = std::make_unique_for_overwrite<gosGlyphMetrics[]>(count);
    const size_t read = std::fread(glyphs.get(), sizeof(gosGlyphMetrics), count, file.get());
    if (read != count) {
        MC2_LOG(Core, Debug, "gos_load_glyphs: short read on {}, expected {:d} glyphs, got {:d}",
                mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(count),
                mc2::fmt::as_u32(static_cast<uint32_t>(read)));
        return reject();
    }

    gi.num_glyphs_ = count;
    gi.start_glyph_ = first;
    gi.max_advance_ = advance;
    gi.font_ascent_ = ascent;
    gi.font_line_skip_ = spacing;
    gi.glyphs_ = std::move(glyphs);

    const int64_t ascent64 = static_cast<int64_t>(gi.font_ascent_);
    for (uint32_t i = 0; i < gi.num_glyphs_; ++i) {
        gosGlyphMetrics& glyph = gi.glyphs_[i];
        const int64_t u = static_cast<int64_t>(glyph.u) + static_cast<int64_t>(glyph.minx);
        const int64_t v = static_cast<int64_t>(glyph.v) + (ascent64 - static_cast<int64_t>(glyph.maxy));
        if (u > INT32_MAX || v > INT32_MAX) {
            MC2_LOG(Core, Debug, "gos_load_glyphs: origin overflows in {} at record {:d}",
                    mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(i));
            return reject();
        }
        if (u < 0 || v < 0) {
            MC2_LOG(Core, Debug, "gos_load_glyphs: negative origin in {} at record {:d} (u {:d}, minx {:d}, v {:d}, maxy {:d}, ascent {:d})",
                    mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(i),
                    mc2::fmt::as_u32(glyph.u), mc2::fmt::as_i32(glyph.minx),
                    mc2::fmt::as_u32(glyph.v), mc2::fmt::as_i32(glyph.maxy),
                    mc2::fmt::as_u32(gi.font_ascent_));
        }
        glyph.u = static_cast<uint32_t>(std::max<int64_t>(u, 0));
        glyph.v = static_cast<uint32_t>(std::max<int64_t>(v, 0));
    }

    return true;
}

std::string gos_font_sibling_path(mc2::czstring dir, mc2::czstring name, mc2::czstring ext)
{
    // A non-empty dir already ends in a separator; an empty one means the working directory, so the result stays relative.
    return std::string(dir) + name + ext;
}
