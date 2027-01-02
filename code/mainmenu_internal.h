// Shared surface of the mainmenu.cpp translation units (mainmenu.cpp, mainmenu_{backdrop,campaign,match}.cpp).
//
// mainmenu.cpp keeps the menu itself: the constructors, begin/end, handleMessage, update and render with the state they share with the pieces.
// The backdrop, the campaign start and mod-layer switch, and the stopped-match and result helpers are split out (see the first line of each piece).
#ifndef MAINMENU_INTERNAL_H
#define MAINMENU_INTERNAL_H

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

// State the pieces share; each is defined once in mainmenu.cpp.
// The reported hit regions; cleared when the lobby opens and at a match's Continue, so a second match prints its controls again.
struct CoopWidgetSeen { std::string position, printed; int stable = 0; };
extern std::map<std::string, CoopWidgetSeen> coopWidgets;
// The stopped match this menu still has to explain: shown with the menu's one-button dialog, which keeps the menu behind it still until OK.
struct StoppedMatch { mc2::net::StopNotice notice; CampaignUnits before; };
extern std::optional<StoppedMatch> stoppedMatch;
// The layers the picked campaign's Game Rules ACCEPT starts from (unset: the mounted ones, for a boot-started campaign).
extern std::optional<PlayerFrontEnd::ModLayers> rulesFrom;
extern PlayerFrontEnd::StagedCampaign stagedCampaign;   // a cross-mod pick awaiting its Game Rules ACCEPT (not mounted yet)

// mainmenu_match.cpp
void campaignProofRow(std::string_view stage);
void coopProofWidget(std::string_view name, float left, float top, float right, float bottom, float width, float height);
std::string takeStoppedMatchText();

// mainmenu_campaign.cpp
long& menuTune();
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
void modSwitchStage(std::string_view phase);
// vfsMounted: the caller already mounted these layers and rebuilt the VFS for them (a save validated under its own layers).
bool switchModLayers(const PlayerFrontEnd::ModLayers& layers, Mechlopedia*& mechlopedia, bool vfsMounted = false);
PlayerFrontEnd::ModLayers soloLayers(std::string_view pack);
bool mountCampaign(std::string& campaignFile, Mechlopedia*& mechlopedia);
void dropUninstalledRuleMods(mc2::rules::GameRules& rules);
std::string startCareerCompany(const std::string& company, mc2::career::Order order, mc2::rules::GameRules rules, Mechlopedia*& mechlopedia, bool zones = false);
// externalCopy: a file from outside (the boot load) owns its slot or gets its own even in repair mode; only the in-process rules switch keeps the slot.
std::expected<void, long> loadCampaignSave(FitIniFile& file, Mechlopedia*& mechlopedia, bool externalCopy = false);
mc2::career::TripHost tripHost( Mechlopedia*& mechlopedia );
void showCampaignRefusal( bool& dialogFlag, mc2::czstring text );

#endif // MAINMENU_INTERNAL_H
