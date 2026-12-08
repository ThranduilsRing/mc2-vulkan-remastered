#include "Platform/NativeFile.hpp"
#include "diagnostic_trace.h"
#include "../mclib/campaign_mod_catalogue.h"
// Copyright (C) Microsoft Corporation. All rights reserved.
#include "mc2_czstring.h"
#include "platform_str.h"
#include <cstring>
#include "prefs.h"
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
    std::string ids;
    const auto& addons = installedAddons();
    for (const auto& addon : addons)
        if (!mc2::mods::compatBase(addon.id) && mc2::mods::selected(mc2::gate::str<"MC2_MOD_DEPS">(), addon.id) &&   // a mounted base is not a rules pick
            mc2::mods::conflict(addon, addons, ids).empty()) mc2::mods::toggle(ids, addon.id);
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
        if (addon.id != "compat-core" && addon.id != "mc2x-compat" && addon.id != "mco-compat" && !mc2::mods::selected(ids, addon.id)) mc2::mods::toggle(ids, addon.id);
    return ids;
}
extern int loadPreferenceHotKeys(FitIniFile&);
extern int savePreferenceHotKeys(std::string&);
extern unsigned long long preferenceHotKeysFingerprint();
// The Gates snapshot plus the game-rules keys (owned here, see prefs.h).
std::vector<mc2::options::PreferenceValue> CPrefs::snapshotValues() const {
    auto out = mc2::options::preferenceSnapshot(*this, render);
    // A rule key equal to the default is never added to options.cfg; a key already in the file stays tracked so a revert to the default
    // still rewrites the stored non-default value.
    // A new campaign's starting rules are the baseline, so a player who explicitly picks Stock keeps Stock.
    const auto defaults = mc2::rules::cfgEntries(mc2::rules::newCampaignDefaults());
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
    sourceText_ = mc2::options::cfg::readTextFile(mc2::net::userFile(namePath).c_str());
    static_cast<mc2::options::Preferences&>(*this) = mc2::options::Preferences{};
    gameRules = mc2::rules::newCampaignDefaults();   // no stored rules: a new campaign starts from the Magic packs
    FitIniFile file;
    if (!sourceText_.empty() && file.open(sourceText_.data(), static_cast<int>(sourceText_.size())) == NO_ERR) {
        mc2::options::loadPreferences(file, *this);
        mc2::rules::loadCfgText(gameRules, sourceText_);
#ifndef VIEWER
        loadPreferenceHotKeys(file);
#endif
        file.close();
    }
    if (renderer < 0 || renderer > 3) renderer = 0;
    if (bitDepth && renderer == 3) bitDepth = 16;
    render = mc2::options::RenderOptions{};
    std::vector<mc2::options::Reject> rejects;
    mc2::options::cfg::loadFromText(render, sourceText_, &rejects);
    for (const auto& reject : rejects)
        mc2::options::logRejectedOption(reject.key, reject.text, reject.why, mc2::options::find(reject.key));
    if (!mc2::options::cfg::get(sourceText_, "GameRulesMods")) {
        gameRules.mods = mc2::rules::envModDefaults();   // the environment's preselection, on top of the new-campaign defaults
        for (const auto& id : mc2::mods::split(mc2::rules::newCampaignDefaults().mods))
            if (!mc2::mods::selected(gameRules.mods, id)) mc2::mods::toggle(gameRules.mods, id);
    }
    autoPickGraphics();
    loadedValues_ = snapshotValues();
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
        useShadows = t.objectShadows; useNonWeaponEffects = t.nonWeaponFx; useHighObjectDetail = t.highObjectDetail;
        aq::g_chosen = {true, pick};
    }
    if (!report || !(mc2::gate::get<"MC2_DIAG_VERBOSE">() || mc2_diag::tagRequested("AUTO_QUALITY"))) return;
    s_logged = true;
    const auto shown = aq::shownPreset(render, t, dev);
    mc2::fmt::print_err("[AUTO_QUALITY v1] gpu=\"{}\" device_type={} vram_mib={} unified={} rt={} source={} tier={} preset={}{} render_scale={:g} why={}\n",
        mc2::fmt::safe(dev.name.c_str()), dev.type, dev.vramBytes / aq::kMiB, dev.unifiedMemory ? 1 : 0, dev.rayQuery ? 1 : 0, source, static_cast<int>(pick.tier),
        mc2::options::gfxpanel::kPresetNames[static_cast<int>(shown.preset)], shown.textureAuto ? "(textures:auto)" : "", render.renderScale,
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

std::expected<void, int> CPrefs::saveStrings(const std::vector<std::pair<std::string, std::string>>& values) {
    // A first save creates the file the way save() does; the strings then go into its [MechCommander2] block.
    if (sourceText_.empty()) if (auto saved = save(); !saved) return saved;
    std::string text = sourceText_;
    for (const auto& [key, value] : values)
        text = mc2::options::cfg::setRaw(std::move(text), "MechCommander2", key, 's', "\"" + (value.empty() ? std::string("-") : value) + "\"");
    if (text == sourceText_) return {};
    return writeText(std::move(text));
}

std::expected<void, int> CPrefs::writeText(std::string text) {
    // Keep the existing recoverable backup, and never expose a partially written file to the next startup.
    const auto current = mc2::net::userFile("options.cfg");
    const auto temporary = mc2::net::userFile("options.cfg.tmp");
    const auto backup = mc2::net::userFile("options.cfg.old");
    if (std::FILE* output = std::fopen(temporary.c_str(), "wb")) {
        const bool written = std::fwrite(text.data(), 1, text.size(), output) == text.size();
        const bool closed = std::fclose(output) == 0;
        if (!written || !closed) { std::remove(temporary.c_str()); return std::unexpected(-1); }
    } else return std::unexpected(-1);
    mc2::platform::MakeLooseFileWritable(current.c_str());
    mc2::platform::MakeLooseFileWritable(backup.c_str());
    std::remove(backup.c_str());
    std::rename(current.c_str(), backup.c_str());
    if (std::rename(temporary.c_str(), current.c_str()) != 0) {
        std::rename(backup.c_str(), current.c_str());
        return std::unexpected(-1);
    }
    sourceText_ = std::move(text); loadedDefault_ = true;
    return {};
}
