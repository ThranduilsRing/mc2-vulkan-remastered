#include "Platform/FileSystem.hpp"
#include "Platform/NativeFile.hpp"
#define MAINMENU_CPP
/*************************************************************************************************\
MainMenu.cpp			: Implementation of the MainMenu component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "Platform/LegacyMouse.hpp"
#include "mc2_czstring.h"
#include"mainmenu.h"
#include"mclib.h"
#include"inifile.h"
#include"logisticsdata.h"
#include "icon_registry.h"
#include "career_preview.h"
#include "career_dialog.h"
#include "mods_window.h"
#include "prewarm.h"
#include"logisticsdialog.h"
#include"gamerulesdialog.h"
#include "rules_switch.h"
#include "../mclib/campaign_mod_catalogue.h"
#include"abutton.h"
#include"optionsscreenwrapper.h"
#include "../res/strings.res.h"
#include"mechlopedia.h"
#include"gamesound.h"
#include"aanimobject.h"
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include"multplyr.h"

#include"prefs.h"
#include "Gates/gate.h"
#include "Gates/render_options.h"
#include "Gates/render_options_cfg.h"
#include "Gates/gate_cold.h"   // str<>()
#include "gos_screenshot.h"
#include "mc2fmt.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "game_editor.h"
#include "imgui.h"
#include "net/runtime.h"
#include "net/internet_match.h"
#include "match_stop.h"
#include "diagnostic_trace.h"
#include "utils/mc2log.h"
#include "menu_save.h"
#include <map>
#include <set>
#include <optional>
#include "Gates/own/MC2_MP_CODE_FILE.h"
extern CPrefs prefs;
extern bool justStartMission;
#include "screen_settle_capture.h"
#include "file.h"
#include "Gates/gate_name.h"
#include "../GameOS/gameos/MC2Strings.h"
#include "logistics.h"
#include "logisticserrors.h"
#include "mission.h"
#include "model_override_registry.h"
#include "anim_override_registry.h"
#include "fx_def_registry.h"
#include "texture_assets.h"
#include "../GameOS/gameos/gos_render.h"
#include "weaponfx.h"

namespace {
bool& coopOpen = mc2::net::lobbyVisible();
// The reported hit regions; cleared when the lobby opens and at a match's Continue, so a second match prints its controls again.
struct CoopWidgetSeen { std::string position, printed; int stable = 0; };
std::map<std::string, CoopWidgetSeen> coopWidgets;
// 219 proof row (mouse-script runs only): the loaded campaign at the lobby and back at the menu after a match must be equal.
void campaignProofRow(std::string_view stage) {
    if (mc2::gate::str<"MC2_INPUT_SCRIPT">().empty() || !mc2_diag::tagRequested("COOP_UI") || !LogisticsData::instance || !LogisticsData::instance->hasCampaignRules()) return;
    auto& data = *LogisticsData::instance;
    const bool ready = data.mechBayDataReady();   // read first: the accessors below build the tables
    std::string inventory, tables;
    for (const auto* mech : data.getInventory())
        inventory += std::to_string(mech->getID()) + ":" + std::to_string(mech->getCost()) + ",";
    int count = 0;
    data.getEncyclopediaMechs(nullptr, count);
    std::vector<const LogisticsVariant*> variants(count);
    data.getEncyclopediaMechs(variants.data(), count);
    for (const auto* variant : variants)
        tables += std::to_string(variant->getID()) + ":" + std::to_string(variant->getCost()) + ",";
    count = 0;
    data.getAllComponents(nullptr, count);
    std::vector<LogisticsComponent*> components(count);
    data.getAllComponents(components.data(), count);
    for (const auto* component : components)
        tables += std::to_string(component->getID()) + ":" + std::to_string(component->getCost()) + ",";
    std::fprintf(stderr, "[MP_CAMPAIGN] stage=%.*s ready=%d cbills=%d rp=%d force=%zu inventory=%s tables=%s last=%s\n", static_cast<int>(stage.size()), stage.data(), ready ? 1 : 0,
        data.getCBills(), data.getResourcePoints(), data.getForceGroup().size(), inventory.c_str(), tables.c_str(),
        data.getLastMission().c_str());
}
// The stopped match this menu still has to explain: shown with the menu's one-button dialog, which keeps the menu behind it still until OK.
struct StoppedMatch { mc2::net::StopNotice notice; CampaignUnits before; };
std::optional<StoppedMatch> stoppedMatch;
bool stopDialogShown = false;   // the dialog on screen is the stopped match's: its OK button is reported to the scripted player
// Report real hit regions to the tailed mouse script; never activate controls here.
void coopProofWidget(std::string_view name, float left, float top, float right, float bottom, float width, float height) {
    if (mc2::gate::str<"MC2_INPUT_SCRIPT">().empty()) return;
    // Report a region only once it has held still for a few frames, and again if it later moves: the first frame of a
    // window lays out differently from the settled one, and a small window (a 640x360 pair) puts that stale position
    // outside the real button.
    auto& seen = coopWidgets;
    char position[48];
    std::snprintf(position, sizeof(position), "%.3f %.3f", (left + right) * 400 / width, (top + bottom) * 300 / height);
    auto& item = seen[std::string(name)];
    item.stable = item.position == position ? item.stable + 1 : 0;
    item.position = position;
    if (item.stable >= 5 && item.printed != position && mc2_diag::tagRequested("COOP_UI")) {
        item.printed = position;
        std::fprintf(stderr, "[COOP_UI] %.*s %s\n", static_cast<int>(name.size()), name.data(), position);
    }
}
// Every installed campaign, pack and save plays in this session (owner 11-28: no relaunch). Mounting other layers rebuilds what was
// read from the old ones and kept: the VFS index, the string catalog, the model/anim/effect override registries, the appearance types,
// the weapon effect table, cached textures, the logistics catalog and every front-end screen pointing into it. Object types, compbas, gamesys, ABL brains and
// terrain load per mission. Not rebuilt: sound banks and fonts, and the gates the game reads once into statics.
// A mod-layer switch, and the campaign start or save load riding on it, is a declared load: the window is pumped at every stage
// checkpoint, the hang dump is held off by those checkpoints, and the SLOW_LOAD limit applies between them. Nests (an outer one owns it).
// The load is timed from a real pump taken as it opens, so the frame's earlier menu work is judged as a frame, not as load time.
struct ModSwitchLoad {
    bool owned = graphics::loading_phase().empty();
    bool pumped = (graphics::pump_window_events(), true);
    graphics::HangLoadScope open;
    explicit ModSwitchLoad(std::string_view phase) {
        if (!owned) return;
        graphics::begin_loading_events();
        graphics::loading_events_phase(phase);   // a string literal: the pump keeps the view
    }
    ~ModSwitchLoad() { if (owned) graphics::end_loading_events(); }
    ModSwitchLoad(const ModSwitchLoad&) = delete;
    ModSwitchLoad& operator=(const ModSwitchLoad&) = delete;
};
// One stage of a switch is done: name the next one in the load-pump rows and pump the window.
void modSwitchStage(std::string_view phase) {
    graphics::loading_events_phase(phase);
    graphics::pump_loading_events();
}
// vfsMounted: the caller already mounted these layers and rebuilt the VFS for them (a save validated under its own layers).
bool switchModLayers(const PlayerFrontEnd::ModLayers& layers, Mechlopedia*& mechlopedia, bool vfsMounted = false) {
    if (!vfsMounted && layers == PlayerFrontEnd::ModLayers{PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()}) return false;
    const ModSwitchLoad load("mod_switch.drop_screens");
    graphics::pump_loading_events();
    if (logistics) logistics->dropScreensForModLayers();
    std::unique_ptr<Mechlopedia>(std::exchange(mechlopedia, nullptr)).reset();
    unit_icons::shutdown();
    if (!vfsMounted) {
        modSwitchStage("mod_switch.vfs");
        PlayerFrontEnd::mountLayers(layers);
        InitModSearchPaths("./mods/");
    }
    modSwitchStage("mod_switch.strings");
    MC2Strings::ReloadForModLayers();
    modSwitchStage("mod_switch.overrides");
    ModelOverrideRegistry::reloadForModLayers();
    AnimOverrideRegistry::reloadForModLayers();
    mc2fxdefs::EffectDefRegistry::reloadForModLayers();
    modSwitchStage("mod_switch.appearance_types");
    Mission::reloadAppearanceTypes();
    modSwitchStage("mod_switch.weapon_effects");
    if (weaponEffects) { weaponEffects->destroy(); weaponEffects->init("Effects"); }   // kept from boot into the next mission
    modSwitchStage("mod_switch.textures");
    mc2::textures::flushSources(false);
    modSwitchStage("mod_switch.logistics");
    if (LogisticsData::instance) LogisticsData::instance->reloadForModLayers();
    modSwitchStage("mod_switch.screens");
    if (logistics) logistics->buildScreensForModLayers();
    graphics::pump_loading_events();
    MC2_LOG(Io, Info, "mod layers switched in session: mod={} deps={}", layers.mod, layers.deps);
    return true;
}
// Solo Missions: a pack's mission plays with the pack layered over the session's mods (its mod.json deps join through the mount); a
// stock row plays on the session's layers.
PlayerFrontEnd::ModLayers soloLayers(std::string_view pack) { return PlayerFrontEnd::soloLayers(pack, PlayerFrontEnd::sessionLayers()); }
// A Game List row of other layers ("<mod>::<fit>") mounts them in this session and becomes its campaign FIT; false = an unusable key.
// The layers the picked campaign's Game Rules ACCEPT starts from (unset: the mounted ones, for a boot-started campaign).
std::optional<PlayerFrontEnd::ModLayers> rulesFrom;
PlayerFrontEnd::StagedCampaign stagedCampaign;   // a cross-mod pick awaiting its Game Rules ACCEPT (not mounted yet)
bool mountCampaign(std::string& campaignFile, Mechlopedia*& mechlopedia) {
    stagedCampaign.cancel();
    const bool crossMod = PlayerFrontEnd::isCrossModKey(campaignFile);
    // A row of the session's own campaign plays on the session's layers: a Solo Missions pack mounted since then does not stay.
    rulesFrom = PlayerFrontEnd::rulesStart(crossMod, {PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()}, PlayerFrontEnd::sessionLayers());
    if (!crossMod) return true;
    PlayerFrontEnd::ModLayers layers;
    std::string fit;
    if (!PlayerFrontEnd::campaignLayers(campaignFile, layers, fit)) return false;
    // Staged only: switching now would rebuild logistics (roster, variants) before the Game Rules dialog is accepted. The dialog's ACCEPT
    // mounts it; with no dialog beginCampaignRules commits it; a cancelled dialog discards it.
    stagedCampaign.stage(layers);
    rulesFrom = layers;
    campaignFile = std::move(fit);
    return true;
}
// The sentence for the one-button dialog that explains why the match stopped ("" when this player chose Leave: nothing to explain).
// One row per return to the menu, judged by scripts/run_mp_loopback_proof.py; the path is last because it may hold spaces.
std::string takeStoppedMatchText() {
    auto stop = std::move(*stoppedMatch);
    stoppedMatch.reset();
    const auto now = campaignUnits();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stop.notice.at).count();
    std::fprintf(stderr, "[MP_STOP v1] at_menu reason=%s ms=%lld flag=%d inventory=%d/%d force=%d/%d log=%s\n",
        mc2::net::stopReasonId(stop.notice.reason), static_cast<long long>(ms), justStartMission ? 1 : 0,
        stop.before.inventory, now.inventory, stop.before.forceGroup, now.forceGroup, stop.notice.log.c_str());
    std::fflush(stderr);
    return mc2::net::stopSentence(stop.notice);
}
// Starts a company on the layers its order needs, with the add-ons of the rules. ALL MAPS belongs to no mod, so no campaign mod stays mounted.
// The other orders play the campaign the player started or loaded in this session; without one, the session's own campaign (a Solo Missions pack
// mounted since the start does not stay). The window and the boot hook both start here. "" = started, else why not.
std::string startCareerCompany(const std::string& company, mc2::career::Order order, mc2::rules::GameRules rules, Mechlopedia*& mechlopedia) {
    rules.pilotOnly = false;   // a campaign's choice, not remembered for a career
    auto& data = *LogisticsData::instance;
    const std::string chosen = data.chosenCampaign();   // before the switch, which forgets it
    PlayerFrontEnd::ModLayers layers = PlayerFrontEnd::careerStart(!chosen.empty(), {PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()},
                                                                   PlayerFrontEnd::sessionLayers());
    std::string fit;
    if (order == mc2::career::Order::allMaps && !PlayerFrontEnd::campaignLayers(PlayerFrontEnd::kStockNoModKey, layers, fit))
        return "the base game cannot be mounted without the campaign mod";
    switchModLayers(PlayerFrontEnd::rulesLayers(rules, layers), mechlopedia);
    return data.startCareer(company, rules, order, chosen);
}
// How MissionBegin is entered for the running campaign's current mission: the career's home campaign has no mission to select, its contract opens
// the briefing.
long missionEntryStatus() {
    return LogisticsData::instance && LogisticsData::instance->isHomeCampaign() ? LogisticsScreen::SKIPONENEXT : LogisticsScreen::RESTART;
}
// What the lobby shows: one line when the connection opens and one per message.
void logCoopLobby(const mc2::net::LobbyState& state) {
    static bool opened = false;
    static std::string error;
    static std::uint32_t notices = 0;
    const bool print = mc2_diag::tagRequested("COOP_UI");
    if (state.opened && !opened) {
        notices = 0;   // a new connection counts from 0 again
        if (print) std::fprintf(stderr, "[COOP_UI] lobby opened role=%s\n", state.hosting ? "host" : "join");
    }
    if (print && !state.error.empty() && state.error != error)
        std::fprintf(stderr, "[COOP_UI] lobby error: %s%s\n", state.refused ? "handshake refused: " : "", state.error.c_str());
    if (print && !state.notice.empty() && state.notices != notices)
        std::fprintf(stderr, "[COOP_UI] lobby notice: handshake refused: %s\n", state.notice.c_str());
    if (!state.notice.empty()) notices = state.notices;
    opened = state.opened;
    error = state.error;
}
// A plain sentence for the common lobby faults; state.error keeps its text for the logs and the proof tools.
bool lobbySearch = false;   // the last join was "Find game on this network"
std::string lobbyErrorText(const mc2::net::LobbyState& s) {
    if (lobbySearch && !s.hosting && s.error == "MP peer disconnected")
        return "No game answered on this network. The host must press Host game first. With a VPN or a second network, type the host's address instead.";
    if (s.error == "MP peer disconnected") return s.hosting ? "The other player left or the connection was lost. Press Host game to wait again."
        : "No answer from the host, or the host closed the lobby. Check the address, that the host pressed Host game, and that the host's firewall lets the game through (UDP, the port in the address).";
    if (s.error == "ENet host creation failed") return "This port is in use, perhaps by a second copy of the game. Close it or type another port.";
    if (s.error.starts_with("invalid MP endpoint")) return "Type the host's address, for example 192.168.1.5:23460, or the name of the host's PC.";
    if (s.error.starts_with("MP loading timeout")) return "The other player did not finish connecting within 10 minutes. Try again.";
    return s.error;
}
std::string stockMissionName(int index) {
    char name[16]; std::snprintf(name, sizeof(name), "mc2_%02d", index + 1);
    return std::string(name);
}
std::string stockMissionLabel(int index) {
    const std::string id = stockMissionName(index);
    const std::string friendly = LogisticsData::instance ? LogisticsData::instance->getMissionFriendlyName(id.c_str()) : std::string();
    return friendly.empty() ? id : friendly + " (" + id + ")";
}
// Internet play (1325). Hidden until the service address is set; no contact with the service or a STUN server before "Continue".
struct InternetPage {
    std::unique_ptr<mc2::net::InternetService> service;
    std::optional<mc2::net::InternetMatch> match;
    bool consented = false, asking = false;
    int hostMode = 0, picked = -1;   // hostMode 0 = only with code, 1 = in the open list
    char code[16] = "";
    std::string codeError;
    std::string handoff;             // the code last written to MC2_MP_CODE_FILE
    ~InternetPage() {
        if (!match) return;
        match->abandon();   // nothing through the session: it is destroyed before this page
        // The close request of a host goes out on the service's own thread; give it a moment, it is not worth a hang.
        const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (service && service->busy() && std::chrono::steady_clock::now() < limit) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
};
InternetPage internetPage;
std::uint32_t internetNow() {
    return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// 16 hex digits of the mounted mods (campaign mod and add-ons), the same for every copy that plays the same ones.
std::string internetModsText() {
    std::uint64_t hash = 1469598103934665603ull;
    for (const unsigned char c : PlayerFrontEnd::activeModId() + "|" + PlayerFrontEnd::activeModDeps()) { hash ^= c; hash *= 1099511628211ull; }
    return std::format("{:016x}", hash);
}
// A proof run on one PC (MC2_MP_CODE_FILE): the internet buttons answer to the proof driver's names Host and Join.
bool internetProofNames() { return !mc2::gate::str<"MC2_MP_CODE_FILE">().empty(); }
bool internetBusy() {
    const auto& page = internetPage;
    return page.match && (page.match->busy() || page.match->phase() == mc2::net::InternetMatch::Phase::Failed ||
                          page.match->phase() == mc2::net::InternetMatch::Phase::Connected);
}
// Every frame the page is open, after pumpLobby.
void internetStep() {
    auto& page = internetPage;
    if (!page.match) return;
    const auto& state = mc2::net::lobbyState();
    if (!state.error.empty() && page.match->busy()) page.match->cancel();   // the lobby's own text says why
    const bool idle = page.match->phase() == mc2::net::InternetMatch::Phase::Idle;
    page.match->setListing(idle, mc2::net::protocolVersion, internetNow());
    page.match->step(internetNow());
    if (page.match->phase() == mc2::net::InternetMatch::Phase::Connected && !state.error.empty()) page.match->cancel();
}
// The page is closed or a match started: nothing keeps running.
void internetClose() {
    auto& page = internetPage;
    if (!page.match) return;
    page.match->setListing(false, 0, 0);
    page.match->cancel();
    page.picked = -1;
    page.handoff.clear();
}
mc2::net::InternetMatch::Setup internetSetup(bool host, const std::string& mission, const std::string& title) {
    mc2::net::InternetMatch::Setup setup;
    setup.proto = mc2::net::protocolVersion;
    setup.build = mc2::net::internetBuildText();
    setup.mods = internetModsText();
    setup.name = std::string(&prefs.playerName[0][0]);
    setup.mission = mission;
    setup.title = title;
    setup.isPrivate = internetPage.hostMode == 0;
    (void)host;
    return setup;
}
void drawInternetPart(int selectedMission, float scale) {
    if (mc2::net::lobbyServiceAddress().empty()) return;
    using Phase = mc2::net::InternetMatch::Phase;
    auto& page = internetPage;
    ImGui::Separator();
    ImGui::TextUnformatted("Internet games");
    const auto consent = [&] {
        page.consented = true;
        page.service = mc2::net::makeLobbyService();
        page.match.emplace(*page.service, mc2::net::internetNat());
        mc2::net::onLobbyStart(&internetClose);
    };
    if (!page.consented && internetProofNames()) consent();   // a scripted proof run has no one to click Continue
    if (!page.consented) {
        if (!page.asking) {
            if (ImGui::Button("Play over the internet ...")) page.asking = true;
            return;
        }
        ImGui::TextWrapped("The other player can see your internet address.");
        if (ImGui::Button("Continue")) consent();
        ImGui::SameLine();
        if (ImGui::Button("Back")) page.asking = false;
        return;
    }
    auto& match = *page.match;
    const auto cancel = [&] { match.cancel(); mc2::net::closeLobby(); page.handoff.clear(); };
    if (match.phase() != Phase::Idle) {
        if (match.phase() == Phase::Failed) {
            ImGui::PushTextWrapPos();
            ImGui::TextUnformatted(match.error().c_str());
            ImGui::PopTextWrapPos();
        } else {
            ImGui::TextUnformatted(match.status().c_str());
        }
        if (!match.code().empty() && match.hosting() && match.phase() == Phase::Waiting) {
            ImGui::TextUnformatted("Tell the other player this code:");
            ImGui::SetWindowFontScale(scale * 2.5f);
            ImGui::TextUnformatted(match.code().c_str());
            ImGui::SetWindowFontScale(scale);
            if (ImGui::Button("Copy")) ImGui::SetClipboardText(match.code().c_str());
            if (const std::string file = mc2::gate::str<"MC2_MP_CODE_FILE">(); !file.empty() && page.handoff != match.code()) {
                // Test support: two copies on one PC pass the code through a file instead of typing it.
                if (std::FILE* out = std::fopen(file.c_str(), "wb")) { std::fputs(match.code().c_str(), out); std::fclose(out); }
                page.handoff = match.code();
                if (mc2_diag::tagRequested("COOP_UI")) std::fprintf(stderr, "[COOP_UI] Listening 0 0\n");   // the proof driver's cue for the guest
            }
        }
        if (!match.notice().empty()) {
            ImGui::PushTextWrapPos();
            ImGui::TextUnformatted(match.notice().c_str());
            ImGui::PopTextWrapPos();
        }
        if (ImGui::Button("Cancel")) cancel();
        coopProofItem("NetCancel");
        return;
    }
    // Nothing is running: the list of open games, join by code, host.
    const auto& games = match.games();
    ImGui::TextUnformatted("Open games:");
    if (ImGui::BeginListBox("##internetgames", ImVec2(-1, ImGui::GetTextLineHeightWithSpacing() * 5.5f))) {
        for (int i = 0; i < static_cast<int>(games.size()); ++i) {
            const auto& game = games[i];
            const auto state = mc2::net::gameState(game, mc2::net::internetBuildText(), internetModsText());
            ImGui::PushID(i);
            const std::string row = game.name + "   " + game.mission + "   " + mc2::net::gameStateText(state);
            if (ImGui::Selectable(row.c_str(), page.picked == i)) page.picked = i;
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }
    if (games.empty()) ImGui::TextUnformatted(match.listed() ? "No open games right now." : "Looking for open games ...");
    if (!match.listError().empty()) { ImGui::PushTextWrapPos(); ImGui::TextUnformatted(match.listError().c_str()); ImGui::PopTextWrapPos(); }
    const bool pickedOk = page.picked >= 0 && page.picked < static_cast<int>(games.size());
    const auto pickedState = pickedOk ? mc2::net::gameState(games[page.picked], mc2::net::internetBuildText(), internetModsText()) : mc2::net::GameState::Same;
    ImGui::BeginDisabled(!pickedOk || pickedState == mc2::net::GameState::OtherVersion);
    if (ImGui::Button("Join")) {
        mc2::net::openMeetingLobby(false, "mc2_01");
        auto setup = internetSetup(false, {}, {});
        setup.id = games[page.picked].id;
        match.startGuest(std::move(setup), internetNow());
    }
    coopProofItem(internetProofNames() ? "NetJoinList" : "NetJoin");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) match.refreshList();
    if (pickedOk && pickedState == mc2::net::GameState::OtherVersion)
        ImGui::TextUnformatted("This game has another version of MechCommander 2 than yours: the two cannot play together.");
    else if (pickedOk && pickedState == mc2::net::GameState::OtherMods)
        ImGui::TextUnformatted("This game uses other mods than yours.");
    ImGui::InputText("Code", page.code, sizeof(page.code));
    if (page.code[0] == 0)
        if (const std::string file = mc2::gate::str<"MC2_MP_CODE_FILE">(); !file.empty())
            if (std::FILE* in = std::fopen(file.c_str(), "rb")) {   // test support, see above
                const auto got = std::fread(page.code, 1, sizeof(page.code) - 1, in);
                page.code[got] = 0;
                std::fclose(in);
            }
    ImGui::SameLine();
    if (ImGui::Button("Join by code")) {
        const std::string normal = mc2::net::lobbyNormalizeCode(page.code);
        if (normal.empty()) page.codeError = mc2::net::internetErrorText("bad_code", {});
        else {
            page.codeError.clear();
            mc2::net::openMeetingLobby(false, "mc2_01");
            auto setup = internetSetup(false, {}, {});
            setup.code = normal;
            match.startGuest(std::move(setup), internetNow());
        }
    }
    coopProofItem(internetProofNames() ? "Join" : "NetJoinCode");
    if (!page.codeError.empty()) ImGui::TextUnformatted(page.codeError.c_str());
    ImGui::Separator();
    ImGui::TextUnformatted("Host a game for the mission chosen above:");
    if (ImGui::RadioButton("Only with code", page.hostMode == 0)) page.hostMode = 0;
    ImGui::SameLine();
    if (ImGui::RadioButton("Show in the open list", page.hostMode == 1)) page.hostMode = 1;
    if (ImGui::Button("Host over the internet")) {
        const std::string mission = stockMissionName(selectedMission);
        mc2::net::openMeetingLobby(true, mission);
        match.startHost(internetSetup(true, mission, stockMissionLabel(selectedMission)), internetNow());
    }
    coopProofItem(internetProofNames() ? "Host" : "NetHost");
}
void drawCoopLobby() {
    if (!ImGui::GetCurrentContext()) return;
    const auto* viewport = ImGui::GetMainViewport();
    const float scale = viewport->WorkSize.y / 1080.0f;
    // Adapters and DHCP leases change between visits: read this PC's addresses again each time the lobby opens.
    static bool addressesRead = false;
    static std::vector<std::string> addresses;
    if (!coopOpen) { addressesRead = false; internetClose(); return; }
    if (!addressesRead) { addresses = mc2::net::lanAddresses(); addressesRead = true; }
    mc2::net::pumpLobby();
    internetStep();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
        viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(740 * scale, 520 * scale));
    ImGui::Begin("Co-op lobby", &coopOpen, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
    ImGui::SetWindowFontScale(scale);
    static char endpoint[64] = "127.0.0.1:23460";
    static int selected = 0;
    const auto& state = mc2::net::lobbyState();
    ImGui::TextUnformatted("MECHCOMMANDER 2 / CO-OP (experimental)");
    ImGui::Separator();
    const bool internetRunning = internetBusy();
    if (!state.offered && !mc2::net::lobbyConnected() && !internetRunning) {
        ImGui::InputText("Address", endpoint, sizeof(endpoint));
        ImGui::TextWrapped("Host a game: your friend joins with this address. Join: type the address your friend sees. Find game looks on this network only.");
        const std::string port = mc2::net::allInterfacesEndpoint(endpoint).substr(std::string_view("0.0.0.0").size());   // ":23460"
        for (const auto& address : addresses) {
            ImGui::PushID(address.c_str());
            ImGui::Text("This PC: %s", address.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText((address + port).c_str());
            ImGui::PopID();
        }
        const auto missionName = [](int index) {
            char name[16]; std::snprintf(name, sizeof(name), "mc2_%02d", index + 1);
            return std::string(name);
        };
        const auto missionLabel = [&missionName](int index) {
            const std::string id = missionName(index);
            const std::string friendly = LogisticsData::instance ? LogisticsData::instance->getMissionFriendlyName(id.c_str()) : std::string();
            return friendly.empty() ? id : friendly + " (" + id + ")";
        };
        if (ImGui::BeginCombo("Stock mission", missionLabel(selected).c_str())) {
            for (int i = 0; i < 24; ++i)
                if (ImGui::Selectable(missionLabel(i).c_str(), selected == i)) selected = i;
            ImGui::EndCombo();
        }
        if (ImGui::Button("Host game")) {
            // The page promises every interface at the typed port; the transport binds exactly the address it is given.
            mc2::net::openLobby(true, mc2::net::allInterfacesEndpoint(endpoint), missionName(selected));
            if (state.error.empty() && mc2_diag::tagRequested("COOP_UI")) std::fprintf(stderr, "[COOP_UI] Listening 0 0\n");
        }
        if (!internetProofNames()) coopProofItem("Host");
        ImGui::SameLine();
        if (ImGui::Button("Join game")) { lobbySearch = false; mc2::net::openLobby(false, endpoint, "mc2_01"); }
        if (!internetProofNames()) coopProofItem("Join");
        ImGui::SameLine();
        if (ImGui::Button("Find game on this network")) { lobbySearch = true; mc2::net::openLobby(false, "255.255.255.255" + port, "mc2_01"); }
        ImGui::TextWrapped("Waiting for a peer after Host or Join. Both players need the same version of the game.");
    }
    if (!state.offered && !mc2::net::lobbyConnected()) drawInternetPart(selected, scale);
    if (!state.offered && state.opened && state.error.empty() && !internetRunning)
        ImGui::TextUnformatted(state.hosting ? "Waiting for the other player..." : lobbySearch ? "Looking for a game on this network..." : "Connecting...");
    if (state.offered && state.error.empty()) {
        ImGui::Text("Mission: %s", state.mission.c_str());
        ImGui::Text("Host: %s", (state.hosting ? state.localReady : state.peerReady) ? "READY" : "not ready");
        ImGui::Text("Player 2: %s", (state.hosting ? state.peerReady : state.localReady) ? "READY" : "not ready");
        bool ready = state.localReady;
        if (ImGui::Checkbox("I'm ready", &ready)) mc2::net::lobbyReady(ready);
        if (!state.localReady) coopProofItem("Ready");
        if (state.hosting) {
            ImGui::BeginDisabled(!state.canStart());
            if (ImGui::Button("Start mission")) mc2::net::lobbyStart();
            if (state.canStart()) coopProofItem("Start");
            ImGui::EndDisabled();
        } else ImGui::TextUnformatted("The host starts when both players are ready.");
    }
    ImGui::PushTextWrapPos();
    if (!state.error.empty()) ImGui::TextUnformatted(lobbyErrorText(state).c_str());
    if (!state.notice.empty()) ImGui::TextUnformatted(state.notice.c_str());
    ImGui::PopTextWrapPos();
    logCoopLobby(state);
    if (ImGui::Button("Back (Esc)") || ImGui::IsKeyPressed(ImGuiKey_Escape) || userInput->getKeyDown(KEY_ESCAPE)) coopOpen = false;
    ImGui::End();
    if (!coopOpen) { mc2::net::closeLobby(); internetClose(); }
}
}
// 219: one box for every outcome of a lobby match (Logistics::render after the result); Continue goes to the main menu. 1134: it is the
// game's own one-button dialog (the art, font and button of the stop notice); the numbers are read from the page, never counted here.
void mc2::net::drawResultPage() {
    auto& page = resultPage;
    static bool began = false;
    auto* dialog = LogisticsOneButtonDialog::instance();
    if (!dialog) {
        page.continued = true;   // no dialog art loaded: nothing to show, the menu comes back
        return;
    }
    userInput->mouseOn();
    if (!began) {
        const auto row = [](const char* who, const SideTally& side) {
            return std::format("{}: {} {}, {} lost, {} destroyed", who, side.started, side.started == 1 ? "unit" : "units", side.lost, side.destroyed);
        };
        const char* result = page.outcome == Outcome::Won ? "Mission won" : page.outcome == Outcome::Lost ? "Mission lost" : "Draw";
        const std::string text = std::format("{}: {}, {}\n{}\n{}\n{}", page.mission, result, matchClock(page.stats.ticks),
            row("Host", page.stats.side[0]), row("Player 2", page.stats.side[1]), row("Enemy", page.stats.side[2]));
        dialog->setText(IDS_DIALOG_OK, IDS_DIALOG_OK, IDS_DIALOG_OK);
        dialog->setText(text.c_str());
        dialog->begin();
        began = true;
    }
    dialog->update();
    dialog->render();
    const auto* ok = dialog->getButton(0);
    float x = ok ? ok->globalLeft() : 0, y = ok ? ok->globalTop() : 0, w = ok ? ok->width() : 0, h = ok ? ok->height() : 0;
    float width = Environment.screenWidth, height = Environment.screenHeight;
    if (dialog->getDefsElementScreenRect("game.mcl_dialog_onebutton.button.cancel_okay_whatever_button", x, y, w, h)) GuiRuntime::GetDisplaySize(width, height);
    if (w > 0 && h > 0) coopProofWidget("Continue", x, y, x + w, y + h, width, height);
    if (!page.announced) {
        page.announced = true;
        if (mc2_diag::tagRequested("COOP_UI")) {
            std::fprintf(stderr, "[MP_RESULT] tick=%llu outcome=%s\n", static_cast<unsigned long long>(page.tick), outcomeText(page.outcome));
            const auto& s = page.stats;
            std::fprintf(stderr, "[MP_STATS] tick=%llu host=%d/%d/%d client=%d/%d/%d enemy=%d/%d/%d\n", static_cast<unsigned long long>(s.ticks),
                s.side[0].started, s.side[0].lost, s.side[0].destroyed, s.side[1].started, s.side[1].lost, s.side[1].destroyed,
                s.side[2].started, s.side[2].lost, s.side[2].destroyed);
        }
    }
    if (dialog->isDone()) {
        began = false;
        page.continued = true;
        coopWidgets.clear();
    }
}
void coopProofItem(std::string_view name) {
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const auto size = ImGui::GetIO().DisplaySize;
    coopProofWidget(name, a.x, a.y, b.x, b.y, size.x, size.y);
}
void coopProofRegion(std::string_view name, float x, float y, float w, float h, float width, float height) {
    coopProofWidget(name, x, y, x + w, y + h, width, height);
}
CampaignUnits campaignUnits() {
    if (!LogisticsData::instance) return {};
    return {static_cast<int>(LogisticsData::instance->getInventory().size()), static_cast<int>(LogisticsData::instance->getForceGroup().size())};
}
void showMatchStopped(mc2::net::StopNotice notice, CampaignUnits before) {
    stoppedMatch = StoppedMatch{std::move(notice), before};
    coopWidgets.clear();   // the scripted player waits for rows printed after the stop
}


constexpr int MM_MSG_NEW_CAMPAIGN = 90;
constexpr int MM_MSG_SAVE = 92;
constexpr int MM_MSG_LOAD = 91;
constexpr int MM_MSG_MULTIPLAYER = 93;
constexpr int MM_MSG_RETURN_TO_GAME = 94;
constexpr int MM_MSG_OPTIONS = 95;
constexpr int MM_MSG_ENCYCLOPEDIA = 96;
constexpr int MM_MSG_EXIT = 97;
constexpr int MM_MSG_SINGLE_MISSION = 98;
constexpr int MM_MSG_LEGAL = 99;

extern volatile bool mc2IsInMouseTimer;
extern volatile bool mc2IsInDisplayBackBuffer;

void MouseTimerKill();

extern void (*AsynFunc)(RECT& WinRect,DDSURFACEDESC2& mouseSurfaceDesc );




extern bool bInvokeOptionsScreenFlag;
bool	MainMenu::bDrawMechlopedia = false;;
bool	MainMenu::bLoadShown = false;

void SplashIntro::init()
{
	FullPathFileName path;
	path.init( artPath, "mcl_splashscreenintro", ".fit" );

	FitIniFile file;
	if ( NO_ERR != file.open( path ) )
	{
		char errorStr[256];
		(*std::format_to_n( errorStr, sizeof(errorStr) - 1, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) ).out = '\0');
		Assert(0,0,errorStr );
	}

	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button", nullptr, "AnimObject" );
}

MainMenu::MainMenu(  )
{
	optionsScreenWrapper = nullptr;
	bOptions = 0;
	bSave = bLoad = 0;
	helpTextArrayID = 0;
	mechlopedia = nullptr;
	bDrawMechlopedia = 0;
	tuneId = -1;
	bLoadSingle = 0;
	bLoadCampaign = 0;
	bRulesDlg = false;
	rulesForSolo = false;
	introOver = 0;
	bHostLeftDlg = 0;

	introMovie = nullptr;
}

//-------------------------------------------------------------------------------------------------

MainMenu::~MainMenu()
{
	if ( optionsScreenWrapper )
		optionsScreenWrapper.reset();
}

int MainMenu::init( FitIniFile& file )
{
	file.seekBlock("Tunes");
	file.readIdLong("TuneId",tuneId);

	setLayoutNeeds( { "mcl_mm.fit", 14, 3, 10, 0, 2, false } ); // stock element counts; see LayoutNeeds
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button", nullptr, "AnimObject" );
	// Text0 is the stock hover-help box (top right); feed it like every other screen.
	helpTextArrayID = 0;
	defsHelpTextKey = "game.mcl_mm.text.help_text_area";

	FullPathFileName name;
	name.init( artPath, "mcl_sp", ".fit" );
	FitIniFile file2;
	if ( NO_ERR != file2.open( name ) )
	{
		char errorStr[256];
		(*std::format_to_n( errorStr, sizeof(errorStr) - 1, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(name)) ).out = '\0');
		Assert(0,0,errorStr );
	}

	background.init( file2, "Static", "Text", "Rect", "Button", nullptr, "AnimObject" );

	for ( int i = 0; i < buttonCount; i++ )
	{
		buttons[i].setMessageOnRelease();
		buttons[i].setPressFX(LOG_VIDEOBUTTONS);
		buttons[i].setHighlightFX(LOG_DIGITALHIGHLIGHT);
	}

	beginAnim.initWithBlockName( &file, "InAnim" );
	endAnim.initWithBlockName( &file, "OutAnim" );


	intro.init();

	FullPathFileName path;
	path.init( artPath, "mcl_mp_loadmap", ".fit" );

	FitIniFile mpFile;

	if ( NO_ERR != mpFile.open( path ) )
	{
		char error[256];
		(*std::format_to_n( error, sizeof(error) - 1, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)) ).out = '\0');
		Assert( 0, 0, error );
		return -1;		
	}

	singleLoadDlg.init( &mpFile );

	introMovie = nullptr;

	// Open on the first displayed update, after startup work and renderer setup.
	introMovie = new MC2Movie;

	return 0;
}

void MainMenu::begin()
{
	// No load is open at the main menu: one left open would hold the hang dump off and keep loading_work pumping.
	if ( !graphics::loading_phase().empty() )
		graphics::end_loading_events();
	rulesFrom.reset();
	if ( const int open = graphics::g_openLoads.load( std::memory_order_relaxed ); open != 0 )	// RAII scopes: only an incompatible quick load
		MC2_LOG( Io, Warn, "main menu: {} hang-hold load scope(s) open (LoadHold caps them at 60 s)", open );	// reaches here inside one
	status = RUNNING;
	promptToQuit = 0;
	beginAnim.begin();
	beginFadeIn( 0 );
	endAnim.end();
	background.beginFadeIn( 0 );
	endResult = RUNNING;
	musicStarted = false;
	bLoadSingle = 0;
	bLoadCampaign = 0;
	bRulesDlg = false;
	promptToDisconnect = 0;
	bLegal = 0;

	// no host left dlg, sometimes we get this begin call 2x's due to netlib weirdness
	if ( !introMovie )
	{
			while (mc2IsInMouseTimer)
				;

			//ONLY set the mouse BLT data at the end of each update.  NO MORE FLICKERING THEN!!!
			// BLOCK THREAD WHILE THIS IS HAPPENING
			mc2IsInDisplayBackBuffer = true;

			mc2UseAsyncMouse = prefs.asyncMouse;
			if ( !mc2UseAsyncMouse)
				MouseTimerKill();

			mc2IsInDisplayBackBuffer = false;

			AsynFunc = nullptr;

			//Force mouse Cursors to smaller or larger depending on new video mode.
			userInput->initMouseCursors("cursors");
			userInput->mouseOn();
			userInput->setMouseCursor( mState_LOGISTICS );

			DWORD localRenderer = prefs.renderer;
			if (prefs.renderer != 0 && prefs.renderer != 3)
				localRenderer = 0;

   			bool localFullScreen = prefs.fullScreen;
   			bool localWindow = !prefs.fullScreen;
   			if (Environment.fullScreen && prefs.fullScreen)
   				localFullScreen = false;


			// make sure we get into 800 x 600 mode
			if ( Environment.screenWidth != 800 )
			{
			
				if (prefs.renderer == 3)
					gos_SetScreenMode(800,600,16,0,0,0,true,localFullScreen,0,localWindow,0,localRenderer);
				else
					gos_SetScreenMode(800,600,16,prefs.renderer,0,0,0,localFullScreen ,0,localWindow,0,localRenderer);
			}


	}
}

void MainMenu::end()
{
	endAnim.end();
	bHostLeftDlg = 0;
	mc2::career::closePreview();   // leaving the menu always closes the preview window
	mc2::modsmenu::closeWindow();

}

void MainMenu::setDrawBackground( bool bNewDrawBackground )
{
	bDrawBackground = bNewDrawBackground;
	if ( bDrawBackground && !introOver)
	{
		intro.begin();
	}
}

// The mod layers a campaign save was made under (mounted in this session before it loads).
static PlayerFrontEnd::ModLayers saveLayers( FitIniFile& file )
{
	char mod[256] = {}, deps[1024] = {};
	const bool recorded = file.seekBlock( "General" ) == NO_ERR && file.readIdString( "ActiveMod", mod, sizeof(mod) - 1 ) == NO_ERR &&
		file.readIdString( "ModDeps", deps, sizeof(deps) - 1 ) == NO_ERR;
	// An older save names its packs only through the legacy rules migration (no Mods key): load it under the layers those rules need.
	const auto rules = mc2::rules::readFit( file, mc2::rules::legacyCampaignMods );
	return { PlayerFrontEnd::saveLoadMod( recorded, mod, PlayerFrontEnd::activeModId() ),
		mc2::mods::dependencies( PlayerFrontEnd::loadModField( deps ), rules.mods, mc2::mods::catalogue( "mods" ) ) };
}

static std::expected<void, long> loadCampaignSave(FitIniFile& file, Mechlopedia*& mechlopedia)
{
	const auto layers = saveLayers(file);
	const PlayerFrontEnd::ModLayers previous{PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()};
	const ModSwitchLoad load("save_load.mount");
	if (layers != previous)
	{
		// The save is checked under its own layers; that mount is kept when it passes (one VFS rebuild), restored when it fails.
		PlayerFrontEnd::mountLayers(layers);
		InitModSearchPaths("./mods/");
		modSwitchStage("save_load.validate");
		const auto validated = LogisticsData::preflightModCampaignSave(file);
		if (!validated)
		{
			modSwitchStage("save_load.restore");
			PlayerFrontEnd::mountLayers(previous);
			InitModSearchPaths("./mods/");
			return validated;
		}
		switchModLayers(layers, mechlopedia, true);
	}
	modSwitchStage("save_load.campaign");
	return LogisticsData::instance->load(file);
}

// What code/career_trip.cpp needs of the menu.
static mc2::career::TripHost tripHost( Mechlopedia*& mechlopedia )
{
	return { [&mechlopedia]( const PlayerFrontEnd::ModLayers& layers ) { switchModLayers( layers, mechlopedia ); },
		[&mechlopedia]( FitIniFile& file ) { return loadCampaignSave( file, mechlopedia ).has_value(); } };
}
static bool tripEntryDrawn = false;	// render() drew BACK TO COMPANY in the last frame; update() takes its click before the menu under it does

// A campaign that cannot start or load: tell the player with the existing one-button dialog (the host-left dialog slot) instead of silently doing nothing.
static void showCampaignRefusal( bool& dialogFlag, mc2::czstring text )
{
	LogisticsOneButtonDialog::instance()->setText( text );
	LogisticsOneButtonDialog::instance()->begin();
	dialogFlag = true;
}

// A loaded career between missions returns to the hub window: the dialog is made here (a fresh process has never built it, and its entry
// button is only drawn on the menu) and opened, so the window is never "open" without an instance. false = no dialog (defs page missing):
// previewOpen stays unset and the caller takes the stock path.
// The ONE place the hub opens (boot-load hook, Load dialog): it ends the splash first, the state a click through it leaves. While the dialog is
// open update() returns early and render() returns before the dialog, so a running splash would keep the hub invisible for good.
bool MainMenu::openCareerHub()
{
	if ( !CareerDialog::init() ) return false;
	introOver = true;
	userInput->mouseOn();
	CareerDialog::instance()->begin();
	return true;
}

void MainMenu::returnFromTrip()
{
	const std::string notice = mc2::career::returnHome( *LogisticsData::instance, tripHost( mechlopedia ) );
	setDrawBackground( true );	// also from the menu over the mech bay: that bay was the employer's
	endAnim.end();
	beginAnim.begin();
	if ( LogisticsData::instance->careerTrip )
		showCampaignRefusal( bHostLeftDlg, notice.c_str() );	// the company could not be loaded: BACK TO COMPANY stays on the menu
	else
	{
		mc2::career::previewNotice() = notice;
		if ( mc2::gate::str<"MC2_BOOT_CAREER">().empty() ) openCareerHub();	// the boot hook settles by itself
	}
}

// New Campaign: after the picker, the Game Rules dialog (hidden in multiplayer: rules are forced to the defaults there).
bool MainMenu::beginCampaignRules( std::string_view campaignFile )
{
	if ( MPlayer || mc2::net::active() || !GameRulesDialog::init() )
	{
		stagedCampaign.commit( [this]( const PlayerFrontEnd::ModLayers& layers ) { switchModLayers( layers, mechlopedia ); } );	// no dialog: the pick mounts now
		return false;
	}
	rulesCampaign = campaignFile;
	introOver = true; // a boot-started campaign may open Rules before the splash animation finishes
	// Rules returns before the normal menu update: bind its background art before the first render.
	background.update();
	bLoadCampaign = false;
	bRulesDlg = true;
	// A player who has never chosen starts a campaign from newCampaignDefaults (code/game_rules.h).
	// Owner 12-11: the stock campaign starts vanilla, any mod campaign on the Magic AI, so the AI is the campaign kind's default, never the
	// last campaign's pick. The mods stay the player's remembered choice. A staged cross-mod pick is not mounted yet: its own mod decides.
	// The mod ACCEPT will mount decides (rulesFrom: the staged pick or the session layers), not whatever is mounted now.
	const std::optional<std::string> rulesMod = rulesFrom ? std::optional<std::string>( rulesFrom->mod ) : std::nullopt;
	const bool stockCampaign = mc2::rules::stockCampaignFor( rulesMod, PlayerFrontEnd::activeModId() );
	// The campaign's own rules file, read from its folder: a staged pick is not mounted yet.
	mc2::rules::GameRules own;
	std::vector<std::string> changed, problems;
	if ( const std::string mod = rulesMod.value_or( std::string( PlayerFrontEnd::activeModId() ) ); !mod.empty() )
		mc2::rules::applyModRulesText( own, mc2::options::cfg::readTextFile( ( "mods/" + mod + "/data/config/game_rules.cfg" ).c_str() ), changed, problems );
	GameRulesDialog::instance()->begin( mc2::rules::newCampaignStart( prefs.gameRules, stockCampaign, own ), true, false, rulesMod );
	return true;
}

int	MainMenu::handleMessage( unsigned long what, unsigned long who )
{
	switch ( who )
	{
		case 100:
            game_editor::enter(true);
            return 1;
		case MM_MSG_NEW_CAMPAIGN:
			if ( MPlayer )
			{
				LogisticsOKDialog::instance()->setText( IDS_PROMPT_TO_DISCONNECT, IDS_DIALOG_NO, IDS_DIALOG_YES );
				LogisticsOKDialog::instance()->begin();
				endResult = MM_MSG_NEW_CAMPAIGN;
				promptToDisconnect = true;
			}
			else
			{
				endAnim.begin();
				beginAnim.end();
				bLoadCampaign = true;
				LogisticsSaveDialog::instance()->beginCampaign();
				if ( LogisticsSaveDialog::instance()->isDone() )
				{
					// a missing campaign file is logged by startNewCampaign; stay on the menu instead of RESTART
					std::string campaignFile = LogisticsSaveDialog::instance()->getFileName();
					if ( !mountCampaign( campaignFile, mechlopedia ) )
					{
						endAnim.end();
						beginAnim.begin();
						showCampaignRefusal( bHostLeftDlg, PlayerFrontEnd::campaignRefusal().empty() ? "This campaign's mod is not installed." : PlayerFrontEnd::campaignRefusal().c_str() );
					}
					else if ( beginCampaignRules( campaignFile ) )
						;	// the Game Rules dialog takes over; ACCEPT starts the campaign
					else if ( LogisticsData::instance->startNewCampaign( campaignFile.c_str()) )
						status = RESTART;
					else
					{
						endAnim.end();
						beginAnim.begin();
						bLoadCampaign = false;
						showCampaignRefusal( bHostLeftDlg, "This campaign could not be started: its campaign file is missing or damaged." );
					}
				}
			}
			break;
		case MM_MSG_SAVE:
			if ( MPlayer )
			{
				LogisticsOKDialog::instance()->setText( IDS_PROMPT_TO_DISCONNECT, IDS_DIALOG_NO, IDS_DIALOG_YES );
				LogisticsOKDialog::instance()->begin();
				endResult = who;
				promptToDisconnect = true;
			}
			else
			{
		
				// need to pop dialog here
				LogisticsSaveDialog::instance()->begin();
				endAnim.begin();
				beginAnim.end();
				bSave = true;
			}
			break;

		case MM_MSG_LOAD:

			if ( MPlayer )
			{
				LogisticsOKDialog::instance()->setText( IDS_PROMPT_TO_DISCONNECT, IDS_DIALOG_NO, IDS_DIALOG_YES );
				LogisticsOKDialog::instance()->begin();
				endResult = who;
				promptToDisconnect = true;
			}
			else
			{
			
				// need to pop dialog here
				LogisticsSaveDialog::instance()->beginLoad();
				endAnim.begin();
				beginAnim.end();
				bLoad = true;
			}
			break;
		case MM_MSG_MULTIPLAYER:
			coopOpen = mc2::net::lobbyFrontEndEligible(bDrawBackground);
			if (coopOpen) {
				// 219: finish this PC's own mech and price tables before a guest mounts the host's files: the first mech of a match
				// would otherwise build them from the host's data, and a new campaign after the match would get the host's mechs.
				const ModSwitchLoad load("coop.local_tables");
				LogisticsData::instance->init();
				coopWidgets.clear();
				campaignProofRow("lobby");
			}
			break;

		case MM_MSG_RETURN_TO_GAME:
			{
			if ( !bDrawBackground )
			{
				endAnim.begin();
				beginAnim.end();
				endResult = NEXT;
				soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
				soundSystem->playDigitalMusic(LogisticsData::instance->getCurrentMissionTune().value_or(-1));
			}
			}
			break;
		case MM_MSG_OPTIONS:
			// need to throw up the options screen here...
			if (!optionsScreenWrapper)
			{
				optionsScreenWrapper = std::make_unique_for_overwrite<OptionsScreenWrapper>();
				optionsScreenWrapper->init();
			}
			optionsScreenWrapper->begin();

			bOptions = !optionsScreenWrapper->isDone();
			break;
		case MM_MSG_ENCYCLOPEDIA:
			bDrawMechlopedia = true;
			beginFadeOut(1.0);
			if ( !mechlopedia )
			{
				mechlopedia = new Mechlopedia;
				mechlopedia->init();
			}

			mechlopedia->begin();
			break;
		case MM_MSG_EXIT:
			promptToQuit = 1;
			// may need to set the text here
			LogisticsOKDialog::instance()->setText( IDS_DIALOG_QUIT_PROMPT,
					IDS_DIALOG_NO, IDS_DIALOG_YES );
				
			LogisticsOKDialog::instance()->begin();
			getButton( who )->press( 0 );
			break;

		case MM_MSG_SINGLE_MISSION:

			if ( MPlayer )
			{
				LogisticsOKDialog::instance()->setText( IDS_PROMPT_TO_DISCONNECT, IDS_DIALOG_NO, IDS_DIALOG_YES );
				LogisticsOKDialog::instance()->begin();
				endResult = who;
				promptToDisconnect = true;
			}
			else
			{
				bLoadSingle = true;
				endAnim.begin();
				beginAnim.end();
				singleLoadDlg.beginSingleMission();
				getButton( who )->press( 0 );
			}
			break;

		case MM_MSG_LEGAL:
			{
				bLegal = 1;
				// may need to set the text here
				if ( !LogisticsLegalDialog::instance() )
				{
					FullPathFileName path;
					path.init( artPath, "mcl_dialoglegal", ".fit" );
					FitIniFile file;
					file.open( path );
					LogisticsLegalDialog::init( file );
				}
				LogisticsLegalDialog::instance()->setText( IDS_DIALOG_OK,
						IDS_DIALOG_OK, IDS_DIALOG_OK );
				//Needs to be this long for LOC!
				// -fs
				char realText[2048];
				cLoadString(IDS_LAWYER_BABBLE, realText, 2047 );
				char lawyerBabble[2048];
				DWORD pIDLen{ 64 };
				char pID[64];
				(*std::format_to_n( pID, sizeof(pID) - 1, "none (not needed)" ).out = '\0');
				gos_LoadDataFromRegistry("PID", pID, &pIDLen);
				sprintf( lawyerBabble, realText, pID );
				LogisticsLegalDialog::instance()->setText( lawyerBabble );
				LogisticsLegalDialog::instance()->begin();
				LogisticsLegalDialog::instance()->setFont( IDS_LAWYER_BABBLE_FONT );				
				getButton( who )->press( 0 );
			}
			break;
		default:
			break;
	}

	return 0;
}

void MainMenu::choose( const mc2::shell::MenuChoice& choice )
{
	const bool load = choice.what == "load";
	if ( load || choice.what == "save" )
	{
		// As if the player had picked the name in our own window: the steps after it are the same.
		LogisticsSaveDialog::instance()->choose( load, choice.name );
		endAnim.begin();
		beginAnim.end();
		( load ? bLoad : bSave ) = true;
		return;
	}
	constexpr std::pair<std::string_view, int> kButtons[] = { { "new", MM_MSG_NEW_CAMPAIGN }, { "solo", MM_MSG_SINGLE_MISSION }, { "multiplayer", MM_MSG_MULTIPLAYER },
		{ "options", MM_MSG_OPTIONS }, { "quit", MM_MSG_EXIT } };
	for ( const auto& [name, id] : kButtons )
		if ( choice.what == name ) handleMessage( 0, id );
}

void MainMenu::skipIntro()
{
	if ( introMovie )
	{
		introMovie->stop();
		delete introMovie;
		introMovie = nullptr;

	}
}

void MainMenu::update()
{
    if (mc2::career::previewOpen && CareerDialog::instance())
    {
        CareerDialog::instance()->update();
        if (std::exchange(CareerDialog::instance()->startRequested, false) && LogisticsData::instance)
        {
            mc2::career::previewStarted(startCareerCompany(std::string(mc2::career::newCompany), mc2::career::previewOrder(), prefs.gameRules, mechlopedia));
            CareerDialog::instance()->refresh();
        }
        if (std::exchange(CareerDialog::instance()->tripRequested, false) && LogisticsData::instance)
        {
            const ModSwitchLoad load("career_trip.mount");
            const std::string why = mc2::career::leaveHome(*LogisticsData::instance, tripHost(mechlopedia));
            const bool stuck = !why.empty() && LogisticsData::instance->careerTrip;   // refused under the pack, and the company did not load again
            if (why.empty() || stuck)
            {
                mc2::career::closePreview();
                if (stuck) showCampaignRefusal(bHostLeftDlg, why.c_str());
                else status = SKIPONENEXT;   // as Solo Missions enters its briefing
                return;
            }
            mc2::career::previewNotice() = why;
            CareerDialog::instance()->refresh();
        }
        if (CareerDialog::instance()->isDone())
        {
            if (CareerDialog::instance()->launchRequested) status = missionEntryStatus();   // GAMEPLAY-18.7: MissionBegin takes the career contract's mission
            CareerDialog::instance()->launchRequested = false;
            mc2::career::closePreview();
        }
        return;
    }
    if (coopOpen || mc2::modsmenu::suppressMenuUpdate()) return;
    if (LogisticsData::instance && LogisticsData::instance->careerTrip && !introMovie && !bHostLeftDlg &&
        (mc2::career::returnsNow(LogisticsData::instance->careerTrip, bDrawBackground) || (tripEntryDrawn && CareerDialog::entryClicked(*this))))
    {
        tripEntryDrawn = false;
        returnFromTrip();
        return;
    }
	{	// via-menu timing marker (scripts/run_smoke.py --via-menu reads its wallclock stamp): the first time the main menu runs
		static bool s_menuMarked = false;
		if ( !s_menuMarked ) { s_menuMarked = true; mc2::fmt::print_out("[VIA_MENU v1] event=main_menu\n"); }
	}
    if (!introMovie) mc2::prewarm::pumpMain(4.0, mc2::prewarm::Screen::MainMenu, !bDrawBackground);
    const auto pickedCampaign = PlayerFrontEnd::takeCampaignStart();
    if (!pickedCampaign.empty() && LogisticsData::instance) {
        skipIntro();
        if (beginCampaignRules(pickedCampaign))
            ;   // the relaunched child shows the same Game Rules dialog as a same-mod campaign; ACCEPT starts it
        else if (LogisticsData::instance->startNewCampaign(pickedCampaign.c_str())) {
            LogisticsData::instance->setRules(prefs.gameRules);
            status = RESTART;
        }
        else
            showCampaignRefusal( bHostLeftDlg, "This campaign could not be started: its campaign file is missing or damaged." );
        return;
    }
	// The bay changed the MODS rows of the running campaign (rules_switch.h): reload its scratch save under the new layers, repairing loadouts.
	if ( !mc2::rules_switch::state().pendingSave.empty() && LogisticsData::instance && !introMovie )
	{
		const std::string name = std::exchange( mc2::rules_switch::state().pendingSave, std::string() );
		FitIniFile file;
		bool loaded = false;
		if ( NO_ERR == file.open( name.c_str(), READ, 50, true ) )
		{
			mc2::rules_switch::state().repairLoad = true;
			loaded = loadCampaignSave( file, mechlopedia ).has_value();
			mc2::rules_switch::state().repairLoad = false;
			file.close();
		}
		std::error_code removeError;
		std::filesystem::remove( name, removeError );   // scratch: never left in the Load list
		if ( loaded )
		{
			LogisticsData::instance->noteRulesSwitch();
			status = missionEntryStatus();
		}
		else
			showCampaignRefusal( bHostLeftDlg, "The rules could not be switched for this campaign; reload your last save." );
		return;
	}
	// MC2_BOOT_LOAD_SAVE=<save .fit>: test hook. One-shot, same sequence as the Load dialog (mount the save's mod layers, then
	// LogisticsData::load), then RESTART; MissionBegin parks at MC2_BOOT_TO_SCREEN (default bay). MC2_SAVE_DIR should name a COPY.
	{
		static bool s_bootLoadFired = false;
		const std::string bootSave = mc2::gate::str<"MC2_BOOT_LOAD_SAVE">();
		if ( !s_bootLoadFired && !bootSave.empty() && LogisticsData::instance && !introMovie )
		{
			s_bootLoadFired = true;
			std::string name = std::filesystem::path( bootSave ).is_absolute() ? bootSave : std::string( savePath ) + bootSave;
			if ( name.size() < 4 || S_stricmp( name.c_str() + name.size() - 4, ".fit" ) != 0 )
				name += ".fit";
			FitIniFile file;
			// Test convention: a save named rules-switch*.fit loads in repair mode, as the bay's rules switch does (rules_switch.h).
			mc2::rules_switch::state().repairLoad = std::filesystem::path( name ).filename().string().starts_with( "rules-switch" );
			const bool bootLoaded = NO_ERR == file.open( name.c_str(), READ, 50, true ) && loadCampaignSave(file, mechlopedia);
			if ( bootLoaded && mc2::rules_switch::state().repairLoad )
				LogisticsData::instance->noteRulesSwitch();
			mc2::rules_switch::state().repairLoad = false;
			if ( bootLoaded )
			{
				file.close();
				mc2::fmt::print_err( "boot-load-save: loaded {}\n", name );
				if ( mc2::career::loadReachesHub() && openCareerHub() )
				{
					setDrawBackground( true );   // a career between missions returns to the hub window (see loadReachesHub)
				}
				else
					status = missionEntryStatus();
			}
			else
				mc2::fmt::print_err( "boot-load-save: FAILED to load {}\n", name );
			return;
		}
	}
	// MC2_BOOT_TO_BAY=<campaign .fit basename> (e.g. "pictures of a rebellion"):
	// headless boot for screen capture. One-shot: auto-start the campaign (mirrors
	// the New-Campaign menu action) and request RESTART, which enters MissionBegin;
	// MissionBegin then jumps straight to the mech bay (see its RESTART handler) so
	// the LOGISTICS capture can dump the bay/purchase/loadout/launch screens with no
	// clicks. Requires MC2_ACTIVE_MOD + MC2_MOD_DEPS set (as options.cfg ActiveMod/ModDeps do).
	{
		static bool s_bootToBayFired = false;
		const std::string bootCampText = mc2::gate::str<"MC2_BOOT_TO_BAY">();   // "" when unset or empty
		const char* bootCamp = bootCampText.c_str();
		// The intro movie plays first unless it was skipped (MC2_MENU_CANARY_SKIP_INTRO, which MissionBegin honours by dropping it):
		// a --via-menu run must pay it like a player; the headless harnesses all set the skip.
		if ( !s_bootToBayFired && bootCamp[0] && LogisticsData::instance && !introMovie )
		{
			s_bootToBayFired = true;
			if ( !LogisticsData::instance->startNewCampaign( bootCamp ) )
			{
				// missing campaign: error already logged, stay on the main menu
				showCampaignRefusal( bHostLeftDlg, "This campaign could not be started: its campaign file is missing or damaged." );
				return;
			}
			// MC2_BOOT_TO_MISSION=<mission FileName>: jump to a specific mission's
			// logistics instead of the campaign's first mission. Used to boot the
			// LAST purchasing-enabled mission (fullest roster -> highest icon indices)
			// for icon-atlas verification. startNewCampaign defaults to mission 0.
			const std::string bootMissionText = mc2::gate::str<"MC2_BOOT_TO_MISSION">();   // "" when unset or empty
			const char* bootMission = bootMissionText.c_str();
			if ( bootMission[0] )
				LogisticsData::instance->setCurrentMissionAnyStage( bootMission );
			status = RESTART;
			return;
		}
	}
	// MC2_BOOT_CAREER=<company name> (GAMEPLAY-18.5 test hook): one-shot. Starts a career company on what is mounted, with or without a mod
	// (LogisticsData::startCareer), freezes the first offered contract and launches it the way the career window does, then
	// enters MissionBegin for that mission. Proof runs pair it with MC2_SOAK_AUTOWIN; a refusal is printed and the menu stays.
	// GAMEPLAY-18.6: when the contract's mission returns here at debrief, the hook settles it and launches the next offer; after the
	// second contract settles it prints "boot-career: done" (and a soak run ends), so one run proves two contracts in a row.
	{
		static bool s_bootCareerFired = false;
		static int s_bootCareerSettled = 0;
		static bool s_bootCareerStopped = false;   // a refusal ends the hook (no retry every frame)
		const std::string bootCareer = mc2::gate::str<"MC2_BOOT_CAREER">();   // "" when unset or empty
		const bool atDebrief = s_bootCareerFired && !s_bootCareerStopped && LogisticsData::instance &&
			LogisticsData::instance->career.phase == mc2::career::Phase::debrief;
		if ( ( !s_bootCareerFired || atDebrief ) && !bootCareer.empty() && LogisticsData::instance && !introMovie )
		{
			auto& data = *LogisticsData::instance;
			std::string why;
			const std::string named = mc2::gate::str<"MC2_BOOT_CAREER_ORDER">();
			const bool packs = named == "packs";	// ALL MAPS, taking the contracts on the maps of installed packs first
			if ( !s_bootCareerFired )
			{
				s_bootCareerFired = true;
				// MC2_BOOT_CAREER_ORDER=random (GAMEPLAY-18.12): the company takes random contracts of the campaign. =allmaps, =packs: the maps
				// of ALL MAPS. Anything else: the campaign in its own order. The layers are mounted as the career window does.
				const auto order = packs ? mc2::career::Order::allMaps : named == "random" ? mc2::career::Order::random : named == "allmaps" ? mc2::career::Order::allMaps : mc2::career::Order::campaign;
				why = startCareerCompany( bootCareer, order, prefs.gameRules, mechlopedia );
			}
			else if ( why = data.settleCareer(); why.empty() && ++s_bootCareerSettled >= 2 )
			{
				mc2::fmt::print_err( "boot-career: done contracts={} cbills={}\n", s_bootCareerSettled, data.getCBills() );
				if ( mc2::gate::get<"MC2_SOAK_AUTOWIN">() )
					gos_TerminateApplication();
				return;
			}
			if ( why.empty() )
			{
				data.careerBoardEntry();   // the window's board entry: a depleted random roster is refilled before the offers are read
				if ( packs ) (void)mc2::career::packMaps( true );
				const auto offers = data.careerOffers();
				const auto fromPack = std::find_if( offers.begin(), offers.end(), [&]( const auto& offer ) { return packs && !offer.source.mod.empty(); } );
				why = offers.empty() ? std::string( "no contract is offered" ) : data.acceptCareerContract( fromPack != offers.end() ? *fromPack : offers.front() );
				if ( why.empty() && mc2::career::needsTrip( data.career ) )
				{
					const std::string mission = data.career.contract->source.mod + "/" + data.career.contract->source.mission;
					if ( why = mc2::career::leaveHome( data, tripHost( mechlopedia ) ); why.empty() )
					{
						mc2::fmt::print_err( "boot-career: launched {}\n", mission );
						status = SKIPONENEXT;
						return;
					}
				}
				else if ( why.empty() ) why = data.launchCareerContract();
			}
			if ( !why.empty() )
			{
				s_bootCareerStopped = true;
				mc2::fmt::print_err( "boot-career: FAILED: {}\n", why );
				return;
			}
			mc2::fmt::print_err( "boot-career: launched {}\n", data.career.contract->source.mission );
			status = missionEntryStatus();
			return;
		}
	}

	// MC2_BOOT_TO_SCREEN=encyclopedia: headless boot straight into the
	// Mechlopedia from the main menu (mirrors MM_MSG_ENCYCLOPEDIA, no fade so
	// captures start immediately). One-shot; harness-capturable without clicks.
	{
		static bool s_bootToEncycloFired = false;
		const std::string bootScrText = mc2::gate::str<"MC2_BOOT_TO_SCREEN">();   // "" when unset or empty
		const char* bootScr = bootScrText.c_str();
		// prefix match: "encyclopedia" or "encyclopedia_<tab>" (tab handled in
		// Mechlopedia::begin)
		if ( !s_bootToEncycloFired && bootScr[0] && !S_strnicmp(bootScr, "encyclopedia", 12)
			&& !mc2::gate::isNonEmpty<"MC2_BOOT_TO_BAY">() && !introMovie )
		{
			s_bootToEncycloFired = true;
			bDrawMechlopedia = true;
			if ( !mechlopedia )
			{
				mechlopedia = new Mechlopedia;
				mechlopedia->init();
			}
			mechlopedia->begin();
		}
	}

	if ( bDrawBackground || MPlayer || LogisticsData::instance->isSingleMission() )
	{
		getButton( MM_MSG_SAVE )->disable( true );
	}
	else
		getButton( MM_MSG_SAVE )->disable( false );

	getButton( MM_MSG_MULTIPLAYER )->disable( !mc2::net::lobbyFrontEndEligible(bDrawBackground) );
	getButton( MM_MSG_RETURN_TO_GAME )->disable( bDrawBackground );

	if ( introMovie )
	{
		mc2::prewarm::pumpMain(4.0, mc2::prewarm::Screen::FrontEndMovie, false);
		userInput->mouseOff();
		if (!introMovie->getMovieName()) {
			FullPathFileName path;
			path.init(moviePath, "msft", ".bik");
			RECT movieRect = {0, 0, Environment.screenWidth, Environment.screenHeight};
			introMovie->init(path, movieRect, true);
		}

		{
			static int s_introDbgFrame = 0;
			gosEnum_KeyStatus escSt  = gos_GetKeyStatus(KEY_ESCAPE);
			gosEnum_KeyStatus spcSt  = gos_GetKeyStatus(KEY_SPACE);
			gosEnum_KeyStatus lmsSt  = gos_GetKeyStatus(KEY_LMOUSE);
			if (escSt != KEY_FREE || spcSt != KEY_FREE || lmsSt != KEY_FREE || s_introDbgFrame % 60 == 0)
				printf("[INTRO_MOVIE] frame=%d esc=%d spc=%d lmouse=%d\n", s_introDbgFrame, static_cast<int>(escSt), static_cast<int>(spcSt), static_cast<int>(lmsSt));
			++s_introDbgFrame;
		}

		if (userInput->getKeyDown(KEY_SPACE) || userInput->getKeyDown(KEY_ESCAPE) || userInput->getKeyDown(KEY_LMOUSE))
		{
			introMovie->stop();
		}

		bool result = introMovie->update();
		if (result)
		{
			
			//Movie's Over.
			//Whack it.
			delete introMovie;
			introMovie = nullptr;
		}

		return;
	}

	if (!musicStarted)
	{
		musicStarted = true;
		soundSystem->setMusicVolume( prefs.MusicVolume );
		soundSystem->playDigitalMusic(tuneId);
	}

	bLoadShown = (bLoad || bLoadCampaign) && endAnim.isDone();
	if ( !introMovie && !bLoadCampaign && mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "loadgame" )
		handleMessage( 0, MM_MSG_NEW_CAMPAIGN );
	{
		// MC2_BOOT_TO_SCREEN=loadsave: the saved-game Load dialog (the one with LOAD FROM FILE), opened once.
		static bool s_bootLoadSaveFired = false;
		if ( !introMovie && !s_bootLoadSaveFired && mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "loadsave" )
		{
			s_bootLoadSaveFired = true;
			handleMessage( 0, MM_MSG_LOAD );
		}
	}
	{
		// MC2_BOOT_TO_SCREEN=editor: the Editor button, pressed on each of the first two main-menu visits (enter -> exit -> enter proof).
		static int s_bootEditorFires = 0;
		if ( !introMovie && s_bootEditorFires < 2 && mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "editor" && intro.allAnimObjectsDone() )
		{
			++s_bootEditorFires;
			handleMessage( 0, 100 );
		}
	}
	if ( !introMovie && !bOptions && mc2::gate::str<"MC2_BOOT_TO_SCREEN">().starts_with( "options" ) )
		handleMessage( 0, MM_MSG_OPTIONS );
	if ( endAnim.isDone() )
	{
		status = endResult;
	}

	if ( bDrawMechlopedia )
	{
		mechlopedia->update();
		if ( mechlopedia->getStatus() == NEXT )
		{
			beginFadeIn( 0 );
			bDrawMechlopedia = 0;
			if ( !bDrawBackground )
				status = NEXT;
		}
		return;
	}

	if ( bOptions )
	{
		OptionsScreenWrapper::status_type result = optionsScreenWrapper->update();
		if (result == OptionsScreenWrapper::opt_DONE)
		{
			optionsScreenWrapper->end();
			bOptions = 0;
		}

		return;
	}

	if ( !introMovie && !bRulesDlg && (intro.allAnimObjectsDone() || introOver) &&
		(mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "game_rules" || mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "game_rules_advanced" || mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "game_rules_advanced_custom") )
	{
		beginCampaignRules("campaign");
		// Front-end screenshot of the Advanced panel (scripts/screen_shot.py game_rules_advanced).
		if ( bRulesDlg && mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "game_rules_advanced" ) GameRulesDialog::instance()->openAdvanced();
		if ( bRulesDlg && mc2::gate::str<"MC2_BOOT_TO_SCREEN">() == "game_rules_advanced_custom" ) GameRulesDialog::instance()->openAdvancedSample();
	}
	if ( bRulesDlg )
	{
		GameRulesDialog* dlg = GameRulesDialog::instance();
		dlg->update();
		if ( dlg->isDone() )
		{
			bRulesDlg = false;
			if ( rulesForSolo )
			{
				// Solo: the map list stays up; ACCEPT remembers the rules, they are applied when the mission is picked.
				rulesForSolo = false;
				if ( dlg->getStatus() == LogisticsScreen::YES )
				{
					prefs.gameRules = dlg->rules();
					(void)prefs.save();
				}
			}
			else if ( dlg->getStatus() == LogisticsScreen::YES )
			{
				mc2::rules::GameRules chosen = dlg->rules();
				prefs.gameRules = dlg->remembered();	// what the next new campaign's options start from
				prefs.gameRules.pilotOnly = false;	// a campaign's choice only: a Single Mission later in the session never inherits it
				(void)prefs.save();
				const PlayerFrontEnd::ModLayers mounted{ PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps() };
				const ModSwitchLoad load( "campaign_start.mount" );
				switchModLayers( PlayerFrontEnd::rulesLayers( chosen, std::exchange( rulesFrom, std::nullopt ).value_or( mounted ) ), mechlopedia );	// + the MODS rows' add-ons; also mounts a staged cross-mod pick
				stagedCampaign.cancel();
				modSwitchStage( "campaign_start.catalog" );
				if ( LogisticsData::instance->startNewCampaign( rulesCampaign.c_str() ) )
				{
					LogisticsData::instance->setRules( chosen );
					status = endResult = RESTART;
				}
				else
				{
					endAnim.end();
					beginAnim.begin();
					showCampaignRefusal( bHostLeftDlg, "This campaign could not be started: its campaign file is missing or damaged." );
				}
			}
			else
			{
				// Cancelled: the staged cross-mod pick is dropped; the mounted layers and the roster were never touched.
				stagedCampaign.cancel();
				rulesFrom.reset();
				endAnim.end();
				beginAnim.begin();
			}
		}
		return;
	}

	if ( (bSave || bLoad || bLoadCampaign) && endAnim.isDone() )
	{
		LogisticsSaveDialog::instance()->update();

		if ( LogisticsSaveDialog::instance()->getStatus() == LogisticsScreen::YES 
			&& LogisticsSaveDialog::instance()->isDone() )
		{
			
			char name[1024];
			const std::string& picked = LogisticsSaveDialog::instance()->getExternalPath();
			bool nameFits = true;
			if ( !picked.empty() && picked.size() < sizeof(name) )
				strcpy( name, picked.c_str() );	// LOAD FROM FILE: in place, never copied into the save folder
			else
			{
				std::string typed = std::string( savePath ) + LogisticsSaveDialog::instance()->getFileName();
				if ( typed.size() < 4 || S_stricmp( typed.c_str() + typed.size() - 4, ".fit" ) != 0 )
					typed += ".fit";
				nameFits = typed.size() < sizeof(name);
				if ( nameFits )
					strcpy( name, typed.c_str() );
				else
					name[0] = 0;
			}

			
			FitIniFile file;
			if ( bSave )
			{
				// make sure the save game directory exists, if not create it
				mc2::platform::CreateSaveDirectory( savePath );

				// Written beside the target and moved over it only when complete: a failed write never costs the player the save it replaces.
				bool saveOk = false;
				if ( !nameFits )
					MC2_LOG(Io, Error, "save: the file name is too long, nothing was saved");
				else
					saveOk = mc2::saveLogisticsFile( name, file,
						[]( FitIniFile& f ) { return LogisticsData::instance->save( f ); },
						[]( std::string_view from, std::string_view to ) { return mc2::platform::ReplaceNativeFile( std::filesystem::path( from ), std::filesystem::path( to ) ); },
						[]( std::string_view s ) { mc2::platform::RemovePath( std::string( s ).c_str() ); } );
				LogisticsSaveDialog::instance()->end();
				bSave = bLoad = 0;
				if ( saveOk )
					status = NEXT;
				else
				{
					// a failed save is not a successful one: stay on the menu and tell the player
					endAnim.end();
					beginAnim.begin();
					showCampaignRefusal( bHostLeftDlg, "The game could not be saved. Any earlier save is unchanged." );
				}
				

			}
			else if ( bLoadCampaign )
			{
				std::string campaignFile = LogisticsSaveDialog::instance()->getFileName();
				if ( !mountCampaign( campaignFile, mechlopedia ) )
				{
					endAnim.end();
					beginAnim.begin();
					showCampaignRefusal( bHostLeftDlg, "This campaign's mod is not installed." );
				}
				else if ( beginCampaignRules( campaignFile ) )
					;	// the Game Rules dialog takes over; ACCEPT starts the campaign
				else if ( LogisticsData::instance->startNewCampaign( campaignFile.c_str()) )
					status = endResult = RESTART;
				else
				{
					endAnim.end();
					beginAnim.begin();
					showCampaignRefusal( bHostLeftDlg, "This campaign could not be started: its campaign file is missing or damaged." );
				}
//				background.beginFadeOut( 1.0f );
//				beginFadeOut( 1.0f );
				bLoadCampaign = 0;
			}
			else
			{
				const bool openedSave = file.open(name, READ, 50, true) == NO_ERR;
				if (!openedSave)
				{
					char errorStr[1024];
					(*std::format_to_n( errorStr, sizeof(errorStr) - 1, "couldn't open the file {}", mc2::fmt::safe(name) ).out = '\0');
					Assert( 0, 0, errorStr );
					MC2_LOG(Io, Error, "campaign save: could not open the save file {}, staying on the menu", mc2::fmt::safe(name));
					endAnim.end();
					beginAnim.begin();
					LogisticsSaveDialog::instance()->end();
					bSave = bLoad = 0;
					showCampaignRefusal( bHostLeftDlg, "This saved game could not be opened: the file is missing or cannot be read." );
				}
				// A save made under other mod layers loads after they are mounted in this session.
				else if (const auto savedLoad = loadCampaignSave(file, mechlopedia); !savedLoad)
				{
					// the save could not be loaded (logged by load; a campaign-file failure changes no state): stay on the menu
					endAnim.end();
					beginAnim.begin();
					LogisticsSaveDialog::instance()->end();
					bSave = bLoad = 0;
					file.close();
					showCampaignRefusal( bHostLeftDlg, savedLoad.error() == CAMPAIGN_SAVE_OTHER_LAYOUT
						? "This saved game was made with an older layout of this campaign and cannot be continued. Start the campaign again."
						: "This saved game could not be loaded. A mod that it needs may be missing, or the file is damaged. The save was not changed." );
				}
				else if ( mc2::career::loadReachesHub() && openCareerHub() )
				{
					// A career between missions (a debrief waiting to settle included) returns to the hub window, not into the stock logistics.
					LogisticsSaveDialog::instance()->end();
					bSave = bLoad = 0;
					file.close();
					endAnim.end();
					beginAnim.begin();
					setDrawBackground( true );
				}
				else
				{
					LogisticsSaveDialog::instance()->end();
					bSave = bLoad = 0;
					file.close();
					// GAMEPLAY-18.6: a save taken at a career debrief (the post-mission autosave) reloads onto the menu with the career window
					// (or the boot hook) in reach, so the contract is settled once; RESTART would enter logistics with the window hidden.
					if ( LogisticsData::instance->career.phase == mc2::career::Phase::debrief &&
						mc2::career::settleReachable() )
					{
						setDrawBackground( true );
						endAnim.end();
						beginAnim.begin();
					}
					else
						status = missionEntryStatus();
				}

			}
		}
		else if ( LogisticsSaveDialog::instance()->getStatus() == LogisticsScreen::NO &&
			LogisticsSaveDialog::instance()->isDone())
		{
			LogisticsSaveDialog::instance()->end();
			bSave = bLoad = bLoadCampaign = 0 ;
			if ( !bDrawBackground )
				status = NEXT;
			else
			{
				beginAnim.begin();
				endAnim.end();
			}
		}
		return;
	}
	else if ( bLoadSingle && endAnim.isDone())
	{
		singleLoadDlg.update();
		if ( singleLoadDlg.takeRulesRequest() && !MPlayer && !mc2::net::active() && GameRulesDialog::init() )
		{
			rulesForSolo = true;
			bRulesDlg = true;
			GameRulesDialog::instance()->begin( prefs.gameRules );
		}
		else if ( singleLoadDlg.isDone() )
		{
			if ( singleLoadDlg.getStatus() == YES )
			{
				const char* pName = singleLoadDlg.getMapFileName();
				if (pName)
				{
					std::string pack, stem;
					const bool packMission = PlayerFrontEnd::splitPackMission( pName, pack, stem );
					switchModLayers( PlayerFrontEnd::rulesLayers( prefs.gameRules, soloLayers( pack ) ), mechlopedia );	// a stock row plays on the session's layers + the MODS rows' add-ons
					LogisticsData::instance->setSingleMission( packMission ? stem.c_str() : pName );
					LogisticsData::instance->setRules( prefs.gameRules );	// solo remembers the last chosen rules
					status = SKIPONENEXT;
				}
			}

			bLoadSingle = 0;
			beginAnim.begin();
			endAnim.end();
		}
	}

	else if ( promptToQuit )
	{
		LogisticsOKDialog::instance()->update();
		{
			if ( LogisticsOKDialog::instance()->getStatus() == LogisticsScreen::YES )
			{
				soundSystem->playDigitalSample( LOG_EXITGAME );
				gos_TerminateApplication();
				promptToQuit = 0;

			}
			else if ( LogisticsOKDialog::instance()->getStatus() == LogisticsScreen::NO)
			{
				if ( LogisticsOKDialog::instance()->isDone() )
					promptToQuit = 0;
			}

			

		}
	}
	else if ( bLegal )
	{
		LogisticsLegalDialog::instance()->update();
		if ( LogisticsLegalDialog::instance()->isDone() )
		{
			LogisticsLegalDialog::instance()->end();
			bLegal = 0;
		}
	}
	else if ( bHostLeftDlg )
	{
		LogisticsOneButtonDialog::instance()->update();
		if ( LogisticsOneButtonDialog::instance()->isDone() )
		{
			LogisticsOneButtonDialog::instance()->end();
			bHostLeftDlg = 0;
		}

		if ( MPlayer ) // has to be done, but can't be done when initialized
		{
			MPlayer->closeSession();
			delete MPlayer;
			MPlayer = nullptr;
		}
	}
	else if ( promptToDisconnect )
	{
		LogisticsOKDialog::instance()->update();
		if ( LogisticsOKDialog::instance()->isDone() )
		{
			if ( YES == LogisticsOKDialog::instance()->getStatus() )
			{
				if ( MPlayer )
				{
					MPlayer->closeSession();
					delete MPlayer;
					MPlayer = nullptr;
				}
				long oldRes = endResult;
				endResult = 0;

				handleMessage( oldRes, oldRes );

				setDrawBackground( true );
			}
			else
				handleMessage( NEXT, NEXT );
			
			promptToDisconnect = 0;
		}
	}
	else
	{
		if ( bDrawBackground  )
		{
			if ( !intro.allAnimObjectsDone() )
			{
				intro.update();
				background.update();
				if (userInput->getKeyDown(KEY_ESCAPE) || (Environment.Renderer == 3))
				{
					introOver = true;
					userInput->mouseOn();
					soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );

				}
				else if ( !introOver )
					return;
			}
			else
			{
				background.update();
				if ( !introOver )
					soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );

				introOver = true;
				userInput->mouseOn();

			}
		}

		beginAnim.update();
		endAnim.update();

		LogisticsScreen::update();
		if ( (!bLoadSingle) && userInput->isLeftClick() && !inside( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			handleMessage( 0, MM_MSG_RETURN_TO_GAME );
		}
	}
}

bool MainMenu::occludesLogisticsScreens() const
{
	// Bink intro plays as a fullscreen GameOS quad; anything routed through
	// the ImGui HUD would composite on top of it.
	if ( introMovie )
		return true;

	// Splash-mode menu (bDrawBackground): render() covers the screen with an
	// opaque fullscreen rect plus the splash background, so the logistics
	// screen behind is never meant to be visible.  NOTE: aAnimation's
	// isAnimating() means "begin() was called and end() was not" -- it stays
	// true for the menu's whole lifetime after the slide-in starts -- so it
	// cannot be used to detect the transition window.  bDrawBackground alone
	// is the correct gate: MissionBegin sets it true for the entire splash
	// and false for the in-logistics ESC menu, where the screen behind the
	// semi-transparent dim is supposed to show.
	return bDrawBackground || bRulesDlg;
}

namespace {
// MENU-BACKDROP-1: the menu's space backdrop. 0 = the original starfield tiles + moon/planet (mcl_sp.fit AnimObjects 0-20);
// 1..4 = the NASA Roman "Carina Nebula Complex" crops A..D (data/art/mcl_menu_backdrop_<a-d>.ktx2, one square 4096 BC7 mip chain
// each). Change this constant to compare; MC2_MENU_BACKDROP=<0-4> overrides it for a run (dev), MC2_MENU_BACKDROP_DRIFT=1 adds a
// very slow pan (default off).
constexpr int kMenuBackdrop = 4;   // owner pick 2026-12-07: crop D (only D ships; 1-3 fall back to 0)
constexpr long kBackdropAnimObjects = 21;   // mcl_sp.fit AnimObjects 0..20: stars (0-11), moon (12), planet tiles (13-20); 21+ is the frame
// Owner 12-20 15:12: the hi-res planet still looks wrong; the stock planet limb tiles (13-20) are back. The still code stays for a later pick.
constexpr bool kPlanetStillEnabled = false;
constexpr long kBackdropFirstBody = 12;     // first AnimObject kept over the new backdrop (the moon); 0-11 are the star tiles it replaces

int menuBackdropChoice()
{
	static const int choice = [] {
		int v = kMenuBackdrop;
		if (const char* e = std::getenv("MC2_MENU_BACKDROP")) v = std::atoi(e);
		return std::clamp(v, 0, 4);
	}();
	return choice;
}

bool menuBackdropDrift()
{
	static const bool on = [] { const char* e = std::getenv("MC2_MENU_BACKDROP_DRIFT"); return e && e[0] == '1'; }();
	return on;
}

// Draws the chosen backdrop cover-fit over the whole drawable: a square texture shows its full width (landscape) or full height
// (portrait) and crops the other axis around its centre, so nothing stretches at any aspect. False when it could not draw.
bool drawMenuBackdrop(int choice)
{
	static DWORD assets[5] = {};
	static bool tried[5] = {};
	if (choice < 1 || choice > 4) return false;
	if (!tried[choice]) {
		tried[choice] = true;
		const char name[] = {'d','a','t','a','/','a','r','t','/','m','c','l','_','m','e','n','u','_','b','a','c','k','d','r','o','p','_',
			static_cast<char>('a' + choice - 1),'.','k','t','x','2',0};
		const DWORD asset = mc2::textures::load(name, gos_Texture_Solid, gosHint_DontShrink | gosHint_MipmapFilter0);
		if (asset != 0 && asset != 0xffffffffu) {
			mc2::textures::pin(asset);
			assets[choice] = asset;
		}
		mc2::fmt::print_out("[MENU_BACKDROP] choice={} loaded={} drift={}\n", choice, assets[choice] != 0, menuBackdropDrift());
	}
	if (!assets[choice]) return false;
	// The menu is an ImGui-layer page (a full-canvas black rect is drawn there first), so the backdrop must go to the same layer in
	// display pixels; Environment.screen* is the 800x600 legacy space and would cover-fit to 4:3.
	float dw = 0.f, dh = 0.f;
	const bool ui = GuiRuntime::GetDisplaySize(dw, dh) && dw > 0.f && dh > 0.f;
	const float sw = ui ? dw : static_cast<float>(Environment.screenWidth);
	const float sh = ui ? dh : static_cast<float>(Environment.screenHeight);
	if (sw < 1.0f || sh < 1.0f) return false;
	const float aspect = sw / sh;
	float halfU = aspect >= 1.0f ? 0.5f : 0.5f * aspect;
	float halfV = aspect >= 1.0f ? 0.5f / aspect : 0.5f;
	float cu = 0.5f, cv = 0.5f;
	if (menuBackdropDrift()) {
		// 3% zoom-in leaves room for a +-1.2% pan on a ~3 minute loop.
		const double t = gos_GetElapsedTime();
		halfU *= 0.97f; halfV *= 0.97f;
		cu += static_cast<float>(0.012 * std::sin(t / 29.0));
		cv += static_cast<float>(0.008 * std::sin(t / 41.0));
	}
	if (ui) {
		const uint64_t tex = mc2::textures::uiId(assets[choice]);
		if (!tex) return false;
		GuiRuntime::DrawUiImage(tex, 0.f, 0.f, sw, sh, cu - halfU, cv - halfV, cu + halfU, cv + halfV, 0xffffffffu);
		return true;
	}
	gos_VERTEX v[4];
	std::memset(v, 0, sizeof(v));
	const float xs[4] = {0.0f, 0.0f, sw, sw};
	const float ys[4] = {0.0f, sh, sh, 0.0f};
	const float us[4] = {cu - halfU, cu - halfU, cu + halfU, cu + halfU};
	const float vs[4] = {cv - halfV, cv + halfV, cv + halfV, cv - halfV};
	for (int i = 0; i < 4; ++i) {
		v[i].x = xs[i]; v[i].y = ys[i]; v[i].z = 0.0f; v[i].rhw = 1.0f;
		v[i].u = us[i]; v[i].v = vs[i];
		v[i].argb = 0xffffffff;
	}
	gos_SetRenderState(gos_State_Texture, mc2::textures::sourceId(assets[choice]));
	gos_SetRenderState(gos_State_Filter, gos_FilterBiLinear);
	gos_SetRenderState(gos_State_AlphaMode, gos_Alpha_OneZero);
	gos_SetRenderState(gos_State_ZCompare, 0);
	gos_SetRenderState(gos_State_ZWrite, 0);
	gos_DrawQuads(v, 4);
	return true;
}

// MENU-BACKDROP-4: layout A. The stock planet limb (mcl_sp.fit AnimObjects 13..20, 800x324 legacy units at y=276) is replaced by one static
// high-resolution still: a frame of the NASA Earth set (data/art/mcl_menu_planet_anim_NN.ktx2, BC7 with alpha (sky transparent, soft atmosphere
// rim), 1920x780). Owner 12-18: the flipbook flashed; a still, no drift, no frame loop. Only the one still is loaded; until it is in (or when the
// file is missing, e.g. a mod install without it) the stock limb shows.
constexpr int kPlanetStillFrame = 0;
constexpr long kPlanetLimbX = 0, kPlanetLimbY = 276, kPlanetLimbW = 800, kPlanetLimbH = 324;   // legacy 800x600 units

struct PlanetStill {
	DWORD asset = 0;
	uint64_t ui = 0;
	bool tried = false;
	bool ready() const { return ui != 0; }
};

PlanetStill& planetStill()
{
	static PlanetStill still;
	return still;
}

void planetStillPump()
{
	PlanetStill& ps = planetStill();
	if (!mc2::options::current().animatedMenuPlanet || ps.tried) return;
	ps.tried = true;
	char name[64];
	std::snprintf(name, sizeof(name), "data/art/mcl_menu_planet_anim_%02d.ktx2", kPlanetStillFrame);
	const DWORD asset = mc2::textures::load(name, gos_Texture_Alpha, gosHint_DontShrink | gosHint_MipmapFilter0);
	if (asset == 0 || asset == 0xffffffffu) {
		mc2::fmt::print_out("[MENU_PLANET] still {} missing: stock limb\n", name);
		return;
	}
	mc2::textures::pin(asset);
	ps.asset = asset;
	ps.ui = mc2::textures::uiId(asset);
	mc2::fmt::print_out("[MENU_PLANET] still {} loaded\n", name);
}

// Draws the still at the stock tile rectangle (canvas transform). False when it could not draw.
bool drawPlanetStill()
{
	PlanetStill& ps = planetStill();
	if (!mc2::options::current().animatedMenuPlanet || !ps.ready()) return false;
	float sx = 1.f, sy = 1.f, ox = 0.f, oy = 0.f;
	aObject::getCanvasTransform(sx, sy, ox, oy);
	GuiRuntime::DrawUiImage(ps.ui, ox + static_cast<float>(kPlanetLimbX) * sx, oy + static_cast<float>(kPlanetLimbY) * sy,
		static_cast<float>(kPlanetLimbW) * sx, static_cast<float>(kPlanetLimbH) * sy, 0.f, 0.f, 1.f, 1.f, 0xffffffffu);
	return true;
}

// MENU-FRAME-1 (owner 2026-12-08): the top row of frame tiles (mcl_sp.fit AnimObjects 21..24, y 0..37) overlaps the "MechCommander 2" title.
// Hidden for every menu style; the title stays and nothing else moves.
void hideTopFramePieces(LogisticsScreen& scene)
{
	constexpr long kFirst = 21, kLast = 24;
	for (long i = kFirst; i <= kLast && i < scene.animObjectsCount; ++i)
		scene.animObjects[i].showGUIWindow(false);
}
} // namespace

void MainMenu::renderPlanetBackground(LogisticsScreen& scene)
{
	hideTopFramePieces(scene);
	// New backdrop: drawn first, full screen, in the UI layer; it replaces only the starfield tiles (AnimObjects 0-11). The moon (12) and
	// the planet limb draw over it (layout A): the hi-res still once loaded, the eight stock tiles (13-20) until then.
	const bool newBackdrop = drawMenuBackdrop(menuBackdropChoice());
	const long animCount = scene.animObjectsCount;
	const long stars = std::min(kBackdropFirstBody, animCount);
	if (newBackdrop)
		for (long i = 0; i < stars; ++i)
			scene.animObjects[i].showGUIWindow(false);
	// The eight stock Planet tiles move together; the moon, stars and menu frame stay fixed. The still does not drift (owner 12-18).
	const double driftTime = gos_GetElapsedTime();
	const int driftX = static_cast<int>(std::lround(6.0 * std::sin(driftTime / 90.0)));
	const int driftY = static_cast<int>(std::lround(3.0 * std::sin(driftTime / 120.0)));
	bool loopDrawn = false;
	if (kPlanetStillEnabled && newBackdrop && scene.animObjectsCount > 20) {
		planetStillPump();
		if (planetStill().ready()) {
			// Draw order moon, limb, then the frame (AnimObjects 21+) from scene.render(); the moon and tiles are hidden there.
			aObject::beginGuiBridgeCanvas();
			scene.animObjects[kBackdropFirstBody].render();
			aObject::endGuiBridge();
			loopDrawn = drawPlanetStill();
			if (loopDrawn)
				for (long i = kBackdropFirstBody; i < kBackdropAnimObjects; ++i)
					scene.animObjects[i].showGUIWindow(false);
		}
	}
	if (!loopDrawn)
		for (long i = 13; i < std::min(kBackdropAnimObjects, animCount); ++i)
			scene.animObjects[i].move(driftX, driftY);
	scene.render();
	if (!loopDrawn)
		for (long i = 13; i < std::min(kBackdropAnimObjects, animCount); ++i)
			scene.animObjects[i].move(-driftX, -driftY);
	if (loopDrawn)
		for (long i = kBackdropFirstBody; i < kBackdropAnimObjects; ++i)
			scene.animObjects[i].showGUIWindow(true);
	if (newBackdrop)
		for (long i = 0; i < stars; ++i)
			scene.animObjects[i].showGUIWindow(true);
}

// Last menu shot written (or failed): log it and quit the way the Exit prompt does.
static void menuShotLastDone(mc2::czstring, bool ok, int w, int h)
{
	mc2::fmt::print_out("[MENU_SHOT] done ok={} {}x{}\n", ok, w, h);
	gos_TerminateApplication();
}

void MainMenu::render()
{
	tripEntryDrawn = false;
	gos_SetUiCanvasActive( !introMovie );
    if (ImGui::GetCurrentContext()) ImGui::GetIO().MouseDrawCursor = true;
    // Dev capture: MC2_SCREENSHOT_AT_FRAME=-6 + MC2_SCREENSHOT_PATH=<stem> saves <stem>.menu1/.menu2/.menu3.tga on the
    // 8th frame and 3 s and 6 s later the main menu renders once its splash animation is done (the global frame counter only starts at
    // mission load; shots before that are the flat fade-in), then quits (run_smoke.py --menu-shot waits for the process to exit).
    if (!introMovie && mc2::gate::get<"MC2_SCREENSHOT_AT_FRAME">() == -6 && (intro.allAnimObjectsDone() || introOver)) {
        static int menuFrames = 0;
        static int shotsTaken = 0;
        static double firstShotTime = 0.0;
        ++menuFrames;
        // Shot 1 on the 8th frame; shots 2 and 3 are 3 s and 6 s of real time later so animated backdrop pieces (the planet loop) visibly move.
        const double nowT = gos_GetElapsedTime();
        const bool takeShot = shotsTaken == 0 ? menuFrames >= 8 : nowT - firstShotTime >= 3.0 * shotsTaken;
        if (takeShot && shotsTaken < 3) {
            if (shotsTaken == 0) firstShotTime = nowT;
            const int n = ++shotsTaken;
            const auto path = mc2::gate::str<"MC2_SCREENSHOT_PATH">() + ".menu" + std::to_string(n) + ".tga";
            // The last shot ends the run through the normal quit path; the callback fires once the present readback wrote the file.
            const bool ok = gos::screenshot::request(path.c_str(), n == 3 ? &menuShotLastDone : nullptr);
            mc2::fmt::print_out("[MENU_SHOT] frame={} ok={} background={} introDone={}\n", menuFrames, ok, bDrawBackground,
                intro.allAnimObjectsDone() || introOver);
        }
    }
    // 219 proof: the main menu is up again after a match (the lane's driver waits for this row; [VIA_MENU] prints once a process).
    if (mc2::net::resultPage.menuPending && !introMovie && bDrawBackground && (intro.allAnimObjectsDone() || introOver)) {
        mc2::net::resultPage.menuPending = false;
        if (!mc2::gate::str<"MC2_INPUT_SCRIPT">().empty() && mc2_diag::tagRequested("COOP_UI"))
            std::fprintf(stderr, "[MP_MENU] tick=%llu\n", static_cast<unsigned long long>(mc2::net::resultPage.tick));
        campaignProofRow("menu");
    }
    if (stoppedMatch && !introMovie && bDrawBackground && !bHostLeftDlg && !coopOpen && (intro.allAnimObjectsDone() || introOver)) {
        const auto text = takeStoppedMatchText();
        if (!text.empty()) {
            showCampaignRefusal( bHostLeftDlg, text.c_str() );   // the menu's one-button dialog, as every refusal here
            stopDialogShown = true;
        }
    }
    if (!introMovie && !bOptions && !bDrawMechlopedia && !coopOpen)
        // Owner 11-15: the community/credits panel appears only once the real menu
        // does, i.e. after the splash logo animation (render() returns early until then).
        PlayerFrontEnd::drawMainMenu(bDrawBackground && !bLegal && !bRulesDlg && !mc2::career::previewOpen &&
                                     !bSave && !bLoad && !bLoadSingle && !bLoadCampaign &&
                                     (intro.allAnimObjectsDone() || introOver || bHostLeftDlg));
    if (!introMovie && bDrawBackground && !bOptions && !bDrawMechlopedia)
        if (coopOpen) drawCoopLobby();
	if (introMovie)
	{
		introMovie->render();
		return;
	}
	if ( bDrawMechlopedia && (fadeTime > fadeOutTime || !fadeOutTime) )
	{
		mechlopedia->render();
		return;
	}

	
	if ( (bDrawBackground || bRulesDlg) && rendersDefsPageOverlay() )
	{
		float dw = 0.f, dh = 0.f;
		if ( GuiRuntime::GetDisplaySize( dw, dh ) && dw > 0.f )
		{
			int x, y, w, h;
			gos_ComputeUiCanvasBox( static_cast<int>(dw), static_cast<int>(dh), &x, &y, &w, &h );
			GuiRuntime::DrawUiRect( static_cast<float>(x), static_cast<float>(y),
				static_cast<float>(w), static_cast<float>(h), 0xff000000, true );
		}
	}
	if ( bOptions )
	{
		optionsScreenWrapper->render();
		mc2::screen_settle::tickFrontEnd(-6, -6, mc2::screen_settle::g_optionsPage);
		return;
	}

	//DO NOT play the splash screen animation in software.
	// WOW does it beat up the framerate!
	float xDelta = 0.f;
	float yDelta = 0.f;  
	long color = 0xff000000;

	if (Environment.Renderer != 3)
	{

		if ( beginAnim.isAnimating() && !beginAnim.isDone() )
		{
			xDelta = beginAnim.getXDelta();
			yDelta = beginAnim.getYDelta();

			float time = beginAnim.getCurrentTime();
			float endTime = beginAnim.getMaxTime();
			if ( endTime )
			{
				color = interpolateColor( 0x00000000, 0x7f000000, time/endTime );

			}
		}

		else if (endAnim.isAnimating() /*&& !endAnim.isDone()*/)
		{
			xDelta = endAnim.getXDelta();
			yDelta = endAnim.getYDelta();

			float time = endAnim.getCurrentTime();
			float endTime = endAnim.getMaxTime();
			if ( endTime && (time <= endTime))
			{
				color = interpolateColor( 0x7f000000, 0x00000000, time/endTime );
			}
		}

		GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
		drawRect( rect, color );

		if ( bDrawBackground && !bRulesDlg )
		{
			renderPlanetBackground(background);
			if (!bRulesDlg) intro.render();
			if ( !intro.allAnimObjectsDone() && !introOver && !bHostLeftDlg )
				return;


		}
	}
	else
	{
		GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
		drawRect( rect, color );
	}

	if ( !xDelta && !yDelta && !hasDefsUiPage() )
	{
		// Legacy GameOS copyright line.  When the data/defs UI page is
		// active it renders this text itself through ImGui; drawing it here
		// too produces a second, GameOS-scaled copy across the screen.
		drawShadowText( 0xffc66600, 0xff000000, textObjects[1].font.getTempHandle(),
			textObjects[1].globalX(), textObjects[1].globalTop(),
			textObjects[1].globalRight(), textObjects[1].globalBottom(),
			true, textObjects[1].textString().c_str(), false, textObjects[1].font.getSize(), 1, 1 );
	}

	textObjects[1].showGUIWindow( false );

	
	if ( (!bSave && !bLoad && !bLoadSingle && !bLoadCampaign) || (!endAnim.isDone() && endResult != RESTART ) )	
		LogisticsScreen::render( xDelta, yDelta );
	else if ( bLoadSingle )
	{
		if ( !bRulesDlg )	// the rules dialog replaces the map list while it is up (the defs pages would draw over it)
			singleLoadDlg.render();
	}
	else
		LogisticsSaveDialog::instance()->render();
	if ( !xDelta && !yDelta && !bRulesDlg && !bSave && !bLoad && !bLoadSingle && !bLoadCampaign && !bLegal )
	{
		static bool markedReady = false;
		if ( !markedReady )
		{
			markedReady = true;
			mc2::fmt::print_out("[MENU_READY v1] animation_complete=1 buttons_drawn=1\n");
			std::fflush(stdout);
		}
		mc2::screen_settle::tickFrontEnd(-1, -1);
	}
 
	if (!coopOpen && !bOptions && !bDrawMechlopedia && !bLoad && !bSave && !bLoadSingle && !bLoadCampaign &&
		!xDelta && !yDelta && !promptToQuit && !promptToDisconnect) {
		// The company waits at home while a pack's map is played: the way back, on the title menu and over the mech bay.
		if (LogisticsData::instance && LogisticsData::instance->careerTrip && !bLegal && !bRulesDlg && !bHostLeftDlg && !mc2::career::previewOpen && CareerDialog::init())
		{
			CareerDialog::drawEntry(*this, textObjects[1].font.getTempHandle(), "BACK TO COMPANY");
			tripEntryDrawn = true;
		}
		else if (bDrawBackground && !bLegal && !bRulesDlg && !bHostLeftDlg && !mc2::career::previewOpen && (intro.allAnimObjectsDone() || introOver))
		{
			if (mc2::career::previewEnabled() && CareerDialog::init())
			{
				CareerDialog::drawEntry(*this, textObjects[1].font.getTempHandle());
				if (CareerDialog::entryClicked(*this)) CareerDialog::instance()->begin();
			}
			mc2::modsmenu::drawWindow();
		}
		const auto* button = getButton(MM_MSG_MULTIPLAYER);
		float x = button->globalLeft(), y = button->globalTop(), w = button->width(), h = button->height();
		float width = Environment.screenWidth, height = Environment.screenHeight;
		// Defs rectangles use the actual display, which can differ from the legacy screen mode.
		if (getDefsElementScreenRect("game.mcl_mm.button.multiplayer", x, y, w, h))
			GuiRuntime::GetDisplaySize(width, height);
		coopProofWidget("Multiplayer", x, y, x + w, y + h, width, height);
	}
	if ( promptToQuit || promptToDisconnect )
	{
		LogisticsOKDialog::instance()->render();
	}
	if ( bLegal )
	{
		LogisticsLegalDialog::instance()->render();
	}
	if ( mc2::career::previewOpen && CareerDialog::instance() ) CareerDialog::instance()->render();
	if ( bRulesDlg )
	{
		GameRulesDialog::instance()->render();
		mc2::screen_settle::tickFrontEnd(-5, -5);
	}
	if ( bHostLeftDlg )
	{
		LogisticsOneButtonDialog::instance()->render();
		if ( stopDialogShown )
		{
			auto* dialog = LogisticsOneButtonDialog::instance();
			const auto* ok = dialog->getButton( 0 );
			float x = ok ? ok->globalLeft() : 0, y = ok ? ok->globalTop() : 0, w = ok ? ok->width() : 0, h = ok ? ok->height() : 0;
			float width = Environment.screenWidth, height = Environment.screenHeight;
			// Defs rectangles use the actual display, which can differ from the legacy screen mode.
			if ( dialog->getDefsElementScreenRect( "game.mcl_dialog_onebutton.button.cancel_okay_whatever_button", x, y, w, h ) )
				GuiRuntime::GetDisplaySize( width, height );
			if ( w > 0 && h > 0 )
				coopProofWidget( "StopOK", x, y, x + w, y + h, width, height );
		}
	}
	else
		stopDialogShown = false;



	
}

void MainMenu::setHostLeftDlg( mc2::czstring playerName )
{
	LogisticsOneButtonDialog::instance()->setPlayerLeftText( playerName );

	if ( MPlayer && MPlayer->playerInfo[MPlayer->commanderID].booted )
	{
		LogisticsOneButtonDialog::instance()->setText( IDS_MP_PLAYER_KICKED,
					IDS_DIALOG_OK, IDS_DIALOG_OK );

	}
	LogisticsOneButtonDialog::instance()->begin();
	bHostLeftDlg = true;

}




//*************************************************************************************************
// end of file ( MainMenu.cpp )
