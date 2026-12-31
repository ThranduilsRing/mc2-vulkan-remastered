#pragma once
// WHAT: the pure rules that put a saved inventory mech back onto the current catalog, and the one-line notice the player sees when a mech
// could not return as saved. WHY: an old save (other build, other install layout, mods not installed) must never leave the player with
// fewer mechs than the file holds; a loadout that cannot be rebuilt falls back to the stock loadout of the same chassis, loudly. (std only.)
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::inventory_restore {

inline char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

inline bool sameText(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lowerAscii(x) == lowerAscii(y); });
}

// The chassis identity is the CSV file stem: "data/objects/x.csv", "data\\objects\\x.csv" and "X.CSV" all name chassis x.
inline std::string chassisStem(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    if (slash != std::string_view::npos) path.remove_prefix(slash + 1);
    const auto dot = path.find_last_of('.');
    if (dot != std::string_view::npos) path = path.substr(0, dot);
    std::string out(path);
    for (auto& c : out) c = lowerAscii(c);
    return out;
}

inline bool sameChassis(std::string_view a, std::string_view b) { return !a.empty() && chassisStem(a) == chassisStem(b); }

struct Candidate {
    std::string pack;         // the provider of the chassis ("" = stock)
    std::string chassisPath;  // the catalog's chassis file
    std::string variant;
    bool designer = false;
};

struct Saved {
    std::string chassis;               // "" = the entry names none
    std::optional<std::string> pack;   // nullopt = the entry names none
    std::string variant;
    std::optional<bool> designer;
};

enum class Match { Exact, StockFallback, Dropped };

struct Decision {
    Match kind = Match::Dropped;
    std::size_t index = 0;   // into the candidates; meaningful unless Dropped
};

// The MC2X/MCO compat kits and the release's shared layer under them (compat-core) provide one chassis set: the release dedupe moves a chassis
// file from mc2x-compat/mco-compat into compat-core, so a save that names the kit finds the chassis under the shared layer's name.
inline bool compatPack(std::string_view p) { return sameText(p, "mc2x-compat") || sameText(p, "mco-compat") || sameText(p, "compat-core"); }
inline bool samePack(std::string_view a, std::string_view b) { return sameText(a, b) || (compatPack(a) && compatPack(b)); }

// The first pack a save's inventory records as a mech's source that is not installed ("" = none; the compat kits are judged by the catalog,
// which accepts any of them). `installed` answers for one pack folder.
template<class Installed>
std::string firstMissingPack(const std::vector<std::string>& packs, Installed&& installed) {
    for (const auto& id : packs) {
        const std::string pack = id.substr(0, id.find('#'));   // a layer id ("camp#scratch") names the folder before the '#'
        if (!pack.empty() && !compatPack(pack) && !installed(pack)) return pack;
    }
    return {};
}

// The chassis stems a save names (inventory entries and player variants), each once, lower case. The catalog must offer every one of them.
inline std::vector<std::string> savedChassisStems(const std::vector<std::string>& chassisPaths) {
    std::vector<std::string> out;
    for (const auto& path : chassisPaths) {
        auto stem = chassisStem(path);
        if (!stem.empty() && std::find(out.begin(), out.end(), stem) == out.end()) out.push_back(std::move(stem));
    }
    return out;
}

// What a mech catalog was built with. Under Purchase All a compat kit's mechs join it; without, only those a save owns.
struct CatalogBuild {
    bool purchaseAll = false;
    bool addedByPurchaseAll = false;   // a kit mech is in it that no save asked for
    bool leftOut = false;              // a kit mech was left out because Purchase All is off
};
// Another Purchase All needs another catalog, but only when a kit is there to add to it or take from it: a stock load builds nothing twice.
inline bool catalogNeedsRebuild(const CatalogBuild& built, bool purchaseAll) {
    return purchaseAll != built.purchaseAll && (purchaseAll ? built.leftOut : built.addedByPurchaseAll);
}

// The company's mechs need this pack: it is one of their packs, or the one that switches such a pack on and off.
template <class Owned, class Managed> bool companyNeedsPack(const Owned& owned, std::string_view id, const Managed& managed) {
    for (const auto& pack : owned) if (samePack(pack, id) || managed.contains(pack)) return true;
    return false;
}
inline bool packAgrees(const Candidate& c, const Saved& s) { return !s.pack || s.pack->empty() || samePack(c.pack, *s.pack); }

// 1. the saved variant of the saved chassis (pack and designer flag preferred, neither required);
// 2. the saved variant name alone when the entry names no chassis (older files);
// 3. the stock (designer) loadout of the same chassis, a different pack spelling accepted;
// 4. nothing: the caller reports the mech, it is never dropped silently.
inline Decision decide(const Saved& saved, const std::vector<Candidate>& candidates) {
    const auto find = [&](auto&& accept) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (accept(candidates[i])) return i;
        return std::nullopt;
    };
    const bool hasChassis = !saved.chassis.empty();
    const auto nameAndChassis = [&](const Candidate& c) { return sameText(c.variant, saved.variant) && (!hasChassis || sameChassis(c.chassisPath, saved.chassis)); };
    if (auto i = find([&](const Candidate& c) { return nameAndChassis(c) && packAgrees(c, saved) && (!saved.designer || c.designer == *saved.designer); }))
        return {Match::Exact, *i};
    // A saved custom loadout that only finds a stock (designer) variant of the same name comes back on the stock loadout and is reported.
    const auto kindOf = [&](std::size_t i) { return saved.designer && !*saved.designer && candidates[i].designer ? Match::StockFallback : Match::Exact; };
    if (auto i = find([&](const Candidate& c) { return nameAndChassis(c) && packAgrees(c, saved); })) return {kindOf(*i), *i};
    if (auto i = find(nameAndChassis)) return {kindOf(*i), *i};
    if (hasChassis) {
        if (auto i = find([&](const Candidate& c) { return c.designer && sameChassis(c.chassisPath, saved.chassis) && packAgrees(c, saved); }))
            return {Match::StockFallback, *i};
        if (auto i = find([&](const Candidate& c) { return c.designer && sameChassis(c.chassisPath, saved.chassis); })) return {Match::StockFallback, *i};
    }
    return {};
}

struct Report {
    std::vector<std::string> replaced;   // "<saved variant> (<chassis>)" for each mech that came back on the stock loadout
    std::vector<std::string> dropped;    // "<saved variant> (<chassis>)" for each mech that could not come back at all
    std::vector<std::string> pilots;     // the saved pilot (FileName) that no roster pilot matches
    long inventoryEntries = 0;          // the file's InventoryCount
    long loaded = 0;                     // mechs now owned
};

inline bool needsNotice(const Report& r) { return !r.replaced.empty() || !r.dropped.empty() || !r.pilots.empty() || (r.inventoryEntries > 0 && r.loaded == 0); }

inline std::string join(const std::vector<std::string>& names) {
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < 6; ++i) out += (i ? ", " : "") + names[i];
    if (names.size() > 6) out += ", +" + std::to_string(names.size() - 6) + " more";
    return out;
}

// One short paragraph for the one-button dialog; empty when nothing needs saying.
inline std::string noticeText(const Report& r) {
    if (!needsNotice(r)) return {};
    std::string msg = "Saved game restored with changes.";
    if (!r.replaced.empty())
        msg += " " + std::to_string(r.replaced.size()) + " mech(s) could not keep their custom loadout and use the stock loadout: " + join(r.replaced) + ".";
    if (!r.dropped.empty())
        msg += " " + std::to_string(r.dropped.size()) + " mech(s) could not be restored: " + join(r.dropped) + ".";
    if (!r.pilots.empty())
        msg += " " + std::to_string(r.pilots.size()) + " pilot(s) could not be found and are missing: " + join(r.pilots) + ".";
    if (r.inventoryEntries > 0 && r.loaded == 0) msg += " No mechs were restored from this save.";
    return msg;
}

// A rules switch reloads the save: the parts line of the switch keeps the load's own notice (mechs dropped or on the stock loadout).
// With no part changed, "every mech still fits" would hide a mech that is gone, so only "Rules changed." stays before it.
inline std::string rulesSwitchNotice(std::string partsLine, bool partsChanged, const std::string& restored) {
    if (restored.empty()) return partsLine;
    return (partsChanged ? std::move(partsLine) : std::string("Rules changed.")) + " " + restored;
}

}  // namespace mc2::inventory_restore
