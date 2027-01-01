#pragma once
#include <algorithm>
#include <map>
#include <cctype>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::mods {
inline std::vector<std::string> split(std::string_view ids) {
    std::vector<std::string> out;
    while (!ids.empty()) {
        const auto end = ids.find_first_of(",;");
        auto id = ids.substr(0, end);
        if (!id.empty() && id != "-" && id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-@.") == std::string_view::npos && id != "." && id != "..")
            out.emplace_back(id);
        ids = end == std::string_view::npos ? std::string_view{} : ids.substr(end + 1);
    }
    return out;
}
// A mod.json without an id is still a manifest: its folder name is the id.
inline std::string manifestId(std::string_view declared, std::string_view folder) {
    return std::string(declared.empty() ? folder : declared);
}
inline bool selected(std::string_view ids, std::string_view id) {
    while (!ids.empty()) {
        const auto end = ids.find_first_of(",;");
        if (ids.substr(0, end) == id) return true;
        ids = end == std::string_view::npos ? std::string_view{} : ids.substr(end + 1);
    }
    return false;
}
inline void toggle(std::string& ids, std::string_view id) {
    auto list = split(ids);
    if (selected(ids, id)) std::erase(list, id);
    else list.emplace_back(id);
    ids.clear();
    for (const auto& item : list) { if (!ids.empty()) ids += ','; ids += item; }
}
struct Addon {
    std::string id, name, description;
    std::set<std::string> files;
    std::vector<std::string> layers;
    bool base = false; // type=dependency compat base (MC2X/MCO): mounts below every other add-on
    bool units = false; // adds or changes mechs or vehicles: a box of its own on the campaign options screen
    std::map<std::string, std::set<std::string>> owners;
    std::set<std::string> managed;
};
inline std::string conflict(const Addon& candidate, const std::vector<Addon>& addons, std::string_view selection) {
    for (const auto& other : addons) {
        if (other.id == candidate.id || !selected(selection, other.id)) continue;
        if (other.base != candidate.base) continue; // base vs add-on: dependencies() mounts the add-on above, it wins per file
        for (const auto& key : candidate.files) {
            if (!other.files.contains(key)) continue;
            const auto a = candidate.owners.find(key), b = other.owners.find(key);
            if (a != candidate.owners.end() && b != other.owners.end() && a->second == b->second) continue;
            return other.name + ": " + key;
        }
    }
    return {};
}
// Packs that mount in every game when installed; the add-on list hides them. kChosenPacks in a selection turns that off: they mount only when the
// selection names them (VANILLA ONLY and the campaign options screen). A save from before it has no such entry and keeps its packs.
inline constexpr std::string_view kChosenPacks = "@chosen-packs";
inline bool autoPack(std::string_view id) { return id == "bt2018_mechs" || id == "mw5_mechs" || id == "mw5-vehicles"; }
// True when two selections mount different layers: only add-ons and kChosenPacks count, the "@" built-ins are live rules that need no remount.
inline bool layerSelectionDiffers(std::string_view a, std::string_view b) {
    auto layers = [](std::string_view ids) {
        std::set<std::string> out;
        for (auto& id : split(ids)) if (!id.starts_with('@') || id == kChosenPacks) out.insert(std::move(id));
        return out;
    };
    return layers(a) != layers(b);
}
inline bool compatBase(std::string_view id) { return id == "mc2x-compat" || id == "mco-compat"; }
// Our packs that only change pictures and models of scenery. A campaign saved with one still loads after the player removed it.
inline bool looksOnly(std::string_view id) { return id == "remastered-buildings" || id == "remastered-trees" || id == "modern-tree-pack-v1"; }
// Add-ons an older build auto-mounted for a save or mission with no recorded Mods selection (legacyCampaignMods). The per-campaign
// compat bases are not, and the art add-ons that arrived after selection existed (remastered-buildings: off by default, opt-in only)
// never were: migrating them would turn Remastered buildings on for a player who never chose them (Classic buildings are the default).
inline bool legacyAutoMounted(std::string_view id) {
    return id != "compat-core" && !compatBase(id) && id != "remastered-buildings";
}
inline bool stockCompatModels(bool stock, std::string_view id) {
    return stock && (compatBase(id) || id == "compat-core");
}
inline std::string rememberedAddons(std::string_view deps, const std::vector<Addon>& addons) {
    std::string ids;
    for (const auto& addon : addons)
        if (!compatBase(addon.id) && selected(deps, addon.id) && conflict(addon, addons, ids).empty())
            toggle(ids, addon.id);
    return ids;
}
// A campaign's own compat base is the only one mounted: another under it stacks two bases (an MCO session with MC2X picked).
// No campaign base (stock campaign): the player's pick stays.
inline std::string withCampaignBase(std::string_view deps, std::string_view campaignBase) {
    std::string out;
    auto append = [&](std::string_view id) { if (!out.empty()) out += ','; out += id; };
    for (const auto& id : split(deps)) if (campaignBase.empty() || !compatBase(id) || id == campaignBase) append(id);
    if (!campaignBase.empty() && !selected(out, campaignBase)) append(campaignBase);
    return out;
}
// A mounted dependency's own dependencies mount right below it (the MC2X/MCO extras over the shared compat-core),
// moved down if a selection listed them higher. Order is highest priority first; a cycle stops after a bounded move count.
template <class SubDeps> inline void expandDependencies(std::vector<std::string>& deps, SubDeps&& subDeps) {
    for (std::size_t i = 0, moves = 0; i < deps.size() && moves < 64; ++i) {
        std::size_t inserted = 0;   // the parent's own subs keep their declared order below it
        for (const auto& sub : subDeps(std::string(deps[i]))) {
            const auto self = deps.begin() + static_cast<std::ptrdiff_t>(i);
            const auto at = std::find(deps.begin(), deps.end(), sub);
            if (at == self || (at != deps.end() && at > self)) continue;
            if (at != deps.end()) { deps.erase(at); --i; ++moves; }
            deps.insert(deps.begin() + static_cast<std::ptrdiff_t>(i + 1 + inserted), sub);
            ++inserted;
        }
    }
}
// A stock campaign keeps its stock props and buildings: a pack mounted for it adds mechs and vehicles, but never
// replaces a stock data/tgl model, ini or animation of a non-mover. Mover = mech arms, an .agl or an object-table row.
template <class InPack, class InStock> inline bool replacesStockProp(std::string_view key, InPack&& inPack, InStock&& inStock) {
    constexpr std::string_view dir = "data/tgl/";
    if (!key.starts_with(dir) || !inStock(key)) return false;
    auto stem = key.substr(dir.size());
    stem = stem.substr(0, stem.find('.'));
    std::vector<std::string> bases{std::string(stem)};
    for (std::string_view suffix : {"damx", "dam", "x", "enc", "l1", "l2", "leftarm", "rightarm"})
        if (stem.size() > suffix.size() && stem.ends_with(suffix)) bases.emplace_back(stem.substr(0, stem.size() - suffix.size()));
    if (const auto fall = stem.find("fall"); fall != std::string_view::npos && fall > 0) bases.emplace_back(stem.substr(0, fall));
    for (const auto& base : bases) {
        const std::string tgl = std::string(dir) + base, csv = "data/objects/" + base + ".csv";
        if (inPack(tgl + "leftarm.tgl") || inStock(tgl + "leftarm.tgl") || inPack(tgl + ".agl") || inPack(csv) || inStock(csv)) return false;
    }
    return true;
}
// Preserve graphics/base layers; gameplay layers are owned entirely by campaign rules.
inline std::string dependencies(std::string_view mounted, std::string_view selection, const std::vector<Addon>& addons) {
    std::string result;
    auto append = [&](std::string_view id) { if (!result.empty()) result += ','; result += id; };
    auto isBase = [&](std::string_view id) { return std::any_of(addons.begin(), addons.end(), [&](const auto& a) { return a.id == id && a.base; }); };
    // Priority is highest-first: add-ons ahead of the compat bases, so e.g. magic weapons override the base's compbas/effects.
    for (const bool basePass : {false, true})
    for (const auto& id : split(selection)) if (!id.starts_with('@') && !autoPack(id) && isBase(id) == basePass) {
        if (!selected(result, id)) append(id);
        for (const auto& addon : addons) if (addon.id == id)
            for (const auto& layer : addon.layers) if (!selected(result, layer)) append(layer);
    }
    for (const auto& id : split(mounted))
        if (id != kChosenPacks && !autoPack(id) && !selected(result, id) && std::none_of(addons.begin(), addons.end(), [&](const auto& a) {
            return a.id == id || (selected(mounted, a.id) && a.managed.contains(id));
        })) append(id);
    // Lowest, where these packs also mount by themselves.
    for (const auto& id : split(selection)) if ((autoPack(id) || id == kChosenPacks) && !selected(result, id)) append(id);
    return result;
}
} // namespace mc2::mods
