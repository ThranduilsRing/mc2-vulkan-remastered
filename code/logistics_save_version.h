#ifndef LOGISTICS_SAVE_VERSION_H
#define LOGISTICS_SAVE_VERSION_H
// MECHLAB-LOC-1: the save/export compatibility boundary for revised chassis layouts. PURE (std only).
#include "inventory_restore.h"
#include <algorithm>
#include <filesystem>
#include <optional>
#include <string_view>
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

// Campaign-save VariantCount: 0 (or a missing key) up to the cap; negative or larger is refused, not clamped.
inline constexpr long kMaxSavedVariants = kMaxSavedCount;

struct ClampedCount {
    long value = 0;           // in [0, maxValue]
    bool outOfRange = false;  // the file held something outside it
};

inline ClampedCount clampSavedCount(long value, long maxValue = kMaxSavedCount) {
    if (value < 0) return {0, true};
    if (value > maxValue) return {maxValue, true};
    return {value, false};
}

inline bool variantCountValid(long count) { return !clampSavedCount(count, kMaxSavedVariants).outOfRange; }

// SAVE-INVENTORY-COUNT-REJECT: PilotCount, InventoryCount and HiredPilotCount in [General] are refused (not clamped to the cap, which
// silently dropped the rest of the roster) when outside 0..kMaxSavedCount. A missing key reads as 0, as the loader does. The caller
// has seeked [General]; `key` names the first offender for the log.
template<class Reader>
bool savedCountsValid(Reader& file, const char** offender = nullptr) {
    for (const char* key : {"PilotCount", "InventoryCount", "HiredPilotCount"}) {
        long count = 0;
        file.readIdLong(key, count);
        if (clampSavedCount(count).outOfRange) {
            if (offender) *offender = key;
            return false;
        }
    }
    return true;
}

// Read the same open file the loader will consume, including an embedded logistics packet.
template<class Reader>
bool completeSave(Reader& file) {
    unsigned char tail[64];
    const auto size = file.getLength();
    const long n = static_cast<long>(std::min<unsigned long>(size, sizeof(tail)));
    if (!n || file.read(size - n, tail, n) != n) return false;
    std::string_view end(reinterpret_cast<const char*>(tail), n);
    end = end.substr(0, end.find_last_not_of(" \t\r\n") + 1);
    if (!end.ends_with("\nFITend") && !end.ends_with("\rFITend")) return false;
    if (file.seekBlock("General") != 0) return false;
    long count = 0;
    file.readIdLong("InventoryCount", count);
    if (clampSavedCount(count).outOfRange) return false;
    for (long i = 0; i < count; ++i)
        if (file.seekBlock(("Inventory" + std::to_string(i)).c_str()) != 0) return false;
    return file.seekBlock("General") == 0;
}

// The first pack folder (under mods/) that an owned mech of the save records and that is not installed; "" = none. `readPack(file)` returns the
// open block's PurchasePack. Both campaign loads (the in-mission probe before teardown and LogisticsData::validateCampaignSave) ask this.
template<class Reader, class ReadPack>
std::string missingSavedPack(Reader& file, ReadPack&& readPack) {
    std::vector<std::string> packs;
    long entries = 0;
    file.seekBlock("General");
    file.readIdLong("InventoryCount", entries);
    entries = clampSavedCount(entries).value;
    for (long i = 0; i < entries; ++i)
        if (file.seekBlock(("Inventory" + std::to_string(i)).c_str()) == 0)
            if (auto pack = readPack(file)) packs.push_back(std::move(*pack));
    std::error_code ec;
    return inventory_restore::firstMissingPack(packs, [&](const std::string& pack) {
        return std::filesystem::is_directory(std::filesystem::path("mods") / pack, ec);
    });
}

// The writer's side: a roster the loader would refuse is not written (the previous save stays).
inline bool savedCountsWritable(long pilots, long inventory, long hiredPilots, long customVariants) {
    return variantCountValid(customVariants) && !clampSavedCount(pilots).outOfRange && !clampSavedCount(inventory).outOfRange && !clampSavedCount(hiredPilots).outOfRange;
}

} // namespace mc2::logistics_save

#endif // LOGISTICS_SAVE_VERSION_H
