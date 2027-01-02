#include "code/atomic_text_write.h"
#include "../../mclib/campaign_mod_catalogue.h"
// Trigger: code/game_rules.h, the [GameRules] campaign save block (LogisticsMissionInfo::save/load) and the options.cfg GameRules keys.
// rules-core: nothing reads the rules for gameplay yet, so these pin the defaults, the descriptor table, validation, persistence and the
// "an old save without the block plays under today's rules" boundary.
#include "doctest.h"

#define private public
#include "logisticsmissioninfo.h"
#undef private
#include "game_rules.h"
#include "campaign_choices.h"
#include "purchase_catalog.h"
#include "heat_model.h"
#include "../../gui/dropdown_hit_test.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "inifile.h"
#include "Gates/preferences_cfg.h"
#include "Gates/preferences_values.h"

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

using namespace mc2::rules;

namespace {
// Other cases in the binary publish rules and leave them published; a save then records the running mode. These cases
// assert the unpublished (default) save, so each runs with the rules unpublished and restores them after.
struct Unpublished {
    bool was = g_published;
    GameRules current = g_current;
    Unpublished() { g_published = false; }
    ~Unpublished() { g_current = current; g_published = was; }
};
// Writes `info` the way LogisticsData::save does (the General block opened by the caller, then the campaign info) and returns the file text.
std::string saveToFile(LogisticsMissionInfo& info, const char* name) {
    const std::string path = std::string(name) + ".fit";
    FitIniFile out;
    REQUIRE(out.create(path.c_str()) == NO_ERR);
    out.writeBlock("General");
    info.save(out);
    out.close();
    return path;
}
bool hasRulesBlock(const std::string& path) {
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    const bool has = in.seekBlock("GameRules") == NO_ERR;
    in.close();
    return has;
}
}  // namespace

TEST_CASE("game rules: defaults equal today's behaviour") {
    const GameRules g;
    CHECK(g.dropLimitMode == kDropTonnage);
    CHECK_FALSE(g.dropWeightPurchase);
    CHECK(g.heat == kHeatMC2);
    CHECK(g.ammoExplosions == kAmmoExplMC2);
    // Shipped called-shot behaviour is floors ON: the rule default follows the MC2_CALLED_SHOT_FIX gate default (Gates/gate_rows_0.inc).
    {
        mc2::gate::ScopedOverride<"MC2_CALLED_SHOT_FIX"> defaults(nullptr);
        CHECK(g.calledShots == (mc2::gate::get<"MC2_CALLED_SHOT_FIX">() ? kCalledFloors : kCalledClassic));
    }
    CHECK(g.calledShots == kCalledFloors);
    CHECK(g.pilotSkillWeight == 100);
    CHECK(g.salvage == kSalvageMC2);
    CHECK(g.cbillMultiplier == 100);
    // Unlimited ammo is a player preference, not a rule: the struct must not shadow it (the dialog shows the Preferences value).
    CHECK(find("UnlimitedAmmo") == std::nullopt);
    // Every default that has a real source today (the table rows below have none yet: the consumer lanes add theirs) matches it.
    // The defaults a later lane makes live (heat, ammo, called shots, salvage, C-Bills) are pinned by that lane's own source.
    // Every table row's default sits inside its own range, keys are unique and findable in any case.
    for (std::size_t i = 0; i < kRuleCount; ++i) {
        const long v = getLong(g, kRules[i]);
        CHECK(v >= kRules[i].lo);
        CHECK(v <= kRules[i].hi);
        CHECK(find(kRules[i].key) == i);
    }
    CHECK(find("heat") == find("HEAT"));
}

TEST_CASE("game rules: range rejection leaves the field untouched") {
    GameRules g;
    const Rule* cbill = &kRules[find("CBillMultiplier").value()];
    CHECK(setLong(g, *cbill, 201) == Verdict::OutOfRange);
    CHECK(setLong(g, *cbill, 49) == Verdict::OutOfRange);
    CHECK(g.cbillMultiplier == 100);
    CHECK(setLong(g, *cbill, 50) == Verdict::Ok);
    CHECK(g.cbillMultiplier == 50);
    CHECK(setFromText(g, *cbill, "abc") == Verdict::Garbage);
    CHECK(setFromText(g, *cbill, "150x") == Verdict::Garbage);
    CHECK(setFromText(g, *cbill, " 150 ") == Verdict::Ok);
    CHECK(g.cbillMultiplier == 150);
    const Rule* heat = &kRules[find("Heat").value()];
    CHECK(setLong(g, *heat, 3) == Verdict::OutOfRange);
    CHECK(setLong(g, *heat, -1) == Verdict::OutOfRange);
    CHECK(g.heat == kHeatMC2);
    const Rule* purchase = &kRules[find("DropWeightPurchase").value()];
    CHECK(setFromText(g, *purchase, "TRUE") == Verdict::Ok);
    CHECK(g.dropWeightPurchase);
    CHECK(setFromText(g, *purchase, "2") == Verdict::OutOfRange);
    CHECK(g.dropWeightPurchase);
    CHECK(setFromText(g, *purchase, "maybe") == Verdict::Garbage);
    CHECK(g.dropWeightPurchase);

    GameRules bad;
    bad.heat = 9;
    bad.cbillMultiplier = 5;
    bad.salvage = kSalvageScarce;
    CHECK(sanitize(bad) == 2);
    CHECK(bad.heat == kHeatMC2);
    CHECK(bad.cbillMultiplier == 100);
    CHECK(bad.salvage == kSalvageScarce);
}

TEST_CASE("game rules: unknown keys are ignored and the BattleTech preset round trips") {
    CHECK_FALSE(find("NoSuchRule").has_value());
    CHECK_FALSE(find("").has_value());

    const GameRules preset = battleTechPreset();
    CHECK_FALSE(preset == GameRules{});
    GameRules viaText;
    for (const Rule& r : kRules)
        CHECK(setFromText(viaText, r, std::to_string(getLong(preset, r))) == Verdict::Ok);
    CHECK(viaText == preset);
    // Every preset value is inside its range (the owner will retune the numbers, not the shape).
    GameRules copy = preset;
    CHECK(sanitize(copy) == 0);
}

TEST_CASE("game rules: campaign save round trip through LogisticsMissionInfo") {
    LogisticsMissionInfo info;
    info.setRules(battleTechPreset());
    const std::string path = saveToFile(info, "game_rules_roundtrip");
    CHECK(hasRulesBlock(path));

    // load() reads the rules even for a save that names no campaign file (a skirmish save); the starting rules are wiped first.
    LogisticsMissionInfo loaded;
    GameRules other;
    other.heat = kHeatOff;
    loaded.setRules(other);
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    CHECK(loaded.load(in).has_value());
    in.close();
    auto expected = battleTechPreset();
    migrateLegacyMods(expected, legacyCampaignMods());
    CHECK(loaded.getRules() == expected);
    std::remove(path.c_str());
}

TEST_CASE("game rules: a save records the running AI mode, and a save without it reports none") {
    const bool wasPublished = g_published;
    const GameRules wasCurrent = g_current;
    for (long ai : {1L, 0L}) {
        GameRules running;
        running.ai = ai;
        publish(running);
        LogisticsMissionInfo info;   // its own rules stay default: the running mode must still be saved
        g_savingMission = true;      // inside a mission; between missions the campaign's own AI is kept (next case)
        const std::string path = saveToFile(info, "game_rules_ai_mode");
        g_savingMission = false;
        LogisticsMissionInfo loaded;
        FitIniFile in;
        REQUIRE(in.open(path.c_str()) == NO_ERR);
        CHECK(loaded.load(in).has_value());
        in.close();
        std::remove(path.c_str());
        CHECK(loaded.rulesHadAi());
        CHECK(loaded.getRules().ai == ai);
    }
    {   // a save between missions keeps the AI chosen in the bay, not the last mission's published one
        GameRules last;
        last.ai = 1;
        publish(last);
        LogisticsMissionInfo chosen;
        GameRules campaign;
        campaign.ai = 0;
        chosen.setRules(campaign);
        const std::string between = saveToFile(chosen, "game_rules_ai_between");
        FitIniFile back;
        REQUIRE(back.open(between.c_str()) == NO_ERR);
        CHECK(readFit(back).ai == 0);
        back.close();
        std::remove(between.c_str());
    }
    g_published = false;   // a save from before the mode was recorded
    LogisticsMissionInfo info;
    const std::string path = saveToFile(info, "game_rules_ai_old");
    LogisticsMissionInfo loaded;
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    CHECK(loaded.load(in).has_value());
    in.close();
    std::remove(path.c_str());
    CHECK_FALSE(loaded.rulesHadAi());
    g_current = wasCurrent;
    g_published = wasPublished;
}

TEST_CASE("game rules: an old save without GameRules loads with the defaults and default saves stay byte-identical") {
    LogisticsMissionInfo info;
    const std::string path = saveToFile(info, "game_rules_old_save");
    CHECK_FALSE(hasRulesBlock(path));   // a default campaign writes no block: identical to a pre-rules save

    LogisticsMissionInfo loaded;
    loaded.setRules(battleTechPreset());   // stale rules from the previous campaign must not leak into an old save
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    CHECK(loaded.load(in).has_value());
    in.close();
    auto expected = GameRules{};
    migrateLegacyMods(expected, legacyCampaignMods());
    CHECK(loaded.getRules() == expected);
    std::remove(path.c_str());
}

TEST_CASE("game rules: a partly damaged GameRules block keeps the good keys and defaults the bad ones") {
    const std::string path = "game_rules_damaged.fit";
    {
        FitIniFile out;
        REQUIRE(out.create(path.c_str()) == NO_ERR);
        out.writeBlock("GameRules");
        out.writeIdLong("Heat", 2);
        out.writeIdLong("CBillMultiplier", 900);   // out of range
        out.writeIdLong("FutureRule", 7);          // unknown key from a newer build
        out.close();
    }
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    const GameRules g = readFit(in);
    in.close();
    std::remove(path.c_str());
    CHECK(g.heat == kHeatHarsh);
    CHECK(g.cbillMultiplier == 100);
    CHECK(g.dropLimitMode == kDropTonnage);
}

TEST_CASE("game rules: options.cfg keys round trip garbage and out-of-range values keep the default") {
    using namespace mc2::options;
    auto snapshot = preferenceSnapshot(Preferences{}, RenderOptions{});
    const auto base = snapshot.size();
    for (const auto& e : cfgEntries(battleTechPreset())) snapshot.push_back({e.key, e.text, e.type});
    bool sawKey = false;
    for (const auto& v : snapshot) sawKey |= v.key == "GameRulesHeat" && v.text == "2" && v.type == 'l';
    CHECK(sawKey);
    CHECK(snapshot.size() == base + kRuleCount - 2 + kRangeSlots + 1);   // all but PilotOnly and MechQuirks, which are chosen per campaign
    const std::string text = rewritePreferences("", {}, snapshot);
    GameRules reloaded;
    loadCfgText(reloaded, text);
    CHECK(reloaded == battleTechPreset());
    // The Preferences loader still reads its own keys from the same text and ignores the rule keys.
    Preferences p;
    FitIniFile file;
    REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
    loadPreferences(file, p);
    file.close();
    CHECK(p.useUnlimitedAmmo == Preferences{}.useUnlimitedAmmo);

    // No keys at all (an old options.cfg) leaves today's defaults.
    GameRules fresh;
    loadCfgText(fresh, "FITini\n[MechCommander2]\nl MusicVolume = 10\nFITend\n");
    CHECK(fresh == GameRules{});
    CHECK_FALSE(fresh.purchaseVehicles);
    CHECK_FALSE(GameRules{}.purchaseVehicles); // new campaign, before any options are read
    GameRules explicitOn;
    loadCfgText(explicitOn, "b GameRulesPurchaseVehicles = true\n");
    CHECK(explicitOn.purchaseVehicles);
    GameRules explicitOff;
    loadCfgText(explicitOff, "b GameRulesPurchaseVehicles = false\n");
    CHECK_FALSE(explicitOff.purchaseVehicles); // preserve an intentional owner choice

    // Out of range, garbage (FitIniFile's atol would make these 0 = a valid non-default Heat Off / Called Off / Weight 0) and a bad bool: default stays.
    GameRules edited;
    loadCfgText(edited,
        "FITini\r\n[MechCommander2]\r\nl GameRulesHeat = 77\r\nl GameRulesCBillMultiplier = 120\r\n"
        "l GameRulesAmmoExplosions = abc\r\nl GameRulesCalledShots = 1x\r\nl GameRulesPilotSkillWeight = \r\n"
        "b GameRulesDropWeightPurchase = banana\r\nl gamerulessalvage = 0\r\nl GameRulesSalvage = 2\r\nFITend\r\n");
    CHECK(edited.heat == kHeatMC2);
    CHECK(edited.cbillMultiplier == 120);
    CHECK(edited.ammoExplosions == kAmmoExplMC2);
    CHECK(edited.calledShots == kCalledFloors);
    CHECK(edited.pilotSkillWeight == 100);
    CHECK_FALSE(edited.dropWeightPurchase);
    CHECK(edited.salvage == kSalvageGenerous);   // keys are case-insensitive and the first occurrence wins

    // A commented-out key is ignored and does not shadow the real one after it.
    GameRules commented;
    loadCfgText(commented, "// l GameRulesHeat = 2\r\n; l GameRulesCBillMultiplier = 60\r\n  # l GameRulesSalvage = 2\r\nl GameRulesHeat = 0\r\n");
    CHECK(commented.heat == kHeatOff);
    CHECK(commented.cbillMultiplier == 100);
    CHECK(commented.salvage == kSalvageMC2);
}

TEST_CASE("game rules: static layout labels and the publish decision") {
    for (const Rule& r : kRules)
        if (r.kind == Kind::Enum) {
            REQUIRE(r.labels != nullptr);
            CHECK(r.nLabels == static_cast<std::size_t>(r.hi + 1));
        }
    // A networked game (legacy MPlayer or the mc2::net lockstep session) publishes the defaults whatever the local rules say.
    CHECK(rulesToPublish(true, battleTechPreset()) == GameRules{});
    CHECK(rulesToPublish(false, battleTechPreset()) == battleTechPreset());
}

TEST_CASE("game rules: clear resets and a campaign save names its campaign file the rules read on that path") {
    LogisticsMissionInfo info;
    info.setRules(battleTechPreset());

    const std::string campaign = "game_rules_campaign_" + std::string(55, 'x') + ".fit";
    {
        FitIniFile out;
        REQUIRE(out.create(campaign.c_str()) == NO_ERR);
        out.writeBlock("Campaign");
        out.writeIdString("CampaignName", "rules test");
        out.writeIdLong("GroupCount", 1);
        out.writeBlock("Group0");
        out.writeIdLong("MissionCount", 0);
        out.close();
    }
    {   // init() starts with clear(), which must put the rules back to the defaults (clear() itself is not linkable through the private-public hack)
        FitIniFile campaignFile;
        REQUIRE(campaignFile.open(campaign.c_str()) == NO_ERR);
        info.setRules(battleTechPreset());
        REQUIRE(info.init(campaignFile).has_value());
        campaignFile.close();
        CHECK(info.getRules() == GameRules{});
    }
    const std::string save = "game_rules_campaign_save.fit";
    {
        FitIniFile out;
        REQUIRE(out.create(save.c_str()) == NO_ERR);
        out.writeBlock("General");
        out.writeIdString("CampaignFile", campaign.c_str());
        out.writeIdLong("CBills", 0);
        out.writeIdLong("Group", 0);
        out.writeIdLong("CompletedMissions", 0);
        out.writeBlock("AdditionalPurchaseFiles");
        writeFit(out, battleTechPreset());
        out.close();
    }
    LogisticsMissionInfo loaded;
    FitIniFile in;
    REQUIRE(in.open(save.c_str()) == NO_ERR);
    const auto r = loaded.load(in);
    in.close();
    std::remove(save.c_str());
    std::remove(campaign.c_str());
    REQUIRE(r.has_value());
    auto expected = battleTechPreset();
    migrateLegacyMods(expected, legacyCampaignMods());
    CHECK(loaded.getRules() == expected);   // the campaign-file path (logisticsmissioninfo.cpp, end of load), not the skirmish early return
}

TEST_CASE("game rules: a damaged campaign path is not a missing legacy key") {
    for (const auto& value : {std::string("unquoted"), "\"" + std::string(2001, 'a') + "\""}) {
        const auto text = "FITini\n[General]\nst CampaignFile = " + value + "\nl Group = 0\nFITend\n";
        FitIniFile in;
        REQUIRE(in.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
        LogisticsMissionInfo info;
        CHECK_FALSE(info.load(in).has_value());
    }
}

TEST_CASE("game rules: the published snapshot defaults and republishes") {
    CHECK(current() == GameRules{});
    publish(battleTechPreset());
    CHECK(current() == battleTechPreset());
    publish(GameRules{});
    CHECK(current() == GameRules{});
}

// Dialog contract (code/gamerulesdialog.cpp): the page supplies one value button per row of kRuleOfRow (every visible rule, the AI level,
// ammunition); the AI level list opens directly under its header and over the value buttons below it; DEFAULTS / BATTLETECH PRESET are
// plain assignments that the cfg text must round trip. Every rule's default option is identifiable as "MC2 Default" in the dialog.
TEST_CASE("game rules: dialog page rows equal the descriptor table presets round trip the default option says MC2 Default") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/defs/ui/packages/default/game/mcl_gamerules.fit", std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string page = ss.str();
    const std::string needle = "key = \"game.mcl_gamerules.button.row";
    std::size_t buttons = 0;
    for (std::size_t at = page.find(needle); at != std::string::npos; at = page.find(needle, at + 1)) ++buttons;
    CHECK(buttons == kRowCount);
    // The page rect ("rect = x,y,w,h") of the element whose key ends in `key`.
    struct Rect { int x, y, w, h; } ;
    auto rect = [&](const char* key) {
        const std::size_t k = page.find(std::string("key = \"game.mcl_gamerules.") + key + "\"");
        REQUIRE(k != std::string::npos);
        const std::size_t r = page.find("rect = \"", k);
        REQUIRE(r != std::string::npos);
        Rect out{0, 0, 0, 0};
        REQUIRE(sscanf(page.c_str() + r + 8, "%d,%d,%d,%d", &out.x, &out.y, &out.w, &out.h) == 4);
        return out;
    };
    const Rect header = rect("button.row10"), first = rect("button.ai_opt0"), last = rect("button.ai_opt3");
    CHECK(ruleOfRow(kDifficultySlot) == kRuleCount);         // row 10's value button is the level list's header
    CHECK(header.y + header.h == first.y);                   // the list opens directly under its header...
    CHECK(first.x == header.x);
    CHECK(first.w == header.w);                              // ...is as wide...
    const Rect list{first.x, first.y, last.x + last.w - first.x, last.y + last.h - first.y};
    CHECK(mc2::dropdown::covers(true, list, rect("button.row11")));   // ...and over the value buttons of the rows below it
    CHECK(mc2::dropdown::covers(true, list, rect("button.row12")));
    CHECK(mc2::dropdown::covers(true, list, rect("button.row13")));
    CHECK(ruleOfRow(kAmmoSlot) == kRuleCount);

    for (const GameRules& preset : {GameRules{}, battleTechPreset(), newCampaignDefaults()}) {
        std::string text;
        for (const CfgEntry& e : cfgEntries(preset)) text += e.key + "=" + e.text + "\n";
        GameRules back;
        loadCfgText(back, text);
        CHECK(back == preset);
    }

    const GameRules defaults;
    for (const Rule& r : kRules)
        if (r.kind == Kind::Enum && r.key != "AI")
            CHECK(std::string(r.labels[getLong(defaults, r) - r.lo]).rfind("MC2 Default", 0) == 0);
}

TEST_CASE("game rules: numeric rules are snapping sliders and the presets land on notches") {
    const std::size_t pilot = *find("PilotSkillWeight"), cbill = *find("CBillMultiplier"), step = *find("DropWeightStep");
    for (const Rule& r : kRules) CHECK(isSlider(r) == (r.kind == Kind::Int || r.kind == Kind::Percent));
    CHECK(!isSlider(kRules[*find("Heat")]));
    CHECK(!isSlider(kRules[*find("DropWeightPurchase")]));

    for (const Rule& r : kRules) {
        if (!isSlider(r)) continue;
        CHECK(valueFromSlider(r, 0) == r.lo);
        CHECK(valueFromSlider(r, kSliderRes) == r.hi);
        for (long v = r.lo; v <= r.hi; v += sliderStep(r)) CHECK(valueFromSlider(r, sliderFromValue(r, v)) == v);   // every notch round trips
        for (long pos = 0; pos <= kSliderRes; ++pos) {                                                             // any position snaps to an allowed value
            const long v = valueFromSlider(r, pos);
            CHECK(v >= r.lo);
            CHECK(v <= r.hi);
            CHECK((v - r.lo) % sliderStep(r) == 0);
        }
        // the dialog applies values through setLong: every snapped value is accepted
        GameRules g;
        CHECK(setLong(g, r, valueFromSlider(r, 437)) == Verdict::Ok);
    }
    // Percent rules snap to 25 % notches; Int rules to single steps.
    CHECK(valueFromSlider(kRules[pilot], 500) == 100);
    CHECK(valueFromSlider(kRules[pilot], 450) == 100);
    CHECK(valueFromSlider(kRules[cbill], 0) == 50);
    CHECK(valueFromSlider(kRules[cbill], 170) == 75);
    CHECK(valueFromSlider(kRules[step], 1000) == 50);
    // The default mark sits on a notch; the BattleTech preset values are on notches too.
    const GameRules d;
    for (std::size_t i : {pilot, cbill, step}) CHECK(valueFromSlider(kRules[i], sliderFromValue(kRules[i], getLong(d, kRules[i]))) == getLong(d, kRules[i]));
    const GameRules bt = battleTechPreset();
    for (std::size_t i : {pilot, cbill, step}) CHECK(valueFromSlider(kRules[i], sliderFromValue(kRules[i], getLong(bt, kRules[i]))) == getLong(bt, kRules[i]));
    // Keyboard: one notch per press, clamped at both ends; an off-grid hand-edited value starts from its nearest notch.
    CHECK(nudgeValue(kRules[pilot], 100, 1) == 125);
    CHECK(nudgeValue(kRules[pilot], 100, -1) == 75);
    CHECK(nudgeValue(kRules[pilot], 200, 1) == 200);
    CHECK(nudgeValue(kRules[cbill], 50, -1) == 50);
    CHECK(nudgeValue(kRules[step], 5, 1) == 6);
    CHECK(nudgeValue(kRules[step], 50, 1) == 50);
    CHECK(nudgeValue(kRules[step], 1, -1) == 1);
    CHECK(nudgeValue(kRules[pilot], 110, 1) == 125);
}

TEST_CASE("game rules: AI persists in options and campaign saves") {
    const Unpublished unpublished;
    GameRules smarter;
    loadCfgText(smarter, "l GameRulesAI = 1\n");
    CHECK(smarter.ai == 1);
    std::string text;
    for (const auto& e : cfgEntries(smarter)) text += e.key + "=" + e.text + "\n";
    GameRules back;
    loadCfgText(back, text);
    CHECK(back == smarter);
    LogisticsMissionInfo info;
    info.setRules(smarter);
    const auto path = saveToFile(info, "game_rules_ai");
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    LogisticsMissionInfo loaded;
    REQUIRE(loaded.load(in).has_value());
    in.close();
    CHECK(loaded.getRules().ai == 1);
    CHECK(GameRules{}.ai == 0);
    loadCfgText(back, "l GameRulesAI = 6\n");   // out of range: the old value stays
    CHECK(back.ai == 1);
    // An old Smarter save stores 1, which is now Magic Enhanced (same behaviour); the TechBrain levels are 2..5.
    CHECK(mc2::rules::aiLabel(1) == "Magic Enhanced");
    loadCfgText(back, "l GameRulesAI = 5\n");
    CHECK(back.ai == 5);
    CHECK(mc2::rules::aiLabel(5) == "TechBrain: Legend");
    std::remove(path.c_str());
}

TEST_CASE("game rules: campaign mods persist and override launcher choices") {
    GameRules chosen;
    chosen.mods = "magic-gamesys-tweaks,@purchase-all";
    std::string cfg;
    for (const auto& e : cfgEntries(chosen)) cfg += e.key + "=" + e.text + "\n";
    GameRules back;
    loadCfgText(back, cfg);
    CHECK(back == chosen);
    LogisticsMissionInfo info;
    info.setRules(chosen);
    const auto path = saveToFile(info, "game_rules_mods");
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    CHECK(readFit(in) == chosen);
    in.close();
    std::remove(path.c_str());
    publish(chosen);
    CHECK(campaignToggle("@purchase-all", false));
    CHECK_FALSE(campaignToggle("@infinite-money", true));
    publish(GameRules{});
    CHECK_FALSE(campaignToggle("@purchase-all", true));
    CHECK(rulesToPublish(true, chosen).mods.empty());
}

// Owner, 11-26 (saves study P1-1): a NEW campaign starts with both Magic gameplay packs on; owner 12-03: and the Magic Enhanced AI. Only the
// new-campaign paths read newCampaignDefaults(); GameRules{} stays the old-save and networked baseline.
TEST_CASE("game rules: new campaigns default to the Magic packs and old saves keep theirs") {
    const Unpublished unpublished;   // the save stamps a running mission's AI; none runs here
    const GameRules fresh = newCampaignDefaults();
    CHECK(mc2::mods::split(fresh.mods) == std::vector<std::string>({"compat-core"}));
    CHECK(fresh.ai == 0);   // fully vanilla (owner 12-11)
    CHECK(newCampaignDefaults(false).ai == 1);   // a mod campaign starts on the Magic AI
    CHECK(newCampaignDefaults(false).mods == fresh.mods);   // and still no rebalance pack
    // stock vs mod comes from the mod the rules start from; the mounted mod only when none is known
    CHECK(stockCampaignFor(std::string(), "some_mod"));            // staged/session stock, another mod mounted
    CHECK(!stockCampaignFor(std::string("some_mod"), ""));         // staged/session mod, stock mounted
    CHECK(stockCampaignFor(std::nullopt, ""));
    CHECK(!stockCampaignFor(std::nullopt, "some_mod"));
    GameRules stock = fresh;
    stock.mods.clear();
    stock.ai = 0;
    CHECK(stock == GameRules{});   // every other rule value is the stock default
    CHECK(GameRules{}.mods.empty());
    CHECK(rulesToPublish(true, fresh) == GameRules{});   // a networked game never inherits the packs
    CHECK(rulesToPublish(false, fresh) == fresh);

    LogisticsMissionInfo info;
    info.setRules(fresh);
    const std::string path = saveToFile(info, "game_rules_new_campaign");
    CHECK(hasRulesBlock(path));   // a new campaign records its packs
    LogisticsMissionInfo loaded;
    loaded.setRules(GameRules{});
    FitIniFile in;
    REQUIRE(in.open(path.c_str()) == NO_ERR);
    CHECK(loaded.load(in).has_value());
    in.close();
    CHECK(loaded.getRules() == fresh);
    std::remove(path.c_str());

    // A save from before the Mods key (other rules, no packs) reads back exactly as saved.
    GameRules older;
    older.heat = kHeatHarsh;
    info.setRules(older);
    const std::string oldPath = saveToFile(info, "game_rules_no_mods_key");
    FitIniFile old;
    REQUIRE(old.open(oldPath.c_str()) == NO_ERR);
    CHECK(readFit(old) == older);
    old.close();
    std::remove(oldPath.c_str());
}

TEST_CASE("game rules: campaign mod conflicts and campaign-only ladder selection") {
    namespace fs = std::filesystem;
    const fs::path root = "game_rules_mod_fixture";
    fs::create_directories(root / "first/data/objects");
    fs::create_directories(root / "second/data/objects");
    fs::create_directories(root / "visual/data/effects");
    fs::create_directories(root / "campaign/data/missions");
    for (const auto& id : {"first", "second", "visual", "campaign", "sample_equipment", "sample_variant", "sample_new_variant", "mw5_mechs", "mw5-vehicles", "bt2018_mechs"}) {
        fs::create_directories(root / id);
        std::ofstream manifest(root / id / "mod.json");
        manifest << "{\"id\":\"" << id << "\",\"type\":\"" << (std::string(id) == "campaign" ? "campaign" : "assets")
                 << "\",\"description\":\"Test description\"}";
    }
    std::ofstream(root / "first/data/objects/CompBas.csv") << "first";
    std::ofstream(root / "second/data/objects/compbas.csv") << "second";
    std::ofstream(root / "visual/data/effects/Fireball.json") << "visual";
    for (const auto& id : {"sample_equipment", "sample_variant", "sample_new_variant", "mc2x-compat", "mco-compat", "mw5_mechs", "mw5-vehicles", "bt2018_mechs"}) {
        fs::create_directories(root / id / "data/objects");
        std::ofstream(root / id / "data/objects/compbas.csv") << "hidden";
    }
    for (const auto& id : {"mc2x-compat", "mco-compat"}) {
        fs::create_directories(root / id / "data/objects");
        std::ofstream(root / id / "mod.json") << "{\"id\":\"" << id << "\",\"type\":\"dependency\"}";
        std::ofstream(root / id / "data/objects/base.csv") << id;
    }
    // The art add-on ("visual") is a player choice like the gameplay ones; a texture pack is not (Graphics Options owns it).
    fs::create_directories(root / "hires");
    std::ofstream(root / "hires/mod.json") << "{\"id\":\"hires\",\"type\":\"assets\",\"radioGroup\":\"texture-quality\"}";
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 5);
    CHECK(addons[4].id == "visual");
    CHECK(addons[0].description == "Test description");
    // MC2X/MCO mechs and models are selectable for a stock campaign and reach the mounted deps.
    CHECK(addons[1].id == "mc2x-compat");
    CHECK(addons[2].id == "mco-compat");
    CHECK(mc2::mods::dependencies("", "mc2x-compat", addons) == "mc2x-compat");
    CHECK(mc2::mods::conflict(addons[3], addons, "first").find("data/objects/compbas.csv") != std::string::npos);
    CHECK(mc2::mods::conflict(addons[3], addons, "").empty());
    CHECK(mc2::mods::dependencies("first,hires", "second,visual,@purchase-all", addons) == "second,visual,hires");
    CHECK(mc2::mods::dependencies("first,visual,hires", "", addons) == "hires");
    CHECK(mc2::mods::split("../escape,first").size() == 1);
    std::string selection;
    mc2::mods::toggle(selection, "first");
    CHECK(mc2::mods::selected(selection, "first"));
    mc2::mods::toggle(selection, "first");
    CHECK(selection.empty());
    fs::create_directories(root / "shared/data/missions");
    std::ofstream(root / "shared/mod.json") << R"({"hidden":true})";
    std::ofstream(root / "shared/data/missions/gamesys.fit") << "shared";
    for (const auto* id : {"first", "visual"})
        std::ofstream(root / id / "mod.json") << R"({"dependencies":["shared"]})";
    const auto linked = mc2::mods::catalogue(root);
    REQUIRE(linked.size() == 5);
    CHECK(mc2::mods::conflict(linked[4], linked, "first").empty());
    CHECK(mc2::mods::dependencies("first,shared,hires", "", linked) == "hires");
    CHECK(mc2::mods::dependencies("first,shared,hires", "visual", linked) == "visual,shared,hires");
    std::ofstream(root / "visual/mod.json") << R"({"dependencies":["shared","second","shared"]})";
    CHECK(mc2::mods::dependencies("", "visual", mc2::mods::catalogue(root)) == "visual,shared,second");
    fs::remove_all(root);
}

TEST_CASE("game rules: one numbered shared archive named by two manifest formats is not a conflict") {
    namespace fs = std::filesystem;
    const fs::path top = "game_rules_shared_part_fixture", root = top / "mods";
    fs::remove_all(top);
    fs::create_directories(root / "a");
    fs::create_directories(root / "b");
    fs::create_directories(top / "paks");
    std::ofstream(root / "a/mod.json") << R"({"id":"a"})";
    std::ofstream(root / "b/mod.json") << R"({"id":"b"})";
    std::ofstream(root / "a/.release-packs") << "paks/shared-5-2.mc2pak\n";
    std::ofstream(root / "b/.release-shared") << "shared-5\n";
    std::string error;
    for (const char* name : {"shared-5", "shared-5-2"}) {
        mc2::vfs::PakWriter writer((top / "paks" / (std::string(name) + ".mc2pak")).string(), {{"unit", "0000000000000000", 0, 0}});
        REQUIRE(writer.add(std::string("data/") + name + ".fit", "unit", std::vector<uint8_t>{'x'}, &error));
        REQUIRE(writer.finish(&error));
    }
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 2);
    CHECK(mc2::mods::conflict(addons[0], addons, "b").empty());
    fs::remove_all(top);
}

TEST_CASE("game rules: the legacy save migration never auto-mounts Remastered Buildings (Classic buildings stay the default on load)") {
    // A save or mission with no Mods selection migrates every add-on older builds auto-mounted; remastered-buildings is opt-in only.
    CHECK_FALSE(mc2::mods::legacyAutoMounted("remastered-buildings"));
    // A campaign saved with a looks-only pack loads without it; one with mechs or rules does not.
    for (const char* id : {"remastered-buildings", "remastered-trees", "modern-tree-pack-v1"}) CHECK(mc2::mods::looksOnly(id));
    for (const char* id : {"mw5_mechs", "magic-gamesys-tweaks", "compat-core", ""}) CHECK_FALSE(mc2::mods::looksOnly(id));
    CHECK_FALSE(mc2::mods::legacyAutoMounted("compat-core"));
    CHECK_FALSE(mc2::mods::legacyAutoMounted("mc2x-compat"));
    CHECK_FALSE(mc2::mods::legacyAutoMounted("mco-compat"));
    CHECK(mc2::mods::legacyAutoMounted("magic-ballistic-weapons"));
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "mc2_legacy_remastered_buildings";
    fs::remove_all(root);
    fs::create_directories(root / "remastered-buildings/data/model_overrides");
    std::ofstream(root / "remastered-buildings/mod.json") << "{\"id\":\"remastered-buildings\",\"type\":\"assets\"}";
    std::ofstream(root / "remastered-buildings/data/model_overrides/models.json") << "{}";
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 1);
    std::string legacy;
    for (const auto& addon : addons) if (mc2::mods::legacyAutoMounted(addon.id)) mc2::mods::toggle(legacy, addon.id);
    CHECK(legacy.empty());
    // The explicit pick under Game Rules > MODS still mounts it.
    CHECK(mc2::mods::dependencies("", "remastered-buildings", addons) == "remastered-buildings");
    fs::remove_all(root);
}

TEST_CASE("game rules: a mod.json key of another type falls back to its default instead of closing the game") {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "mc2_mod_json_wrong_types";
    fs::remove_all(root);
    fs::create_directories(root / "odd-types");
    std::ofstream(root / "odd-types/mod.json") << "{\"name\":null,\"hidden\":1,\"description\":5,\"type\":[1]}";
    const auto addons = mc2::mods::catalogue(root);   // threw nlohmann::json::type_error
    REQUIRE(addons.size() == 1);
    CHECK(addons[0].name == "odd-types");
    fs::remove_all(root);
}

TEST_CASE("game rules: an MCO campaign session with MC2X selected mounts only mco-compat") {
    CHECK(mc2::mods::withCampaignBase("magic-ballistic-weapons,mc2x-compat", "mco-compat") == "magic-ballistic-weapons,mco-compat");
    CHECK(mc2::mods::withCampaignBase("mc2x-compat,mco-compat", "mco-compat") == "mco-compat");
    CHECK(mc2::mods::withCampaignBase("mc2x-compat", "") == "mc2x-compat");   // stock campaign: the player's pick stays
    // The shared compat-core is not a per-campaign base: the one-base rule keeps it, and expandDependencies then mounts it below the extra.
    CHECK(mc2::mods::withCampaignBase("compat-core,mc2x-compat", "mco-compat") == "compat-core,mco-compat");
    auto stacked = mc2::mods::split(mc2::mods::withCampaignBase("compat-core,mc2x-compat", "mco-compat"));
    mc2::mods::expandDependencies(stacked, [](const std::string& id) { return id == "mco-compat" ? std::vector<std::string>{"compat-core"} : std::vector<std::string>{}; });
    CHECK(stacked == std::vector<std::string>{"mco-compat", "compat-core"});
}

TEST_CASE("game rules: a stock campaign keeps stock props, while pack mechs and vehicles stay") {
    const std::set<std::string> pack{"data/tgl/atlasleftarm.tgl", "data/tgl/anihilator.agl", "data/objects/apc.csv"};
    const std::set<std::string> stock{"data/tgl/hangar.tgl", "data/tgl/hangardamx.tgl", "data/tgl/atlas.tgl", "data/tgl/atlasdam.tgl",
                                      "data/tgl/anihilator.tgl", "data/tgl/anihilatorfallbackwarddam.tgl", "data/tgl/apc.tgl", "data/tgl/apcx.tgl"};
    const auto inPack = [&](std::string_view k) { return pack.contains(std::string(k)); };
    const auto inStock = [&](std::string_view k) { return stock.contains(std::string(k)); };
    const auto drops = [&](std::string_view k) { return mc2::mods::replacesStockProp(k, inPack, inStock); };
    CHECK(drops("data/tgl/hangar.tgl"));
    CHECK(drops("data/tgl/hangardamx.tgl"));
    CHECK(!drops("data/tgl/atlas.tgl"));
    CHECK(!drops("data/tgl/atlasdam.tgl"));
    CHECK(!drops("data/tgl/anihilator.tgl"));
    CHECK(!drops("data/tgl/anihilatorfallbackwarddam.tgl"));
    CHECK(!drops("data/tgl/apc.tgl"));
    CHECK(!drops("data/tgl/apcx.tgl"));
    CHECK(!drops("data/tgl/newmech.tgl"));      // a pack addition has no stock file to protect
    CHECK(!drops("data/textures/hangar.tga"));  // only tgl models are covered
    // MODDING-12.5 S3: the files a tree/effect colour mod ships are never collateral of the guard, even with stock twins.
    std::set<std::string> stockWithColour = stock;
    const char* const colourKeys[] = {"data/model_overrides/models.json", "data/model_overrides/autumn_oak_7001_l0.glb",
                                      "data/model_overrides/autumn_oak_7001_l0.ktx2", "data/effects/defs/Howto_Plasma_hit.fxdef.json",
                                      "data/objects/effects_add.csv", "data/objects/effects.csv"};
    for (const char* k : colourKeys) stockWithColour.insert(k);
    const auto inStock2 = [&](std::string_view k) { return stockWithColour.contains(std::string(k)); };
    for (const char* k : colourKeys) CHECK(!mc2::mods::replacesStockProp(k, inPack, inStock2));
    CHECK(mc2::mods::replacesStockProp("data/tgl/hangar.tgl", inPack, inStock2));   // control
}

TEST_CASE("game rules: compat base and add-on overlap resolves by mount order (real mc2x-compat vs magic overlap)") {
    namespace fs = std::filesystem;
    const fs::path root = "game_rules_mod_overlap_fixture";
    // Real v0.4 overlap: mc2x-compat and magic-ballistic-weapons both ship these two object tables.
    const auto put = [&](const char* id, const char* type, const char* file) {
        fs::create_directories(root / id / "data/objects");
        std::ofstream(root / id / "mod.json") << "{\"id\":\"" << id << "\",\"type\":\"" << type << "\"}";
        std::ofstream(root / id / "data/objects" / file) << id;
    };
    for (const char* f : {"compbas.csv", "effects.csv"}) {
        put("mc2x-compat", "dependency", f);
        put("mco-compat", "dependency", f);
        put("magic-ballistic-weapons", "assets", f);
        put("other-weapons", "assets", f);
    }
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 4);
    const auto& magic = addons[0];
    const auto& mc2x = addons[1];
    REQUIRE(magic.id == "magic-ballistic-weapons");
    REQUIRE(mc2x.id == "mc2x-compat");
    CHECK(mc2::mods::conflict(magic, addons, "mc2x-compat").empty());
    CHECK(mc2::mods::conflict(mc2x, addons, "magic-ballistic-weapons").empty());
    // The add-on mounts ahead of the base whatever order the player ticked them in.
    CHECK(mc2::mods::dependencies("", "mc2x-compat,magic-ballistic-weapons", addons) == "magic-ballistic-weapons,mc2x-compat");
    // Real conflicts stay blocked: two add-ons, two compat bases.
    CHECK_FALSE(mc2::mods::conflict(magic, addons, "other-weapons").empty());
    CHECK_FALSE(mc2::mods::conflict(mc2x, addons, "mco-compat").empty());
    fs::remove_all(root);
}

TEST_CASE("game rules: compat-core is the one MODS pick; the hidden extras mount over it with their campaign") {
    namespace fs = std::filesystem;
    const fs::path root = "game_rules_compat_core_fixture";
    const auto put = [&](const char* id, const char* json) {
        fs::create_directories(root / id / "data/objects");
        std::ofstream(root / id / "mod.json") << json;
        std::ofstream(root / id / "data/objects/object2.pak") << id;
    };
    put("compat-core", R"({"id":"compat-core","type":"dependency"})");
    put("mc2x-compat", R"({"id":"mc2x-compat","type":"dependency","hidden":true,"dependencies":["compat-core"]})");
    put("mco-compat", R"({"id":"mco-compat","type":"dependency","hidden":true,"dependencies":["compat-core"]})");
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 1);
    CHECK(addons[0].id == "compat-core");
    CHECK(addons[0].base);
    const auto sub = [](const std::string& id) {
        return id == "mc2x-compat" || id == "mco-compat" ? std::vector<std::string>{"compat-core"} : std::vector<std::string>{};
    };
    // Campaign manifest names its extra: the core follows right below it.
    std::vector<std::string> deps{"cveg", "mc2x-compat"};
    mc2::mods::expandDependencies(deps, sub);
    CHECK(deps == std::vector<std::string>{"cveg", "mc2x-compat", "compat-core"});
    // A stock pick of the core saved in the rules, then an MCO campaign: the extra still wins over the core.
    deps = {"compat-core", "mco-compat"};
    mc2::mods::expandDependencies(deps, sub);
    CHECK(deps == std::vector<std::string>{"mco-compat", "compat-core"});
    // Sibling priority survives: parent declares {override, base}; override stays above base.
    deps = {"parent"};
    mc2::mods::expandDependencies(deps, [](const std::string& id) {
        return id == "parent" ? std::vector<std::string>{"override", "base"} : std::vector<std::string>{};
    });
    CHECK(deps == std::vector<std::string>{"parent", "override", "base"});
    // A dependency cycle terminates.
    deps = {"a", "b"};
    mc2::mods::expandDependencies(deps, [](const std::string& id) { return std::vector<std::string>{id == "a" ? "b" : "a"}; });
    CHECK(deps.size() == 2);
    fs::remove_all(root);
}

TEST_CASE("game rules: GameRules{} is the frozen legacy stock baseline (change a value only with a save migration)") {
    const GameRules g;
    CHECK(g.mods.empty());
    CHECK_FALSE(g.purchaseVehicles);
    CHECK(g.ai == 0);
    CHECK(g.dropLimitMode == kDropTonnage);
    CHECK_FALSE(g.dropWeightPurchase);
    CHECK(g.dropWeightStep == 5);
    CHECK(g.heat == kHeatMC2);
    CHECK(g.ammoExplosions == kAmmoExplMC2);
    CHECK(g.calledShots == kCalledFloors);
    CHECK(g.pilotSkillWeight == 100);
    CHECK(g.salvage == kSalvageMC2);
    CHECK(g.cbillMultiplier == 100);
}

TEST_CASE("game rules: new-campaign defaults, legacy add-on migration and the add-on exclusions") {
    const Unpublished unpublished;
    // newCampaignDefaults differs in Mods and AI (Magic, owner 12-03): old saves, an absent key and networked games stay on stock.
    auto stock = newCampaignDefaults();
    CHECK(stock.ai == 0);
    stock.mods.clear();
    CHECK(stock == GameRules{});
    CHECK(!mc2::mods::selected(newCampaignDefaults().mods, "magic-ballistic-weapons"));   // owner 12-11: the weapon rebalance is opt-in
    CHECK(!mc2::mods::selected(newCampaignDefaults().mods, "magic-gamesys-tweaks"));
    CHECK(rulesToPublish(true, newCampaignDefaults()) == GameRules{});
    // A default save writes no block.
    LogisticsMissionInfo info;
    const auto plain = saveToFile(info, "game_rules_plain");
    CHECK_FALSE(hasRulesBlock(plain));
    {   // ...so reading it back is an old save: the legacy selection is restored.
        FitIniFile legacyIn;
        REQUIRE(legacyIn.open(plain.c_str()) == NO_ERR);
        CHECK(readFit(legacyIn, [] { return std::string("magic-ballistic-weapons"); }).mods == "magic-ballistic-weapons");
        legacyIn.close();
    }
    std::remove(plain.c_str());
    // An old save (no block) ran with the launcher toggles and its add-on layers: restored once, then saved as a selection.
    GameRules old;
    migrateLegacyMods(old, "@faster-weapons,magic-ballistic-weapons,magic-gamesys-tweaks");
    CHECK(mc2::mods::selected(old.mods, "@faster-weapons"));
    CHECK(mc2::mods::selected(old.mods, "magic-ballistic-weapons"));
    info.setRules(old);
    const auto migrated = saveToFile(info, "game_rules_migrated");
    FitIniFile in;
    REQUIRE(in.open(migrated.c_str()) == NO_ERR);
    CHECK(readFit(in, [] { return std::string("@infinite-money"); }) == old);   // a selection is never migrated again
    in.close();
    std::remove(migrated.c_str());
    // An explicit empty selection ("-" in the block) is not migrated either.
    GameRules empty; empty.mods = "-";
    info.setRules(empty);
    const auto chosen = saveToFile(info, "game_rules_chosen");
    REQUIRE(in.open(chosen.c_str()) == NO_ERR);
    CHECK(readFit(in, [] { return std::string("magic-ballistic-weapons"); }).mods == "-");
    in.close();
    std::remove(chosen.c_str());
    {   // A pre-11-23 campaign save: [General] records ModDeps "-" (none) but there is no [GameRules] Mods key -> the legacy selection.
        const std::string legacySave = "game_rules_moddeps_dash.fit";
        {
            FitIniFile out;
            REQUIRE(out.create(legacySave.c_str()) == NO_ERR);
            out.writeBlock("General");
            out.writeIdString("ActiveMod", "-");
            out.writeIdString("ModDeps", "-");
            out.close();
        }
        FitIniFile legacyIn;
        REQUIRE(legacyIn.open(legacySave.c_str()) == NO_ERR);
        CHECK(readFit(legacyIn, [] { return std::string("magic-ballistic-weapons"); }).mods == "magic-ballistic-weapons");
        legacyIn.close();
        std::remove(legacySave.c_str());
    }
    // Nothing to restore (a stock or harness install) leaves the save as it was.
    GameRules bare;
    migrateLegacyMods(bare, "");
    CHECK(bare == GameRules{});
    // options.cfg: an explicit Stock ("-", no Magic pack) survives a round trip; no selection made stores an empty value.
    GameRules stockPick; stockPick.mods = "-";
    std::string cfg;
    for (const auto& e : cfgEntries(stockPick)) cfg += e.key + "=" + e.text + "\n";
    GameRules back;
    loadCfgText(back, cfg);
    CHECK(back == stockPick);
    CHECK(cfgEntries(GameRules{}).back().text == "\"\"");
    namespace fs = std::filesystem;
    const fs::path root = "game_rules_excluded_fixture";
    for (const auto& id : {"mw5_mechs", "mw5-vehicles", "bt2018_mechs", "sample_kit", "magic-brain-1.45", "magic-gamesys-tweaks"}) {
        fs::create_directories(root / id / "data/defs/equipment");
        std::ofstream(root / id / "mod.json") << "{\"id\":\"" << id << "\",\"type\":\"assets\"}";
        std::ofstream(root / id / "data/defs/equipment/weapons.csv") << id;
    }
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 1);
    CHECK(addons[0].id == "magic-gamesys-tweaks");
    // A compat layer the campaign mounted stays in the saved ModDeps with no add-on selected.
    CHECK(mc2::mods::selected(mc2::mods::dependencies("mc2x-compat", "", addons), "mc2x-compat"));
    fs::remove_all(root);
}

TEST_CASE("game rules: weapon supply and vehicle toggle persist with campaign inventory") {
    LogisticsMissionInfo info;
    GameRules rules;
    rules.weaponSupply = 1;
    rules.mods = "@salvage-all,@salvage-vehicles";
    info.setRules(rules);
    info.weaponSupply.settle({{7, 2}, {8, -3}});
    const auto path = saveToFile(info, "game_rules_supply");
    FitIniFile file;
    REQUIRE(file.open(path.c_str()) == NO_ERR);
    LogisticsMissionInfo restored;
    REQUIRE(restored.load(file).has_value());
    CHECK(restored.getRules() == rules);
    CHECK(restored.weaponSupply.spare == info.weaponSupply.spare);
    CHECK(restored.weaponSupply.bought == info.weaponSupply.bought);
    CHECK_FALSE(restored.weaponSupply.allows(2, {{7, 1}}));
    file.close();
    std::remove(path.c_str());
}

TEST_CASE("game rules: AI boxes map options.cfg GameRulesAI to (mode, TechBrain level) and back") {
    using mc2::rules::AiMode;
    struct Row { long stored; AiMode mode; long level; };
    // 0 Stock, 1 Magic, 2..5 TechBrain levels 0..3 (Stock Enhanced, Veteran, Elite, Legend): the owner's existing values keep their selection.
    for (const Row& r : {Row{0, AiMode::Stock, 0}, Row{1, AiMode::Magic, 0}, Row{2, AiMode::TechBrain, 0}, Row{3, AiMode::TechBrain, 1},
                         Row{4, AiMode::TechBrain, 2}, Row{5, AiMode::TechBrain, 3}}) {
        GameRules loaded;
        loadCfgText(loaded, "l GameRulesAI = " + std::to_string(r.stored) + "\n");
        CHECK(loaded.ai == r.stored);
        CHECK(mc2::rules::aiMode(loaded.ai) == r.mode);
        CHECK(mc2::rules::aiTechLevel(loaded.ai) == r.level);
        CHECK(mc2::rules::aiFromChoice(r.mode, r.level) == r.stored);
    }
    CHECK(mc2::rules::aiFromChoice(AiMode::Stock, 3) == 0);    // the level is ignored unless TechBrain is picked
    CHECK(mc2::rules::aiFromChoice(AiMode::Magic, 3) == 1);
    CHECK(mc2::rules::aiFromChoice(AiMode::TechBrain, 9) == 5);
    CHECK(mc2::rules::aiFromChoice(AiMode::TechBrain, -1) == 2);
    CHECK(mc2::rules::aiLabel(3) == "TechBrain: Veteran");
    CHECK(mc2::rules::kTechBrainLevelLabels[1] == "Veteran");
}

TEST_CASE("game rules: every rule value has player help") {
    for (const auto& r : mc2::rules::kRules)
        for (long v = r.lo; v <= r.hi; ++v) {
            INFO(r.key, " value ", v);
            CHECK_FALSE(mc2::rules::ruleDescription(r, v).empty());
        }
}

// Player 12-06: the rows behind the open AI level list highlighted while a level was picked. One rule for both drop-downs
// (the defs GuiCombo popup and this list): the open list owns the pointer over everything it covers.
TEST_CASE("game rules: an open drop-down owns the pointer over the controls it covers") {
    struct Rect { float x, y, w, h; };
    const Rect list{440, 392, 230, 112};                     // the AI DIFFICULTY list: four 28 px entries under its header
    const Rect header{440, 360, 230, 32};
    const Rect covered[]{Rect{440, 396, 230, 32}, Rect{440, 432, 230, 32}, Rect{440, 468, 230, 32}};   // the rows below it
    SUBCASE("a pointer inside the list is over the list, never over the button beneath") {
        for (const Rect& r : covered) {
            CHECK(mc2::dropdown::overList(true, list, r.x + 10, r.y + 10));
            CHECK(mc2::dropdown::covers(true, list, r));
            CHECK_FALSE(mc2::dropdown::covers(false, list, r));   // closed: every row is itself again
        }
        CHECK(mc2::dropdown::overList(true, list, list.x, list.y));                  // the top and left edges belong to it
        CHECK_FALSE(mc2::dropdown::overList(true, list, list.x, list.y + list.h));   // the bottom edge does not
        CHECK_FALSE(mc2::dropdown::overList(true, list, header.x + 5, header.y + 5));   // its header is not the list
    }
    SUBCASE("a closed list covers nothing, wherever the pointer is") {
        CHECK_FALSE(mc2::dropdown::overList(false, list, 550, 450));
        CHECK_FALSE(mc2::dropdown::covers(false, list, covered[0]));
    }
    SUBCASE("the label cell of a covered row and a control that only touches an edge are not covered") {
        CHECK_FALSE(mc2::dropdown::covers(true, list, Rect{130, 396, 290, 25}));
        CHECK_FALSE(mc2::dropdown::covers(true, list, Rect{440, 504, 230, 32}));
        CHECK_FALSE(mc2::dropdown::covers(true, list, Rect{670, 392, 100, 32}));
    }
    SUBCASE("a click outside closes the open list, except the click that opened it") {
        CHECK(mc2::dropdown::outsideClick(true, list, false, 150, 470));                      // parked away from an open list
        CHECK_FALSE(mc2::dropdown::outsideClick(true, list, false, list.x + 5, list.y + 5)); // inside it: that is a pick
        CHECK_FALSE(mc2::dropdown::outsideClick(true, list, true, header.x + 5, header.y + 5));   // its header toggles it itself
        CHECK_FALSE(mc2::dropdown::outsideClick(false, list, false, 550, 340));              // the TECHBRAIN box click that opened it
    }
}

TEST_CASE("game rules: the page gives every rule one row, the AI level its own row under AI, and ammunition the last row") {
    using namespace mc2::rules;
    CHECK(kRowCount == 15);
    std::set<std::size_t> shown;
    for (std::size_t row = 0; row < kRowCount; ++row) {
        const std::size_t rule = ruleOfRow(row);
        if (rule == kRuleCount) continue;
        CHECK(kRules[rule].key != "PurchaseVehicles");   // it lives on the MODS panel
        CHECK(shown.insert(rule).second);                // no rule twice
        CHECK(rowOfRule(rule) == row);
    }
    CHECK(shown.size() == kRuleCount - 2);               // MechQuirks has no row either; every other rule is on the page
    CHECK(ruleOfRow(kDifficultySlot) == kRuleCount);
    CHECK(ruleOfRow(kAmmoSlot) == kRuleCount);
    CHECK(kAmmoSlot == kRowCount - 1);
    CHECK(rowOfRule(kRuleCount) == kRowCount);
    // AI behaviour and its difficulty read as one control with two parts: the rows are neighbours.
    std::size_t ai = kRuleCount;
    for (std::size_t i = 0; i < kRuleCount; ++i) if (kRules[i].key == "AI") ai = i;
    REQUIRE(ai < kRuleCount);
    CHECK(rowOfRule(ai) + 1 == kDifficultySlot);
}

TEST_CASE("game rules: the AI relabel is display only: every stored value loads the same from options.cfg and the save block") {
    using namespace mc2::rules;
    // Six values, six different names; "Stock" names one thing (the easiest TechBrain level), never the behaviour.
    std::set<std::string> names;
    for (long stored = 0; stored <= 5; ++stored) {
        GameRules g;
        g.ai = stored;
        CHECK(aiFromChoice(aiMode(stored), aiTechLevel(stored)) == stored);   // (behaviour, level) and the one number agree
        names.insert(std::string(aiLabel(stored)));
        // An older build wrote the same key and number under the old names.
        std::string text;
        for (const CfgEntry& e : cfgEntries(g)) text += std::string(1, e.type) + " " + e.key + " = " + e.text + "\n";
        GameRules fromCfg;
        loadCfgText(fromCfg, text);
        CHECK(fromCfg == g);
        loadCfgText(fromCfg, "l GameRulesAI = " + std::to_string(stored) + "\n");
        CHECK(fromCfg.ai == stored);
        const std::string path = "gamerules_relabel_" + std::to_string(stored) + ".fit";
        {
            FitIniFile out;
            REQUIRE(out.create(path.c_str()) == NO_ERR);
            writeFit(out, g, true);
            out.close();
            FitIniFile in;
            REQUIRE(in.open(path.c_str()) == NO_ERR);
            CHECK(readFit(in).ai == stored);
            CHECK(fitHasAi(in));
            in.close();
        }
        std::remove(path.c_str());
    }
    CHECK(names.size() == 6);
    CHECK(names.count("Original") == 1);
    int stockNames = 0;
    for (const std::string& n : names) stockNames += n.find("Stock") != std::string::npos;
    CHECK(stockNames == 1);
    // Each option's help names that option, and the original game's default says so.
    const char* const behaviours[] = {"ORIGINAL", "MAGIC", "TECHBRAIN"};
    for (long b = 0; b < 3; ++b)
        CHECK(aiBehaviourHelp(b, true).substr(0, std::string_view(behaviours[b]).size()) == behaviours[b]);
    CHECK(aiBehaviourHelp(1, false) != aiBehaviourHelp(1, true));   // Magic without its installed profile says so
    const auto aiRule = mc2::rules::find("AI");
    REQUIRE(aiRule.has_value());
    for (long l = 0; l < kTechBrainLevels; ++l) {
        std::string name(kTechBrainLevelLabels[l]);
        for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        CHECK(aiLevelHelp(l).substr(0, name.size()) == name);
        CHECK(std::string_view(ruleDescription(kRules[*aiRule], l + kTechBrainFirst)) == aiLevelHelp(l));
    }
    CHECK(std::string_view(ruleDescription(kRules[*aiRule], 0)) == aiBehaviourHelp(0, true));
    CHECK(aiBehaviourHelp(0, true).find("default") != std::string_view::npos);
    CHECK_FALSE(kAiNoLevelHelp.empty());
    CHECK_FALSE(kAiDifficultyHelp.empty());
}

TEST_CASE("game rules: AMMUNITION is the UnlimitedAmmo preference, and options.cfg round trips both of its values") {
    using namespace mc2::options;
    // The row edits no rule: no rule key is the preference's, so no save or GameRules cfg line carries it.
    bool prefKeyInRules = false;
    for (const auto& e : cfgEntries(GameRules{})) prefKeyInRules |= e.key == "UnlimitedAmmo";
    CHECK_FALSE(prefKeyInRules);
    for (const bool unlimited : {true, false}) {
        Preferences p;
        p.useUnlimitedAmmo = unlimited;
        const std::string text = rewritePreferences("", {}, preferenceSnapshot(p, RenderOptions{}));
        CHECK(text.find(unlimited ? "UnlimitedAmmo = TRUE" : "UnlimitedAmmo = FALSE") != std::string::npos);
        Preferences back;
        FitIniFile file;
        REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
        loadPreferences(file, back);
        file.close();
        CHECK(back.useUnlimitedAmmo == unlimited);
    }
    CHECK(Preferences{}.useUnlimitedAmmo);   // the original game's default: unlimited
}

TEST_CASE("game rules: PilotOnly is off, set by a campaign's own rules, saved only when on, never in a networked game") {
    GameRules g;
    CHECK_FALSE(g.pilotOnly);
    std::vector<std::string> changed, problems;
    applyModRulesText(g, "PilotOnly = TRUE\n", changed, problems);
    CHECK(g.pilotOnly);
    CHECK(problems.empty());
    for (const auto& e : cfgEntries(g)) CHECK(e.key != "GameRulesPilotOnly");
    CHECK_FALSE(rulesToPublish(true, g).pilotOnly);
    for (const bool on : {true, false}) {
        GameRules saved;
        saved.salvage = kSalvageScarce;
        saved.pilotOnly = on;
        const std::string path = "pilot_only_rule_test.fit";
        FitIniFile out;
        REQUIRE(out.create(path.c_str()) == NO_ERR);
        writeFit(out, saved);
        out.close();
        std::ifstream raw(path);
        CHECK((std::string(std::istreambuf_iterator<char>(raw), {}).find("PilotOnly") != std::string::npos) == on);
        raw.close();
        FitIniFile in;
        REQUIRE(in.open(path.c_str()) == NO_ERR);
        CHECK(readFit(in) == saved);
        in.close();
        std::remove(path.c_str());
    }
}

// A mod's data/config/game_rules.cfg: stock < mods in load order < the player's own options.cfg keys; bad lines are reported and skipped.
TEST_CASE("game rules: mod rules file layers stock < mod < explicit player keys") {
    std::vector<std::string> changed, problems;

    // Stock only: no mod text changes nothing.
    GameRules stock;
    CHECK(stock == GameRules{});

    // Mod adds: bare keys, the GameRules prefix, a type letter, comments and CRLF all read.
    GameRules g;
    applyModRulesText(g, "// howto\r\nSalvage = 2\r\nl GameRulesCBillMultiplier = 150\r\n; note\r\n\r\nPurchaseVehicles = TRUE\r\n", changed, problems);
    CHECK(problems.empty());
    CHECK(g.salvage == kSalvageScarce);
    CHECK(g.cbillMultiplier == 150);
    CHECK(g.purchaseVehicles);
    CHECK(changed == std::vector<std::string>{"Salvage=2", "CBillMultiplier=150", "PurchaseVehicles=1"});

    // Load order: a later mod overrides an earlier one per key; untouched keys survive.
    applyModRulesText(g, "Salvage = 0\n", changed, problems);
    CHECK(g.salvage == kSalvageGenerous);
    CHECK(g.cbillMultiplier == 150);

    // Explicit player keys win over every mod, only for the keys the player wrote.
    loadCfgText(g, "l GameRulesSalvage = 1\n");
    CHECK(g.salvage == kSalvageMC2);
    CHECK(g.cbillMultiplier == 150);

    // Bad entries: one problem each naming the line, the valid lines around them still apply, the field is untouched.
    GameRules b;
    std::vector<std::string> ch2, pr2;
    applyModRulesText(b, "Heat = 9\nNoSuchRule = 1\nSalvage\nCBillMultiplier = abc\nGameRulesMods = x\nHeat = 0\n", ch2, pr2);
    CHECK(pr2.size() == 5);
    CHECK(b.heat == 0);
    CHECK(b.cbillMultiplier == 100);
    CHECK(b.mods.empty());
    CHECK(ch2 == std::vector<std::string>{"Heat=0"});
}

// ---- Advanced rules and ruleset files (docs/game-rulesets.md) ----
TEST_CASE("advanced: every knob defaults to stock and a stock ruleset is recognised") {
    const GameRules g;
    CHECK(advancedIsStock(g));
    CHECK(rangesAreStock(g.weaponRange)); CHECK(g.damageScale == 100); CHECK(g.heatGeneration == 100); CHECK(g.heatDissipation == 100);
    CHECK(g.bvWeapon == 100); CHECK(g.bvArmor == 100); CHECK(g.bvStructure == 100); CHECK(g.bvExcess == 50);
    for (const Rule& r : kAdvancedRules) CHECK(r.lo <= getLong(g, r)); // the stock value is inside every range
    for (const Rule& r : kAdvancedRules) CHECK(getLong(g, r) <= r.hi);
    CHECK(g.damageTaken == 100); CHECK(g.enemyAggression == 100);
    static_assert(kAdvancedCount == 9);
    for (std::size_t i = 0; i < kAdvancedCount; ++i) CHECK(kAdvancedInfo[i].key == kAdvancedRules[i].key);
}

// ---- ACCESS-12 assists (DamageTaken, EnemyAggression): Advanced knobs, so single player only and saved with the campaign ----
TEST_CASE("assists: stock leaves damage and aggression untouched, other values scale on the damage grid") {
    for (const float d : {0.0f, 0.25f, 1.0f, 7.75f, 12.5f, 255.0f}) CHECK(assistDamageTaken(d, 100) == d);   // stock: the input, bit for bit
    CHECK(assistAggressionScale(100) == 1.0f);
    CHECK(assistDamageTaken(10.0f, 50) == 5.0f);
    CHECK(assistDamageTaken(7.0f, 50) == 3.5f);
    CHECK(assistDamageTaken(1.0f, 30) == 0.25f);       // 0.3 floors to the 0.25 grid
    CHECK(assistDamageTaken(0.25f, 25) == 0.25f);      // a hit that did damage still does some
    CHECK(assistDamageTaken(0.0f, 25) == 0.0f);
    CHECK(assistDamageTaken(200.0f, 200) == 255.0f);   // the WeaponShotInfo range
    CHECK(assistAggressionScale(50) == 0.5f);
    CHECK(assistAggressionScale(200) == 2.0f);
    for (const Rule& r : kAdvancedRules)
        if (r.key == "DamageTaken" || r.key == "EnemyAggression") { CHECK(r.lo == 25); CHECK(r.hi == 200); }
}

TEST_CASE("assists: networked games play stock and a ruleset file carries them") {
    GameRules g;
    g.damageTaken = 50; g.enemyAggression = 75;
    CHECK_FALSE(advancedIsStock(g));
    const GameRules net = rulesToPublish(true, g);
    CHECK(net.damageTaken == 100); CHECK(net.enemyAggression == 100);
    CHECK(rulesToPublish(false, g).damageTaken == 50);
    GameRules back; std::vector<std::string> changed, problems;
    applyModRulesText(back, rulesetText(g), changed, problems);
    CHECK(problems.empty());
    CHECK(back.damageTaken == 50); CHECK(back.enemyAggression == 75);
    resetAdvanced(g);
    CHECK(g.damageTaken == 100); CHECK(g.enemyAggression == 100);
    CHECK(rulesetText(GameRules{}).find("DamageTaken = 100") != std::string::npos);   // the ruleset documents the stock value
}

TEST_CASE("advanced: a ruleset file round-trips every rule and every knob") {
    GameRules g = newCampaignDefaults();
    g.dropLimitMode = kDropBattleValue; g.pilotSkillWeight = 150; g.purchaseVehicles = true;
    g.weaponRange[rangeSlot(0, 0)] = 70; g.weaponRange[rangeSlot(1, 2)] = 300; g.damageScale = 75; g.heatGeneration = 0; g.heatDissipation = 250;
    g.bvWeapon = 120; g.bvArmor = 80; g.bvStructure = 90; g.bvExcess = 20;
    const std::string text = rulesetText(g);
    GameRules back;
    std::vector<std::string> changed, problems;
    applyModRulesText(back, text, changed, problems);
    CHECK(problems.empty());
    back.mods = g.mods; // a ruleset never carries the mod selection
    CHECK(back == g);
    // The same text is a valid mod rules file and loads identically.
    GameRules viaMod; std::vector<std::string> c2, p2;
    applyModRulesText(viaMod, text, c2, p2);
    CHECK(p2.empty());
    CHECK(viaMod.weaponRange[rangeSlot(0, 0)] == 70); CHECK(viaMod.weaponRange[rangeSlot(1, 2)] == 300);
    // Saving what was loaded gives the same file.
    back.mods.clear(); g.mods.clear();
    CHECK(rulesetText(back) == rulesetText(g));
}

TEST_CASE("advanced: reset to stock, bad values and notes") {
    GameRules g; g.weaponRange[rangeSlot(2, 1)] = 300; g.bvExcess = 5; g.heat = kHeatHarsh;
    CHECK_FALSE(advancedIsStock(g));
    resetAdvanced(g);
    CHECK(advancedIsStock(g));
    CHECK(g.heat == kHeatHarsh); // only the knobs reset
    GameRules h; std::vector<std::string> ch, pr;
    applyModRulesText(h, "RangeLaserShort = 1000\nDamageScale = abc\nNoSuchKnob = 5\nHeatDissipation = 150   // faster\n", ch, pr);
    CHECK(pr.size() == 3);
    CHECK(rangesAreStock(h.weaponRange)); CHECK(h.damageScale == 100); // a bad line leaves the knob stock
    CHECK(h.heatDissipation == 150);
    GameRules s; s.weaponRange[rangeSlot(0, 0)] = 9999; s.damageScale = 0;
    CHECK(sanitize(s) == 2);
    CHECK(advancedIsStock(s));
}

TEST_CASE("advanced: the heat helpers are identities at stock") {
    CHECK(mc2::heat::scaleHeat(7.0f, 100) == 7.0f);
    CHECK(mc2::heat::scaleCoolSeconds(20, 100) == 20);
    CHECK(mc2::heat::scaleHeat(10.0f, 50) == 5.0f);
    CHECK(mc2::heat::scaleHeat(10.0f, 0) == 0.0f);
    CHECK(mc2::heat::scaleCoolSeconds(20, 200) == 10);   // twice the dissipation: half the time to cool
    CHECK(mc2::heat::scaleCoolSeconds(20, 50) == 40);
    CHECK(mc2::heat::scaleCoolSeconds(1, 500) == 1);     // never below one second
}

TEST_CASE("advanced: networked games publish stock knobs") {
    GameRules g; g.weaponRange[rangeSlot(0, 2)] = 250; g.damageScale = 200;
    CHECK(advancedIsStock(rulesToPublish(true, g)));
    CHECK(rulesToPublish(false, g).weaponRange[rangeSlot(0, 2)] == 250);
}

TEST_CASE("advanced: non-stock knobs ride the campaign save, a stock-knob save carries none, a ruleset file reloads") {
    Unpublished guard;
    const char* const knobKeys[] = {"RangeLaserShort", "RangePPCLong", "DamageScale", "HeatGeneration", "HeatDissipation", "BvWeapon", "BvArmor", "BvStructure", "BvExcess", "DamageTaken", "EnemyAggression"};
    const auto fileText = [](const std::filesystem::path& path) { std::ifstream f(path, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); };

    // Non-stock knobs: written to the save, restored on load over a stale stock campaign.
    GameRules custom = battleTechPreset();
    custom.weaponRange[rangeSlot(0, 0)] = 70; custom.weaponRange[rangeSlot(1, 2)] = 300; custom.damageScale = 75; custom.heatGeneration = 0; custom.heatDissipation = 250;
    custom.bvWeapon = 120; custom.bvArmor = 80; custom.bvStructure = 90; custom.bvExcess = 20;
    custom.damageTaken = 50; custom.enemyAggression = 150;
    LogisticsMissionInfo withKnobs;
    withKnobs.setRules(custom);
    const std::string knobSave = saveToFile(withKnobs, "game_rules_adv_knobs");
    const std::string knobText = fileText(knobSave);
    for (const char* k : knobKeys) CHECK(knobText.find(k) != std::string::npos);
    LogisticsMissionInfo reloaded;
    reloaded.setRules(GameRules{});
    FitIniFile in;
    REQUIRE(in.open(knobSave.c_str()) == NO_ERR);
    CHECK(reloaded.load(in).has_value());
    in.close();
    std::remove(knobSave.c_str());
    CHECK(reloaded.getRules().weaponRange[rangeSlot(0, 0)] == 70); CHECK(reloaded.getRules().weaponRange[rangeSlot(1, 2)] == 300);
    CHECK(reloaded.getRules().damageScale == 75);
    CHECK(reloaded.getRules().heatGeneration == 0); CHECK(reloaded.getRules().heatDissipation == 250);
    CHECK(reloaded.getRules().bvWeapon == 120); CHECK(reloaded.getRules().bvArmor == 80);
    CHECK(reloaded.getRules().bvStructure == 90); CHECK(reloaded.getRules().bvExcess == 20);
    CHECK(reloaded.getRules().damageTaken == 50); CHECK(reloaded.getRules().enemyAggression == 150);
    CHECK_FALSE(advancedIsStock(reloaded.getRules()));

    // A stock-knob save (page rules changed, even with the block forced by a running game) names no knob key.
    for (bool published : {false, true}) {
        g_published = published;
        g_current = GameRules{};
        LogisticsMissionInfo stockKnobs;
        stockKnobs.setRules(battleTechPreset());
        const std::string stockSave = saveToFile(stockKnobs, "game_rules_adv_stock");
        const std::string stockText = fileText(stockSave);
        std::remove(stockSave.c_str());
        CHECK(stockText.find("[GameRules]") != std::string::npos);
        for (const char* k : knobKeys) CHECK(stockText.find(k) == std::string::npos);
    }

    // A ruleset file on disk: save, read back, load; the knobs come back and the file is also a valid mod rules file.
    const std::string rsPath = "game_rules_adv_ruleset.cfg";
    REQUIRE(mc2::io::writeRulesetFile(rsPath, rulesetText(custom)) == nullptr);
    GameRules loadedRules; std::vector<std::string> changed, problems;
    applyModRulesText(loadedRules, fileText(rsPath), changed, problems);
    std::remove(rsPath.c_str());
    CHECK(problems.empty());
    CHECK(loadedRules.weaponRange[rangeSlot(0, 0)] == 70); CHECK(loadedRules.damageScale == 75); CHECK(loadedRules.bvExcess == 20);
    CHECK(loadedRules.heatDissipation == 250); CHECK(loadedRules.dropLimitMode == custom.dropLimitMode);

    // Networked games publish stock knobs whatever the campaign holds.
    CHECK(advancedIsStock(rulesToPublish(true, custom)));
    CHECK(rulesToPublish(false, custom).weaponRange[rangeSlot(0, 0)] == 70);
}

// ---- Weapon ranges: per class Short / Medium / Long in meters (code/weapon_range_rules.h) ----
namespace {
const StockBands kStock{};   // 0-60, 30-120, 60-180 (gamesys.fit)
}

TEST_CASE("weapon ranges: stock rules give the stock window of every weapon, bit for bit") {
    const RangeValues stockRanges{};
    for (long id = 0; id < 300; ++id)
        for (long band = 0; band < 3; ++band) {
            const Window w = weaponWindow(stockRanges, id, band, kStock);
            CHECK(w.lo == kStock.lo[band]); CHECK(w.hi == kStock.hi[band]);
            CHECK(overriddenReach(stockRanges, id, band, kStock) == -1.0f);
        }
    CHECK(weaponWindow(stockRanges, 140, 3, kStock).hi == 0.0f);   // the mixed bands carry no window
    CHECK(weaponWindow(stockRanges, 140, -1, kStock).hi == 0.0f);
}

TEST_CASE("weapon ranges: the class table covers the stock weapons and nothing else") {
    CHECK(rangeClassOf(140) == 0); CHECK(rangeClassOf(156) == 0); CHECK(rangeClassOf(145) == 1); CHECK(rangeClassOf(154) == 1);
    CHECK(rangeClassOf(120) == 2); CHECK(rangeClassOf(124) == 3); CHECK(rangeClassOf(125) == 4); CHECK(rangeClassOf(135) == 4);
    CHECK(rangeClassOf(101) == 5); CHECK(rangeClassOf(104) == 6); CHECK(rangeClassOf(114) == 7); CHECK(rangeClassOf(160) == 8);
    CHECK(rangeClassOf(161) == 8); CHECK(rangeClassOf(155) == 9);
    CHECK(rangeClassOf(98) == 6); CHECK(rangeClassOf(105) == 7); CHECK(rangeClassOf(107) == 5); CHECK(rangeClassOf(121) == 2);   // rows the magic-ballistic-weapons mod restores
    CHECK(rangeClassOf(133) == 3); CHECK(rangeClassOf(136) == 4); CHECK(rangeClassOf(126) == 8); CHECK(rangeClassOf(148) == 0);
    for (long id : {0L, 1L, 106L, 115L, 127L, 162L, 255L, 256L, 1000L, -1L}) CHECK(rangeClassOf(id) == -1);   // anti-missile systems, undefined and out of table
    int covered = 0;
    for (long id = 0; id < 256; ++id) if (rangeClassOf(id) >= 0) ++covered;
    CHECK(covered == 13 + 3 + 7 + 3 + 3 + 13 + 4 + 2 + 3 + 1);
}

TEST_CASE("weapon ranges: a class override changes only that class and scales the band minimum") {
    RangeValues r{};
    r[rangeSlot(0, 0)] = 90;   // Laser Short 60 -> 90
    r[rangeSlot(0, 1)] = 150;  // Laser Medium 120 -> 150
    const Window laserMed = weaponWindow(r, 140, 1, kStock);
    CHECK(laserMed.hi == 150.0f);
    CHECK(laserMed.lo == doctest::Approx(30.0f * 150.0f / 120.0f));
    CHECK(weaponWindow(r, 156, 0, kStock).hi == 90.0f);
    CHECK(weaponWindow(r, 156, 0, kStock).lo == 0.0f);
    CHECK(weaponWindow(r, 141, 2, kStock).hi == 180.0f);      // Laser Long untouched: its slot is 0 -> stock reach (a class with any slot set keeps stock for the others)
    CHECK(weaponWindow(r, 145, 1, kStock).hi == 120.0f);      // PPC is another class: stock
    CHECK(weaponWindow(r, 999, 1, kStock).hi == 120.0f);      // a mod's weapon: stock
    CHECK(overriddenReach(r, 140, 1, kStock) == 150.0f);
    CHECK(overriddenReach(r, 145, 1, kStock) == -1.0f);
}

TEST_CASE("weapon ranges: Short < Medium < Long is enforced on read and on edit") {
    RangeValues r{};
    r[rangeSlot(3, 0)] = 200;  // SRM Short past the stock Medium (120) and Long (180)
    const ClassReach reach = resolveClassReach(r, 3, kStock);
    CHECK(reach.hi[0] == 200.0f); CHECK(reach.hi[1] == 205.0f); CHECK(reach.hi[2] == 210.0f);
    CHECK(reach.hi[0] < reach.hi[1]); CHECK(reach.hi[1] < reach.hi[2]);
    // The slider edit stops a step short of the neighbour and snaps to the step grid.
    const float eff[3] = {60.0f, 120.0f, 180.0f};
    CHECK(editedRangeValue(500, 0, eff, 60.0f) == 115);        // Short capped at Medium - 5
    CHECK(editedRangeValue(1, 1, eff, 120.0f) == 65);          // Medium floored at Short + 5
    CHECK(editedRangeValue(124, 1, eff, 120.0f) == 125);       // snaps to 5
    CHECK(editedRangeValue(9999, 2, eff, 180.0f) == kRangeMax);
    CHECK(editedRangeValue(5, 0, eff, 60.0f) == kRangeMin);
    CHECK(editedRangeValue(60, 0, eff, 60.0f) == 0);           // equal to stock = stock (0): the row reads MC2 Default again
    CHECK(editedRangeValue(180, 2, eff, 180.0f) == 0);
}

TEST_CASE("weapon ranges: save block, options.cfg and ruleset file round-trip custom values, stock writes nothing") {
    Unpublished guard;
    GameRules g; g.weaponRange[rangeSlot(0, 0)] = 70; g.weaponRange[rangeSlot(4, 2)] = 400; g.weaponRange[rangeSlot(9, 1)] = 40;
    CHECK_FALSE(advancedIsStock(g));
    // options.cfg: loading the text restores them.
    std::string cfg;
    for (const CfgEntry& e : cfgEntries(g)) cfg += std::string(1, e.type) + " " + e.key + " = " + e.text + "\n";
    GameRules fromCfg; loadCfgText(fromCfg, cfg);
    CHECK(fromCfg.weaponRange == g.weaponRange);
    CHECK(cfg.find("GameRulesRangeLaserShort = 70") != std::string::npos);
    CHECK(cfg.find("GameRulesRangePPCShort = 0") != std::string::npos);   // every slot is listed so a reset overwrites an older custom line
    // A garbage or out-of-range cfg value keeps stock.
    GameRules bad; loadCfgText(bad, "l GameRulesRangeLaserShort = abc\nl GameRulesRangePPCLong = 99999\nl GameRulesRangeLRMShort = 7\n");
    CHECK(rangesAreStock(bad.weaponRange));
    // Campaign save: written only when not stock, read back.
    LogisticsMissionInfo info; info.setRules(g);
    const std::string path = saveToFile(info, "game_rules_ranges_save");
    std::ifstream f(path, std::ios::binary); std::stringstream s; s << f.rdbuf(); f.close();
    CHECK(s.str().find("RangeLaserShort") != std::string::npos);
    CHECK(s.str().find("RangePPCShort") == std::string::npos);   // untouched slots are not written
    LogisticsMissionInfo back; back.setRules(GameRules{});
    FitIniFile in; REQUIRE(in.open(path.c_str()) == NO_ERR);
    CHECK(back.load(in).has_value()); in.close();
    std::remove(path.c_str());
    CHECK(back.getRules().weaponRange == g.weaponRange);
    LogisticsMissionInfo plain; plain.setRules(GameRules{});
    const std::string stockPath = saveToFile(plain, "game_rules_ranges_stock");
    std::ifstream f2(stockPath, std::ios::binary); std::stringstream s2; s2 << f2.rdbuf(); f2.close();
    std::remove(stockPath.c_str());
    CHECK(s2.str().find("RangeLaser") == std::string::npos);
    CHECK(s2.str().find("RangeFlamer") == std::string::npos);
    // Ruleset file.
    GameRules viaFile; std::vector<std::string> changed, problems;
    applyModRulesText(viaFile, rulesetText(g), changed, problems);
    CHECK(problems.empty());
    CHECK(viaFile.weaponRange == g.weaponRange);
    // Networked games play stock; solo plays the campaign's.
    CHECK(rangesAreStock(rulesToPublish(true, g).weaponRange));
    CHECK(rulesToPublish(false, g).weaponRange == g.weaponRange);
    CHECK(rangeSummary(g) == "Laser 70/0/0 Streak 0/0/400 Flamer 0/40/0");
    CHECK(rangeSummary(GameRules{}).empty());
}

TEST_CASE("weapon ranges: reset to stock clears every range and a stock key set is stock") {
    GameRules g; g.weaponRange[rangeSlot(5, 1)] = 150; g.weaponRange[rangeSlot(6, 2)] = 500;
    CHECK_FALSE(advancedIsStock(g));
    resetAdvanced(g);
    CHECK(advancedIsStock(g)); CHECK(g == GameRules{});
    GameRules sane; sane.weaponRange[0] = 3; sane.weaponRange[1] = 700;
    CHECK(sanitize(sane) == 2); CHECK(rangesAreStock(sane.weaponRange));
    for (int s = 0; s < kRangeSlots; ++s) { const auto key = rangeSlotKey(s); CHECK(findRangeSlot(key) == s); CHECK(findRangeSlot("GameRules" + key) == std::nullopt); }
    CHECK(findRangeSlot("rangelaserShort") == 0);   // keys are case-insensitive
    CHECK(findRangeSlot("RangeScale") == std::nullopt);
}

TEST_CASE("game rules: only a changed add-on layer needs a remount (rules switch in a running campaign)") {
    CHECK_FALSE(mc2::mods::layerSelectionDiffers("compat-core", "compat-core"));
    CHECK_FALSE(mc2::mods::layerSelectionDiffers("compat-core,magic-gamesys-tweaks", "magic-gamesys-tweaks,compat-core"));   // order is not a change
    CHECK_FALSE(mc2::mods::layerSelectionDiffers("compat-core", "compat-core,@faster-weapons,@infinite-money"));   // built-in rows are live
    CHECK(mc2::mods::layerSelectionDiffers("compat-core", "compat-core,magic-ballistic-weapons"));
    CHECK(mc2::mods::layerSelectionDiffers("magic-gamesys-tweaks,compat-core", "compat-core"));
    CHECK_FALSE(mc2::mods::layerSelectionDiffers("", "-"));
}

TEST_CASE("game rules: New Campaign opens vanilla for the stock campaign and on the Magic AI for a mod campaign") {
    const GameRules never;   // a player who never chose: no remembered mods
    const GameRules stockStart = newCampaignStart(never, true), modStart = newCampaignStart(never, false);
    CHECK(stockStart.ai == 0);
    CHECK_FALSE(mc2::mods::selected(stockStart.mods, "magic-ballistic-weapons"));
    CHECK_FALSE(mc2::mods::selected(stockStart.mods, "magic-gamesys-tweaks"));
    CHECK(modStart.ai == 1);
    CHECK_FALSE(mc2::mods::selected(modStart.mods, "magic-ballistic-weapons"));   // the campaign's own mod brings what it needs
    // A remembered choice keeps its mods but never carries the AI from the last campaign into the other kind.
    GameRules chosen; chosen.mods = "magic-ballistic-weapons,compat-core"; chosen.ai = 1;
    CHECK(newCampaignStart(chosen, true).ai == 0);
    CHECK(mc2::mods::selected(newCampaignStart(chosen, true).mods, "magic-ballistic-weapons"));
    chosen.ai = 0;
    CHECK(newCampaignStart(chosen, false).ai == 1);
    chosen.pilotOnly = true;
    CHECK_FALSE(newCampaignStart(chosen, false).pilotOnly);
    CHECK(newCampaignStart(never, false, chosen).pilotOnly);
}

TEST_CASE("game rules: a start drops the add-ons that are not installed any more, and only those") {
    GameRules r; r.mods = "compat-core,deleted-pack,@chosen-packs,kept-pack";
    CHECK(dropUninstalledMods(r, [](const std::string& id) { return id != "deleted-pack"; }));
    CHECK(r.mods == "compat-core,@chosen-packs,kept-pack");
    CHECK_FALSE(dropUninstalledMods(r, [](const std::string&) { return true; }));
    GameRules loaded; loaded.mods = "a,b";
    CHECK(dropMods(loaded, {"b", "zzz"}));
    CHECK(loaded.mods == "a");
    GameRules only; only.mods = "deleted-pack";
    CHECK(dropMods(only, {"deleted-pack"}));
    CHECK(only.mods == "-");   // an emptied list stays an explicit choice, not "never chosen"
    // A save's add-ons: a deleted folder is "gone" (the load decides), a present folder lacking a dependency refuses.
    GameRules saved; saved.mods = "compat-core,deleted-pack,needs-dep,@x";
    const auto needs = [](std::string_view id) { return id != "compat-core" && !id.starts_with('@'); };
    const auto lacks = [](const std::string& id) { return id == "deleted-pack" ? id : id == "needs-dep" ? std::string("dep") : std::string(); };
    const auto folderGone = [](const std::string& id) { return id == "deleted-pack"; };
    auto check = checkRuleMods(saved, "", needs, lacks, folderGone);
    CHECK(check.gone == std::vector<std::string>{"deleted-pack"});
    CHECK(check.missing == "dep");
    GameRules partial; partial.mods = "half-pack";   // folder there, payload incomplete: lacks() names the id, the folder is not gone
    CHECK(checkRuleMods(partial, "", needs, [](const std::string& id) { return id; }, folderGone).missing == "half-pack");
    CHECK(checkRuleMods(saved, "campaign-mod", needs, [](const std::string& id) { return id == "campaign-mod" ? id : std::string(); }, folderGone).missing == "campaign-mod");
}

// The screen objects require a window. Pin the actual input guards, as in
// test_astra_purchase_pilot_flows.cpp, so these assertions also run on base.
namespace {
std::string rules974Source(const char* path) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + path);
    REQUIRE(in.good());
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}
}
TEST_CASE("974 hidden rows and mods controls reject input") {
    const auto source = rules974Source("code/gamerulesdialog.cpp");
    CHECK(source.find("setDefsElementDisabled( rowKey( kind, i ), state.disabled )") != std::string::npos);
    CHECK(source.find("{ \"accept\", \"back\", \"preset\" }") != std::string::npos);
    CHECK(source.find("modsPanel.setDefsElementDisabled( std::string(\"game.mcl_gamerules.button.\") + key, true )") != std::string::npos);
    const auto poll = source.find("void GameRulesDialog::pollSliders()");
    REQUIRE(poll != std::string::npos);
    const auto read = source.find("getDefsSliderValue", poll);
    REQUIRE(read != std::string::npos);
    CHECK(source.substr(poll, read - poll).find("!ruleActive( r.key )") != std::string::npos);
}
TEST_CASE("974 unavailable pilots cannot be dragged or returned to the roster") {
    const auto source = rules974Source("code/pilotreadyscreen.cpp");
    const auto begin = source.find("auto* pilot = pIcons[i].getMech()->getPilot();");
    REQUIRE(begin != std::string::npos);
    const auto end = source.find("clearRosterPilot( pIcons[i] );", begin);
    REQUIRE(end != std::string::npos);
    const auto drag = source.substr(begin, end - begin);
    CHECK(drag.find("if ( mayLeaveMech( pilot ) )") != std::string::npos);
    CHECK(drag.find("beginDrag( pilot );") != std::string::npos);
    CHECK(drag.find("dimPilot( true );") != std::string::npos);
    CHECK(source.find("if ( pOldPilot && mayLeaveMech( pOldPilot ) )") != std::string::npos);
    // Only a vehicle's icon is lit again at once; a mech's icon stays as dark as it was before this change.
    CHECK(source.find("if (vehicle) icon.dimPilot(false);") != std::string::npos);
}

#if __has_include("pilot_drag_rule.h")
#include "pilot_drag_rule.h"
#endif
#include <array>
#include <regex>

namespace {
// Dependent lookup lets the tests compile against main's Rule too. The fallback
// is main's actual row behavior: compact and hide, but leave hit testing enabled.
// The call-site checks above prevent a detached policy from satisfying the test.
template<class R> std::array<int, 3> row974(const R& r, int hiddenAbove) {
    if constexpr (requires { ruleRowState(r, hiddenAbove); }) {
        const auto state = ruleRowState(r, hiddenAbove);
        return {state.hidden, state.disabled, state.shift};
    } else {
        const bool hidden = r.key == "DropLimitMode" || r.key == "DropWeightPurchase" ||
            r.key == "DropWeightStep" || r.key == "Heat" || r.key == "AmmoExplosions";
        return {hidden, false, -36 * hiddenAbove};
    }
}
template<class R> std::optional<long> slider974(const R& r, long position, long previous) {
    if constexpr (requires { activeSliderValue(r, position, previous); })
        return activeSliderValue(r, position, previous);
    else {
        if (!isSlider(r) || position == previous) return std::nullopt;
        return valueFromSlider(r, position);
    }
}
struct Hit974 { int x, y, w, h; bool enabled = true; int rule = -1; };
Hit974 rect974(const std::string& fit, const std::string& key) {
    const auto at = fit.find("key = \"game.mcl_gamerules." + key + "\"");
    REQUIRE(at != std::string::npos);
    const auto end = fit.find('}', at);
    const auto block = fit.substr(at, end - at);
    const std::regex rect(R"rect(hitRect = "(-?\d+),(-?\d+),(\d+),(\d+)")rect");
    std::smatch m; REQUIRE(std::regex_search(block, m, rect));
    return {std::stoi(m[1]), std::stoi(m[2]), std::stoi(m[3]), std::stoi(m[4])};
}
bool contains974(const Hit974& r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
bool overlaps974(const Hit974& a, const Hit974& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
struct Pilot974 { bool available; bool isAvailable() const { return available; } };
bool mayLeave974(Pilot974* pilot) {
#if __has_include("pilot_drag_rule.h")
    const Pilot974* automatic = pilot && !pilot->available ? pilot : nullptr;
    return mc2::pilotMayLeaveMech<Pilot974>(pilot, automatic);
#else
    return true; // main starts a drag from any icon, including the vehicle pilot
#endif
}
}
TEST_CASE("974 FIT hit boxes: hidden rules cannot overlap active input in either column") {
    const auto fit = rules974Source("data/defs/ui/packages/default/game/mcl_gamerules.fit");
    const auto source = rules974Source("code/gamerulesdialog.cpp");
    std::vector<Hit974> buttons;
    int hiddenAbove = 0;
    for (size_t row = 0; row < kRowCount; ++row) {
        const auto ri = ruleOfRow(row);
        auto button = rect974(fit, "button.row" + std::to_string(row));
        if (ri < kRuleCount) {
            const auto state = row974(kRules[ri], hiddenAbove);
            button.y += state[2]; button.enabled = !state[1]; button.rule = static_cast<int>(ri);
            hiddenAbove += state[0];
            if (kRules[ri].key == "AI") button.enabled = false; // boxes replace the AI row button
        } else { button.y -= 36 * hiddenAbove; if (row == kDifficultySlot) button.enabled = false; }
        buttons.push_back(button);
    }
    CHECK(hiddenAbove == 5);
    // The right column reuses the same FIT, without the left column's compaction.
    // All rows enabled is the worst case; dependencies may disable some at runtime.
    for (size_t row = 0; row < kRowCount; ++row) {
        auto b = rect974(fit, "button.row" + std::to_string(row)); b.x += 640; buttons.push_back(b);
    }
    const bool modsChromeDisabled = source.find("modsPanel.setDefsElementDisabled( std::string(\"game.mcl_gamerules.button.\") + key, true )") != std::string::npos;
    for (const char* key : {"accept", "back", "preset"}) {
        auto b = rect974(fit, std::string("button.") + key); b.x += 640;
        b.enabled = !modsChromeDisabled; buttons.push_back(b);
    }
    for (size_t a = 0; a < buttons.size(); ++a)
        for (size_t b = a + 1; b < buttons.size(); ++b)
            if (buttons[a].enabled && buttons[b].enabled) CHECK_FALSE(overlaps974(buttons[a], buttons[b]));
    GameRules rules; const auto before = rules;
    int hits = 0;
    for (const auto& b : buttons) if (b.enabled && contains974(b, 555, 16) && b.rule >= 0) {
        ++hits; const auto& rule = kRules[b.rule];
        setLong(rules, rule, (getLong(rules, rule) + 1 > rule.hi) ? rule.lo : getLong(rules, rule) + 1);
    }
    CHECK(hits == 1);
    CHECK(rules.calledShots != before.calledShots);
    rules.calledShots = before.calledShots;
    CHECK(rules == before);
    // The invisible footer buttons must not react to a click on the help text.
    for (const auto& b : buttons) if (b.enabled) {
        CHECK_FALSE(contains974(b, 640 + 130, 535));
        CHECK_FALSE(contains974(b, 640 + 430, 535));
    }
    REQUIRE(source.find("mc2::rules::ruleRowState(") != std::string::npos);
    CHECK_FALSE(row974(kRules[5], 0)[1]); // active controls are re-enabled on refresh
    auto reactivated = kRules[0]; reactivated.key = "CalledShots";
    CHECK_FALSE(row974(reactivated, 0)[0]); CHECK_FALSE(row974(reactivated, 0)[1]);
    CHECK(source.find("!ruleActive( mc2::rules::kRules[ruleOfSlot( s )].key ) ) continue;") != std::string::npos);
}
TEST_CASE("974 hidden slider ignores a click and its stale position on the second begin") {
    GameRules working;
    for (int begin = 0; begin < 2; ++begin) {
        working = GameRules{}; // begin/defaults resets values but the widget position survives
        if (const auto value = slider974(kRules[2], 788, 0)) setLong(working, kRules[2], *value);
        CHECK(working.dropWeightStep == 5);
    }
    const auto active = slider974(kRules[6], 750, 0);
    REQUIRE(active); CHECK(*active == 150);
    const auto source = rules974Source("code/gamerulesdialog.cpp");
    CHECK(source.find("mc2::rules::activeSliderValue( r, pos, lastSlider[i] )") != std::string::npos);
}
TEST_CASE("974 pilot guard leaves both shared vehicle pilots assigned and out of the roster") {
    Pilot974 automatic{false}, normal{true};
    Pilot974* vehicleA = &automatic; Pilot974* vehicleB = &automatic; Pilot974* mech = nullptr;
    std::vector<Pilot974*> roster;
    auto putBack = [&](Pilot974* p) {
        if (vehicleA == p) vehicleA = nullptr;
        if (vehicleB == p) vehicleB = nullptr;
        roster.push_back(p);
    };
    // The drag guard encloses beginDrag, dimPilot and clearing the icon.
    Pilot974* dragged = nullptr;
    if (mayLeave974(vehicleA)) { dragged = vehicleA; vehicleA = nullptr; }
    CHECK(dragged == nullptr); CHECK(vehicleA == &automatic);
    CHECK(mayLeave974(static_cast<Pilot974*>(nullptr))); CHECK(mayLeave974(&normal));
    // Dropping a roster pilot on A must not put the shared vehicle pilot back.
    vehicleA = &automatic;
    if (vehicleA && mayLeave974(vehicleA)) putBack(vehicleA);
    vehicleA = &normal;
    if (!roster.empty()) mech = roster.front(); // subsequent ADD PILOT
    CHECK(vehicleA == &normal); CHECK(vehicleB == &automatic); CHECK(mech == nullptr); CHECK(roster.empty());
    const auto source = rules974Source("code/pilotreadyscreen.cpp");
    CHECK(source.find("pIcons[i].getPilot() && pIcons[i].getPilot()->get().isAvailable()") != std::string::npos);
    CHECK(source.find("if ( !pPilot || !mayLeaveMech( pPilot ) ) return;") != std::string::npos);
    CHECK(source.find("mc2::pilotMayLeaveMech(pilot, LogisticsData::instance->getVehiclePilot())") != std::string::npos);
#if __has_include("pilot_drag_rule.h")
    // A roster pilot whom the purchase file does not name is unavailable too, but he goes back to the list when he is displaced.
    Pilot974 unnamed{false};
    CHECK(mc2::pilotMayLeaveMech<Pilot974>(&unnamed, &automatic));
    CHECK_FALSE(mc2::pilotMayLeaveMech<Pilot974>(&automatic, &automatic));
#endif
}

#if __has_include("pilot_drag_rule.h")
TEST_CASE("1949 the open HIRE PILOTS panel owns the pointer over it: press, drag anchor and right click") {
    CHECK(mc2::onOpenPanel(true, 200.f, 150.f, 160.f, 90.f, 480.f, 230.f));
    CHECK_FALSE(mc2::onOpenPanel(true, 159.f, 150.f, 160.f, 90.f, 480.f, 230.f));
    CHECK_FALSE(mc2::onOpenPanel(true, 200.f, 320.f, 160.f, 90.f, 480.f, 230.f));
    CHECK_FALSE(mc2::onOpenPanel(false, 200.f, 150.f, 160.f, 90.f, 480.f, 230.f));
    CHECK(mc2::panelKeepsPointer(true, true, false, false));    // right click on the panel
    CHECK(mc2::panelKeepsPointer(false, true, true, true));     // a drag that began on the panel
    CHECK_FALSE(mc2::panelKeepsPointer(false, true, true, false));  // a drag that began elsewhere (pilot ghost, scroll thumb) crosses it
    CHECK_FALSE(mc2::panelKeepsPointer(false, true, false, true));  // plain hover updates the screen
    CHECK_FALSE(mc2::panelKeepsPointer(true, false, false, false)); // right click off the panel
    // Click on the panel, then press the scroll thumb quickly: the second press is a double click without a click, and it began off the panel.
    bool owner = mc2::pressOwner(true, false, true, false);
    CHECK(owner);
    CHECK(mc2::pressOwner(false, false, false, owner));   // held or dragged: unchanged
    owner = mc2::pressOwner(false, true, false, owner);
    CHECK_FALSE(mc2::panelKeepsPointer(false, true, true, owner));
}
#endif

TEST_CASE("974 removing a roster pilot restores the automatic vehicle pilot immediately") {
    Pilot974 automatic{false}, normal{true};
    for (bool vehicle : {false, true}) {
        Pilot974* assigned = &normal;
        if (mayLeave974(assigned)) {
#if __has_include("pilot_drag_rule.h")
            assigned = mc2::pilotAfterRemoval(vehicle, &automatic);
#else
            assigned = nullptr; // main only restores automatic pilots in begin()
#endif
        }
        CHECK(assigned == (vehicle ? &automatic : nullptr));
    }
    const auto source = rules974Source("code/pilotreadyscreen.cpp");
    CHECK(source.find("icon.setPilot(mc2::pilotAfterRemoval(vehicle, automatic))") != std::string::npos);
    size_t count = 0, at = 0;
    while ((at = source.find("clearRosterPilot( pIcons[i] );", at)) != std::string::npos) { ++count; ++at; }
    CHECK(count == 3); // drag, REMOVE and returning a displaced roster pilot
}

TEST_CASE("game rules: the campaign options screen: vanilla means no packs, one box per kind, needed packs stay") {
    namespace ch = mc2::choices;
    ch::Campaign c;
    c.autoPacks = {"bt2018_mechs", "mw5_mechs"};
    c.addons = {{.id = "compat-core", .name = "C", .base = true, .units = true}, {.id = "magic-ballistic-weapons", .name = "B"}, {.id = "magic-gamesys-tweaks", .name = "G"},
                {.id = "mco-compat", .name = "M", .base = true, .units = true}, {.id = "mw4_mechs", .name = "W", .units = true}, {.id = "new-mechs", .name = "New Mechs (beta)", .units = true}};
    const auto boxes = ch::unitBoxes(c);
    REQUIRE(boxes.size() == 5);   // compat-core and mco-compat share one box
    CHECK(boxes[4].name == "NEW MECHS");
    auto g = newCampaignDefaults();
    CHECK_FALSE(ch::isVanilla(c, g));
    CHECK(ch::unitTick(c, g, boxes[1]) == ch::Tick::On);   // an old selection mounts BT2018 by itself
    ch::setUnits(c, g, boxes[1], false);
    CHECK(ch::unitTick(c, g, boxes[1]) == ch::Tick::Off);
    CHECK(ch::unitTick(c, g, boxes[2]) == ch::Tick::On);   // MW5 keeps its state
    CHECK(mc2::mods::dependencies("bt2018_mechs", g.mods, c.addons) == "compat-core,@chosen-packs,mw5_mechs");
    mc2::mods::toggle(g.mods, "magic-gamesys-tweaks");
    CHECK(ch::weaponsTick(c, g) == ch::Tick::Mixed);
    mc2::mods::toggle(g.mods, "@infinite-money");
    g.salvage = kSalvageScarce;
    CHECK(ch::advancedChanges(c, g) == 2);
    g = ch::vanilla(c);
    CHECK(ch::isVanilla(c, g));
    auto old = g;
    old.mods.clear();
    CHECK_FALSE(ch::isVanilla(c, old));   // an old save without the stored pack choice behaves as today
    CHECK(ch::advancedChanges(c, g) == 0);
    const auto deps = mc2::mods::dependencies("bt2018_mechs,mw5_mechs,compat-core", g.mods, c.addons);
    CHECK(deps == "@chosen-packs");
    for (const bool stock : {true, false}) {
        CHECK_FALSE(mc2purchase::mountInstalledPack("bt2018_mechs", stock, deps, false));
        CHECK(mc2purchase::mountInstalledPack("bt2018_mechs", stock, "compat-core", false));   // old saves keep it
        CHECK(mc2purchase::mountInstalledPack("mw5_mechs", stock, "@chosen-packs,mw5_mechs", false));
    }
    CHECK(mc2::mods::layerSelectionDiffers("compat-core", "compat-core,@chosen-packs"));
    // A campaign that needs a pack: ticked, locked, and still vanilla.
    c.needs = {"mw4_mechs"};
    CHECK(ch::unitTick(c, g, boxes[3]) == ch::Tick::On);
    ch::setUnits(c, g, boxes[3], false);
    CHECK(ch::unitTick(c, g, boxes[3]) == ch::Tick::On);
    CHECK(ch::isVanilla(c, g));
    // A running campaign from an old save: its BT2018 mechs stay, whatever is reset.
    c.running = true;
    g = newCampaignDefaults();
    ch::keepUnits(c, g);
    CHECK_FALSE(ch::canBeVanilla(c, g));
    ch::reset(c, g);
    CHECK(ch::unitTick(c, g, boxes[1]) == ch::Tick::On);
    // The same with MC2X mechs only: the box, VANILLA ONLY and RESET ALL leave the pack in, with and without the kChosenPacks mark.
    c.autoPacks.clear();
    c.needs.clear();
    for (const char* mods : {"compat-core", "compat-core,@chosen-packs"}) {
        g = {};
        g.mods = mods;
        ch::keepUnits(c, g);
        CHECK_FALSE(ch::canBeVanilla(c, g));
        const auto running = ch::unitBoxes(c);
        ch::setUnits(c, g, running[0], false);
        ch::reset(c, g);
        CHECK(ch::unitTick(c, g, running[0]) == ch::Tick::On);
        ch::setUnits(c, g, running[1], true);   // a pack that was off can still be added
        CHECK(ch::unitTick(c, g, running[1]) == ch::Tick::On);
    }
    // An MC1 or MW4 campaign: the MC2 mech pack is always off and cannot be ticked.
    CHECK(ch::otherGameCampaign("mw4_campaign", "MechWarrior 4"));
    CHECK(ch::otherGameCampaign("mc1_campaign", "MechCommander 1"));
    CHECK_FALSE(ch::otherGameCampaign("MC2X-a", "MC2X"));
    CHECK_FALSE(ch::otherGameCampaign("my-mw4-mechs", "my mc1 pack"));
    c.otherGame = true;
    g = {};
    g.mods = "compat-core,@chosen-packs";
    const auto foreign = ch::unitBoxes(c);
    // One in progress keeps the pack its company's mechs come from, whatever is clicked.
    ch::keepUnits(c, g);
    ch::dropBarred(c, g);
    ch::setUnits(c, g, foreign[0], false);
    ch::reset(c, g);
    CHECK(ch::unitTick(c, g, foreign[0]) == ch::Tick::On);
    CHECK_FALSE(ch::canBeVanilla(c, g));
    c.running = false;
    ch::keepUnits(c, g);
    ch::dropBarred(c, g);
    CHECK(ch::unitTick(c, g, foreign[0]) == ch::Tick::Off);
    ch::setUnits(c, g, foreign[0], true);
    CHECK(ch::unitTick(c, g, foreign[0]) == ch::Tick::Off);
    CHECK(ch::canBeVanilla(c, g));
}

TEST_CASE("game rules: New Campaign Escape goes back to the picker, one named help line, START on the rules page") {
    const auto rules = rules974Source("code/gamerulesdialog.cpp");
    CHECK(rules.find("if ( choosingCampaign ) backToChoice = true;") != std::string::npos);
    CHECK(rules.find("setDefsElementVisible( \"game.mcl_gamerules.button.accept\", true );") != std::string::npos);
    CHECK(rules.find("if ( fromOptions && !optionsOpen && ( who == YES || who == kBack || who == NO ) )") != std::string::npos);
    CHECK(rules.find("const bool modHelp = modsLit && !showFocus;") != std::string::npos);
    CHECK(rules.find("return name + \" - \" + help;") != std::string::npos);
    CHECK(rules974Source("code/mainmenu.cpp").find("else if ( dlg->backToCampaignChoice() )") != std::string::npos);
    CHECK(rules974Source("code/logisticsdialog.cpp").find("if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_PRESSED && bFocus )") != std::string::npos);
}

TEST_CASE("game rules: the rules page behind ADVANCED has the first page's VANILLA ONLY bar, one state, and no second RESET ALL on a new campaign") {
    const auto rules = rules974Source("code/gamerulesdialog.cpp"), options = rules974Source("code/campaign_options.cpp");
    CHECK(rules.find("options.drawVanilla( vx, vy, vw, vh, vu, barLit, barFocus && showFocus );") != std::string::npos);
    CHECK(rules.find("options.toggleVanilla();") != std::string::npos);
    CHECK(rules.find("if ( fromOptions && working != barSeen ) { barSeen = working; options.followRules(); }") != std::string::npos);
    CHECK(rules.find("const bool oneControl = fromOptions && campaignStart;") != std::string::npos);
    CHECK(rules.find("static_assert( hiddenRuleUnits() >= kBarShift") != std::string::npos);
    CHECK(rules.find("if ( barLit ) return \"VANILLA ONLY - \" + options.vanillaHelp();") != std::string::npos);
    CHECK(options.find("drawBar( row, at, s, lit && showFocus, false );") != std::string::npos);
    CHECK(options.find("vanillaOn = mc2::choices::returnedVanilla( campaign, *rules, custom, vanillaOn );") != std::string::npos);
}

TEST_CASE("game rules: returning from the full list keeps the rules that became vanilla as the OFF mix") {
    namespace ch = mc2::choices; ch::Campaign c; c.autoPacks = {"bt2018_mechs"};
    auto rules = ch::vanilla(c), custom = rules; ch::setUnits(c, rules, ch::unitBoxes(c)[0], true); custom = rules; ch::setUnits(c, rules, ch::unitBoxes(c)[0], false);
    REQUIRE(ch::returnedVanilla(c, rules, custom, false)); CHECK_FALSE(mc2::mods::selected(custom.mods, "bt2018_mechs"));
}

TEST_CASE("game rules: a save between missions keeps the campaign's Pilot only, a save inside a mission takes the running mission's") {
    const bool wasPublished = g_published;
    const GameRules wasCurrent = g_current;
    GameRules sent;
    sent.pilotOnly = false;
    publish(sent);   // the last mission's snapshot
    LogisticsMissionInfo info;
    GameRules campaign;
    campaign.pilotOnly = true;
    info.setRules(campaign);
    for (const bool inMission : {false, true}) {
        g_savingMission = inMission;
        const std::string path = saveToFile(info, "game_rules_pilot_only_save");
        g_savingMission = false;
        FitIniFile in;
        REQUIRE(in.open(path.c_str()) == NO_ERR);
        CHECK(readFit(in).pilotOnly == !inMission);
        in.close();
        std::remove(path.c_str());
    }
    g_current = wasCurrent;
    g_published = wasPublished;
}

TEST_CASE("mods: a pack the company's mechs come from stays on, and so does the pack that switches it") {
    const std::set<std::string> owned{"mech-pack"}, none;
    CHECK(mc2::inventory_restore::companyNeedsPack(owned, "mech-pack", none));
    CHECK(mc2::inventory_restore::companyNeedsPack(owned, "parent", std::set<std::string>{"other", "mech-pack"}));
    CHECK_FALSE(mc2::inventory_restore::companyNeedsPack(owned, "parent", std::set<std::string>{"other"}));
    CHECK_FALSE(mc2::inventory_restore::companyNeedsPack(none, "mech-pack", none));
}
