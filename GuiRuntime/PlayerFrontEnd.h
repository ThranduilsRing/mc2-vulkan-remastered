#pragma once
#include "Gates/render_options.h"
#include "../code/game_rules.h"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace PlayerFrontEnd {
// The game owns CPrefs; the shared UI also links into tools without CPrefs.
extern bool (*saveRenderOptions)(const mc2::options::RenderOptions&);
// The game writes string keys into options.cfg through CPrefs (key, value; "" is stored as "-"), so a later CPrefs save keeps them.
extern bool (*saveContentSettings)(const std::vector<std::pair<std::string, std::string>>& values);
// Start-up: mount the content options.cfg names (ActiveMod / ModDeps), run a relaunch's one-shot start (StartOnBoot), and migrate
// the retired launcher's launcher_env.json once.
void loadSettings();
bool prepareCampaignRules(mc2::rules::GameRules& rules, std::string_view fit);
void drawMainMenu(bool showCredits);
void drawOptions();
void requestCampaignStart(std::string fit);
std::string takeCampaignStart();
std::string takeCampaignLaunch();
std::string takeSaveLoad();
int restartIfRequested(int argc, char** argv);

// New Campaign menu: every installed campaign (stock + each mod), not only the mounted layer's.
struct CampaignMenuEntry { std::string key, text; };
std::vector<CampaignMenuEntry> otherModCampaigns();   // campaigns that need a different mod layer; key = "<mod>::<fit>"
std::vector<CampaignMenuEntry> packMissions();        // Solo Missions of every installed mission pack; key = "<mod>::mission:<stem>"
inline constexpr std::string_view kStockNoModKey = "::campaign";   // stock campaign with no mod layer mounted
inline bool isCrossModKey(std::string_view key) { return key.find("::") != std::string_view::npos; }
// A packMissions() key -> its pack and mission stem; false (both empty) for a stock Solo Missions row.
inline bool splitPackMission(std::string_view key, std::string& pack, std::string& stem) {
    constexpr std::string_view sep = "::mission:";
    const auto at = key.find(sep);
    pack.clear(); stem.clear();
    if (at == 0 || at == std::string_view::npos || at + sep.size() >= key.size()) return false;
    pack = key.substr(0, at);
    stem = key.substr(at + sep.size());
    return true;
}
// A campaign save's General block records the mounted layers as ActiveMod / ModDeps ("-" = none, an empty quoted string reads back as absent).
inline std::string saveModField(std::string_view value) { return value.empty() ? std::string("-") : std::string(value); }
inline std::string loadModField(std::string_view value) { return value == "-" ? std::string() : std::string(value); }
// The mod a save loads under: its recorded ActiveMod; a save from before the layer keys ran under the mounted mod, so only its packs can differ.
inline std::string saveLoadMod(bool recorded, std::string_view modField, std::string_view activeMod) {
    return recorded ? loadModField(modField) : std::string(activeMod);
}
std::string activeModId();                           // the mounted campaign mod ("" = stock)
std::string activeModDeps();                           // the mounted add-on layers (MC2_MOD_DEPS)
std::string activeBase();                              // the mounted compatibility base ("" = none), shown read-only in Game Rules
// Picking a key from otherModCampaigns() (or "::campaign" = stock with no mod layer): save the choice, relaunch the game into it.
bool relaunchForCampaign(std::string_view key);
// A campaign save records the mod layers it was made under; when they differ from the mounted ones, relaunch into them and load it there.
bool relaunchForSave(bool recorded, std::string_view savedMod, std::string_view savedDeps, std::string_view saveFile);
}
