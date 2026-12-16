#ifndef LOGISTICS_SAVE_VERSION_H
#define LOGISTICS_SAVE_VERSION_H
// MECHLAB-LOC-1: the save/export compatibility boundary for revised chassis layouts. PURE (std only).
#include <optional>
#include <string>
#include <vector>
//
// A variant on a package chassis whose pack declares LayoutRev > 1 uses coordinates that an older build
// would restore blindly. Two mechanisms keep older builds out:
//   * the variant block carries `LayoutChassis` instead of `Chassis`, so an older reader (which asks for
//     `Chassis`) takes its existing clean reject: a multiplayer .var export is skipped;
//   * a campaign / in-mission save that holds such a variant is stamped 10005; older builds compare the
//     stamp for equality with 10004 and refuse it. Saves without one stay 10004, loadable everywhere.
// This build reads both stamps. (code/logistics_archive.h is a private codec nothing calls; left at 10004.)

namespace mc2::logistics_save {

inline constexpr long kBaseVersion = 10004;      // every build before the layout revision, and saves without a revised variant
inline constexpr long kRevisedVersion = 10005;   // a save holding a variant on a layout-revised package chassis

inline long saveVersionFor(bool holdsRevisedLayoutVariant) { return holdsRevisedLayoutVariant ? kRevisedVersion : kBaseVersion; }
inline bool saveVersionReadable(long v) { return v == kBaseVersion || v == kRevisedVersion; }

// FIT key under which a variant block names its chassis. Stock chassis and layout rev 1 keep `Chassis`.
inline const char* variantChassisKey(int layoutRev) { return layoutRev > 1 ? "LayoutChassis" : "Chassis"; }
inline bool layoutRevised(int layoutRev) { return layoutRev > 1; }

// Read the cell records written by LogisticsVariant::save before solving an older layout as a whole.
template<class Item, class Reader>
std::optional<std::vector<Item>> readComponentCells(Reader& file) {
    long count = 0;
    if (file.readIdLong("ComponentCount", count) != 0 || count < 0 || count > 54)
        return std::nullopt;
    std::vector<Item> items;
    for (long i = 0; i < count; ++i) {
        const std::string key = "Component" + std::to_string(i);
        long id = 0, x = -1, y = -1;
        if (file.readIdLong(key.c_str(), id) != 0 ||
            file.readIdLong((key + "x").c_str(), x) != 0 ||
            file.readIdLong((key + "y").c_str(), y) != 0)
            return std::nullopt;
        items.push_back({static_cast<int>(id), x, y});
    }
    return items;
}

// A count read from a save or campaign file drives a loop or an allocation: bound it before use.
// Same cap as the HiredPilotCount clamp; the shipped saves carry about 102 pilots.
inline constexpr long kMaxSavedCount = 4096;

// Mission part count in a save (shipped missions carry at most 96) and special-area footprint count (264..520 bytes each).
inline constexpr long kMaxSavedParts = 4096;
inline constexpr long kMaxSavedSpecialAreas = 65536;

// VariantCount of a campaign save: the player-made variant blocks it holds, each one allocating a LogisticsVariant on load. The shipped
// saves carry at most 13 (gulag_0_5_1_mc2_10.fit). Outside 0..this cap the save is refused, not clamped.
inline constexpr long kMaxSavedVariants = 4096;

// Every one of the three lengths in a multiplayer .var header (lzSize, zlibSize, fileSize). encryptFile writes one saved variant block,
// a few KB (largest in the shipped saves: 4503 bytes); over this cap the file is refused before anything is allocated.
inline constexpr long kMaxVariantFileBytes = 1024 * 1024;

struct ClampedCount {
    long value = 0;           // in [0, maxValue]
    bool outOfRange = false;  // the file held something outside it
};

inline ClampedCount clampSavedCount(long value, long maxValue = kMaxSavedCount) {
    if (value < 0) return {0, true};
    if (value > maxValue) return {maxValue, true};
    return {value, false};
}

} // namespace mc2::logistics_save

#endif // LOGISTICS_SAVE_VERSION_H
