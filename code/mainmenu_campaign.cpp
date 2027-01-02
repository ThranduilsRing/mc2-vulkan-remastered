// MainMenu: the mod-layer switch, the campaign start and save load riding on it, the career trip host and the Game Rules step of New Campaign.
// Declared in mainmenu.h; shared names in mainmenu_internal.h.
/*************************************************************************************************\
MainMenu.cpp			: Implementation of the MainMenu component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "mainmenu_internal.h"

// Every installed campaign, pack and save plays in this session (owner 11-28: no relaunch). Mounting other layers rebuilds what was
// read from the old ones and kept: the VFS index, the string catalog, the model/anim/effect override registries, the appearance types,
// the weapon effect table, cached textures, the logistics catalog and every front-end screen pointing into it. Object types, compbas, gamesys, ABL brains and
// terrain load per mission. The sound bank is read again when another layer serves one of its files. Not rebuilt: fonts, and the gates the game reads once into statics.
// A mod-layer switch, and the campaign start or save load riding on it, is a declared load: the window is pumped at every stage
// checkpoint, the hang dump is held off by those checkpoints, and the SLOW_LOAD limit applies between them. Nests (an outer one owns it).
// The load is timed from a real pump taken as it opens, so the frame's earlier menu work is judged as a frame, not as load time.
long& menuTune() { static long tune = -1; return tune; }   // the title screen's TuneId, for a switch that replaces the sound bank
// One stage of a switch is done: name the next one in the load-pump rows and pump the window.
void modSwitchStage(std::string_view phase) {
    graphics::loading_events_phase(phase);
    graphics::pump_loading_events();
}
bool switchModLayers(const PlayerFrontEnd::ModLayers& layers, Mechlopedia*& mechlopedia, bool vfsMounted) {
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
namespace {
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
}
// A campaign or career start drops the add-ons of the remembered rules that are not installed any more, so a deleted one never locks the new saves.
void dropUninstalledRuleMods(mc2::rules::GameRules& rules) {
    mc2::rules::dropUninstalledMods(rules, [](const std::string& id) { return !ruleModNeedsFolder(id) || missingPackOf(id).empty(); });
}
// Starts a company on the layers its order needs, with the add-ons of the rules. ALL MAPS belongs to no mod, so no campaign mod stays mounted.
// The other orders play the campaign the player started or loaded in this session; without one, the session's own campaign (a Solo Missions pack
// mounted since the start does not stay). The window and the boot hook both start here. "" = started, else why not.
std::string startCareerCompany(const std::string& company, mc2::career::Order order, mc2::rules::GameRules rules, Mechlopedia*& mechlopedia, bool zones) {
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
std::expected<void, long> loadCampaignSave(FitIniFile& file, Mechlopedia*& mechlopedia, bool externalCopy)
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
mc2::career::TripHost tripHost( Mechlopedia*& mechlopedia )
{
	return { [&mechlopedia]( const PlayerFrontEnd::ModLayers& layers ) { switchModLayers( layers, mechlopedia ); },
		[&mechlopedia]( FitIniFile& file ) { return loadCampaignSave( file, mechlopedia ).has_value(); } };
}
// A campaign that cannot start or load: tell the player with the existing one-button dialog (the host-left dialog slot) instead of silently doing nothing.
void showCampaignRefusal( bool& dialogFlag, mc2::czstring text )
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
