#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "objective_text.h"
#include "inventory_restore.h"
#include "../mclib/campaign_mods.h"

namespace mc2purchase {
inline bool mountInstalled(std::string_view type, bool campaign, bool units) {
    return type != "campaign" && type != "dependency" && !campaign && (type == "assets" || units);
}

// A stock campaign mounts an installed pack only when the player selected it (MC2_MOD_DEPS, comma/semicolon
// separated) or it is a bundled default; a pack that merely sits under mods/ never changes a stock mission.
// The imported rosters are defaults: the add-on picker hides them (campaign_mod_catalogue.h), so nothing selects them.
inline bool mountForStock(std::string_view id, std::string_view selectedDeps) {
    if (id == "mc2-industrial-kit" || id == "mc2-vehicle-kit") return true;
    if (mc2::mods::autoPack(id) && !mc2::mods::selected(selectedDeps, mc2::mods::kChosenPacks)) return true;
    for (std::size_t start = 0; start <= selectedDeps.size();) {
        auto end = selectedDeps.find_first_of(",;", start);
        if (end == std::string_view::npos) end = selectedDeps.size();
        auto item = selectedDeps.substr(start, end - start);
        while (!item.empty() && (item.front() == ' ' || item.front() == '\t')) item.remove_prefix(1);
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) item.remove_suffix(1);
        if (item == id) return true;
        start = end + 1;
    }
    return false;
}

// MODDING-14: the experimental Remastered Buildings add-on (mods/remastered-buildings, default OFF). The Graphics switch
// RemasteredBuildings selects it exactly as a picker selection would; it never mounts merely because it is installed,
// not even under a campaign mod (where every other installed asset pack mounts).
inline constexpr std::string_view kRemasteredBuildingsPack = "remastered-buildings";
// The new trees (mods/remastered-trees) always mount when installed: packs mount before the options are read, and the tree rows decide at
// mission load whether their models are used (mclib/bdactor_type.cpp).
inline constexpr std::string_view kRemasteredTreesPack = "remastered-trees";
inline bool mountInstalledPack(std::string_view id, bool stockMode, std::string_view selectedDeps, bool remasteredBuildings) {
    if (id == kRemasteredTreesPack) return true;
    if (id == kRemasteredBuildingsPack) return remasteredBuildings || mountForStock(id, selectedDeps);
    return (!stockMode && !mc2::mods::selected(selectedDeps, mc2::mods::kChosenPacks)) || mountForStock(id, selectedDeps);
}
// The player's selection plus the packs the options select, lowest priority last (MC2_MOD_DEPS order is highest-first).
inline std::string selectedDepsWithOptions(std::string_view selectedDeps, bool remasteredBuildings) {
    std::string out(selectedDeps);
    if (remasteredBuildings && !mountForStock(kRemasteredBuildingsPack, selectedDeps))
        out += (out.empty() ? "" : ",") + std::string(kRemasteredBuildingsPack);
    return out;
}

template<class File>
void saveIdentity(File& file, std::string_view pack, std::string_view name) {
    file.writeIdString("PurchasePack", std::string(pack).c_str());
    file.writeIdString("Variant", std::string(name).c_str());
}

inline bool identityMatches(std::string_view pack, std::string_view name,
    const std::optional<std::string>& savedPack, std::string_view savedName) {
    const auto same = [](std::string_view a, std::string_view b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
            const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
            return lower(x) == lower(y);
        });
    };
    return same(name, savedName) && (!savedPack || same(pack, *savedPack) || mc2::inventory_restore::samePack(pack, *savedPack));
}

template<class File>
void saveInventoryIdentity(File& file, std::string_view pack, std::string_view name,
    std::string_view chassis, bool designer, const char* pilot = nullptr) {
    file.writeIdString("Chassis", std::string(chassis).c_str());
    saveIdentity(file, pack, name);
    if (pilot) file.writeIdString("Pilot", pilot);
    file.writeIdBoolean("Designer", designer);
}

// Prefer every saved variant key; old saves/catalogs retain the first package/name match.
template<class File, class Range, class Source>
auto loadInventoryVariant(File& file, Range& variants, Source source) {
    const auto name = objective_text::readPlain(file, "Variant").value_or(std::string());
    const auto pack = objective_text::readPlain(file, "PurchasePack");
    const auto chassis = objective_text::readPlain(file, "Chassis");
    bool designer = false;
    const bool hasDesigner = file.readIdBoolean("Designer", designer) == 0;
    auto fallback = variants.end();
    for (auto it = variants.begin(); it != variants.end(); ++it) {
        const auto& variant = **it;
        const auto candidatePack = source(variant.getFileName());
        if (!identityMatches(candidatePack, variant.getName(), pack, name)) continue;
        if (fallback == variants.end()) fallback = it;
        if ((!hasDesigner || variant.isDesignerMech() == designer) &&
            (!chassis || identityMatches(candidatePack, variant.getFileName(), pack, *chassis)))
            return it;
    }
    return fallback;
}

struct Unlock {
    std::string chassis;
    long mission = 0;
};

inline int missionNumber(std::string_view path) {
    // Custom campaigns keep their authored stock lists and get the starting additions.
    const auto slash = path.find_last_of("/\\");
    path.remove_prefix(slash == path.npos ? 0 : slash + 1);
    if (path.size() != 14 || path.substr(0, 8) != "purchase" || path.substr(10) != ".fit" ||
        path[8] < '0' || path[8] > '9' || path[9] < '0' || path[9] > '9') return 1;
    const int n = (path[8] - '0') * 10 + path[9] - '0';
    return n >= 1 && n <= 24 ? n : 0;
}

// Stock mission mc2_NN awards data/missions/PurBonusNN.fit (extra components, e.g. the Clan lasers of PurBonus11 that four of mission 24's
// eight chassis mount) when its technology objective is done. A save that reached a later mission without carrying that award lists only
// the chassis whose weapons the mission's own purchase file covers. Empty for any name that is not a stock mission.
inline std::string bonusFileName(std::string_view mission) {
    if (mission.size() > 4 && mission.substr(mission.size() - 4) == ".fit") mission.remove_suffix(4);
    if (mission.size() != 6 || mission.substr(0, 4) != "mc2_" || mission[4] < '0' || mission[4] > '9' || mission[5] < '0' || mission[5] > '9')
        return {};
    return "PurBonus" + std::string(mission.substr(4)) + ".fit";
}

// The bonus files of the missions the campaign has passed that the save does not hold yet, as dir + name.
template<class Exists>
std::vector<std::string> missingBonusFiles(const std::vector<std::string>& passedMissions, const std::vector<std::string>& held,
                                           std::string_view dir, Exists exists) {
    const auto lower = [](std::string_view s) {
        std::string out(s.substr(s.find_last_of("/\\") == s.npos ? 0 : s.find_last_of("/\\") + 1));
        for (auto& c : out) c = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
        return out;
    };
    std::vector<std::string> out;
    for (const auto& mission : passedMissions) {
        const auto name = bonusFileName(mission);
        if (name.empty() || std::any_of(held.begin(), held.end(), [&](std::string_view h) { return lower(h) == lower(name); })) continue;
        const auto path = std::string(dir) + name;
        if (exists(path) && std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);   // a mission listed twice must not restore its file twice
    }
    return out;
}

inline bool sameStemExact(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
        return lower(x) == lower(y);
    });
}

// Stock data spells the Javelin chassis "jevelin" (buildings.csv row and unlocks.fit Unit174) while installed packs ship
// javelin.csv, so the two spellings name one chassis. Returns the other spelling, or empty when the stem has no alias.
inline std::string_view aliasStem(std::string_view stem) {
    if (sameStemExact(stem, "jevelin")) return "javelin";
    if (sameStemExact(stem, "javelin")) return "jevelin";
    return {};
}

inline bool sameStem(std::string_view a, std::string_view b) {
    if (sameStemExact(a, b)) return true;
    const auto alias = aliasStem(a);
    return !alias.empty() && sameStemExact(alias, b);
}

// A chassis CSV path with its stem swapped for the alias spelling ("data/objects/jevelin.csv" -> ".../javelin.csv"),
// empty when the stem has no alias. Used to retry a chassis open that missed under the stock spelling.
inline std::string aliasChassisPath(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    const auto dir = slash == path.npos ? std::string_view{} : path.substr(0, slash + 1);
    const auto file = path.substr(dir.size());
    const auto dot = file.rfind('.');
    const auto stem = file.substr(0, dot);
    const auto ext = dot == file.npos ? std::string_view{} : file.substr(dot);
    const auto alias = aliasStem(stem);
    if (alias.empty()) return {};
    return std::string(dir) + std::string(alias) + std::string(ext);
}

// The chassis stem of a "data/objects/<stem>.csv" key, empty for any other key.
inline std::string_view objectCsvStem(std::string_view key) {
    constexpr std::string_view dir = "data/objects/", ext = ".csv";
    if (key.size() <= dir.size() + ext.size() || key.substr(0, dir.size()) != dir || key.substr(key.size() - ext.size()) != ext) return {};
    const auto stem = key.substr(dir.size(), key.size() - dir.size() - ext.size());
    return stem.find('/') == stem.npos ? stem : std::string_view{};
}

// A stock campaign with an MC2X/MCO compat kit mounts the kit's mech art only. A mech the kit models but stock does not
// own also needs its chassis CSV, or Purchase All has nothing to list. A stock chassis CSV (or its alias spelling) is never replaced.
template<class HasModel, class InStock>
bool mountsCompatChassisCsv(std::string_view key, HasModel&& hasModel, InStock&& inStock) {
    const auto stem = objectCsvStem(key);
    if (stem.empty() || !hasModel(stem) || inStock(std::string(key))) return false;
    const auto alias = aliasStem(stem);
    return alias.empty() || !inStock("data/objects/" + std::string(alias) + ".csv");
}

// The compat chassis stems that are not already a chassis row of the stock table (same chassis under its alias spelling counts).
inline std::vector<std::string> compatOnlyStems(const std::vector<std::string>& candidates, const std::vector<std::string>& taken) {
    std::vector<std::string> out;
    for (const auto& stem : candidates) {
        const auto same = [&](const std::string& other) { return sameStem(stem, other); };
        if (std::none_of(taken.begin(), taken.end(), same) && std::none_of(out.begin(), out.end(), same)) out.push_back(stem);
    }
    return out;
}

inline bool unlocked(std::string_view chassis, int mission, const std::vector<Unlock>& table) {
    // Every installed MW5 chassis is purchasable from the start, including vehicles.
    if (chassis.substr(0, 4) == "mw5_") return true;
    return std::any_of(table.begin(), table.end(), [&](const Unlock& row) {
        return sameStem(row.chassis, chassis) && mission >= row.mission && row.mission > 0;
    });
}

inline bool supplementalAvailable(std::string_view chassis, bool package, int mission,
    const std::vector<Unlock>& table) {
    const bool listed = std::any_of(table.begin(), table.end(), [&](const Unlock& row) { return sameStem(row.chassis, chassis); });
    return unlocked(chassis, mission, table) || (package && !listed);
}

// A variant is sold when each of its parts is in the purchase file; ammunition is never bought alone, it comes with its weapon (1705).
inline bool partSellable(bool inPurchaseFile, bool ammunition) { return inPurchaseFile || ammunition; }

// Owner 12-28: with default rules a community campaign sells what its author's purchase files list.
// The stock campaign keeps its pack unlocks along the mission; Purchase All sells the packs too (12-09);
// OnlyThese keeps Purchase All inside the campaign's own list (12-24).
inline bool supplementalSold(std::string_view chassis, bool package, int mission, const std::vector<Unlock>& table,
                             bool stockCampaign, bool purchaseAll, bool onlyThese) {
    if (onlyThese) return false;
    if (purchaseAll) return true;
    return stockCampaign && supplementalAvailable(chassis, package, mission, table);
}

// data/defs/purchase/unlocks.fit as one table: the unlock missions above, the chassis that are vehicles (their CSV carries
// no vehicle component) with the campaign's own icon cell, and the objects that are never sold (dropships, warships, turrets).
struct UnitTable {
    std::vector<Unlock> unlocks;
    struct Vehicle { std::string chassis; long icon = 0; };
    std::vector<Vehicle> vehicles;
    std::vector<std::string> notForSale;
};
inline const UnitTable::Vehicle* tableVehicle(const UnitTable& t, std::string_view chassis) {
    for (const auto& v : t.vehicles) if (sameStem(v.chassis, chassis)) return &v;
    return nullptr;
}
inline bool neverSold(const UnitTable& t, std::string_view chassis) {
    return std::any_of(t.notForSale.begin(), t.notForSale.end(), [&](std::string_view s) { return sameStem(s, chassis); });
}
// The purchase list's row rule (owner 11-29): only what the player can buy now. An unavailable (locked) unit, a dropship or other
// object that is never sold, and a vehicle the rules and the campaign do not sell are all absent; a vehicle the campaign's own purchase
// file lists is sold whatever the stock vehicle rule says.
inline bool listed(bool available, bool neverSold, bool vehicle, bool purchaseVehicles, bool authored) {
    return available && !neverSold && (!vehicle || purchaseVehicles || authored);
}


// Package registration owns imported chassis; otherwise use the winning CSV provider.
inline std::string source(std::string_view package, std::string_view csvOwner) {
    return std::string(package.empty() ? csvOwner : package);
}

struct Item {
    std::string source, name;
    float tonnage = 0;
    bool vehicle = false;
};
// A vehicle the campaign's own purchase file lists is sold whatever the stock vehicle rule says.
inline bool purchasable(bool vehicle, bool purchaseVehicles, bool authored = false) {
    return !vehicle || purchaseVehicles || authored;
}

inline long vehiclePrice(long ratedPrice, float tons, long perTon, long minimum) {
    return ratedPrice > 0 ? ratedPrice : std::max(minimum, static_cast<long>(tons * perTon));
}
// The unit-type category grid on the purchase screen (owner 11-28, after MC2X's Unit Purchasing sorting): one active category filters
// both the storage and the available list. The classes follow the stock MC2 weight bands.
enum class Category { All, Mechs, Vehicles, Light, Medium, Heavy, Assault };
inline constexpr int kCategoryCount = 7;
inline const char* categoryLabel(Category c) {
    switch (c) {
    case Category::All: return "ALL";
    case Category::Mechs: return "MECHS";
    case Category::Vehicles: return "VEHICLES";
    case Category::Light: return "LIGHT";
    case Category::Medium: return "MEDIUM";
    case Category::Heavy: return "HEAVY";
    case Category::Assault: return "ASSAULT";
    }
    return "";
}
inline bool matchesCategory(Category c, bool vehicle, float tons) {
    switch (c) {
    case Category::All: return true;
    case Category::Mechs: return !vehicle;
    case Category::Vehicles: return vehicle;
    // the weight bands are mech classes: a vehicle shows only under ALL and VEHICLES
    case Category::Light: return !vehicle && tons < 40.f;
    case Category::Medium: return !vehicle && tons >= 40.f && tons < 60.f;
    case Category::Heavy: return !vehicle && tons >= 60.f && tons < 80.f;
    case Category::Assault: return !vehicle && tons >= 80.f;
    }
    return true;
}

struct Group {
    std::string source;
    std::vector<std::size_t> items;
    bool open = false;
    bool vehicle = false;
};

// Index validation is independent of openness (F7 also visits closed groups).
inline std::vector<std::size_t> validItems(const Group& group, std::size_t itemCount) {
    std::vector<std::size_t> valid;
    for (const auto i : group.items)
        if (i < itemCount) valid.push_back(i);
    return valid;
}

inline std::vector<Group> group(const std::vector<Item>& items, std::string_view campaignSource) {
    std::vector<Group> groups;
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto g = std::find_if(groups.begin(), groups.end(), [&](const Group& candidate) {
            return candidate.source == items[i].source && candidate.vehicle == items[i].vehicle;
        });
        if (g == groups.end()) {
            groups.push_back({items[i].source, {}, !items[i].vehicle || items[i].source == campaignSource, items[i].vehicle});
            g = groups.end() - 1;
        }
        g->items.push_back(i);
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        if (a.vehicle != b.vehicle) return a.vehicle < b.vehicle;
        return a.source < b.source;
    });
    for (auto& g : groups)
        std::stable_sort(g.items.begin(), g.items.end(), [&](std::size_t a, std::size_t b) {
            if (items[a].tonnage != items[b].tonnage) return items[a].tonnage > items[b].tonnage;
            return items[a].name < items[b].name;
        });
    return groups;
}

// Engine adapter, kept out of the pure grouping/availability rules above.
std::string chassisSource(std::string_view csvPath);
const UnitTable& unitTable();   // data/defs/purchase/unlocks.fit, read once per VFS generation
}
