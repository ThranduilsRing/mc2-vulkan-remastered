#pragma once
#include <string>
#include <string_view>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include "logisticserrors.h"

namespace mc2::components {
// Cooked namespace and authored cells keep legacy overlays and resized footprints from cropping the new art.
struct CookedIcon { std::string_view source; const char* file; int width, height; };
inline const CookedIcon* cookedIcon(std::string_view file) {
    static constexpr CookedIcon icons[] = {
        {"mcl_mc_armorplating.tga", "mc2_component_armorplating.tga", 1, 1},
        {"mcl_mc_clanerlargelaser.tga", "mc2_component_clanerlargelaser.tga", 1, 2},
        {"mcl_mc_clanerlaser.tga", "mc2_component_clanerlaser.tga", 1, 1},
        {"mcl_mc_clanerppc.tga", "mc2_component_clanerppc.tga", 1, 3},
        {"mcl_mc_clangaussrifle.tga", "mc2_component_clangaussrifle.tga", 2, 4},
        {"mcl_mc_clanheavylargelaser.tga", "mc2_component_clanheavylargelaser.tga", 1, 2},
        {"mcl_mc_clanheavylaser.tga", "mc2_component_clanheavylaser.tga", 1, 1},
        {"mcl_mc_clanlrmrack.tga", "mc2_component_clanlrmrack.tga", 1, 1},
        {"mcl_mc_clanpulselargelaser.tga", "mc2_component_clanpulselargelaser.tga", 1, 2},
        {"mcl_mc_clanpulselaser.tga", "mc2_component_clanpulselaser.tga", 1, 1},
        {"mcl_mc_clanstreaksrmpack.tga", "mc2_component_clanstreaksrmpack.tga", 1, 1},
        {"mcl_mc_clanultraheavyautocannon.tga", "mc2_component_clanultraheavyautocannon.tga", 2, 4},
        {"mcl_mc_clanultralightautocannon.tga", "mc2_component_clanultralightautocannon.tga", 2, 2},
        {"mcl_mc_clanultramediumautocannon.tga", "mc2_component_clanultramediumautocannon.tga", 2, 3},
        {"mcl_mc_erlargelaser.tga", "mc2_component_erlargelaser.tga", 1, 2},
        {"mcl_mc_erlaser.tga", "mc2_component_erlaser.tga", 1, 1},
        {"mcl_mc_erppc.tga", "mc2_component_erppc.tga", 1, 3},
        {"mcl_mc_flamerarray.tga", "mc2_component_flamerarray.tga", 1, 1},
        {"mcl_mc_gaussrifle.tga", "mc2_component_gaussrifle.tga", 2, 4},
        {"mcl_mc_heatsink.tga", "mc2_component_heatsink.tga", 1, 1},
        {"mcl_mc_heavyautocannon.tga", "mc2_component_heavyautocannon.tga", 2, 4},
        {"mcl_mc_jumpjets.tga", "mc2_component_jumpjets.tga", 2, 2},
        {"mcl_mc_largelaser.tga", "mc2_component_largelaser.tga", 1, 2},
        {"mcl_mc_laser.tga", "mc2_component_laser.tga", 1, 1},
        {"mcl_mc_lightautocannon.tga", "mc2_component_lightautocannon.tga", 2, 2},
        {"mcl_mc_lightgaussrifle.tga", "mc2_component_lightgaussrifle.tga", 2, 3},
        {"mcl_mc_longtomcannon.tga", "mc2_component_longtomcannon.tga", 2, 5},
        {"mcl_mc_lrmrack.tga", "mc2_component_lrmrack.tga", 1, 1},
        {"mcl_mc_mediumautocannon.tga", "mc2_component_mediumautocannon.tga", 2, 3},
        {"mcl_mc_mgarray.tga", "mc2_component_mgarray.tga", 1, 1},
        {"mcl_mc_ppc.tga", "mc2_component_ppc.tga", 1, 3},
        {"mcl_mc_pulselargelaser.tga", "mc2_component_pulselargelaser.tga", 1, 2},
        {"mcl_mc_pulselaser.tga", "mc2_component_pulselaser.tga", 1, 1},
        {"mcl_mc_srmpack.tga", "mc2_component_srmpack.tga", 1, 1},
        {"mcl_mc_streaksrmpack.tga", "mc2_component_streaksrmpack.tga", 1, 1},
        {"mcl_mc_swarmlrmrack.tga", "mc2_component_swarmlrmrack.tga", 1, 1},
        {"mcl_mc_thunderboltmissile.tga", "mc2_component_thunderboltmissile.tga", 2, 4},
        {"mcl_mc_ultraheavyautocannon.tga", "mc2_component_ultraheavyautocannon.tga", 2, 4},
        {"mcl_mc_ultralightautocannon.tga", "mc2_component_ultralightautocannon.tga", 2, 2},
        {"mcl_mc_ultramediumautocannon.tga", "mc2_component_ultramediumautocannon.tga", 2, 3},
    };
    for (const auto& icon : icons) if (file == icon.source || file == icon.file) return &icon;
    return nullptr;
}

// Why a placement was refused, in the words the mech lab shows (drop, double-click and Add button).
inline const char* placementRefusal(int code) {
    switch (code) {
        case COMPONENT_TOO_HOT: return "Not enough cooling for this component.";
        case NO_COMPATIBLE_MOUNT: return "No free hardpoint of this weapon type on this chassis.";
        case COMPONENT_TOO_HEAVY: return "Over this chassis payload: remove equipment or armor plating.";
        case INVALID_LOCATION: return "Place the component wholly inside one body location.";
        case JUMPJETS_NOT_ALLOWED: return "This chassis cannot mount jump jets.";
        case ONLY_ONE_JUMPJET_ALLOWED: return "Jump jets are already installed.";
        case ONLY_ONE_SENSOR_ALLOWED: return "Remove the installed sensors before adding another sensor suite.";
        case ONLY_ONE_ECM_ALLOWED: return "This electronic warfare component is already installed.";
        case NO_MORE_ARMOR: return "Armor is already at the maximum.";
        case OMNI_ARMOR_FIXED: return "OmniMech armor is fixed and cannot be changed.";
        default: return "Component cannot fit here: choose a free valid slot.";
    }
}

// The OmniMech rules (fixed armor, free weapon places) exist only in the experimental hardpoint lab and only while the player's
// OMNIMECH RULES switch is on; the classic lab keeps the original game's rule.
inline bool omniRulesApply(bool omniChassis, bool hardpointLab, bool rulesSwitch) {
    return omniChassis && hardpointLab && rulesSwitch;
}
// Weapon places of an OmniMech are free everywhere except in the hardpoint lab with the switch off (the classic lab has none).
inline bool omniPlacesFree(bool omniChassis, bool hardpointLab, bool rulesSwitch) {
    return omniChassis && (!hardpointLab || rulesSwitch);
}

inline bool restoreGridDrag(bool fromGrid, bool overGrid, bool overInventory, bool cancelled) {
    return fromGrid && (cancelled || (!overGrid && !overInventory));
}

// A vanilla-only campaign keeps a 'Mech's sensor, ECM and probe fixed: the lab shows them but never adds, removes, moves or sells them.
inline bool fixedElectronics(bool vanillaOnly, bool electronics) {
    return vanillaOnly && electronics;
}
inline bool coolingAllowsRemoval(float maximum, float removed, float heat) {
    return maximum - removed >= heat;
}

// A removed grid item is placed once: at the destination, or back at its source.
// Copy the source because placement callbacks can change the UI selection.
template<class Add>
inline bool finishGridDrop(long& x, long& y, bool fromGrid,
                           long sourceX, long sourceY, Add add) {
    if (add(x, y) == 0) return true;
    if (!fromGrid) return false;
    x = sourceX;
    y = sourceY;
    return add(x, y) == 0;
}
// The same, but the source is restored by `restore` (no placement rules: the part was there a moment ago).
template<class Add, class Restore>
inline bool finishGridDrop(long& x, long& y, bool fromGrid,
                           long sourceX, long sourceY, Add add, Restore restore) {
    if (add(x, y) == 0) return true;
    if (!fromGrid) return false;
    x = sourceX;
    y = sourceY;
    return restore(x, y) == 0;
}

// Lowercase legacy launcher aliases resolve to the one-cell model cook.
inline const char* launcherIcon(std::string_view file) {
    constexpr std::pair<std::string_view, const char*> families[] = {
        {"clanlrm", "mcl_mc_clanlrmrack.tga"}, {"swarmlrm", "mcl_mc_swarmlrmrack.tga"},
        {"lrm", "mcl_mc_lrmrack.tga"}, {"clanstreaksrm", "mcl_mc_clanstreaksrmpack.tga"},
        {"streaksrm", "mcl_mc_streaksrmpack.tga"}, {"srm", "mcl_mc_srmpack.tga"}};
    for (const auto& [family, icon] : families) if (file.find(family) != file.npos) return icon;
    return nullptr;
}
// Ids of weapons the parts table gave no picture (LogisticsComponent::init fills it; only these are worth a line).
inline std::set<int>& weaponsWithoutPicture() { static std::set<int> ids; return ids; }
// The content-log line for a part the parts table left out (no picture), naming the mech that carries it.
inline std::string leftOutPartLine(std::string_view mech, int id) {
    return "[CONTENT] mech " + std::string(mech) + " carries part " + std::to_string(id) + ", which the parts table left out (no picture); the mech goes without it";
}
// Variants without stock models share the same textured family preview as their icons.
inline const char* previewModel(std::string_view file) {
    constexpr std::pair<std::string_view, const char*> families[] = {
        {"clanlrm", "mcl_mc_clanlrmrack"}, {"swarmlrm", "mcl_mc_swarmlrmrack"},
        {"lrm", "mcl_mc_lrmrack"}, {"clanstreaksrm", "mcl_mc_clanstreaksrmpack"},
        {"streaksrm", "mcl_mc_streaksrmpack"}, {"srm", "mcl_mc_srmpack"},
        {"clanlightlbx", "mcl_mc_clanultralightautocannon"}, {"xlengine", "mcl_mc_heatsink"}};
    for (const auto& [family, model] : families) if (file.find(family) != file.npos) return model;
    return nullptr;
}
// Inactive storage can contain a previous loadout. Unmapped live components
// are preserved without indexing the logistics table with a missing location.
template<std::size_t N, class Item, class Location, class Logistics>
inline void resetSnapshot(int32_t (&out)[N], const Item (&inventory)[N], long active,
                          const Location (&locations)[N], const Logistics (&table)[N]) {
    for (std::size_t i = 0; i < N; ++i) out[i] = 0xff;
    for (long item = 0; item < active && item < static_cast<long>(N); ++item) {
        out[item] = inventory[item].masterID;
        if (out[item] == 0xff) continue;
        for (std::size_t location = 0; location < N; ++location) {
            if (locations[location] != item) continue;
            if (table[location].clearOut) out[item] = 0xff;
            break;
        }
    }
}

// MECH-LOCATION-MOUNTS-1: a weapon/ammo item takes a free critical slot in the body location the
// mech lab placed it in. A missing location uses the legacy sequential mount.
template<std::size_t N, class Table>
inline std::optional<std::size_t> pickWeaponAmmoSlot(const Table (&table)[N], std::size_t first, const bool (&used)[N], long location) {
    for (std::size_t t = first; t < N; ++t)
        if (!used[t] && (location < 0 || table[t].bodyLocation == location)) return t;
    return std::nullopt;
}

// Rack sizes are authored in the CSV name, never the localized display string.
// A numbered rack (LRM10, SRM6, MRM40, "Missile/15") is that many projectiles, up to kMaxRack.
// An unnumbered rack takes its family size from the mods' own tables: plain "LRM Rack" damage is ~5x a
// missile of its LRM10/LRM20 siblings, "SRM Pack" and "SR Missile Pack" match the SRM2 pack, and the
// unnumbered MRM racks have no numbered sibling in their own table, so they take the smallest MRM rack
// the numbered tables ship (MRM10). Other unnumbered missiles (Thunderbolt, bombs, rockets) are single projectiles.
inline constexpr int kMaxRack = 40;
inline int rackSize(std::string_view name) {
    struct Family { std::string_view marker; int unnumbered; };
    constexpr Family families[] = {{"LRM", 5}, {"SRM", 2}, {"MRM", 10}, {"Missile/", 1}, {"SR Missile", 2}};
    for (const auto& family : families) {
        const auto marker = name.find(family.marker);
        if (marker == name.npos) continue;
        auto digit = name.find_first_of("0123456789", marker);
        if (digit == name.npos) return family.unnumbered;
        int count = 0;
        while (digit < name.size() && name[digit] >= '0' && name[digit] <= '9') {
            count = count * 10 + name[digit++] - '0';
            if (count > kMaxRack) return 1;
        }
        return count > 0 ? count : 1;
    }
    return 1;
}

// A salvo splits one shot's damage across the projectiles that actually launched.
inline float salvoShare(float damage, int launched) {
    return launched > 1 ? damage / static_cast<float>(launched) : damage;
}

// Missile rows keep two independent numbers. ammoAmount is the stock "ammo per shot" (always 1) and is the ONLY
// input to per-hit damage; rackSize is the authored launcher size and is visual (projectile count) only.
// Folding the rack size into ammoAmount tripled LRM5 and doubled Streak SRM2 damage (262321c50).
struct MissileRow { long ammoAmount; long rackSize; };
inline MissileRow missileRow(std::string_view name) { return {1, rackSize(name)}; }

// Projectile multiplier applied to the damage column on a hit: half the ammo per shot rounded up, all of it for streaks.
inline long missilesPerHit(long ammoAmount, bool streak) {
    if (streak) return ammoAmount;
    return ammoAmount <= 0 ? ammoAmount : (ammoAmount + 1) / 2;
}

inline float missileHitDamage(long ammoAmount, float damage, bool streak) {
    return static_cast<float>(missilesPerHit(ammoAmount, streak)) * damage;
}

inline float nextSpeedClass(float speed) {
    constexpr float ladder[] = {5, 10, 15, 19, 23, 27, 31, 35};
    for (int i = 0; i < 7; ++i)
        if (speed <= ladder[i]) return ladder[i + 1];
    return speed;
}

// Display speed of a chassis speed class. Stock classes map to fixed values; a mod chassis can carry any class
// (the Omega is 17), so classes between or past the stock ones interpolate along the same curve. 0 for a
// class that cannot move: nothing a unit lists may show a negative speed.
inline std::optional<int> displaySpeed(long speed) {
    constexpr long classes[] = {0, 5, 10, 15, 19, 23, 27, 31, 35};
    constexpr long shown[] = {0, 17, 34, 54, 65, 86, 97, 119, 130};
    constexpr int last = 8;
    if (speed <= 0) return std::nullopt;
    int i = 1;
    while (i < last && speed > classes[i]) ++i;
    return static_cast<int>(shown[i - 1] + (shown[i] - shown[i - 1]) * (speed - classes[i - 1]) / (classes[i] - classes[i - 1]));
}

inline bool defensive(float damage, unsigned char range) {
    return damage == 0.0f && range == 255;
}

inline bool canIntercept(bool disabled, float ready, float now, long ammo) {
    return !disabled && ready <= now && ammo > 0;
}
}

namespace mc2::components {
// MECH-LOCATION-STOCK-SAFE-1: a loadout is mounted by body location only when the mech lab authored a
// location for at least one item (-1 everywhere = a stock design: legacy sequential mount and damage).
inline bool mountedByLocation(std::span<const int> locations) {
    for (const int location : locations) if (location >= 0) return true;
    return false;
}

// A compbase row's first field is the master ID. It indexes the string table (name base + id, abbreviation base + id,
// 1000 apart), so a missing, non-numeric or out-of-range field must reject the row instead of wrapping into another range.
inline constexpr long kMaxMasterComponentId = 999;
inline std::optional<long> parseMasterId(std::string_view field) {
    if (field.empty()) return std::nullopt;
    const std::string text(field);  // strtol needs a terminator
    char* end = nullptr;
    const long v = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || v < 0 || v > kMaxMasterComponentId) return std::nullopt;
    return v;
}

// initEXCEL reads its row with strtok, which skips empty fields: a field is one non-empty run between commas.
// A row cut short ("115,") leaves strtok returning null for the later fields; those must be refused, not dereferenced.
inline constexpr int kRowFieldsThroughForm = 2;   // master id, form
inline constexpr int kRowFieldsThroughRange = 11;  // ... name, size, recycle, heat, tonnage, damage, CV, resource points, range
inline int countRowFields(std::string_view row) {
    int fields = 0;
    bool inField = false;
    for (const char c : row) {
        if (c == '\0') break;
        if (c == ',') inField = false;
        else if (!inField) { inField = true; ++fields; }
    }
    return fields;
}
}
