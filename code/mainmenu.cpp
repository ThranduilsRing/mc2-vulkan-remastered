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
#include "career_zones_game.h"
#include "career_dialog.h"
#include "mods_window.h"
#include "menu_window.h"
#include "optionsarea.h"
#include "../gui/PlayerChrome.h"
#include "../gui/sound.h"
#include "update_check.h"
#include "coop_page.h"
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
#include <utility>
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
#include "logistics_save_version.h"
#include <map>
#include <set>
#include <optional>
#include "Gates/own/MC2_MP_CODE_FILE.h"
#include "Gates/own/MC2_BOOT_CAREER_CONTRACTS.h"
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
#include "equipment_registry.h"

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
// terrain load per mission. The sound bank is read again when another layer serves one of its files. Not rebuilt: fonts, and the gates the game reads once into statics.
// A mod-layer switch, and the campaign start or save load riding on it, is a declared load: the window is pumped at every stage
// checkpoint, the hang dump is held off by those checkpoints, and the SLOW_LOAD limit applies between them. Nests (an outer one owns it).
// The load is timed from a real pump taken as it opens, so the frame's earlier menu work is judged as a frame, not as load time.
long& menuTune() { static long tune = -1; return tune; }   // the title screen's TuneId, for a switch that replaces the sound bank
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
    modSwitchStage("mod_switch.sound_bank");
    if (soundSystem) {
        // The menu file is served by the layers just mounted, and the open menu only read it at its own start: a pack can move the tune.
        {
            FullPathFileName menuFit;
            menuFit.init(artPath, "mcl_mm", ".fit");
            FitIniFile menuFile;
            long fresh = -1;
            bool readOk = NO_ERR == menuFile.open(menuFit) && NO_ERR == menuFile.seekBlock("Tunes") && NO_ERR == menuFile.readIdLong("TuneId", fresh);
            menuTune() = mc2::menuTuneAfterSwitch(readOk, fresh, menuTune());
        }
        soundSystem->reloadForModLayers();   // the menu is up: no mission holds the packet files
        // A bank read again stopped the tune and may number its tunes differently: every screen this switch can lead to (hub,
        // briefing, title) gets the menu's tune from the new bank, never the old number.
        static unsigned reloadsSeen = 0;
        if (soundSystem->bankReloadCount() != reloadsSeen) {
            reloadsSeen = soundSystem->bankReloadCount();
            soundSystem->setMusicVolume(prefs.MusicVolume);
            soundSystem->playDigitalMusic(menuTune());
        }
    }
    modSwitchStage("mod_switch.textures");
    mc2::textures::flushSources(false);
    // A campaign can change the cursor sheet without a resolution change.
    if (userInput) {
        const bool visible = UserInput::drawMouse;
        userInput->initMouseCursors("cursors");
        if (visible) userInput->mouseOn();
    }
    modSwitchStage("mod_switch.logistics");
    // The weapon table and the equipment ADD rows are globals the catalog rebuild only fills when empty: the old layers' must go first.
    MasterComponent::freeMasterList();
    equipmentRestoreAddFill({});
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
// The pack folder an add-on id needs is not there any more ("" = there, or a kind of id that has no folder of its own).
std::string missingPackOf(const std::string& id) {
    std::error_code ec;
    const auto dir = std::filesystem::path("mods") / id;
    bool marked = false;
    if (!std::filesystem::is_directory(dir, ec) || !mc2::mods::markerPayloadThere(dir, "paks", marked)) return id;
    return mc2::mods::missingNeed("mods", id);
}
bool packFolderGone(const std::string& id) {
    std::error_code ec;
    return !std::filesystem::is_directory(std::filesystem::path("mods") / id, ec);
}
bool ruleModNeedsFolder(std::string_view id) {
    return !(id.starts_with('@') || mc2::mods::autoPack(id) || mc2::mods::compatBase(id) || mc2::mods::looksOnly(id) || id == "compat-core");
}
// A campaign or career start drops the add-ons of the remembered rules that are not installed any more, so a deleted one never locks the new saves.
void dropUninstalledRuleMods(mc2::rules::GameRules& rules) {
    mc2::rules::dropUninstalledMods(rules, [](const std::string& id) { return !ruleModNeedsFolder(id) || missingPackOf(id).empty(); });
}
// Starts a company on the layers its order needs, with the add-ons of the rules. ALL MAPS belongs to no mod, so no campaign mod stays mounted.
// The other orders play the campaign the player started or loaded in this session; without one, the session's own campaign (a Solo Missions pack
// mounted since the start does not stay). The window and the boot hook both start here. "" = started, else why not.
// What the boot-load hook hands the boot-career hook: 0 = no load asked for, 1 = a career company between missions was loaded, 2 = the load
// or the company was refused. With a load asked for, the career hook never starts a fresh company over it.
static int s_bootCareerHandoff = 0;

std::string startCareerCompany(const std::string& company, mc2::career::Order order, mc2::rules::GameRules rules, Mechlopedia*& mechlopedia, bool zones = false) {
    rules.pilotOnly = false;   // a campaign's choice, not remembered for a career
    dropUninstalledRuleMods(rules);
    auto& data = *LogisticsData::instance;
    const std::string chosen = data.chosenCampaign();   // before the switch, which forgets it
    PlayerFrontEnd::ModLayers layers = PlayerFrontEnd::careerStart(!chosen.empty(), {PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()},
                                                                   PlayerFrontEnd::sessionLayers());
    std::string fit;
    if (order == mc2::career::Order::allMaps && !PlayerFrontEnd::campaignLayers(PlayerFrontEnd::kStockNoModKey, layers, fit))
        return "the base game cannot be mounted without the campaign mod";
    switchModLayers(PlayerFrontEnd::rulesLayers(rules, layers), mechlopedia);
    return data.startCareer(company, rules, order, chosen, zones);
}
// How MissionBegin is entered for the running campaign's current mission: the career's home campaign has no mission to select, its contract opens
// the briefing.
long missionEntryStatus() {
    return LogisticsData::instance && LogisticsData::instance->isHomeCampaign() ? LogisticsScreen::SKIPONENEXT : LogisticsScreen::RESTART;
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
        const auto row = [](std::string_view who, const SideTally& side) {
            return std::format("{}: {} {}, {} lost, {} destroyed", who, side.started, side.started == 1 ? "unit" : "units", side.lost, side.destroyed);
        };
        const char* result = page.outcome == Outcome::Won ? "Mission won" : page.outcome == Outcome::Lost ? "Mission lost" : "Draw";
        const std::string text = std::format("{}: {}, {}\n{}\n{}\n{}", page.mission, result, matchClock(page.stats.ticks),
            row(mc2::net::matchPlayerName(true), page.stats.side[0]), row(mc2::net::matchPlayerName(false), page.stats.side[1]), row("Enemy", page.stats.side[2]));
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
constexpr int MM_MSG_MODS = 101;
constexpr int MM_MSG_UPDATE = 102;
constexpr int MM_MSG_CAREER = 104;   // 103 is reserved for the import row

extern volatile bool mc2IsInMouseTimer;
extern volatile bool mc2IsInDisplayBackBuffer;

void MouseTimerKill();

extern void (*AsynFunc)(RECT& WinRect,DDSURFACEDESC2& mouseSurfaceDesc );




extern bool bInvokeOptionsScreenFlag;
bool	MainMenu::bDrawMechlopedia = false;;
bool	MainMenu::bLoadShown = false;

static bool suppressMenuUpdate = false;   // set by a window drawn this frame, cleared at the start of the next render

mcui::MenuWindow::MenuWindow(const char* title, float width)
{
    suppressMenuUpdate = true;
    const auto* v = ImGui::GetMainViewport();
    const float scale = std::max(1.f, v->WorkSize.y / 1080.f);
    ImGui::PushFont(static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", static_cast<int>(18 * scale))));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 138, 13, 255));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32_BLACK);
    ImGui::PushStyleColor(ImGuiCol_Button, 0u);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, 0u);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, 0u);
    ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(61, 33, 0, 255));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(87, 46, 0, 255));
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, IM_COL32(168, 90, 8, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * scale, 5 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18 * scale, 14 * scale));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings;
    if (width > 0) {
        const float w = std::min(width * ImGui::GetFontSize() / 18.f, v->WorkSize.x * .94f);
        ImGui::SetNextWindowPos({v->WorkPos.x + v->WorkSize.x * .5f, v->WorkPos.y + v->WorkSize.y * .5f}, ImGuiCond_Always, {.5f, .5f});
        ImGui::SetNextWindowSizeConstraints({w, 0}, {w, v->WorkSize.y * .94f});
        flags |= ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
    } else {
        // Leave room for the Mods checkboxes even with enlarged interface text.
        const float w = std::min(16 * ImGui::GetFontSize() + 36 * scale, v->WorkSize.x * .94f);
        ImGui::SetNextWindowSizeConstraints({w, 0}, {v->WorkSize.x, v->WorkSize.y});
        ImGui::SetNextWindowSize({std::max(w, v->WorkSize.x * .42f), v->WorkSize.y * .7f}, ImGuiCond_Appearing);
        ImGui::SetNextWindowPos({v->WorkPos.x + v->WorkSize.x * .5f, v->WorkPos.y + v->WorkSize.y * .5f}, ImGuiCond_Appearing, {.5f, .5f});
    }
    ImGui::Begin(title, nullptr, flags);
    const auto p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
    mc2::chrome::panel({p.x, p.y, z.x, z.y}, ImGui::GetWindowDrawList());
    ImGui::TextUnformatted(title);
}

mcui::MenuWindow::~MenuWindow()
{
    ImGui::End();
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(8);
    ImGui::PopFont();
}

bool mcui::menuButton(const char* label) { return button(label, {}); }

// CAREER stands in the list of a solo title menu while the career is on; during a pack's trip the way back is drawn instead.
static bool careerRowShown(bool title)
{
    return title && mc2::career::previewEnabled() && !MPlayer && !mc2::net::active() &&
        !(LogisticsData::instance && LogisticsData::instance->careerTrip);
}

// The rows of the menu list. UPDATE and CAREER join them while there is something to show; the others then move closer together.
static void layoutMenuRows(MainMenu& menu, const std::string& update, bool title)
{
    static constexpr const char* kRows[] = {"start_new_campaign", "career", "load_game", "save_game", "multiplayer", "skirmish", "options",
        "encyclopedia", "mods", "return_to_game", "editor", "update", "exit"};
    const std::string page = "game.mcl_mm.button.";
    const bool career = careerRowShown(title);
    // Text first: setting text reveals an element, the visibility after it decides.
    menu.setDefsElementText(page + "career", LogisticsData::instance && LogisticsData::instance->career.active() ? "BACK TO COMPANY" : "CAREER");
    menu.setDefsElementHelpReason(page + "career", "Lead your own company from contract to contract.");
    menu.setDefsElementVisible(page + "career", career);
    // Mods are chosen on the title menu only, not over a running campaign.
    menu.setDefsElementDisabled(page + "mods", !title);
    menu.setDefsElementHelpReason(page + "mods", title ? "Switch mods on or off and import campaigns." : "Return to the title menu to change mods.");
    menu.setDefsElementHelpReason(page + "update", "A new version is ready to download.");
    menu.setDefsElementVisible(page + "update", !update.empty());
    if (!update.empty()) {
        menu.setDefsElementText(page + "update", update);
        menu.setDefsElementTextColor(page + "update", 0xffffffff);
    }
    const int count = 11 + (update.empty() ? 0 : 1) + (career ? 1 : 0), height = count <= 11 ? 28 : 26;
    int row = 0;
    for (const char* name : kRows) {
        if (update.empty() && std::string_view(name) == "update") continue;
        if (!career && std::string_view(name) == "career") continue;
        const int y = 122 + ((365 - height) * row++ + (count - 1) / 2) / (count - 1);   // the frame's opening: 122..487
        menu.setDefsElementRect(page + name, 274, y, 256, height);
        menu.setDefsElementRect(page + name, 274, y, 256, height, true);
    }
}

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
	menuTune() = tuneId;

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
	mc2::update::menu::setWindowOpen(false);
	suppressMenuUpdate = false;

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
static PlayerFrontEnd::ModLayers saveLayers( FitIniFile& file, mc2::rules::GameRules rules )
{
	char mod[256] = {}, deps[2048] = {};
	const bool recorded = file.seekBlock( "General" ) == NO_ERR && file.readIdString( "ActiveMod", mod, sizeof(mod) ) == NO_ERR &&
		file.readIdString( "ModDeps", deps, sizeof(deps) ) == NO_ERR;
	// An older save names its packs only through the legacy rules migration (no Mods key): load it under the layers those rules need.
	mc2::rules::migrateLegacyMods( rules, mc2::rules::legacyCampaignMods() );
	return { PlayerFrontEnd::saveLoadMod( recorded, mod, PlayerFrontEnd::activeModId() ),
		mc2::mods::dependencies( PlayerFrontEnd::loadModField( deps ), rules.mods, mc2::mods::catalogue( "mods" ) ) };
}

// externalCopy: a file from outside (the boot load) owns its slot or gets its own even in repair mode; only the in-process rules switch keeps the slot.
static std::expected<void, long> loadCampaignSave(FitIniFile& file, Mechlopedia*& mechlopedia, bool externalCopy = false)
{
	const auto recordedRules = mc2::rules::readFit(file);
	const auto layers = saveLayers(file, recordedRules);
	// Old saves inherit the current defaults. Only check explicitly recorded add-ons.
	// A save that names a deleted add-on stays refused: its equipment ordinals, pilots and variants cannot be proven unneeded once the pack is
	// gone (1960 follow-up). New starts no longer record such an id (dropUninstalledRuleMods), so a new save never locks.
	auto [missing, gone] = mc2::rules::checkRuleMods( recordedRules, layers.mod, ruleModNeedsFolder, missingPackOf, packFolderGone );
	if ( missing.empty() && !gone.empty() ) missing = gone.front();
	if ( !missing.empty() )
	{
		MC2_LOG(Io, Error, "campaign save: missing pack '{}', refusing the load", missing);
		missingPackName() = std::move(missing);
		return std::unexpected(CAMPAIGN_SAVE_PACK_MISSING);
	}
	const PlayerFrontEnd::ModLayers previous{PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()};
	const ModSwitchLoad load("save_load.mount");
	if (layers != previous)
	{
		if (!mc2::logistics_save::completeSave(file)) return std::unexpected(INVALID_FILE_NAME);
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
	const auto loaded = LogisticsData::instance->load(file);
	if ( loaded && LogisticsData::instance->career.active() && ( externalCopy || !mc2::rules_switch::state().repairLoad ) )
	{
		// A copy must not inherit another company's local hub or quicksave slot.
		auto& data = *LogisticsData::instance;
		if ( !mc2::career::ownsSaveSlot( file.getFilename(), data.careerSaveFile() ) )
		{
			data.career.saveName.clear();
			data.hubSavePath();
		}
	}
	if (loaded) mc2::career::previewNotice().clear();
	return loaded;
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
	mc2::rules::GameRules start = mc2::rules::newCampaignStart( prefs.gameRules, stockCampaign, own );
	dropUninstalledRuleMods( start );
	GameRulesDialog::instance()->begin( start, true, false, rulesMod );
	return true;
}

int	MainMenu::handleMessage( unsigned long what, unsigned long who )
{
	switch ( who )
	{
		case 100:
            game_editor::enter(true);
            return 1;
		case MM_MSG_MODS:
			if ( bDrawBackground ) mc2::modsmenu::openWindow();
			return 1;
		case MM_MSG_UPDATE:
			mc2::update::menu::setWindowOpen(true);
			return 1;
		case MM_MSG_CAREER:
			if ( careerRowShown( bDrawBackground ) ) openCareerHub();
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
            mc2::career::previewStarted(startCareerCompany(std::string(mc2::career::newCompany), mc2::career::previewOrder(), prefs.gameRules, mechlopedia, std::exchange(mc2::career::zg::startZones(), false)));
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
    if (coopOpen || suppressMenuUpdate) return;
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
    if (!introMovie) {
        if (LogisticsData::instance && bDrawBackground) LogisticsData::instance->prepareMechBayData();   // the click on a new campaign then waits only for the rest
        mc2::prewarm::pumpMain(4.0, mc2::prewarm::Screen::MainMenu, !bDrawBackground);
    }
    const auto pickedCampaign = PlayerFrontEnd::takeCampaignStart();
    if (!pickedCampaign.empty() && LogisticsData::instance) {
        skipIntro();
        if (beginCampaignRules(pickedCampaign))
            ;   // the relaunched child shows the same Game Rules dialog as a same-mod campaign; ACCEPT starts it
        else if (LogisticsData::instance->startNewCampaign(pickedCampaign.c_str())) {
            { auto start = prefs.gameRules; dropUninstalledRuleMods(start); LogisticsData::instance->setRules(start); }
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
		if ( loaded )
		{
			std::error_code removeError;
			std::filesystem::remove( name, removeError );
			LogisticsData::instance->noteRulesSwitch();
			status = missionEntryStatus();
		}
		else
			showCampaignRefusal( bHostLeftDlg, std::format( "The rules could not be switched. The recovery copy is {} in the save folder.",
				std::filesystem::path( name ).filename().string() ).c_str() );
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
			const bool carryOn = !mc2::gate::str<"MC2_BOOT_CAREER">().empty();   // the career hook goes on with this company
			// Test convention: a save named rules-switch*.fit loads in repair mode, as the bay's rules switch does (rules_switch.h).
			mc2::rules_switch::state().repairLoad = std::filesystem::path( name ).filename().string().starts_with( "rules-switch" );
			const bool bootLoaded = NO_ERR == file.open( name.c_str(), READ, 50, true ) && loadCampaignSave(file, mechlopedia, true);
			if ( bootLoaded && mc2::rules_switch::state().repairLoad )
				LogisticsData::instance->noteRulesSwitch();
			mc2::rules_switch::state().repairLoad = false;
			if ( bootLoaded )
			{
				file.close();
				mc2::fmt::print_err( "boot-load-save: loaded {}\n", name );
				if ( carryOn )
				{
					const auto phase = LogisticsData::instance->career.phase;
					const bool between = LogisticsData::instance->career.active() && ( phase == mc2::career::Phase::board || phase == mc2::career::Phase::ready ||
						phase == mc2::career::Phase::debrief || phase == mc2::career::Phase::settled );
					s_bootCareerHandoff = between ? 1 : 2;   // no hub window: the hook settles and launches by itself
				}
				else if ( mc2::career::loadReachesHub() && openCareerHub() )
				{
					setDrawBackground( true );   // a career between missions returns to the hub window (see loadReachesHub)
				}
				else
					status = missionEntryStatus();
			}
			else
			{
				if ( carryOn ) s_bootCareerHandoff = 2;
				mc2::fmt::print_err( "boot-load-save: FAILED to load {}\n", name );
			}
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
		// A career hook set: the menu start of the harness reaches it instead of this jump.
		if ( !s_bootToBayFired && bootCamp[0] && mc2::gate::str<"MC2_BOOT_CAREER">().empty() && LogisticsData::instance && !introMovie )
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
	// MC2_BOOT_CAREER_CONTRACTS-th contract settles (default 2) it prints "boot-career: done" (a soak run ends) and the hook is over.
	{
		static bool s_bootCareerFired = false;
		static int s_bootCareerSettled = 0;
		static bool s_bootCareerStopped = false;   // a refusal ends the hook (no retry every frame)
		const std::string bootCareer = mc2::gate::str<"MC2_BOOT_CAREER">();   // "" when unset or empty
		const bool atDebrief = s_bootCareerFired && !s_bootCareerStopped && LogisticsData::instance &&
			LogisticsData::instance->career.phase == mc2::career::Phase::debrief;
		if ( ( !s_bootCareerFired || atDebrief ) && !bootCareer.empty() && !MPlayer && !mc2::net::active() && LogisticsData::instance && !introMovie )
		{
			auto& data = *LogisticsData::instance;
			std::string why;
			const std::string named = mc2::gate::str<"MC2_BOOT_CAREER_ORDER">();
			const bool packs = named == "packs";	// ALL MAPS, taking the contracts on the maps of installed packs first
			const bool zonesBoot = named == "zones";	// a War Zones company: the same start as the START page's
			bool settleNow = s_bootCareerFired;
			bool frozen = false;   // a loaded company whose offer is already signed: launch it, take no other
			if ( !s_bootCareerFired )
			{
				s_bootCareerFired = true;
				// MC2_BOOT_CAREER_ORDER=random (GAMEPLAY-18.12): the company takes random contracts of the campaign. =allmaps, =packs: the maps
				// of ALL MAPS. Anything else: the campaign in its own order. The layers are mounted as the career window does.
				const auto order = packs || zonesBoot ? mc2::career::Order::allMaps : named == "random" ? mc2::career::Order::random : named == "allmaps" ? mc2::career::Order::allMaps : mc2::career::Order::campaign;
				if ( s_bootCareerHandoff == 1 && data.career.active() )
				{
					// A loaded company goes on from its phase; a fresh company is never started over its save.
					const auto phase = data.career.phase;
					mc2::fmt::print_err( "boot-career: continued {} phase={}\n", data.career.saveName, static_cast<int>( phase ) );
					settleNow = phase == mc2::career::Phase::debrief;
					frozen = phase == mc2::career::Phase::ready;
				}
				else if ( !mc2::gate::str<"MC2_BOOT_LOAD_SAVE">().empty() )
					why = "the company save was not loaded as a company between contracts";
				else
					why = startCareerCompany( bootCareer, order, prefs.gameRules, mechlopedia, zonesBoot );
			}
			if ( settleNow && why.empty() )
			{
				why = data.settleCareer();
				if ( why.empty() && data.hubSaveFailed ) why = "the settlement is not saved: the autosave failed";   // never counted, never built on
			}
			if ( settleNow && why.empty() && ++s_bootCareerSettled >= mc2::gate::get<"MC2_BOOT_CAREER_CONTRACTS">() )
			{
				s_bootCareerStopped = true;   // the limit ends the hook: later debriefs belong to the player
				mc2::fmt::print_err( "boot-career: done contracts={} cbills={}\n", s_bootCareerSettled, data.getCBills() );
				if ( mc2::gate::get<"MC2_SOAK_AUTOWIN">() )
					gos_TerminateApplication();
				return;
			}
			if ( why.empty() )
			{
				if ( !frozen )
				{
					data.careerBoardEntry();   // the window's board entry: a depleted random roster is refilled before the offers are read
					if ( packs ) (void)mc2::career::packMaps( true );
					const auto offers = data.careerOffers();
					const auto fromPack = std::find_if( offers.begin(), offers.end(), [&]( const auto& offer ) { return packs && !offer.source.mod.empty(); } );
					why = offers.empty() ? std::string( "no contract is offered" ) : data.acceptCareerContract( fromPack != offers.end() ? *fromPack : offers.front() );
				}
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

	if ( auto* mpButton = getButton( MM_MSG_MULTIPLAYER ) )
		mpButton->disable( !mc2::net::lobbyFrontEndEligible(bDrawBackground) );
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
		soundSystem->playDigitalMusic(menuTune());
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
				if ( LogisticsData::instance->startNewCampaign( rulesCampaign.c_str(), true, &chosen ) )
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
			else if ( dlg->backToCampaignChoice() )
			{
				// Escape/BACK on the New Campaign rules page steps one page back to the campaign choice (the picker).
				stagedCampaign.cancel();
				rulesFrom.reset();
				endAnim.begin();
				beginAnim.end();
				bLoadCampaign = true;
				LogisticsSaveDialog::instance()->beginCampaign();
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
			
			auto* dialog = LogisticsSaveDialog::instance();
			const std::string path = bSave ? dialog->saveTarget() : !dialog->getExternalPath().empty()
				? dialog->getExternalPath() : dialog->savePathFor( dialog->getFileName() );
			const char* name = path.c_str();

			FitIniFile file;
			if ( bSave )
			{
				// make sure the save game directory exists, if not create it
				mc2::platform::CreateSaveDirectory( savePath );

				// Written beside the target and moved over it only when complete: a failed write never costs the player the save it replaces.
				bool saveOk = false;
				if ( !*name )
					MC2_LOG(Io, Error, "save: invalid or inaccessible path, nothing was saved");
				else
					saveOk = mc2::saveLogisticsFile( name, file,
						[]( FitIniFile& f ) { return LogisticsData::instance->save( f ); },
						[dialog]( const auto& from, const auto& to ) { return mc2::platform::ReplaceNativeFile( from, std::filesystem::u8path( to ), dialog->overwriteConfirmed() ); },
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
					showCampaignRefusal( bHostLeftDlg, PlayerFrontEnd::campaignRefusal().empty() ? "This campaign's mod is not installed." : PlayerFrontEnd::campaignRefusal().c_str() );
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
				const bool openedSave = *name && file.open(name, READ, 50, true) == NO_ERR;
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
					static std::string packRefusal;   // the dialog keeps the pointer
					if ( savedLoad.error() == CAMPAIGN_SAVE_PACK_MISSING )
						packRefusal = missingPackSentence( true );
					showCampaignRefusal( bHostLeftDlg, savedLoad.error() == CAMPAIGN_SAVE_PACK_MISSING
						? packRefusal.c_str()
						: savedLoad.error() == CAMPAIGN_SAVE_FINISHED
						? "This campaign is complete. Its final save is an archive. Choose an earlier save to play again."
						: savedLoad.error() == CAMPAIGN_SAVE_OTHER_LAYOUT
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
	layoutMenuRows(*this, bDrawBackground ? mc2::update::menu::buttonLabel() : std::string(), bDrawBackground);
	const bool windowWasOpen = std::exchange(suppressMenuUpdate, false);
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
    if (!introMovie && !bOptions && !bDrawMechlopedia && !coopOpen) {
        if (windowWasOpen && ImGui::GetCurrentContext()) ImGui::BeginDisabled();   // credits links behind a menu window
        // Owner 11-15: the community/credits panel appears only once the real menu
        // does, i.e. after the splash logo animation (render() returns early until then).
        PlayerFrontEnd::drawMainMenu(bDrawBackground && !bLegal && !bRulesDlg && !mc2::career::previewOpen &&
                                     !bSave && !bLoad && !bLoadSingle && !bLoadCampaign &&
                                     (intro.allAnimObjectsDone() || introOver || bHostLeftDlg));
        if (windowWasOpen && ImGui::GetCurrentContext()) ImGui::EndDisabled();
    }
    if (!introMovie && bDrawBackground && !bOptions && !bDrawMechlopedia)
        if (coopOpen) mc2::coop_page::draw();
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
			if (mc2::update::menu::draw(!mc2::modsmenu::isOpen())) gos_TerminateApplication();
			if (!suppressMenuUpdate) mc2::modsmenu::drawWindow();
		}
		const auto* button = getButton(MM_MSG_MULTIPLAYER);
		float x = button ? button->globalLeft() : 0, y = button ? button->globalTop() : 0, w = button ? button->width() : 0, h = button ? button->height() : 0;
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
