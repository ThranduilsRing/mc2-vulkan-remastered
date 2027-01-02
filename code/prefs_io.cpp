#include "Platform/NativeFile.hpp"
#include "diagnostic_trace.h"
#include "../mclib/campaign_mod_catalogue.h"
// Copyright (C) Microsoft Corporation. All rights reserved.
#include "mc2_czstring.h"
#include "platform_str.h"
#include <cstring>
#include "prefs.h"
#include "../GameOS/gameos/fullscreen_transition.h"
#include "../GameOS/gameos/early_cfg.h"
#include "atomic_text_write.h"
#include "../mclib/vfs.h"
#include "utils/mc2log.h"
#include "Gates/gate.h"
#include "net/user_paths.h"
#include "Gates/preferences_cfg.h"
#include "Gates/render_options_publish.h"
#include "GuiRuntime/AutoQuality.h"
// GameOS/gameos/gameos_input.cpp: the one parse of MC2_WINDOW_OFFSCREEN / MC2_NO_CURSOR_GRAB (the unit binary stubs it).
bool gos_UnattendedRunRequested();
static const std::vector<mc2::mods::Addon>& installedAddons() {
    static const auto addons = mc2::mods::catalogue("mods");
    return addons;
}
std::string mc2::rules::envModDefaults() {
    auto ids = mc2::mods::rememberedAddons(mc2::gate::str<"MC2_MOD_DEPS">(), installedAddons());
    for (const auto& [id, on] : {std::pair{"@faster-weapons", mc2::gate::get<"MC2_DIRECT_FIRE_STRAIGHT">()},
         {"@infinite-money", mc2::gate::get<"MC2_CHEAT_INFINITE_MONEY">()}, {"@salvage-all", mc2::gate::get<"MC2_CHEAT_SALVAGE_ALL">()},
         {"@purchase-all", mc2::gate::get<"MC2_PURCHASE_ALL">()}, {"@jumpjets-all", mc2::gate::get<"MC2_JUMPJETS_ALL">()}})
        if (on) mc2::mods::toggle(ids, id);
    return ids;
}
// Before add-on selection, every installed catalogue add-on auto-mounted. Preserve those layers plus the environment toggles.
std::string mc2::rules::legacyCampaignMods() {
    // Without the saved content choice (harness runs) the layers are fixed by the environment: keep the toggles, name no other packs.
    if (!mc2::gate::get<"MC2_LAUNCHER_ENV_JSON">()) return envModDefaults();
    std::string ids = envModDefaults();
    for (const auto& addon : installedAddons())
        if (mc2::mods::legacyAutoMounted(addon.id) && !mc2::mods::selected(ids, addon.id)) mc2::mods::toggle(ids, addon.id);
    return ids;
}
extern int loadPreferenceHotKeys(std::string_view);
extern int savePreferenceHotKeys(std::string&);
extern unsigned long long preferenceHotKeysFingerprint();
// Mod rule defaults (data/config/game_rules.cfg in each mounted mod, applied in load order, the highest-priority mod last). Files are re-read only
// when the mod layer changes. Each applied rule and each bad line is reported once per distinct result: `[MOD] rules: ...` names the mod and the rules.
static void applyModRuleDefaults(mc2::rules::GameRules& g) {
    static uint64_t s_gen = ~0ull;
    static std::vector<std::pair<std::string, std::string>> s_layers;   // (mod id, file text), lowest priority first
    if (s_gen != mc2::vfs::generation()) {
        s_gen = mc2::vfs::generation();
        s_layers.clear();
        auto chain = mc2::vfs::candidates("data/config/game_rules.cfg");
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            if (it->provider == mc2::vfs::Provider::Mod && !it->physicalPath.empty())
                s_layers.emplace_back(it->mountName, mc2::options::cfg::readTextFile(it->physicalPath.c_str()));
    }
    static std::string s_lastReport;
    std::string report;
    for (const auto& [mod, text] : s_layers) {
        std::vector<std::string> changed, problems;
        mc2::rules::applyModRulesText(g, text, changed, problems);
        if (!changed.empty()) { report += "[MOD] rules: mod '" + mod + "' sets"; for (const auto& c : changed) report += " " + c; report += "\n"; }
        for (const auto& p : problems) report += "[MOD] rules: mod '" + mod + "' data/config/game_rules.cfg: bad entry " + p + ", skipped\n";
    }
    if (report != s_lastReport) { s_lastReport = report; if (!report.empty()) mc2::fmt::print_err("{}", mc2::fmt::safe(report.c_str())); }
}

// The rules a direct --mission start (harness, quickstart) plays under: the stock defaults, then the mods' rule defaults, then the player's own
// explicit options.cfg GameRules keys. The mod selection (GameRulesMods) is left alone, so it stays the environment's. With no mod and no
// GameRules keys this is exactly the old behaviour: the defaults.
mc2::rules::GameRules CPrefs::directStartRules() const {
    mc2::rules::GameRules g;
    applyModRuleDefaults(g);
    const std::string keepMods = g.mods;
    mc2::rules::loadCfgText(g, sourceText_);
    g.mods = keepMods;
    return g;
}

void mc2::rules::publishDirectStartRules(bool networked) {
    auto rules = prefs.directStartRules();
    rules.ai = mc2::options::g_quickstartAI;
    const auto published = rulesToPublish(networked, rules);
    auto sameButAi = published;   // the AI is not in the snapshot line, so it alone never needs a second one
    sameButAi.ai = current().ai;
    const bool changed = !(sameButAi == current());
    publish(published);
    if (changed)   // the default snapshot line printed at mission start would be wrong now
        MC2_LOG(Io, Info, "[GAME_RULES] snapshot networked={} calledShots={} pilotSkillWeight={} salvage={} cbillMultiplier={}", networked, published.calledShots, published.pilotSkillWeight, published.salvage, published.cbillMultiplier);
}

// The Gates snapshot plus the game-rules keys (owned here, see prefs.h).
std::vector<mc2::options::PreferenceValue> CPrefs::snapshotValues() const {
    auto out = mc2::options::preferenceSnapshot(*this, render);
    // A rule key equal to the default is never added to options.cfg; a key already in the file stays tracked so a revert to the default
    // still rewrites the stored non-default value.
    // A new campaign's starting rules are the baseline, so a player who explicitly picks Stock keeps Stock.
    // A mod's rule defaults count as the baseline too: a player value that differs from the mod's is explicit and must be written.
    auto baseline = mc2::rules::newCampaignDefaults();
    applyModRuleDefaults(baseline);
    const auto defaults = mc2::rules::cfgEntries(baseline);
    const auto current = mc2::rules::cfgEntries(gameRules);
    for (std::size_t i = 0; i < current.size(); ++i) {
        if ((current[i].key != "GameRulesMods" || mc2::rules::envModDefaults().empty()) && current[i].text == defaults[i].text && !mc2::options::cfg::get(sourceText_, current[i].key).has_value()) continue;
        out.push_back({current[i].key, current[i].text, current[i].type});
    }
    return out;
}
int CPrefs::load(mc2::czstring name) {
    FullPathFileName path;
    path.init("./", name, ".cfg");
    loadedDefault_ = S_stricmp(name, "options") == 0;
    const char* namePath = path;
    auto source = mc2::options::cfg::readForUpdate(mc2::net::userFile(namePath).c_str());
    readFailed_ = !source;
    if (readFailed_) return -1;
    sourceText_ = std::move(*source);
    static_cast<mc2::options::Preferences&>(*this) = mc2::options::Preferences{};
    gameRules = mc2::rules::newCampaignDefaults();   // no stored rules: a new campaign starts from the Magic packs
    applyModRuleDefaults(gameRules);                 // then the mods' rule defaults; the player's own stored keys below win
    FitIniFile file;
    if (!sourceText_.empty() && file.open(sourceText_.data(), static_cast<int>(sourceText_.size())) == NO_ERR) {
        mc2::options::loadPreferences(file, *this);
        if (const auto raw = mc2::options::cfg::get(sourceText_, "AudioDevice"); raw && raw->starts_with('"') && raw->ends_with('"')) {
            const auto device = mc2::earlycfg::stringValue(*raw);
            if (device.size() < sizeof(audioDevice)) std::memcpy(audioDevice, device.c_str(), device.size() + 1);
        }
        // A text key whose value holds a double quote (a name typed with one) is read as AudioDevice is: to the last quote of the line.
        mc2::options::forEachPreference(static_cast<mc2::options::Preferences&>(*this), [&](const auto& key, auto& value, char) {
            using T = std::remove_cvref_t<decltype(value)>;
            if constexpr (std::is_array_v<T> && std::rank_v<T> == 1 && std::is_same_v<std::remove_extent_t<T>, char>) {
                const auto raw = mc2::options::cfg::get(sourceText_, key);
                std::string text;
                if (!raw || !mc2::options::unquotedText(*raw, text)) return;   // not stringValue: a typed "-" is a name, not the empty mark
                if (text.size() < sizeof(T)) std::memcpy(value, text.c_str(), text.size() + 1);
            }
        });
        mc2::rules::loadCfgText(gameRules, sourceText_);
#ifndef VIEWER
        loadPreferenceHotKeys(sourceText_);
#endif
        file.close();
    }
    if (renderer < 0 || renderer > 3) renderer = 0;
    if (bitDepth != 16 && bitDepth != 32) bitDepth = 32;   // only 16 and 32 are depths (0 and SDL's 24-bit colour count are not)
    if (bitDepth && renderer == 3) bitDepth = 16;
    render = mc2::options::RenderOptions{};
    std::vector<mc2::options::Reject> rejects;
    mc2::options::cfg::loadFromText(render, sourceText_, &rejects);
    for (const auto& reject : rejects)
        mc2::options::logRejectedOption(reject.key, reject.text, reject.why, mc2::options::find(reject.key));
    if (!mc2::gate::get<"MC2_LAUNCHER_ENV_JSON">() || !mc2::options::cfg::get(sourceText_, "GameRulesMods")) {
        gameRules.mods = mc2::rules::envModDefaults();   // the environment's preselection, on top of the new-campaign defaults
        for (const auto& id : mc2::mods::split(mc2::rules::newCampaignDefaults().mods))
            if (!mc2::mods::selected(gameRules.mods, id)) mc2::mods::toggle(gameRules.mods, id);
    }
    autoPickGraphics();
    mc2::options::gfxpanel::resolveUnavailable(render);   // a temporal mode this build has no provider for shows what the renderer runs
    loadedValues_ = snapshotValues();
    // Settings from before the new trees do not know their row: decide it once from the card. The next save writes both rows, also when switched off.
    if (mc2::options::autoquality::startsWithNewTrees(mc2::options::g_device) && !gos_UnattendedRunRequested() && !mc2::gate::get<"MC2_SMOKE_MODE">() &&
        !mc2::options::cfg::get(sourceText_, "RestoredLeaves")) {
        if (!mc2::options::cfg::get(sourceText_, "UpdatedTrees")) render.updatedTrees = true;
        render.restoredLeaves = render.updatedTrees;
        std::erase_if(loadedValues_, [](const auto& v) { return v.key == "UpdatedTrees" || v.key == "RestoredLeaves"; });
    }
    // Ground grass starts on the same cards, decided once the same way.
    if (mc2::options::autoquality::startsWithNewTrees(mc2::options::g_device) && !gos_UnattendedRunRequested() && !mc2::gate::get<"MC2_SMOKE_MODE">() &&
        !mc2::options::cfg::get(sourceText_, "GroundGrass")) {
        render.groundGrass = true;
        std::erase_if(loadedValues_, [](const auto& v) { return v.key == "GroundGrass"; });
    }
    // While the whole preset is chosen by the card, nothing of it is written by an unrelated save: a file with only these rows would look like the
    // player's own graphics settings at the next start and the rest of the preset would be lost.
    if (mc2::options::autoquality::g_chosen.active) loadedValues_ = snapshotValues();
    // Startup reads these before SoundSystem exists; loading the defaults-screen draft must not publish it.
    if (this == &prefs) mc2::options::runtimePreferences() = static_cast<const mc2::options::Preferences&>(*this);
#ifndef VIEWER
    loadedKeyboard_ = preferenceHotKeysFingerprint();
#endif
    return 0;
}

// First launch (no saved graphics settings): choose the preset from the graphics card. A saved choice is never touched. Harness runs keep their own
// explicit settings, so they skip the pick unless the override channel asks for it (MC2_OPTIONS_OVERRIDE=AutoQuality=1). One log line per process.
void CPrefs::autoPickGraphics() {
    namespace aq = mc2::options::autoquality;
    static bool s_logged = false;
    const bool report = !s_logged;
    const auto& dev = mc2::options::g_device;
    const bool harness = gos_UnattendedRunRequested() || mc2::gate::get<"MC2_SMOKE_MODE">();
    const bool saved = aq::hasSavedGraphics(sourceText_);
    const char* source = saved ? "saved" : (harness && !mc2::options::g_autoQualityForced) ? "harness" : !dev.known ? "no_device" : "first_launch";
    aq::g_chosen = {};
    mc2::options::gfxpanel::Toggles t{pilotVideos, useShadows, useNonWeaponEffects, useHighObjectDetail, asyncMouse};
    aq::Pick pick;
    if (!std::strcmp(source, "first_launch")) {
        pick = aq::pickPreset(dev);
        aq::applyPick(pick, render, t);
        // A toggle the player already saved (Options ACCEPT writes it without any render key) stays theirs.
        namespace cfg = mc2::options::cfg;
        if (!cfg::get(sourceText_, "Shadows")) useShadows = t.objectShadows;
        if (!cfg::get(sourceText_, "UseNonWeaponEffects")) useNonWeaponEffects = t.nonWeaponFx;
        if (!cfg::get(sourceText_, "HighObjectDetail")) useHighObjectDetail = t.highObjectDetail;
        aq::g_chosen = {true, pick};
        // The card's own pick is the start value, not a change in the running game: only the first load of the real prefs latches it
        // (a draft such as OrgPrefs, opened from the Options screen, and a later reload must not move the applied value).
        static bool s_latched = false;
        if (this == &prefs && !s_latched) { s_latched = true; mc2::options::g_appliedBaseQuality = render.baseQuality; }
    }
    if (!report || !(mc2::gate::get<"MC2_DIAG_VERBOSE">() || mc2_diag::tagRequested("AUTO_QUALITY"))) return;
    s_logged = true;
    const auto shown = aq::shownPreset(render, t, dev);
    mc2::fmt::print_err("[AUTO_QUALITY v1] gpu=\"{}\" device_type={} vram_mib={} unified={} rt={} source={} tier={} preset={}{} render_scale={:g} frame_limit={} why={}\n",
        mc2::fmt::safe(dev.name.c_str()), dev.type, dev.vramBytes / aq::kMiB, dev.unifiedMemory ? 1 : 0, dev.rayQuery ? 1 : 0, source, static_cast<int>(pick.tier),
        mc2::options::gfxpanel::kPresetNames[static_cast<int>(shown.preset)], shown.textureAuto ? "(textures:auto)" : "", render.renderScale, render.frameRateLimit,
        mc2::fmt::safe(aq::g_chosen.active ? pick.why : saved ? "saved graphics settings" : "not chosen"));
}

std::expected<void, int> CPrefs::save() {
    const auto values = snapshotValues();
    std::string text = mc2::options::rewritePreferences(sourceText_, loadedValues_, values);
#ifndef VIEWER
    if (sourceText_.empty() || loadedKeyboard_ != preferenceHotKeysFingerprint())
        savePreferenceHotKeys(text);
#endif
    if (loadedDefault_ && text == sourceText_ && !sourceText_.empty()) return {};
    if (auto written = writeText(std::move(text)); !written) return written;
    loadedValues_ = values;
#ifndef VIEWER
    loadedKeyboard_ = preferenceHotKeysFingerprint();
#endif
    return {};
}

bool CPrefs::dropRefusedSize(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) {
    const mc2::present::SavedSize keep = mc2::present::reconcileSavedSize(resolutionX, resolutionY, refusedW, refusedH, drawW, drawH);
    if (!keep.changed) return false;
    const long previousX = resolutionX, previousY = resolutionY;
    resolutionX = keep.w;
    resolutionY = keep.h;
    if (!save()) { resolutionX = previousX; resolutionY = previousY; return false; }
    return true;
}

std::pair<unsigned, unsigned> CPrefs::savedFullscreenSize() const {
    const auto pick = mc2::earlycfg::savedPick(resolutionX, resolutionY, resolutionPicked);
    return {static_cast<unsigned>(pick.w), static_cast<unsigned>(pick.h)};
}

std::expected<void, int> CPrefs::saveStrings(const std::vector<std::pair<std::string, std::string>>& values) {
    // A first save creates the file the way save() does; the strings then go into its [MechCommander2] block.
    if (sourceText_.empty()) if (auto saved = save(); !saved) return saved;
    std::string text = sourceText_;
    for (const auto& [key, value] : values)
        text = mc2::options::cfg::setRaw(std::move(text), "MechCommander2", key, 's', "\"" + (value.empty() ? std::string("-") : value) + "\"");
    if (text == sourceText_) return {};
    return writeText(std::move(text));
}

std::expected<void, int> CPrefs::restore(const CPrefs& opened) {
    const bool saved = sourceText_ != opened.sourceText_;
    // The on-disk baseline (sourceText_, loadedValues_, loadedDefault_) only moves to the opening state once the write took: a failed
    // restore keeps it, so a retry still sees the file differ from the opening text and writes it.
    const auto diskText = std::move(sourceText_);
    const auto diskValues = std::move(loadedValues_);
    const bool diskDefault = loadedDefault_;
    const auto diskKeyboard = loadedKeyboard_;
    *this = opened;
    if (!saved) return {};
    auto written = sourceText_.empty() ? save()   // there was no options.cfg: write the opening values
                                       : writeText(sourceText_);
    if (!written) {
        sourceText_ = diskText; loadedValues_ = diskValues; loadedDefault_ = diskDefault; loadedKeyboard_ = diskKeyboard;
    }
    return written;
}

std::expected<void, int> CPrefs::writeText(std::string text) {
    if (readFailed_) return std::unexpected(-1);
    // Stage beside options.cfg, then one same-directory replace: there is never a moment with no options.cfg, and a failure leaves it untouched.
    // options.cfg.old is a best-effort copy of the file about to be replaced. State advances only after the replace took.
    const auto current = mc2::net::userFile("options.cfg");
    const auto backup = mc2::net::userFile("options.cfg.old");
    mc2::platform::MakeLooseFileWritable(current.c_str());
    mc2::platform::MakeLooseFileWritable(backup.c_str());
    std::error_code ignored;
    std::filesystem::copy_file(current, backup, std::filesystem::copy_options::overwrite_existing, ignored);
    if (mc2::io::writeTextFileAtomic(current, text)) return std::unexpected(-1);
    sourceText_ = std::move(text); loadedDefault_ = true;
    return {};
}
