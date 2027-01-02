#pragma once
// The choices of the campaign options screen (code/campaign_options.cpp): VANILLA ONLY, one box per kind of unit pack, and a few gameplay boxes.
// WHAT: pure functions over the stored rules (GameRules, its Mods list) and the installed packs. Nothing new is stored: a box reads and writes the
// same keys as the full list. The one addition is mods::kChosenPacks in Mods, which says that BT2018 and MW5 mount only when they are named.
#include "game_rules.h"
#include <set>

namespace mc2::choices {
enum class Tick { Off, On, Mixed };

inline constexpr std::string_view kMagicPacks[] = {"magic-ballistic-weapons", "magic-gamesys-tweaks"};

struct Campaign {
    std::vector<mc2::mods::Addon> addons;   // mods::catalogue
    std::vector<std::string> autoPacks;     // installed packs that mount by themselves (mods::autoPack)
    std::set<std::string> needs;            // every pack the campaign's own mod.json asks for
    mc2::rules::GameRules base;             // the campaign as its makers shipped it
    bool running = false;                   // a campaign in progress: the packs its mechs may come from stay
    bool otherGame = false;                 // an MC1 or MW4 campaign: the MC2 mech packs (MCO / MC2X) are off there, unless the running one already has them
    std::set<std::string> kept;             // running: the other unit packs that were on when the screen opened (keepUnits)
    bool installed(std::string_view id) const {
        return std::ranges::find(autoPacks, id) != autoPacks.end() || std::ranges::any_of(addons, [&](const auto& a) { return a.id == id; });
    }
};
struct UnitBox { std::string name, help; std::vector<std::string> packs; };

// A campaign of MechCommander 1 or MechWarrior 4: the exact pack id (mc1_campaign, mw4_campaign) or campaign_group written by the converters; no MC2 mech pack belongs in it.
inline bool otherGameCampaign(std::string_view id, std::string_view group) {
    return id == "mc1_campaign" || id == "mw4_campaign" || group == "MechCommander 1" || group == "MechWarrior 4";
}
inline bool mc2MechPack(std::string_view id) { return id == "compat-core" || mc2::mods::compatBase(id); }
inline bool barred(const Campaign& c, std::string_view id) {
    return c.otherGame && mc2MechPack(id) && !c.needs.contains(std::string(id)) && !c.kept.contains(std::string(id));
}
inline bool mounted(const Campaign& c, const mc2::rules::GameRules& g, std::string_view id) {
    if (c.needs.contains(std::string(id)) || mc2::mods::selected(g.mods, id)) return true;
    return mc2::mods::autoPack(id) && !mc2::mods::selected(g.mods, mc2::mods::kChosenPacks);
}
inline bool packOn(const Campaign& c, const mc2::rules::GameRules& g, std::string_view id) { return !barred(c, id) && mounted(c, g, id); }
inline void setPack(mc2::rules::GameRules& g, std::string_view id, bool on) {
    if (mc2::mods::selected(g.mods, id) != on) mc2::mods::toggle(g.mods, id);
}
// A list from before kChosenPacks mounts every pack of autoPacks: name them, so that a box can switch each one.
inline void nameAutoPacks(const Campaign& c, mc2::rules::GameRules& g) {
    if (mc2::mods::selected(g.mods, mc2::mods::kChosenPacks)) return;
    setPack(g, mc2::mods::kChosenPacks, true);
    for (const auto& id : c.autoPacks) setPack(g, id, true);
}

// MCO and MC2X mechs are the same models: one box. compat-core holds both; without it one of the two older packs does.
inline std::vector<UnitBox> unitBoxes(const Campaign& c) {
    const UnitBox known[] = {
        {"MCO / MC2X MECHS", "The mechs and vehicles of the MCO and MC2X mods.", {"compat-core", "mc2x-compat", "mco-compat"}},
        {"BATTLETECH 2018 MECHS", "The mechs of the BattleTech game of 2018.", {"bt2018_mechs"}},
        {"MECHWARRIOR 5 MECHS", "The mechs of MechWarrior 5.", {"mw5_mechs"}},
        {"MECHWARRIOR 4 MECHS AND VEHICLES", "The mechs and vehicles of MechWarrior 4.", {"mw4_mechs", "mw4_vehicles"}},
        {"VEHICLES AND INFANTRY", "More vehicles, infantry and Elementals.", {"mw5-vehicles"}}};
    std::vector<UnitBox> out;
    std::set<std::string> taken;
    for (const auto& box : known) {
        UnitBox shown{box.name, box.help, {}};
        for (const auto& id : box.packs) if (taken.insert(id).second && c.installed(id)) shown.packs.push_back(id);
        if (!shown.packs.empty()) out.push_back(std::move(shown));
    }
    for (const auto& addon : c.addons) {
        if (!addon.units || taken.contains(addon.id)) continue;
        std::string name = addon.name.substr(0, addon.name.find(" ("));
        for (char& ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        out.push_back({name, addon.description, {addon.id}});
    }
    return out;
}
inline bool compatBox(const UnitBox& box) { return box.packs.front() == "compat-core" || mc2::mods::compatBase(box.packs.front()); }
inline bool barredBox(const Campaign& c, const UnitBox& box) {
    return std::ranges::any_of(box.packs, [&](const auto& id) { return barred(c, id); }) && std::ranges::none_of(box.packs, [&](const auto& id) { return c.kept.contains(id); });
}
// An MC1 or MW4 campaign takes the MC2 mech packs off, whatever the stored list says; a running one keeps those it has (call keepUnits first).
inline void dropBarred(const Campaign& c, mc2::rules::GameRules& g) {
    if (!c.otherGame) return;
    for (const auto& id : mc2::mods::split(g.mods)) if (barred(c, id)) setPack(g, id, false);
}
inline bool needed(const Campaign& c, const UnitBox& box) { return std::ranges::any_of(box.packs, [&](const auto& id) { return c.needs.contains(id); }); }
// The company of a running campaign can own mechs of every unit pack that is on. Without the pack a reload drops them, so this screen never
// takes one away: not with its box, not with VANILLA ONLY, not with RESET ALL.
inline void keepUnits(Campaign& c, const mc2::rules::GameRules& g) {
    c.kept.clear();
    if (!c.running) return;
    for (const auto& box : unitBoxes(c)) for (const auto& id : box.packs) if (!c.needs.contains(id) && mounted(c, g, id)) c.kept.insert(id);
}
inline bool keepsAny(const Campaign& c, const mc2::rules::GameRules& g) { return std::ranges::any_of(c.kept, [&](const auto& id) { return packOn(c, g, id); }); }
inline bool fixedByStart(const Campaign& c, const mc2::rules::GameRules& g, const UnitBox& box) {
    return c.running && (mc2::mods::autoPack(box.packs.front()) || std::ranges::any_of(box.packs, [&](const auto& id) { return c.kept.contains(id) && packOn(c, g, id); }));
}
inline Tick unitTick(const Campaign& c, const mc2::rules::GameRules& g, const UnitBox& box) {
    const auto on = std::ranges::count_if(box.packs, [&](const auto& id) { return packOn(c, g, id); });
    if (on == 0) return Tick::Off;
    return compatBox(box) || on == static_cast<long>(box.packs.size()) ? Tick::On : Tick::Mixed;
}
inline void setUnits(const Campaign& c, mc2::rules::GameRules& g, const UnitBox& box, bool on) {
    if (needed(c, box) || barredBox(c, box) || fixedByStart(c, g, box)) return;
    if (mc2::mods::autoPack(box.packs.front())) nameAutoPacks(c, g);
    for (const auto& id : box.packs) setPack(g, id, on && (!compatBox(box) || id == box.packs.front()));
}

inline Tick weaponsTick(const Campaign& c, const mc2::rules::GameRules& g) {
    int on = 0, all = 0;
    for (const auto id : kMagicPacks) if (c.installed(id)) { ++all; on += packOn(c, g, id); }
    return on == 0 ? Tick::Off : on == all ? Tick::On : Tick::Mixed;
}
inline void setWeapons(const Campaign& c, mc2::rules::GameRules& g, bool on) {
    for (const auto id : kMagicPacks) if (c.installed(id) && !c.needs.contains(std::string(id))) setPack(g, id, on);
}
inline Tick aiTick(long ai) { return ai == 0 ? Tick::Off : ai == 1 ? Tick::On : Tick::Mixed; }

// The campaign as shipped: its own rules, no pack it does not need.
inline mc2::rules::GameRules vanilla(const Campaign& c) {
    auto g = c.base;
    g.mods = mc2::mods::kChosenPacks;
    return g;
}
// The changes no box of the screen shows ("ADVANCED (3 CHANGED)").
inline int advancedChanges(const Campaign& c, const mc2::rules::GameRules& g) {
    int n = g.ai > 1 && g.ai != c.base.ai;
    for (const auto& r : mc2::rules::kRules)
        if (r.key != "AI" && r.key != "PurchaseVehicles" && r.key != "PilotOnly" && r.key != "MechQuirks" && mc2::rules::getLong(g, r) != mc2::rules::getLong(c.base, r)) ++n;
    for (const auto& r : mc2::rules::kAdvancedRules) if (mc2::rules::getLong(g, r) != mc2::rules::getLong(c.base, r)) ++n;
    for (std::size_t i = 0; i < g.weaponRange.size(); ++i) n += g.weaponRange[i] != c.base.weaponRange[i];
    std::set<std::string> boxed(std::begin(kMagicPacks), std::end(kMagicPacks));
    boxed.emplace(mc2::mods::kChosenPacks);
    for (const auto& box : unitBoxes(c)) boxed.insert(box.packs.begin(), box.packs.end());
    for (const auto& id : mc2::mods::split(g.mods)) n += !boxed.contains(id) && !c.needs.contains(id) && (id.starts_with('@') || c.installed(id));
    return n;
}
inline bool isVanilla(const Campaign& c, const mc2::rules::GameRules& g) {
    if (!mc2::mods::selected(g.mods, mc2::mods::kChosenPacks)) return false;   // an old save without a stored choice behaves as today
    auto rules = g;
    rules.mods = c.base.mods;
    if (rules != c.base) return false;
    for (const auto& id : mc2::mods::split(g.mods)) if (id != mc2::mods::kChosenPacks && !c.needs.contains(id) && (id.starts_with('@') || c.installed(id))) return false;
    return std::ranges::none_of(c.autoPacks, [&](const auto& id) { return !c.needs.contains(id) && packOn(c, g, id); });
}
// A running campaign cannot give back the packs its mechs may come from.
inline bool canBeVanilla(const Campaign& c, const mc2::rules::GameRules& g) { return !c.running || !keepsAny(c, g); }
// Back from the full list: VANILLA ONLY follows the rules; if they became vanilla, they become what OFF brings back.
inline bool returnedVanilla(const Campaign& c, const mc2::rules::GameRules& g, mc2::rules::GameRules& custom, bool vanillaOn) {
    const bool v = isVanilla(c, g);
    if (v && !vanillaOn) custom = g;
    return v;
}
// As shipped, except for the packs a running campaign cannot give back.
inline void reset(const Campaign& c, mc2::rules::GameRules& g) {
    auto clean = vanilla(c);
    if (!canBeVanilla(c, g)) {
        // A list from before kChosenPacks stays one: its BT2018 and MW5 go on mounting by themselves.
        const bool chosen = mc2::mods::selected(g.mods, mc2::mods::kChosenPacks);
        if (!chosen) clean.mods.clear();
        for (const auto& id : c.kept) if (chosen || !mc2::mods::autoPack(id)) setPack(clean, id, packOn(c, g, id));
        if (clean.mods.empty()) clean.mods = "-";
    }
    g = clean;
}
}  // namespace mc2::choices
