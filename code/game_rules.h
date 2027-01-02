// code/game_rules.h -- the per-campaign / per-skirmish rule choices (the "Game Rules" menu).
//
// WHAT: one struct of values (GameRules), one descriptor table naming each rule with its kind, range and default, and the validation and
// FIT read/write shared by every place a value arrives: the campaign save ([GameRules] block), options.cfg (solo / new-campaign defaults,
// keys "GameRules<Key>") and the later dialog rows. Modelled on Gates/render_options.h (kOptions). Standard library only; it never logs.
// WHY: rules are chosen when a campaign or skirmish starts and may be edited between missions, so they live with the campaign, not in
// the renderer options. Every default equals today's behaviour: an absent key, an old save and a tool that never loads them all agree.
// Bay style is NOT a rule: it stays RenderOptions::mechLabLocations.
// Nothing reads these for gameplay yet; the combat/economy/drop-limit lanes consume rules().
#pragma once

#include <charconv>
#include "../mclib/campaign_mods.h"
#include "weapon_range_rules.h"
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::rules {

// Enum values are stored as long (the descriptor table drives one integer slot per rule). The numeric values are written to saves: never
// renumber, only append.
// DropLimitMode: what caps a drop.
inline constexpr long kDropTonnage = 0, kDropBattleValue = 1, kDropNone = 2;
// HeatMode, AmmoExplosionMode, CalledShotMode, SalvageMode.
inline constexpr long kHeatOff = 0, kHeatMC2 = 1, kHeatHarsh = 2;
inline constexpr long kAmmoExplOff = 0, kAmmoExplMC2 = 1, kAmmoExplLethal = 2;
inline constexpr long kCalledOff = 0, kCalledFloors = 1, kCalledClassic = 2;
inline constexpr long kSalvageGenerous = 0, kSalvageMC2 = 1, kSalvageScarce = 2;

struct GameRules {
    std::string mods;          // campaign add-on folder IDs and @ gameplay choices, comma-separated
    // Mods holds "-" (split() ignores it) for the player's explicit empty selection; empty means none was ever made, which is
    // also what a save block without Mods means (see migrateLegacyMods).
    bool purchaseVehicles     = false;
    long weaponSupply         = 0;             // unlimited, limited 2 (initial choice), limited 1, limited 3
    long ai                   = 0;             // 0 = Stock (ORIGINAL in the menus: the original ABL), 1 = Magic Enhanced (Magic ABL 1.45), 2..5 = TechBrain at level 0..3 (code/techbrain_layer.h)
    long dropLimitMode        = kDropTonnage;   // what caps a drop: tonnage (today), battle value, or nothing (tonnage still shown as info)
    bool dropWeightPurchase   = false;          // the player may buy extra drop weight
    long dropWeightStep       = 5;              // tons (or BV points per ton-equivalent later) per purchase
    long heat                 = kHeatMC2;
    long ammoExplosions       = kAmmoExplMC2;
    long calledShots          = kCalledFloors;  // Floors = the shipped behaviour (MC2_CALLED_SHOT_FIX default ON since 1120b); Classic = stock
    long pilotSkillWeight     = 100;            // percent of today's skill influence on to-hit
    long salvage              = kSalvageMC2;
    long cbillMultiplier      = 100;            // percent of the mission-objective C-Bill payout, 50..200 (salvage is a cost, not income; the additionalCBills stipend is unscaled)
    long combatMovement       = 1;
    bool pilotOnly            = false;          // the player drives one mech for the whole mission, no commander view (code/pilot_drive.cpp pilotOnly)
    bool mechQuirks           = false;          // every chassis has one good and one bad side (code/mech_quirks.h); a career sets it, never a page row or a match
    // ADVANCED (the Advanced panel of the Game Rules dialog; kAdvancedRules below): numbers the simulation already reads, as percents of
    // stock. Every default is the stock value, so a game that never touches them plays, saves and hashes exactly as before.
    RangeValues weaponRange{};                      // per weapon class Short/Medium/Long maximum reach in meters (weapon_range_rules.h); 0 = the gamesys.fit value
    long damageScale          = 100;            // damage of every hit, on top of the difficulty setting
    long heatGeneration       = 100;            // heat a shot adds to a mech's alpha-strike heat
    long heatDissipation      = 100;            // how fast that heat bleeds off
    long bvWeapon             = 100;            // Battle Value: weight of weapon value
    long bvArmor              = 100;            // Battle Value: weight of armor
    long bvStructure          = 100;            // Battle Value: weight of internal structure
    long bvExcess             = 50;             // Battle Value: percent of a weapon's value kept once its heat exceeds the sink budget
    // ASSISTS (ACCESS-12): Advanced knobs too, so single player only (rulesToPublish gives a networked game stock) and saved with the campaign.
    long damageTaken          = 100;            // damage of every hit a unit hostile to the player lands (gameobj.cpp WeaponShotInfo::init)
    long enemyAggression      = 100;            // weight of aggressive tactics for pilots hostile to the player (warrior_move.cpp, techbrain_layer.cpp)
    // Unlimited ammo is NOT a rule: it stays the player preference UnlimitedAmmo (Gates/preferences_values.h); the Game Rules dialog
    // shows and edits it as its AMMUNITION row (code/gamerulesdialog.cpp), so the option is findable there (player 12-06).
    bool operator==(const GameRules&) const = default;
};

// The "BattleTech" preset button. PLACEHOLDER VALUES: the owner tunes these; only the shape (a function returning a filled GameRules) is fixed.
inline GameRules battleTechPreset() {
    GameRules r;
    r.dropLimitMode      = kDropBattleValue;
    r.dropWeightPurchase = true;
    r.dropWeightStep     = 5;
    r.heat               = kHeatHarsh;
    r.ammoExplosions     = kAmmoExplLethal;
    r.calledShots        = kCalledFloors;
    r.pilotSkillWeight   = 150;
    r.salvage            = kSalvageScarce;
    r.cbillMultiplier    = 75;
    return r;
}

// What a NEW campaign starts from and what the dialog's DEFAULTS button returns to. Owner 12-11 (issues #56/#57; supersedes the 11-26 packs
// default and the 12-03 Magic AI default):
//  - the STOCK campaign is fully vanilla: no Magic Ballistic Weapons (stock compbas: stock autocannon sizes, no MCO-only parts), no Magic
//    Gamesys Tweaks, the stock AI;
//  - any NON-STOCK campaign (community / mod campaigns: MCO, Exodus, Carver, MC2X...) starts on the Magic Enhanced AI (they are tuned for
//    it); the weapon and gamesys packs stay off unless the campaign's own mod ships or requires them. The caller judges stock by
//    PlayerFrontEnd::activeModId().empty() once the campaign's layers are mounted (code/mainmenu.cpp beginCampaignRules).
// Every mod toggle and the AI stay editable at any time, in a running campaign too. compat-core stays: it only adds MC2X/MCO mech models
// (205 object tables, ships no compbas; the one stock object it overrides is lightcopter.csv). Only the new-campaign paths use this:
// GameRules{} stays the old-save and networked baseline, so an old save without a Mods key plays exactly as before, and a save that
// names its mods keeps them.
inline GameRules newCampaignDefaults(bool stockCampaign = true) {
    GameRules r;
    r.mods = "compat-core";
    r.ai = stockCampaign ? 0 : 1;   // Original (stock) AI for stock; Magic Enhanced (Magic ABL 1.45) for mod campaigns
    return r;
}
// The rules the New Campaign dialog opens with: the player's remembered mods (the defaults when none were ever chosen), and always the AI
// default of this campaign kind, never the previous campaign's AI (stock vanilla, mod campaign Magic). Pilot only is never remembered either:
// it starts as the campaign's own mod sets it (`own`), else off.
inline GameRules newCampaignStart(const GameRules& remembered, bool stockCampaign, const GameRules& own = {}) {
    GameRules start = remembered.mods.empty() ? newCampaignDefaults(stockCampaign) : remembered;
    start.ai = newCampaignDefaults(stockCampaign).ai;
    start.pilotOnly = own.pilotOnly;
    return start;
}

// Takes the add-on ids `gone` out of the rules' mod list. True when one was there.
inline bool dropMods(GameRules& r, const std::vector<std::string>& gone) {
    bool any = false;
    for (const auto& id : gone) if (mc2::mods::selected(r.mods, id)) { mc2::mods::toggle(r.mods, id); any = true; }
    if (any && r.mods.empty()) r.mods = "-";   // "" means no choice was ever made (a load would add the old auto-mounted packs); "-" is the explicit empty one
    return any;
}
// What a save's recorded add-ons lack: `missing` refuses the load (the campaign's own mod, or an add-on whose folder is there but a
// dependency is not), `gone` are add-ons of the rules whose folder is deleted (the load decides whether the company needed them).
// `lacks(id)` names what the id needs that is not installed ("" = nothing); `needsFolder(id)` is false for ids that have no folder.
struct RuleModsCheck { std::string missing; std::vector<std::string> gone; };
// Only a folder that is not there at all is "gone" (`folderGone(id)`); a folder with an incomplete payload keeps the refusal.
template <class NeedsFolder, class Lacks, class FolderGone>
inline RuleModsCheck checkRuleMods(const GameRules& r, std::string_view layerMod, NeedsFolder&& needsFolder, Lacks&& lacks, FolderGone&& folderGone) {
    RuleModsCheck out;
    if (!layerMod.empty()) out.missing = lacks(std::string(layerMod));
    for (const auto& id : mc2::mods::split(r.mods)) {
        if (!out.missing.empty()) break;
        if (!needsFolder(id)) continue;
        const std::string what = lacks(id);
        if (what.empty()) continue;
        if (what == id && folderGone(id)) out.gone.push_back(id);
        else out.missing = what;
    }
    return out;
}
// A campaign or a career never starts with an add-on that is not installed any more: `installed(id)` is false for a deleted one.
template <class Installed>
inline bool dropUninstalledMods(GameRules& r, Installed&& installed) {
    std::vector<std::string> gone;
    for (const auto& id : mc2::mods::split(r.mods)) if (!installed(id)) gone.push_back(id);
    return dropMods(r, gone);
}

// Stock or mod campaign: judged from the mod the campaign's rules start from (a staged cross-mod pick, or the session layers ACCEPT mounts),
// and only when none is known from the mounted mod. Empty mod id = stock.
inline bool stockCampaignFor(const std::optional<std::string>& rulesMod, std::string_view mountedMod) {
    return rulesMod ? rulesMod->empty() : mountedMod.empty();
}

enum class Kind { Bool, Enum, Int, Percent };

// Dialog-local policy: generic defs widgets on other pages retain their input behavior.
constexpr bool ruleActive(std::string_view key) {
    for (std::string_view hidden : {"DropLimitMode", "DropWeightPurchase", "DropWeightStep", "Heat", "AmmoExplosions"})
        if (key == hidden) return false;
    return true;
}

struct Rule {
    std::string_view   key;       // FIT key in the [GameRules] block (a string literal); options.cfg writes "GameRules" + key
    Kind               kind;
    long               lo, hi;    // accepted range for Enum, Int and Percent
    bool GameRules::*  b;
    long GameRules::*  l;
    const std::string_view* labels; // Enum: one display label per value, lo..hi; null otherwise
    std::size_t        nLabels;     // Enum: how many labels (checked against hi below)
};

struct RuleRowState { bool hidden, disabled; int shift; };
constexpr RuleRowState ruleRowState(const Rule& rule, int hiddenAbove) {
    return {!ruleActive(rule.key), !ruleActive(rule.key), -36 * hiddenAbove};
}

namespace detail {
constexpr Rule boolRule(std::string_view k, bool GameRules::*m) { return {k, Kind::Bool, 0, 1, m, nullptr, nullptr, 0}; }
template <std::size_t N>
constexpr Rule enumRule(std::string_view k, long GameRules::*m, long hi, const std::string_view (&labels)[N]) { return {k, Kind::Enum, 0, hi, nullptr, m, labels, N}; }
constexpr Rule intRule(std::string_view k, long GameRules::*m, long lo, long hi) { return {k, Kind::Int, lo, hi, nullptr, m, nullptr, 0}; }
constexpr Rule pctRule(std::string_view k, long GameRules::*m, long lo, long hi) { return {k, Kind::Percent, lo, hi, nullptr, m, nullptr, 0}; }
inline constexpr std::string_view kDropLabels[]    = {"MC2 Default (Tonnage)", "Battle Value", "None"};
inline constexpr std::string_view kHeatLabels[]    = {"Off", "MC2 Default (On)", "Harsh"};
inline constexpr std::string_view kAmmoLabels[]    = {"Off", "MC2 Default (On)", "Lethal"};
inline constexpr std::string_view kCalledLabels[]  = {"Off", "MC2 Default (Floors)", "Classic"};
inline constexpr std::string_view kSalvageLabels[] = {"Generous", "MC2 Default", "Scarce"};
// The behaviour names never reuse a TechBrain level's words: "Stock" (the old name of 0) read as the level "Stock Enhanced"
// (player 12-06). The stored numbers and keys are unchanged, so old saves and options.cfg load exactly as before.
inline constexpr std::string_view kAiLabels[] = {"Original", "Magic Enhanced", "TechBrain: Stock Enhanced", "TechBrain: Veteran", "TechBrain: Elite", "TechBrain: Legend"};
inline constexpr std::string_view kSupplyLabels[] = {"MC2 Default (Unlimited)", "Limited (2)", "Limited (1)", "Limited (3)"};
inline constexpr std::string_view kCombatMovementLabels[] = {"Stock-like", "MC2 Default - Maneuvering"};
}  // namespace detail

inline constexpr Rule kRules[] = {
    detail::enumRule("DropLimitMode",      &GameRules::dropLimitMode,    kDropNone,      detail::kDropLabels),
    detail::boolRule("DropWeightPurchase", &GameRules::dropWeightPurchase),
    detail::intRule ("DropWeightStep",     &GameRules::dropWeightStep,   1, 50),
    detail::enumRule("Heat",               &GameRules::heat,             kHeatHarsh,     detail::kHeatLabels),
    detail::enumRule("AmmoExplosions",     &GameRules::ammoExplosions,   kAmmoExplLethal, detail::kAmmoLabels),
    detail::enumRule("CalledShots",        &GameRules::calledShots,      kCalledClassic, detail::kCalledLabels),
    detail::pctRule ("PilotSkillWeight",   &GameRules::pilotSkillWeight, 0, 200),
    detail::enumRule("Salvage",            &GameRules::salvage,          kSalvageScarce, detail::kSalvageLabels),
    detail::pctRule ("CBillMultiplier",    &GameRules::cbillMultiplier,  50, 200),
    detail::boolRule("PurchaseVehicles",   &GameRules::purchaseVehicles),
    detail::enumRule("AI",                 &GameRules::ai,               5,              detail::kAiLabels),
    detail::enumRule("WeaponSupply",       &GameRules::weaponSupply,     3,              detail::kSupplyLabels),
    detail::enumRule("CombatMovement",     &GameRules::combatMovement,   1,              detail::kCombatMovementLabels),
    detail::boolRule("PilotOnly",          &GameRules::pilotOnly),
    detail::boolRule("MechQuirks",         &GameRules::mechQuirks),   // no page row (kRuleOfRow), not remembered in options.cfg, written only when on
};

// The Advanced panel's knobs. Same descriptor type as kRules, but they are not rows of the page and not options.cfg keys: they are saved with
// the campaign ([GameRules] block, only when not stock) and travel in a ruleset file (rulesetText below, also valid as a mod's game_rules.cfg).
// A percent of 100 is stock, except BvExcess (stock 50). Weapon range is not a percent: it is per weapon class in meters (GameRules::weaponRange,
// weapon_range_rules.h), saved and loaded below beside these. Each effect is a hook the simulation already has: range bands (WeaponRanges),
// applyDifficultyWeapon, getWeaponHeat, heatState.tick, and the BV profile coefficients (data/defs/rules/battle_value.fit).
inline constexpr Rule kAdvancedRules[] = {
    detail::pctRule("DamageScale",     &GameRules::damageScale,     10, 500),
    detail::pctRule("HeatGeneration",  &GameRules::heatGeneration,  0, 500),
    detail::pctRule("HeatDissipation", &GameRules::heatDissipation, 25, 500),
    detail::pctRule("BvWeapon",        &GameRules::bvWeapon,        10, 400),
    detail::pctRule("BvArmor",         &GameRules::bvArmor,         10, 400),
    detail::pctRule("BvStructure",     &GameRules::bvStructure,     10, 400),
    detail::pctRule("BvExcess",        &GameRules::bvExcess,        0, 100),
    detail::pctRule("DamageTaken",     &GameRules::damageTaken,     25, 200),
    detail::pctRule("EnemyAggression", &GameRules::enemyAggression, 25, 200),
};
inline constexpr std::size_t kAdvancedCount = sizeof(kAdvancedRules) / sizeof(kAdvancedRules[0]);

struct AdvancedInfo { std::string_view key, group, label, help; };
inline constexpr AdvancedInfo kAdvancedInfo[kAdvancedCount] = {
    {"DamageScale", "DAMAGE", "Damage per hit", "Damage of every hit, both sides, as a percent of stock (after the difficulty setting)."},
    {"HeatGeneration", "HEAT", "Heat generated", "Heat each shot adds to a mech's alpha-strike heat. 0% fires cold; 200% overheats twice as fast."},
    {"HeatDissipation", "HEAT", "Heat dissipation", "How fast stored heat bleeds off. 200% cools twice as fast; 50% half as fast."},
    {"BvWeapon", "BATTLE VALUE", "Weapon weight", "Battle Value: how much weapon value counts, as a percent of stock."},
    {"BvArmor", "BATTLE VALUE", "Armor weight", "Battle Value: how much armor counts, as a percent of stock."},
    {"BvStructure", "BATTLE VALUE", "Structure weight", "Battle Value: how much internal structure counts, as a percent of stock."},
    {"BvExcess", "BATTLE VALUE", "Overheated weapons keep", "Battle Value: percent of a weapon's value kept when its heat does not fit the mech's heat sinks. Stock 50%."},
    {"DamageTaken", "ASSISTS", "Damage from enemies", "Damage of every hit an enemy lands on your or allied units, as a percent of stock (after the difficulty setting and Damage per hit). Your own fire is unchanged."},
    {"EnemyAggression", "ASSISTS", "Enemy aggression", "How often enemy pilots charge, chase and circle in rather than hold back. 50% makes them about half as eager. Applies with Combat movement set to Maneuvering and with TechBrain."},
};

// ASSISTS (ACCESS-12) effects, pure so the unit test checks the same arithmetic the simulation runs. At 100 both return their input untouched,
// so a stock game takes no new float path.
// A hostile hit's damage scaled by DamageTaken, kept on the 0.25 grid applyDifficultyWeapon keeps, never below 0.25 for a hit that did damage.
inline float assistDamageTaken(float dmg, long pct) {
    if (pct == 100) return dmg;
    float d = dmg * static_cast<float>(pct) / 100.0f;
    d = static_cast<float>(static_cast<long>(d / 0.25f)) * 0.25f;
    if (dmg > 0.0f && d < 0.25f) d = 0.25f;
    return d < 0.0f ? 0.0f : (d > 255.0f ? 255.0f : d);
}
// The factor applyPilotModulation multiplies the aggressive tactic weights by, for a pilot hostile to the player.
inline float assistAggressionScale(long pct) { return pct == 100 ? 1.0f : static_cast<float>(pct) / 100.0f; }

// Player help for the AI rule's two controls. The behaviour is 0 Original, 1 Magic, 2 TechBrain (what runs: brain_execution_policy.cpp
// decide(), the Magic ABL 1.45 profile files in ablmc2.cpp); a level is a TechBrain tier (techbrain_layer.h kLevels: reaction time,
// targeting, coordination, tactics, morale; never unit stats). The original game had no difficulty levels: its default is Original.
inline std::string_view aiBehaviourHelp(long behaviour, bool magicInstalled) {
    constexpr std::string_view help[] = {
        "ORIGINAL - the AI of the original game: each mission's own scripted tactics, exactly as shipped. This is the original game's default.",
        "MAGIC - the Magic mod's smarter AI (Magic ABL 1.45) in campaigns built for it; other campaigns play ORIGINAL.",
        "TECHBRAIN - the remaster's tactical AI layer on top of every mission's AI. How smart it plays is set by AI DIFFICULTY."};
    if (behaviour == 1 && !magicInstalled) return "MAGIC - the Magic AI profile is not installed in this game: it plays ORIGINAL until it is.";
    return help[behaviour < 0 ? 0 : behaviour > 2 ? 2 : behaviour];
}
inline std::string_view aiLevelHelp(long level) {
    constexpr std::string_view help[] = {
        "STOCK ENHANCED - the easiest level: reacts after 1.5 s, attacks the nearest threat. The original game had no levels (ORIGINAL).",
        "VETERAN - reacts after 1 s, prefers weaker targets and shares targets with allies within 300 m.",
        "ELITE - reacts after 0.5 s, focus-fires on what nearby allies already attack (500 m) and flanks.",
        "LEGEND - reacts after 0.2 s, hunts the biggest threat first, coordinates within 700 m, flanks and pursues."};
    constexpr long count = static_cast<long>( sizeof( help ) / sizeof( help[0] ) );
    static_assert( count == 4, "one help line per TechBrain level" );
    return help[level < 0 ? 0 : level >= count ? count - 1 : level];
}
// The AI DIFFICULTY row while Original or Magic is picked (the levels exist for TechBrain only).
inline constexpr std::string_view kAiNoLevelHelp = "Only TECHBRAIN has difficulty levels. ORIGINAL and MAGIC always play as shipped.";
// What the AI DIFFICULTY control is, shown for its header: levels scale decisions only (techbrain_layer.h: no stat changes).
inline constexpr std::string_view kAiDifficultyHelp = "AI DIFFICULTY - how smart TECHBRAIN fights: reaction time, targeting, tactics and teamwork. No level makes units stronger.";

// Player help follows the stored value; inactive rules are explicitly identified by the dialog.
inline std::string ruleDescription(const Rule& r, long v) {
    const auto k = r.key;
    if (k == "DropLimitMode") return v == 0 ? "Limit deployment by total mech tonnage." : v == 1 ? "Limit deployment by Battle Value, a measure of combat strength." : "Deploy without a weight or Battle Value limit.";
    if (k == "DropWeightPurchase") return v ? "Allow buying extra drop capacity." : "Extra drop capacity cannot be bought.";
    if (k == "DropWeightStep") return "Each drop-capacity purchase adds " + std::to_string(v) + " tons.";
    if (k == "Heat") return v == 0 ? "Heat mode: Off." : v == 1 ? "Heat mode: standard MC2 behavior." : "Heat mode: Harsh.";
    if (k == "AmmoExplosions") return v == 0 ? "Ammo explosion mode: Off." : v == 1 ? "Ammo explosion mode: standard MC2 behavior." : "Ammo explosion mode: Lethal.";
    if (k == "CalledShots") return v == 0 ? "Aimed shots become ordinary shots for both sides." : v == 2 ? "Use the original MC2 aimed-shot penalties, without minimum hit chances." : "Aimed shots keep at least 30% head, 45% arm or 50% leg hit chance, capped by the unaimed chance.";
    if (k == "PilotSkillWeight") return "Use " + std::to_string(v) + "% of pilot gunnery skill for hit chance; 0% removes its contribution, 100% is normal.";
    if (k == "Salvage") return "Recover mechs for " + std::string(v == 0 ? "60%" : v == 1 ? "80%" : "100%") + " of their price. This changes cost, not which wrecks are offered.";
    if (k == "CBillMultiplier") return "Pay " + std::to_string(v) + "% of mission-objective C-Bills; stipends and salvage refunds are unchanged.";
    if (k == "PurchaseVehicles") return v ? "Ground vehicles can be bought in the vehicle bay." : "Ground vehicles cannot be bought.";
    if (k == "AI") return v <= 1 ? std::string(aiBehaviourHelp(v, true)) : std::string(aiLevelHelp(v - 2));
    if (k == "WeaponSupply") return v == 0 ? "Buy unlimited copies of available weapons." : "Buy at most " + std::to_string(v == 1 ? 2 : v == 2 ? 1 : 3) + " new copies of each weapon per mission; spare inventory is usable first.";
    if (k == "CombatMovement") return v ? "Pilots reposition and use cover while engaging enemies." : "Use the original combat movement.";
    if (k == "PilotOnly") return v ? "You drive the first mech of your force from start to end; the others follow your orders (F1-F5). If your mech is lost, so is the mission." : "Command the whole force; F8 takes over a mech at any time.";
    if (k == "MechQuirks") return v ? "Every chassis has one strength and one weakness, and a few machines a past of their own." : "Every machine of a kind plays the same.";
    return {};
}

// The AI rule value as button text ("Original", "Magic Enhanced", "TechBrain: Veteran" ...).
inline std::string_view aiLabel(long ai) { return detail::kAiLabels[ai < 0 ? 0 : ai > 5 ? 5 : ai]; }

// The Game Rules dialog shows the AI as two rows: AI BEHAVIOUR is three boxes (Original | Magic | TechBrain), AI DIFFICULTY is the
// TechBrain level drop-down. The stored value (options.cfg GameRulesAI, the [GameRules] save block) stays the single number above:
// 0 Stock (shown as ORIGINAL), 1 Magic, 2..5 TechBrain level 0..3. These map both ways.
enum class AiMode { Stock, Magic, TechBrain };
inline constexpr long kTechBrainFirst = 2, kTechBrainLevels = 4;
inline constexpr std::string_view kTechBrainLevelLabels[kTechBrainLevels] = {"Stock Enhanced", "Veteran", "Elite", "Legend"};
inline AiMode aiMode(long ai) { return ai <= 0 ? AiMode::Stock : ai == 1 ? AiMode::Magic : AiMode::TechBrain; }
inline long aiTechLevel(long ai) { return ai < kTechBrainFirst ? 0 : ai > kTechBrainFirst + kTechBrainLevels - 1 ? kTechBrainLevels - 1 : ai - kTechBrainFirst; }
inline long aiFromChoice(AiMode mode, long techLevel) {
    if (mode == AiMode::Stock) return 0;
    if (mode == AiMode::Magic) return 1;
    return kTechBrainFirst + (techLevel < 0 ? 0 : techLevel > kTechBrainLevels - 1 ? kTechBrainLevels - 1 : techLevel);
}

inline constexpr std::size_t kRuleCount = sizeof(kRules) / sizeof(kRules[0]);

// The Game Rules page's rows, top to bottom: kRules indices, except two rows that are not a stored rule of their own: the AI rule's TechBrain
// level, kept right under AI (player 12-06: "Stock" the behaviour and "Stock Enhanced" the level read as one control), and the UnlimitedAmmo
// player preference (the AMMUNITION row). PurchaseVehicles lives on the MODS panel. Row count and order are pinned by tests/unit.
inline constexpr int kDifficultyRow = -1, kAmmoRow = -2;   // kRuleOfRow entries of the two rows that are not a stored rule
inline constexpr int kRuleOfRow[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, kDifficultyRow, 11, 12, 13, kAmmoRow};
inline constexpr std::size_t kRowCount = sizeof(kRuleOfRow) / sizeof(kRuleOfRow[0]);
inline constexpr std::size_t kDifficultySlot = 10, kAmmoSlot = 14;   // indices into kRuleOfRow
static_assert(kRuleOfRow[kAmmoSlot] == kAmmoRow && kRuleOfRow[kDifficultySlot] == kDifficultyRow, "the difficulty and ammunition slots name their rows");
// The kRules index a page row shows, kRuleCount when it is the difficulty or the ammunition row; rowOfRule is its inverse (kRowCount: none).
constexpr std::size_t ruleOfRow(std::size_t row) { return kRuleOfRow[row] < 0 ? kRuleCount : static_cast<std::size_t>(kRuleOfRow[row]); }
constexpr std::size_t rowOfRule(std::size_t rule) {
    for (std::size_t r = 0; r < kRowCount; ++r)
        if (kRuleOfRow[r] == static_cast<int>(rule)) return r;
    return kRowCount;
}

namespace detail {
constexpr bool labelsMatchRanges() {
    for (const Rule& r : kRules)
        if (r.kind == Kind::Enum && (r.lo != 0 || r.nLabels != static_cast<std::size_t>(r.hi - r.lo + 1))) return false;
    return true;
}
}  // namespace detail
static_assert(detail::labelsMatchRanges(), "every Enum rule needs exactly one label per value lo..hi");

// Dialog sliders: every numeric rule (Int, Percent) is a slider that snaps to notches. Percent notches are 25 %, Int notches 1.
// A slider position is 0..kSliderRes; the page's GuiSlider uses the same full scale.
inline constexpr long kSliderRes = 1000;
constexpr bool isSlider(const Rule& r) { return r.kind == Kind::Int || r.kind == Kind::Percent; }
constexpr long sliderStep(const Rule& r) { return r.kind == Kind::Percent ? 25 : 1; }
constexpr long sliderNotches(const Rule& r) { return (r.hi - r.lo) / sliderStep(r); }
constexpr long clampNotch(const Rule& r, long n) { return n < 0 ? 0 : (n > sliderNotches(r) ? sliderNotches(r) : n); }
// Value at a slider position (nearest notch).
constexpr long valueFromSlider(const Rule& r, long pos) {
    const long n = sliderNotches(r);
    return r.lo + clampNotch(r, (pos * n + kSliderRes / 2) / kSliderRes) * sliderStep(r);
}
inline std::optional<long> activeSliderValue(const Rule& r, long pos, long previous) {
    if (!ruleActive(r.key) || !isSlider(r) || pos == previous) return std::nullopt;
    return valueFromSlider(r, pos);
}
// Canonical slider position of a value (nearest notch; a hand-edited off-grid value shows at the nearest notch).
constexpr long sliderFromValue(const Rule& r, long v) {
    const long n = sliderNotches(r);
    return (clampNotch(r, (v - r.lo + sliderStep(r) / 2) / sliderStep(r)) * kSliderRes + n / 2) / n;
}
// Keyboard: one notch left (dir < 0) or right (dir > 0) from the value's nearest notch.
constexpr long nudgeValue(const Rule& r, long v, int dir) {
    return r.lo + clampNotch(r, (v - r.lo + sliderStep(r) / 2) / sliderStep(r) + (dir < 0 ? -1 : 1)) * sliderStep(r);
}

enum class Verdict { Ok, Garbage, OutOfRange };

namespace detail {
constexpr char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
inline bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}
inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}
}  // namespace detail

// Keys are case-insensitive; an unknown key is the caller's to ignore.
inline std::optional<std::size_t> find(std::string_view key) {
    for (std::size_t i = 0; i < kRuleCount; ++i)
        if (detail::equalsNoCase(key, kRules[i].key)) return i;
    return std::nullopt;
}
// A rule of either table (the page's rules or the Advanced knobs) by key, for the mod and ruleset files that carry both.
inline std::optional<Rule> findAny(std::string_view key) {
    for (const Rule& r : kRules)
        if (detail::equalsNoCase(key, r.key)) return r;
    for (const Rule& r : kAdvancedRules)
        if (detail::equalsNoCase(key, r.key)) return r;
    return std::nullopt;
}

// The per-class range slots (weapon_range_rules.h) are keyed "Range<Class><Band>", e.g. "RangeLaserShort", in every file that carries rules
// (ruleset, mod game_rules.cfg, options.cfg as "GameRulesRangeLaserShort", the save block).
inline std::string rangeSlotKey(int slot) {
    return "Range" + std::string(kRangeClassKeys[slot / kRangeBands]) + std::string(kRangeBandKeys[slot % kRangeBands]);
}
inline std::optional<int> findRangeSlot(std::string_view key) {
    if (!detail::equalsNoCase(key.substr(0, 5), "Range")) return std::nullopt;
    for (int s = 0; s < kRangeSlots; ++s)
        if (detail::equalsNoCase(key, rangeSlotKey(s))) return s;
    return std::nullopt;
}
// "Laser 70/0/0 PPC 0/0/300": the classes a player changed, meters per band (0 = stock), for the log. Empty at stock.
inline std::string rangeSummary(const GameRules& g) {
    std::string out;
    for (int c = 0; c < kRangeClassCount; ++c) {
        if (rangeClassIsStock(g.weaponRange, c)) continue;
        if (!out.empty()) out += ' ';
        out += std::string(kRangeClassKeys[c]);
        for (int b = 0; b < kRangeBands; ++b) out += (b ? "/" : " ") + std::to_string(g.weaponRange[static_cast<std::size_t>(rangeSlot(c, b))]);
    }
    return out;
}
// 0 (stock) or a distance inside [kRangeMin, kRangeMax] in meters; anything else is refused and the slot stays as it was.
inline Verdict setRangeSlot(GameRules& g, int slot, long v) {
    if (!rangeValueValid(v)) return Verdict::OutOfRange;
    g.weaponRange[static_cast<std::size_t>(slot)] = v;
    return Verdict::Ok;
}
inline Verdict setRangeSlotFromText(GameRules& g, int slot, std::string_view text) {
    text = detail::trim(text);
    long v = 0;
    const auto res = std::from_chars(text.data(), text.data() + text.size(), v);
    if (text.empty() || res.ec != std::errc{} || res.ptr != text.data() + text.size()) return Verdict::Garbage;
    return setRangeSlot(g, slot, v);
}

// A rejected value leaves the field untouched. Bool rules take 0/1, the others a value inside [lo, hi].
inline Verdict setLong(GameRules& g, const Rule& r, long v) {
    if (v < r.lo || v > r.hi) return Verdict::OutOfRange;
    if (r.kind == Kind::Bool) g.*(r.b) = v != 0;
    else g.*(r.l) = v;
    return Verdict::Ok;
}

inline long getLong(const GameRules& g, const Rule& r) { return r.kind == Kind::Bool ? (g.*(r.b) ? 1L : 0L) : g.*(r.l); }

// The Advanced knobs back at their stock values (the panel's "Reset to stock"); nothing else in the rules changes.
inline void resetAdvanced(GameRules& g) {
    const GameRules stock;
    for (const Rule& r : kAdvancedRules) setLong(g, r, getLong(stock, r));
    g.weaponRange = stock.weaponRange;
}
// True while every Advanced knob and every weapon range is at its stock value: the simulation then runs exactly the unmodified code.
inline bool advancedIsStock(const GameRules& g) {
    const GameRules stock;
    for (const Rule& r : kAdvancedRules)
        if (getLong(g, r) != getLong(stock, r)) return false;
    return rangesAreStock(g.weaponRange);
}

// "Key=Value" text form: booleans TRUE/FALSE/1/0 in any case, numbers must parse in full.
inline Verdict setFromText(GameRules& g, const Rule& r, std::string_view text) {
    text = detail::trim(text);
    if (r.kind == Kind::Bool) {
        if (detail::equalsNoCase(text, "true"))  return setLong(g, r, 1);
        if (detail::equalsNoCase(text, "false")) return setLong(g, r, 0);
    }
    long v = 0;
    const auto res = std::from_chars(text.data(), text.data() + text.size(), v);
    if (text.empty() || res.ec != std::errc{} || res.ptr != text.data() + text.size()) return Verdict::Garbage;
    return setLong(g, r, v);
}

// Any field outside its range goes back to its default (a hand-edited options.cfg); returns how many were reset.
inline int sanitize(GameRules& g) {
    const GameRules defaults;
    int reset = 0;
    for (const Rule& r : kRules) {
        const long v = getLong(g, r);
        if (v < r.lo || v > r.hi) {
            setLong(g, r, getLong(defaults, r));
            ++reset;
        }
    }
    for (const Rule& r : kAdvancedRules) {
        const long v = getLong(g, r);
        if (v < r.lo || v > r.hi) {
            setLong(g, r, getLong(defaults, r));
            ++reset;
        }
    }
    for (long& v : g.weaponRange)
        if (!rangeValueValid(v)) { v = 0; ++reset; }
    return reset;
}

// options.cfg: the keys are "GameRules" + Key, typed lines like every other preference ("l GameRulesHeat = 2", "b GameRulesDropWeightPurchase = TRUE").
// cfgEntries lists them for the lossless options.cfg writer (key, text, type letter 'b' or 'l'); loadCfgText reads them back from the raw file text
// with setFromText, so garbage ("l GameRulesHeat = abc") or an out-of-range value keeps the default instead of becoming 0. First occurrence wins.
struct CfgEntry { std::string key, text; char type; };

inline std::vector<CfgEntry> cfgEntries(const GameRules& g) {
    std::vector<CfgEntry> out;
    for (const Rule& r : kRules) {
        if (r.key == "PilotOnly" || r.key == "MechQuirks") continue;   // chosen per campaign, never remembered: a remembered value would outrank the campaign's own game_rules.cfg
        std::string key = "GameRules";
        key += r.key;
        if (r.kind == Kind::Bool) out.push_back({key, g.*(r.b) ? "TRUE" : "FALSE", 'b'});
        else out.push_back({key, std::to_string(g.*(r.l)), 'l'});
    }
    // The weapon ranges, in meters; 0 is stock. Every slot is listed so a reset to stock overwrites an older custom line.
    for (int s = 0; s < kRangeSlots; ++s)
        out.push_back({"GameRules" + rangeSlotKey(s), std::to_string(g.weaponRange[static_cast<std::size_t>(s)]), 'l'});
    out.push_back({"GameRulesMods", g.mods.empty() ? "\"\"" : "\"" + g.mods + "\"", 's'});   // no selection made: empty; "-" is the explicit empty one
    return out;
}

inline void loadCfgText(GameRules& g, std::string_view text) {
    constexpr std::string_view prefix = "GameRules";
    bool seen[kRuleCount] = {};
    bool seenRange[kRangeSlots] = {};
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = detail::trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.starts_with("//") || line.starts_with(';') || line.starts_with('#')) continue;   // a commented-out key does not count
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view name = detail::trim(line.substr(0, eq));
        const std::size_t sp = name.find_last_of(" \t");   // drop the type letter ("l ", "b ")
        if (sp != std::string_view::npos) name = name.substr(sp + 1);
        if (name.size() <= prefix.size() || !detail::equalsNoCase(name.substr(0, prefix.size()), prefix)) continue;
        if (detail::equalsNoCase(name, "GameRulesMods")) {
            auto value = detail::trim(line.substr(eq + 1));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
            g.mods = value == "-" ? "-" : "";
            for (const auto& id : mc2::mods::split(value)) { if (!g.mods.empty()) g.mods += ','; g.mods += id; }
            continue;
        }
        if (const auto slot = findRangeSlot(name.substr(prefix.size()))) {
            if (!seenRange[*slot]) { seenRange[*slot] = true; setRangeSlotFromText(g, *slot, line.substr(eq + 1)); }
            continue;
        }
        const auto idx = find(name.substr(prefix.size()));
        if (!idx || seen[*idx] || kRules[*idx].key == "MechQuirks") continue;   // never remembered, so a hand-edited line cannot switch it on for every campaign
        seen[*idx] = true;
        setFromText(g, kRules[*idx], line.substr(eq + 1));
    }
}

// A mod's rules file (data/config/game_rules.cfg in the mod folder): lines "Key = value" (optional type letter and "GameRules" prefix, so an options.cfg
// line pastes in unchanged, and an optional trailing "// note"); "//", ";" and "#" start a comment line. The keys are the page's rules and the Advanced knobs;
// the same text is a player's ruleset file (rulesetText). It sets the rule DEFAULTS: stock < mod(s) in load order < the player's own
// options.cfg keys (loadCfgText, applied after this). A bad line (unknown rule, garbage or out-of-range value) is reported in `problems` and
// skipped; the rest of the file still applies. `changed` receives "Key=value" for each line applied.
inline void applyModRulesText(GameRules& g, std::string_view text, std::vector<std::string>& changed, std::vector<std::string>& problems) {
    constexpr std::string_view prefix = "GameRules";
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = detail::trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.empty() || line.starts_with("//") || line.starts_with(';') || line.starts_with('#')) continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) { problems.push_back("'" + std::string(line) + "': no '='"); continue; }
        std::string_view name = detail::trim(line.substr(0, eq));
        const std::size_t sp = name.find_last_of(" \t");
        if (sp != std::string_view::npos) name = name.substr(sp + 1);
        if (name.size() > prefix.size() && detail::equalsNoCase(name.substr(0, prefix.size()), prefix)) name.remove_prefix(prefix.size());
        const std::optional<Rule> rule = findAny(name);
        const std::optional<int> slot = rule ? std::nullopt : findRangeSlot(name);
        if (!rule && !slot) { problems.push_back("'" + std::string(line) + "': unknown rule '" + std::string(name) + "'"); continue; }
        std::string_view value = line.substr(eq + 1);
        if (const std::size_t note = value.find("//"); note != std::string_view::npos) value = value.substr(0, note);   // "HeatDissipation = 120  // stock 100"
        if (slot) {
            const Verdict rv = setRangeSlotFromText(g, *slot, value);
            if (rv != Verdict::Ok) { problems.push_back("'" + std::string(line) + "': value is " + (rv == Verdict::OutOfRange ? "out of range" : "not a number")); continue; }
            changed.push_back(rangeSlotKey(*slot) + "=" + std::to_string(g.weaponRange[static_cast<std::size_t>(*slot)]));
            continue;
        }
        const Verdict v = setFromText(g, *rule, value);
        if (v != Verdict::Ok) { problems.push_back("'" + std::string(line) + "': value is " + (v == Verdict::OutOfRange ? "out of range" : "not a number")); continue; }
        changed.push_back(std::string(rule->key) + "=" + std::to_string(getLong(g, *rule)));
    }
}

// The campaign save block. Written only when a rule differs from today's behaviour, so a default campaign saves byte-identically to older builds,
// and read key by key: an absent key (an old save) or an out-of-range value keeps the default. Old builds ignore the unknown block. A typed line
// whose value is not a number reads as 0 through FitIniFile (atol): only the program writes this block, and the hand-edited file is options.cfg
// (loadCfgText above, which does reject garbage).
inline constexpr const char* kFitBlock = "GameRules";

template <class File>
void writeFit(File& file, const GameRules& g, bool force = false) {
    if (!force && g == GameRules{}) return;   // force: a save that must record the AI mode even when every rule is a default
    file.writeBlock(kFitBlock);
    if (!g.mods.empty()) file.writeIdString("Mods", g.mods.c_str());   // "-" is written as stored: an explicit empty selection is never migrated
    for (const Rule& r : kRules) {
        if ((r.key == "PilotOnly" && !g.pilotOnly) || (r.key == "MechQuirks" && !g.mechQuirks)) continue;   // only when on: every other save stays byte-identical
        if (r.kind == Kind::Bool) file.writeIdBoolean(r.key, g.*(r.b));
        else file.writeIdLong(r.key, g.*(r.l));
    }
    // Advanced knobs are written only when changed: a save of an unmodified ruleset is byte-identical to one from before they existed.
    const GameRules stock;
    for (const Rule& r : kAdvancedRules)
        if (getLong(g, r) != getLong(stock, r)) file.writeIdLong(r.key, g.*(r.l));
    // Weapon ranges (meters), only the slots a player changed.
    for (int s = 0; s < kRangeSlots; ++s)
        if (g.weaponRange[static_cast<std::size_t>(s)] != 0) file.writeIdLong(rangeSlotKey(s).c_str(), g.weaponRange[static_cast<std::size_t>(s)]);
}

// Returns the rules found in `file` (defaults when the block or a key is missing). The file position is left inside the block when it exists.
template <class File>
GameRules readFit(File& file) {
    GameRules g;
    if (file.seekBlock(kFitBlock) != 0) return g;
    char mods[4096] = {};
    if (file.readIdString("Mods", mods, sizeof(mods) - 1) == 0) {
        if (std::string_view(mods) == "-") g.mods = "-";   // the explicit empty selection
        else for (const auto& id : mc2::mods::split(mods)) { if (!g.mods.empty()) g.mods += ','; g.mods += id; }
    }
    for (const Rule& r : kRules) {
        if (r.kind == Kind::Bool) {
            bool v = g.*(r.b);
            if (file.readIdBoolean(r.key, v) == 0) g.*(r.b) = v;
        } else {
            long v = 0;
            if (file.readIdLong(r.key, v) == 0) setLong(g, r, v);
        }
    }
    for (const Rule& r : kAdvancedRules) {   // absent in every save that never changed them: stock
        long v = 0;
        if (file.readIdLong(r.key, v) == 0) setLong(g, r, v);
    }
    for (int s = 0; s < kRangeSlots; ++s) {   // absent unless a player changed it: stock
        long v = 0;
        if (file.readIdLong(rangeSlotKey(s).c_str(), v) == 0) setRangeSlot(g, s, v);
    }
    return g;
}

// True when the block names the AI mode: a save written before the mode was recorded has no key and keeps the running mode.
template <class File>
bool fitHasAi(File& file) {
    long v = 0;
    return file.seekBlock(kFitBlock) == 0 && file.readIdLong("AI", v) == 0;
}

// Missing is not empty. A block without Mods (or no block) was saved before add-on selection and ran with `legacy`: the launcher
// toggles and every add-on the older builds auto-mounted. The selection is restored once and then saved; nothing to restore (a
// stock or harness install) leaves the save exactly as it was.
inline void migrateLegacyMods(GameRules& g, std::string_view legacy) {
    if (!g.mods.empty()) return;   // a selection (a list, or "-" for explicitly none) is never migrated
    g.mods = legacy;
}

// readFit with that migration; `legacy` is a callable returning the selection (legacyCampaignMods, defined in code/prefs_io.cpp).
std::string legacyCampaignMods();
// A direct (no-campaign) mission start: publishes stock < mod rule defaults < the player's options.cfg keys, with the quickstart AI, and logs the
// [GAME_RULES] snapshot line when it differs from the default one already printed (defined in code/prefs_io.cpp).
void publishDirectStartRules(bool networked);
template <class File, class Legacy>
GameRules readFit(File& file, Legacy&& legacy) {
    GameRules g = readFit(file);
    migrateLegacyMods(g, legacy());
    return g;
}

// A player's ruleset file: every rule of the page and every Advanced knob as "Key = value", each with its stock value and range in a trailing
// note, so the file reads as its own documentation. The text is also a valid mod game_rules.cfg (applyModRulesText), so a ruleset can ship as a
// mod. The mod selection is not part of a ruleset. See docs/game-rulesets.md.
inline std::string rulesetText(const GameRules& g) {
    const GameRules stock;
    std::string out =
        "// MechCommander 2 ruleset. One \"Key = value\" per line; the note after // is the stock value and the allowed range.\n"
        "// A line may be deleted: a missing key keeps the stock value. Use this file as a ruleset (Game Rules -> Advanced -> Load ruleset)\n"
        "// or ship it as data/config/game_rules.cfg in a mod.\n";
    const auto line = [&](const Rule& r) {
        std::string key(r.key);
        const long v = getLong(g, r), s = getLong(stock, r);
        out += key + " = " + (r.kind == Kind::Bool ? (v ? "TRUE" : "FALSE") : std::to_string(v));
        out += "    // stock " + (r.kind == Kind::Bool ? std::string(s ? "TRUE" : "FALSE") : std::to_string(s));
        if (r.kind != Kind::Bool) out += ", " + std::to_string(r.lo) + ".." + std::to_string(r.hi);
        out += "\n";
    };
    out += "\n// Game rules\n";
    for (const Rule& r : kRules)
        if (r.key != "MechQuirks" || g.mechQuirks) line(r);   // off is not written: an exported ruleset of today stays as it was
    std::string_view group;
    for (std::size_t i = 0; i < kAdvancedCount; ++i) {
        if (kAdvancedInfo[i].group != group) { group = kAdvancedInfo[i].group; out += "\n// Advanced: " + std::string(group) + "\n"; }
        line(kAdvancedRules[i]);
    }
    out += "\n// Advanced: weapon ranges. Maximum reach in meters of each weapon class's Short / Medium / Long band; 0 = stock (the game data's\n"
           "// value), otherwise " + std::to_string(kRangeMin) + ".." + std::to_string(kRangeMax) + " in steps of " + std::to_string(kRangeStep) + ", each band longer than the one before.\n";
    for (int s = 0; s < kRangeSlots; ++s)
        out += rangeSlotKey(s) + " = " + std::to_string(g.weaponRange[static_cast<std::size_t>(s)]) + "\n";
    return out;
}

// The immutable snapshot the simulation reads, published at mission start (Mission::init) and again by loadLogistics after an in-mission save is
// restored (the first point the saved rules are read; the old mission's snapshot stays current until then, so nothing may read current() while a
// load is running), mirroring mc2::options::current(). Publish only while no sim tick runs. A tool that never publishes sees the defaults.
inline GameRules g_current{};
inline const GameRules& current() { return g_current; }
inline bool g_published = false;
inline void publish(const GameRules& g) { g_current = g; g_published = true; }
inline bool g_savingMission = false;   // true only while a save made inside a running mission writes the logistics block: then current() is the rules the mission runs
inline bool campaignToggle(std::string_view id, bool launcher) { return g_published ? mc2::mods::selected(g_current.mods, id) : launcher; }

// What a mission start publishes: the campaign / skirmish rules for a solo game, the defaults for any networked one (legacy MPlayer or the
// lockstep mc2::net session): the wire carries no rules, so every peer must simulate the same ones.
inline GameRules rulesToPublish(bool networked, const GameRules& g) { return networked ? GameRules{} : g; }

// A ground vehicle fires from a weapon node only when the appearance gave one (node >= 0) that is not recycling. Node indices run after the smoke
// nodes (2..5 for four weapon nodes), so no fixed upper bound: the appearance reports a non-node index as recycling for ever (9999).
// A mech location (arm 5, leg 7, ...) aimed at a vehicle lands on one of its four sides (front, left, right, rear): no random draw, same on every peer.
inline long vehicleHitSide(long location, long numLocations) { return location >= numLocations ? location % 4 : location; }
inline bool vehicleMuzzleRefused(long node, float recycleTime) { return node < 0 || recycleTime > 0.0f; }

}  // namespace mc2::rules
