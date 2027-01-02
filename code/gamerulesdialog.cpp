#include "../mclib/campaign_mod_catalogue.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/PlayerSettings.h"
#include "brain_execution_policy.h"
#define GAMERULESDIALOG_CPP
// GameRulesDialog: see gamerulesdialog.h. Rows are generated from mc2::rules::kRules; the page (mcl_gamerules.fit) supplies kPageRows slots.
#include "gamerulesdialog.h"
#include "atomic_text_write.h"
#include "mainmenu.h"
#include "imgui.h"
#include "net/user_paths.h"
#include "logisticsdata.h"
#include "logisticsmech.h"
#include "purchase_catalog.h"
#include <filesystem>
#include <fstream>
#include <string_view>
#include <sstream>
#include "../GuiRuntime/GuiRuntime.h"
#include "../gui/dropdown_hit_test.h"
#include "../gui/UiDefs.h"
#include "../gui/PlayerChrome.h"
#include "optionsarea.h"
#include "../GameOS/gameos/gos_input.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include "mclib.h"
#include "platform_windows.h"
#include "abutton.h"
#include "inifile.h"
#include "prefs.h"
#include "gamesound.h"
#include "sounds.h"
#include "utils/mc2log.h"

std::unique_ptr<GameRulesDialog> GameRulesDialog::s_instance = nullptr;
extern CPrefs prefs;

namespace {
constexpr unsigned long kRowBase = 100;     // value button of row i sends 100 + i
constexpr unsigned long kAiStock = 120, kAiMagic = 121, kAiTech = 122, kAiOption = 123;	// the three AI boxes (the third is the TechBrain level drop-down) and its 4 entries (kAiOption + level)
const char* const kAiKeys[] = { "ai_stock", "ai_magic", "ai_tech", "ai_opt0", "ai_opt1", "ai_opt2", "ai_opt3" };
std::string aiKey( std::string_view name ) { return std::string( "game.mcl_gamerules.button." ).append( name ); }
std::string upper( std::string_view v ) { std::string t( v ); for ( char& c : t ) c = static_cast<char>( std::toupper( static_cast<unsigned char>( c ) ) ); return t; }
constexpr unsigned long kLaunch = 90, kDefaults = 91, kPreset = 92, kBack = 93, kAdvanced = 94;

std::string sliderKey( std::size_t row ) { return std::string( "game.mcl_gamerules.slider.row" ).append( std::to_string( row ) ); }
std::string valueKey( std::size_t row ) { return std::string( "game.mcl_gamerules.text.value" ).append( std::to_string( row ) ); }
std::string rowKey( std::string_view kind, std::size_t row ) { return std::string( "game.mcl_gamerules." ).append( kind ).append( ".row" ).append( std::to_string( row ) ); }

// "PilotSkillWeight" -> "PILOT SKILL WEIGHT", "CBillMultiplier" -> "C-BILL MULTIPLIER".
std::string labelFor( std::string_view key )
{
	if ( key == "AI" ) return "AI BEHAVIOUR";	// its other half is the AI DIFFICULTY row below
	if ( key == "CBillMultiplier" ) return "C-BILL MULTIPLIER";
	std::string out;
	for ( std::size_t i = 0; i < key.size(); ++i )
	{
		const char c = key[i];
		const bool up = std::isupper( static_cast<unsigned char>( c ) ) != 0;
		if ( i && up )
		{
			const bool prevLower = std::islower( static_cast<unsigned char>( key[i - 1] ) ) != 0;
			const bool nextLower = i + 1 < key.size() && std::islower( static_cast<unsigned char>( key[i + 1] ) ) != 0;
			if ( prevLower || nextLower ) out += ' ';
		}
		out += static_cast<char>( std::toupper( static_cast<unsigned char>( c ) ) );
	}
	return out;
}

std::string valueText( const mc2::rules::GameRules& g, const mc2::rules::Rule& r )
{
	const long v = mc2::rules::getLong( g, r );
	if ( r.kind == mc2::rules::Kind::Enum ) return std::string( r.labels[v - r.lo] );	// the default option's label already says "MC2 Default"
	std::string text;
	if ( r.kind == mc2::rules::Kind::Bool ) text = v ? "On" : "Off";
	else text = std::to_string( v ) + ( r.kind == mc2::rules::Kind::Percent ? "%" : "" );
	return v == mc2::rules::getLong( mc2::rules::GameRules{}, r ) ? "MC2 Default (" + text + ")" : text;
}

using mc2::rules::ruleActive;
constexpr long kMountX = 169, kMountY = 200, kModsX = 640;   // the mods column sits kModsX right of the rules column
// The VANILLA ONLY bar of a campaign's full list stands over both columns and every row moves down kBarShift units; the rules the page hides
// leave 36 units each, so the help line and the buttons keep their place (checked here).
constexpr int kBarShift = 56, kBarHeight = 52;
constexpr int hiddenRuleUnits()
{
	int n = 0;
	for ( std::size_t i = 0; i < mc2::rules::kRowCount; ++i )
		if ( mc2::rules::ruleOfRow( i ) < mc2::rules::kRuleCount && !ruleActive( mc2::rules::kRules[mc2::rules::ruleOfRow( i )].key ) ) n += 36;
	return n;
}
static_assert( hiddenRuleUnits() >= kBarShift, "the rows moved down by the VANILLA ONLY bar must still end above the help line" );
constexpr std::size_t kModRows = GameRulesDialog::kPageRows - 1;   // all rows above the help text (owner 12-05: a 10-row cap scrolled needlessly); the last row is only free where hidden rules move it up
std::vector<mc2::mods::Addon>& addonList() { static auto value = mc2::mods::catalogue("mods"); return value; }
const auto& addons() { return addonList(); }
void refreshAddons() { addonList() = mc2::mods::catalogue("mods"); }   // each opening: an import since the last one adds its units
struct ModText { const char* id; const char* name; const char* description; };
constexpr ModText builtins[] = {
	{"@faster-weapons", "FASTER WEAPONS", "Straight shots travel twice as fast."},
	{"@purchase-all", "PURCHASE ALL", "Buy any available mech or component."},
	{"@purchase-vehicles", "  > VEHICLES", "Also buy ground vehicles in the vehicle bay."},
	{"@infinite-money", "INFINITE MONEY", "Spend freely without running out of C-Bills."},
	{"@salvage-all", "SALVAGE EVERYTHING", "Make every enemy mech wreck available to select for salvage."},
	{"@salvage-vehicles", "  > VEHICLES", "Also offer wrecked enemy ground vehicles for salvage selection."},
	{"@jumpjets-all", "JUMP JETS FOR ALL", "Fit jump jets to any mech."}
};
constexpr std::string_view kCompatCore = "compat-core";
constexpr std::size_t kBuiltins = 7;
// "@purchase-vehicles" is a row of this list but not a mod: it shows and edits the stored GameRules::purchaseVehicles rule (options.cfg GameRulesPurchaseVehicles).
bool modOn(const mc2::rules::GameRules& g, std::string_view id) { return id == "@purchase-vehicles" ? g.purchaseVehicles : mc2::mods::selected(g.mods, id); }
std::string modId(std::size_t i) { return i < kBuiltins ? builtins[i].id : addons()[i - kBuiltins].id; }
std::string modName(std::size_t i) {
	if (i < kBuiltins) return builtins[i].name;
	const auto& a = addons()[i - kBuiltins];
	if (a.id == kCompatCore) return "MCO/MC2X 'MECHS";
	if (a.id == "mc2x-compat") return "MC2X MECHS AND MODELS";   // fallback rows when compat-core is not installed
	if (a.id == "mco-compat") return "MCO MECHS AND MODELS";
	if (a.id == "core_unlocks") return "RARE WEAPONS";
	if (a.id == "sample_equipment") return "HOT MEDIUM LASER";
	if (a.id == "sample_new_variant") return "ATLAS SAMPLER";
	if (a.id == "sample_variant") return "ATLAS LASERBOAT";
	if (a.id == "magic-ballistic-weapons") return "WEAPONS";
	if (a.id == "magic-gamesys-tweaks") return "GAME RULES";
	return a.name.substr(0, a.name.find(" ("));
}
std::string modDescription(std::size_t i) {
	if (i < kBuiltins) return builtins[i].description;
	const auto& a = addons()[i - kBuiltins];
	if (a.id == kCompatCore) return "Uses MC2X and MCO mech models in the stock campaign.";
	if (a.id == "mc2x-compat" || a.id == "mco-compat") return "Uses " + std::string(a.id == "mc2x-compat" ? "MC2X" : "MCO") + " mech models in the stock campaign.";
	if (a.id == "core_unlocks") return "Buy Clan Gauss Rifles and ER PPCs.";
	if (a.id == "sample_equipment") return "Adds a harder-hitting medium laser.";
	if (a.id == "sample_new_variant") return "Adds an Atlas with ER PPC and large laser.";
	if (a.id == "sample_variant") return "Adds an Atlas loaded with energy weapons.";
	if (a.id == "magic-ballistic-weapons") return "Switches the Magic Ballistic Weapons mod: stock weapon sizes and stats change and parts are added or restored (Mk II ECM, advanced sensors). OFF = stock MechCommander 2 weapons and parts.";
	if (a.id == "magic-gamesys-tweaks") return "Switches the Magic Game Rules mod: weapon ranges, sensors and AI pilot skills are retuned. OFF = stock MechCommander 2 values.";
	return "Adds gameplay content for this campaign.";
}
std::string includedPack(std::size_t i, std::string_view selection) {
    if (i < kBuiltins) return {};
    for (std::size_t j = 0; j < addons().size(); ++j) {
        const auto& pack = addons()[j];
        if (pack.id != modId(i) && mc2::mods::selected(selection, pack.id) &&
            std::find(pack.layers.begin(), pack.layers.end(), modId(i)) != pack.layers.end()) return modName(j + kBuiltins);
    }
    return {};
}
// The page's rows (kRuleOfRow, game_rules.h): kRules indices, the AI rule's TechBrain level right under AI and the UnlimitedAmmo player
// preference. PurchaseVehicles stays a kRules entry (options.cfg and the save block persist it) but lives on the MODS panel.
constexpr std::size_t kDifficultySlot = mc2::rules::kDifficultySlot, kAmmoSlot = mc2::rules::kAmmoSlot, kRows = mc2::rules::kRowCount;
static_assert( kRows == GameRulesDialog::kPageRows, "mcl_gamerules.fit supplies one row slot per kRuleOfRow entry" );
std::size_t ruleOfSlot( std::size_t slot ) { return mc2::rules::ruleOfRow( slot ); }
std::size_t slotOfRule( std::size_t rule ) { return mc2::rules::rowOfRule( rule ); }
std::size_t aiSlot() { for ( std::size_t i = 0; i < mc2::rules::kRuleCount; ++i ) if ( mc2::rules::kRules[i].key == "AI" ) return slotOfRule( i ); return kRows; }
// hoverOption: 0..2 an AI behaviour box, kHeaderOption the difficulty header, 10..13 an entry of the open level list.
constexpr int kHeaderOption = 9;
std::string rowName( std::size_t slot )
{
	if ( slot == kDifficultySlot ) return "AI DIFFICULTY";
	if ( slot == kAmmoSlot ) return "AMMUNITION";
	const std::size_t ri = ruleOfSlot( slot );
	return ri < mc2::rules::kRuleCount ? labelFor( mc2::rules::kRules[ri].key ) : std::string{};
}
struct Area { float x, y, w, h; };
constexpr unsigned int kActiveColor = 0xffc66600, kGreyColor = 0xff858585, kActiveValueColor = 0xff5C96C2;
std::string modsTitle = "MODS";
UiDefs::WheelRows modsWheel;
std::string campaignBase;   // the running campaign's own compat base: the other compat row is locked off
bool campaignOtherGame = false;   // an MC1 or MW4 campaign: the MC2 mech packs stay off, except those the running one has
std::set<std::string> campaignKept;
bool lockedBase(std::size_t i) { return i >= kBuiltins && ((!campaignBase.empty() && mc2::mods::compatBase(modId(i)) && modId(i) != campaignBase) || (campaignOtherGame && mc2::choices::mc2MechPack(modId(i)) && !campaignKept.contains(modId(i)))); }
// The packs the mechs and vehicles of the running campaign's company come from (begin). Such a pack cannot be switched off: a reload without it drops them.
std::set<std::string> ownedPacks;
bool lockedOwned(std::size_t i, std::string_view mods) {
	if ( i < kBuiltins || !mc2::mods::selected(mods, modId(i)) ) return false;
	const auto& addon = addons()[i - kBuiltins];
	return mc2::inventory_restore::companyNeedsPack(ownedPacks, addon.id, addon.managed);
}
}  // namespace

GameRulesDialog::GameRulesDialog() = default;
GameRulesDialog::~GameRulesDialog() = default;

bool GameRulesDialog::init()
{
	if ( s_instance ) return true;
	for ( std::size_t i = 0; i < mc2::rules::kRuleCount; ++i )
		if ( mc2::rules::kRules[i].key != "PurchaseVehicles" && mc2::rules::kRules[i].key != "MechQuirks" && slotOfRule( i ) == kRows )
		{
			MC2_LOG( Ui, Error, "[GAME_RULES] rule {} has no row among the {} rows of mcl_gamerules.fit; dialog disabled", mc2::rules::kRules[i].key.data(), kPageRows );
			return false;
		}
	auto d = std::make_unique<GameRulesDialog>();
	FullPathFileName backgroundPath;
	backgroundPath.init(artPath, "mcl_sp", ".fit");
	FitIniFile backgroundFile;
	if (backgroundFile.open(backgroundPath) != NO_ERR) return false;
	d->menuBackground.init(backgroundFile, "Static", "Text", "Rect", "Button", nullptr, "AnimObject");
	// Defs-only screen: the legacy FIT name only selects the page (data/defs/ui/packages/default/game/<stem>.fit).
	if ( !d->tryInitDefsOnly( "mcl_gamerules.fit" ) )
	{
		MC2_LOG( Ui, Warn, "[GAME_RULES] mcl_gamerules defs page not available; the rules dialog is skipped" );
		return false;
	}
	if (!d->modsPanel.tryInitDefsOnly("mcl_gamerules.fit")) return false;
	if (!d->useSoloMissionFrame(kMountX, kMountY, false) || !d->modsPanel.useSoloMissionFrame(kMountX + kModsX, kMountY, true)) return false;
	d->modsPanel.owner = d.get();
	for ( const char* key : { "accept", "back", "preset" } )
		d->modsPanel.setDefsElementDisabled( std::string("game.mcl_gamerules.button.") + key, true );
	d->modsPanel.setDefsElementVisible("game.mcl_gamerules.button.accept", false);
	d->modsPanel.setDefsElementVisible("game.mcl_gamerules.button.back", false);
	// A hidden button still hit-tests: the mods column's copy of ADVANCED is hidden AND disabled, so it can never open the panel from there.
	d->modsPanel.setDefsElementVisible("game.mcl_gamerules.button.advanced", false);
	d->modsPanel.setDefsElementDisabled("game.mcl_gamerules.button.advanced", true);
	d->setDefsElementVisible("game.mcl_gamerules.text.description", true);
	d->setDefsElementText( rowKey( "text", kDifficultySlot ), "AI DIFFICULTY" );	// a fixed label: refreshRows never writes this row
	for ( const char* k : kAiKeys ) { d->setDefsElementVisible( aiKey( k ), false ); d->modsPanel.setDefsElementVisible( aiKey( k ), false ); }
	// A hidden button still hit-tests: the mods column's copies of the AI boxes sit over its mod rows and forwarded their clicks to the rules
	// column (a mod-row click switched AI BEHAVIOUR to TECHBRAIN and opened the level list). Nothing in refreshMods re-enables them.
	for ( const char* k : kAiKeys ) d->modsPanel.setDefsElementDisabled( aiKey( k ), true );
	if ( !d->options.init() ) MC2_LOG( Ui, Warn, "[GAME_RULES] mcl_campaign_options defs page not available; campaigns open the full list" );
	s_instance = std::move( d );
	return true;
}

void GameRulesDialog::begin( const mc2::rules::GameRules& start, bool campaignStart, bool runningCampaign, const std::optional<std::string>& stagedMod )
{
	refreshAddons();
	working = start;
	editMods = true;	// owner 12-11: every mod row and the AI are editable at any time, a running campaign included
	inCampaign = runningCampaign;
	choosingCampaign = campaignStart;
	backToChoice = false;
	advancedEscapeField = false;
	ownedPacks.clear();
	if ( runningCampaign )
		for ( const auto& mech : LogisticsData::instance->getInventory() )
			if ( const auto pack = mc2purchase::chassisSource( mech->getFileName() ); !pack.empty() ) ownedPacks.insert( pack );
	stockCampaign = mc2::rules::stockCampaignFor( stagedMod, PlayerFrontEnd::activeModId() );	// stagedMod = the mod the rules start from (not mounted yet)
	setDefsElementText("game.mcl_gamerules.button.accept", campaignStart ? "LAUNCH" : "APPLY");
	focusRow = -1;
	showFocus = false;
	moveFocus( 1 );
	moveTo( kMountX, kMountY );
	modsPanel.moveTo(kMountX + kModsX, kMountY);
	modOffset = highlightedMod = 0;
	modsDrag = modsLit = false;
	modsWheel.reset();
	aiOpen = false;
	aiHold = 0;
	ammoUnlimited = prefs.useUnlimitedAmmo;
	// The compatibility base is picked from the campaign's manifest; shown read-only (upper case: see the value buttons).
	std::string base = stagedMod ? PlayerFrontEnd::baseOfCampaign( *stagedMod ) : PlayerFrontEnd::activeBase();
	campaignBase = stockCampaign ? std::string{} : base;
	campaignOtherGame = false;
	campaignKept.clear();
	if ( runningCampaign ) for ( const auto& id : mc2::mods::split( working.mods ) ) campaignKept.emplace( id );
	for (char& c : base) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	modsTitle = "MODS - BASE: " + (base.empty() ? std::string("NONE") : base);
	status = RUNNING;
	bDone = false;
	advancedOpen = false;
	advancedNotice.clear();
	fromOptions = optionsOpen = ( campaignStart || runningCampaign ) && options.hasDefsUiPage();
	if ( fromOptions )
	{
		const std::string mod = stagedMod.value_or( PlayerFrontEnd::activeModId() );
		mc2::choices::Campaign campaign;
		campaign.addons = addons();
		campaign.running = runningCampaign;
		campaign.base.ai = mc2::rules::newCampaignDefaults( stockCampaign ).ai;
		for ( const char* id : { "bt2018_mechs", "mw5-vehicles", "mw5_mechs" } )
			if ( std::error_code ec; std::filesystem::exists( std::filesystem::path( "mods" ) / id / "mod.json", ec ) ) campaign.autoPacks.emplace_back( id );
		if ( !mod.empty() )
		{
			for ( const auto& found : PlayerFrontEnd::scanModCampaigns( "mods", false, mod ) ) campaign.otherGame = mc2::choices::otherGameCampaign( found.id, found.group );
			campaignOtherGame = campaign.otherGame;
			mc2::mods::needs( "mods", mod, campaign.needs );
			if ( !campaignBase.empty() ) { campaign.needs.insert( campaignBase ); mc2::mods::needs( "mods", campaignBase, campaign.needs ); }
			std::ifstream own( std::filesystem::path( "mods" ) / mod / "data" / "config" / "game_rules.cfg", std::ios::binary ); // data-path-seam: the picked campaign's own rules, not mounted yet // path-audit: loose-only
			std::stringstream text;
			text << own.rdbuf();
			std::vector<std::string> changed, problems;
			mc2::rules::applyModRulesText( campaign.base, text.str(), changed, problems );
		}
		options.open( working, std::move( campaign ), campaignStart, stockCampaign );
	}
	// The full list can START/APPLY with the rules shown too (the same launch path as the options page's START); BACK returns to the options page.
	setDefsElementVisible( "game.mcl_gamerules.button.accept", true );
	setDefsElementDisabled( "game.mcl_gamerules.button.accept", false );
	if ( fromOptions ) setDefsElementText( "game.mcl_gamerules.button.accept", campaignStart ? "START" : "APPLY" );
	modsPanel.setDefsElementVisible( "game.mcl_gamerules.button.defaults", !fromOptions );
	modsPanel.setDefsElementDisabled( "game.mcl_gamerules.button.defaults", fromOptions );
	// A new campaign's RESET ALL did what VANILLA ONLY does (every rule and pack as the campaign ships it), so the bar replaced it; a running
	// campaign keeps it: it goes back to as shipped but keeps the extra 'Mechs the company owns, which VANILLA ONLY cannot give back.
	const bool oneControl = fromOptions && campaignStart;
	setDefsElementText( "game.mcl_gamerules.button.defaults", fromOptions ? "RESET ALL" : "DEFAULTS" );	// first: setting text reveals the button
	setDefsElementVisible( "game.mcl_gamerules.button.defaults", !oneControl );
	setDefsElementDisabled( "game.mcl_gamerules.button.defaults", oneControl );
	barFocus = barLit = false;
	if ( fromOptions ) focusRow = -1;
	barSeen = working;
	setDefsElementText( "game.mcl_gamerules.button.advanced", fromOptions ? "FINE TUNING" : "ADVANCED" );
	refreshRows();
	soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
	gos_KeyboardFlush();
}

void GameRulesDialog::refreshRows()
{
	refreshMods();
	setDefsElementText( "game.mcl_gamerules.text.title", "GAME RULES" );
	// Hidden (inactive) rows leave no gap: every row below one moves up a row stride.
	constexpr int kRowStride = 36;
	int hiddenAbove = 0, aiShift = 0;
	for ( std::size_t i = 0; i < kPageRows; ++i )
	{
		const std::size_t ri = ruleOfSlot( i );
		const auto state = ri < mc2::rules::kRuleCount ? mc2::rules::ruleRowState( mc2::rules::kRules[ri], hiddenAbove )
			: mc2::rules::RuleRowState{false, false, -kRowStride * hiddenAbove};
		const bool hidden = state.hidden;
		for ( const char* kind : { "button", "slider" } )
			setDefsElementDisabled( rowKey( kind, i ), state.disabled );
		const int shift = state.shift + barShift();
		if ( i == aiSlot() ) aiShift = shift;
		for ( const char* kind : { "text", "button", "slider" } )
			setDefsElementShiftY( rowKey( kind, i ), shift );
		setDefsElementShiftY( valueKey( i ), shift + 7 );	// on one line with the row's label, whose text box starts 7 units into the row
		if ( hidden )
		{
			for ( const char* kind : { "text", "button", "slider" } )
				setDefsElementVisible( rowKey( kind, i ), false );
			setDefsElementVisible( valueKey( i ), false );
			++hiddenAbove;
		}
	}
	for ( const char* k : kAiKeys ) setDefsElementShiftY( aiKey( k ), aiShift );
	for ( std::size_t i = 0; i < kPageRows; ++i )	// the mods column moves with them
	{
		for ( const char* kind : { "text", "button", "slider" } ) modsPanel.setDefsElementShiftY( rowKey( kind, i ), barShift() );
		modsPanel.setDefsElementShiftY( valueKey( i ), barShift() + 7 );
	}
	for ( std::size_t i = 0; i < kPageRows; ++i )
	{
		const std::size_t ri = ruleOfSlot( i );
		const bool used = ri < mc2::rules::kRuleCount && ruleActive( mc2::rules::kRules[ri].key );
		if ( i == kAmmoSlot )	// not a rule: the UnlimitedAmmo preference, on this screen so the base game's ammo option is findable (player 12-06)
		{
			std::string vt = ammoUnlimited ? "Unlimited" : "Limited";
			for ( char& c : vt ) c = static_cast<char>( std::toupper( static_cast<unsigned char>( c ) ) );
			setDefsElementText( rowKey( "text", i ), "AMMUNITION" );
			setDefsElementText( rowKey( "button", i ), vt );
			setDefsElementTextColor( rowKey( "text", i ), kActiveColor );
			setDefsElementTextColor( rowKey( "button", i ), kActiveValueColor );
			setDefsElementDisabled( rowKey( "button", i ), false );
			setDefsElementVisible( rowKey( "button", i ), true );
			continue;
		}
		if ( i == kDifficultySlot )	// its label is fixed (init); its value button is the level list's header, filled by refreshAi()
			continue;
		setDefsElementVisible( rowKey( "text", i ), used );
		const bool slider = used && mc2::rules::isSlider( mc2::rules::kRules[ri] );
		if ( !used )
		{
			setDefsElementVisible( rowKey( "button", i ), false );
			continue;
		}
		const mc2::rules::Rule& r = mc2::rules::kRules[ri];
		if ( slider )
		{
			lastSlider[i] = mc2::rules::sliderFromValue( r, mc2::rules::getLong( working, r ) );
			setDefsSliderValue( sliderKey( i ), static_cast<int>( lastSlider[i] ) );
			const long v = mc2::rules::getLong( working, r );
			setDefsElementText( valueKey( i ), std::to_string( v ) + ( r.kind == mc2::rules::Kind::Percent ? "%" : "" ) );
			setDefsElementTextColor( valueKey( i ), kActiveValueColor );
		}
		setDefsElementText( rowKey( "text", i ), labelFor( r.key ) );
		if ( !slider )	// setting text reveals an element, so a slider row's value button is never given any
		{
			// Upper case, like the labels: Agency's lower-case 'u' glyph renders a stray superscript ("est") over the letter.
			std::string vt = valueText( working, r );
			for ( char& c : vt ) c = static_cast<char>( std::toupper( static_cast<unsigned char>( c ) ) );
			setDefsElementText( rowKey( "button", i ), vt );
			setDefsElementTextColor( rowKey( "button", i ), kActiveValueColor );
		}
		setDefsElementTextColor( rowKey( "text", i ), kActiveColor );
		setDefsElementVisible( rowKey( "button", i ), !slider );
		setDefsElementVisible( sliderKey( i ), slider );
		setDefsElementVisible( valueKey( i ), slider );
	}
	refreshAi();
}

// The AI rule as two rows. AI BEHAVIOUR is three boxes, Original | Magic | TechBrain. AI DIFFICULTY is the TechBrain level drop-down: the
// row's value button is its header and ai_opt0..3 the entries, opened over the value buttons of the rows below. The stored value is the one
// GameRules::ai number (game_rules.h aiMode/aiTechLevel/aiFromChoice), so nothing saved changes.
void GameRulesDialog::refreshAi()
{
	const std::size_t ai = aiSlot();
	const mc2::rules::AiMode mode = mc2::rules::aiMode( working.ai );
	if ( mode == mc2::rules::AiMode::TechBrain ) techLevel = mc2::rules::aiTechLevel( working.ai );
	const bool magicOk = mc2::brainpolicy::profileInstalled();
	const bool tech = mode == mc2::rules::AiMode::TechBrain;
	if ( !tech ) aiOpen = false;
	setDefsElementVisible( rowKey( "button", ai ), false );
	setDefsElementDisabled( rowKey( "button", ai ), true );	// the three boxes are this row's control; the hidden button still hit-tests under them
	const unsigned int sel = 0xffffffff, norm = kActiveValueColor;
	auto box = [&]( const char* name, const std::string& text, bool selected, bool enabled ) {
		setDefsElementText( aiKey( name ), text );
		setDefsElementTextColor( aiKey( name ), !enabled ? kGreyColor : selected ? sel : norm );
		setDefsElementDisabled( aiKey( name ), !enabled );
		setDefsElementVisible( aiKey( name ), true );
	};
	box( "ai_stock", "ORIGINAL", mode == mc2::rules::AiMode::Stock, true );
	box( "ai_magic", "MAGIC", mode == mc2::rules::AiMode::Magic, magicOk || mode == mc2::rules::AiMode::Magic );
	box( "ai_tech", "TECHBRAIN", tech, true );
	// The header shows the level, or a greyed note while Original or Magic is picked (the level is kept for when TechBrain is picked again).
	setDefsElementText( rowKey( "button", kDifficultySlot ), tech ? upper( mc2::rules::kTechBrainLevelLabels[techLevel] ) : "ONLY WITH TECHBRAIN" );
	setDefsElementTextColor( rowKey( "text", kDifficultySlot ), tech ? kActiveColor : kGreyColor );
	setDefsElementTextColor( rowKey( "button", kDifficultySlot ), tech ? norm : kGreyColor );
	setDefsElementDisabled( rowKey( "button", kDifficultySlot ), !tech );
	setDefsElementVisible( rowKey( "button", kDifficultySlot ), true );
	for ( long l = 0; l < mc2::rules::kTechBrainLevels; ++l )
	{
		const std::string name = "ai_opt" + std::to_string( l );
		setDefsElementText( aiKey( name ), upper( mc2::rules::kTechBrainLevelLabels[l] ) );
		setDefsElementTextColor( aiKey( name ), l == techLevel ? sel : norm );
		// A hidden button still hit-tests: closed, the entries must not take the pointer (a click where an entry sits picked a level
		// and also hit the row's own button beneath, player 12-06).
		setDefsElementVisible( aiKey( name ), aiOpen );
		setDefsElementDisabled( aiKey( name ), !aiOpen );
	}
	// The open list is modal: every value button it draws over is hidden and, as a hidden button still hit-tests, disabled while it is
	// open, and for aiHold frames after a pick so the same click cannot also hit the row beneath (player 12-06: rows behind the list
	// took the pointer).
	const bool covered = aiOpen || aiHold > 0;
	float x, y, w, h;
	if ( !listRect( x, y, w, h ) ) return;
	const Area list{x, y, w, h};
	for ( std::size_t s = 0; s < kPageRows; ++s )
	{
		if ( ruleOfSlot( s ) < mc2::rules::kRuleCount && !ruleActive( mc2::rules::kRules[ruleOfSlot( s )].key ) ) continue;
		if ( ( ruleOfSlot( s ) >= mc2::rules::kRuleCount && s != kAmmoSlot ) || s == ai || !getDefsElementScreenRect( rowKey( "button", s ), x, y, w, h ) ) continue;
		if ( !mc2::dropdown::covers( true, list, Area{x, y, w, h} ) ) continue;
		setDefsElementVisible( rowKey( "button", s ), !covered );
		setDefsElementDisabled( rowKey( "button", s ), covered );
	}
}

// The screen rect the open level list covers: from the top of its first entry to the bottom of its last.
bool GameRulesDialog::listRect( float& x, float& y, float& w, float& h )
{
	float ex, ey, ew, eh;
	if ( !getDefsElementScreenRect( aiKey( kAiKeys[3] ), x, y, w, h ) || !getDefsElementScreenRect( aiKey( kAiKeys[3 + mc2::rules::kTechBrainLevels - 1] ), ex, ey, ew, eh ) ) return false;
	h = ey + eh - y;
	return ey >= y && h > 0.0f;
}

// The help line: the highlighted row's current choice. Over an AI option (a behaviour box, the difficulty header, an open list entry) it
// describes that option instead, so the same line is the option's tooltip.
std::string GameRulesDialog::rowHelp() const
{
	std::string help;
	if ( barLit ) return "VANILLA ONLY - " + options.vanillaHelp();
	if ( hoverOption >= 0 && hoverOption < 3 ) help = std::string( mc2::rules::aiBehaviourHelp( hoverOption, mc2::brainpolicy::profileInstalled() ) );
	else if ( hoverOption == kHeaderOption ) help = std::string( mc2::rules::kAiDifficultyHelp );
	else if ( highlightedRow == static_cast<int>( kDifficultySlot ) )
	{
		if ( mc2::rules::aiMode( working.ai ) != mc2::rules::AiMode::TechBrain ) help = std::string( mc2::rules::kAiNoLevelHelp );
		else help = std::string( mc2::rules::aiLevelHelp( hoverOption >= 10 ? hoverOption - 10 : techLevel ) );
	}
	else if ( highlightedRow == static_cast<int>( kAmmoSlot ) )
		help = ammoUnlimited ? "AMMUNITION UNLIMITED - weapons never run out of ammo. This is the original game's default."
			: "AMMUNITION LIMITED - weapons use up the ammo loaded in the Mech Lab and can run dry in battle, as in the original game's option.";
	else
	{
		const std::size_t ri = ruleOfSlot( highlightedRow < 0 ? 0 : static_cast<std::size_t>( highlightedRow ) );
		if ( ri >= mc2::rules::kRuleCount ) return {};
		const mc2::rules::Rule& r = mc2::rules::kRules[ri];
		help = ( ruleActive( r.key ) ? std::string{} : std::string( "Not active yet. " ) ) + mc2::rules::ruleDescription( r, mc2::rules::getLong( working, r ) );
	}
	// Say which row the single help line explains: its name first.
	const std::string name = rowName( highlightedRow < 0 ? 0 : static_cast<std::size_t>( highlightedRow ) );
	if ( name.empty() || help.empty() || help.starts_with( name ) ) return help;
	return name + " - " + help;
}

int GameRulesDialog::ModsPanel::handleMessage(unsigned long message, unsigned long who)
{
	if (who >= kRowBase + kModRows && who < kRowBase + kPageRows) return 0;	// a hidden row still hit-tests
	if (who >= kRowBase && who < kRowBase + kModRows) {
		const auto i = who - kRowBase + owner->modOffset;
		if (i >= addons().size() + kBuiltins || lockedBase(i) || lockedOwned(i, owner->working.mods)) return 0;
		if (!owner->editMods && modId(i) != "@purchase-vehicles") return 0;
		if (modId(i) == "@salvage-vehicles" && !mc2::mods::selected(owner->working.mods, "@salvage-all")) return 0;
		if (modId(i) == "@purchase-vehicles") {	// a rule, not a mod: editable wherever the rules dialog is, as the Game Rules row was
			owner->working.purchaseVehicles = !owner->working.purchaseVehicles;
			owner->highlightedMod = static_cast<int>(i);
			owner->refreshMods();
			return 0;
		}
		const bool on = mc2::mods::selected(owner->working.mods, modId(i));
		if (i >= kBuiltins && !on && !mc2::mods::conflict(addons()[i - kBuiltins], addons(), owner->working.mods).empty()) return 0;
		mc2::mods::toggle(owner->working.mods, modId(i));
		owner->modNotice = !on && modId(i) == kCompatCore ? "MCO/MC2X MECH MODELS ON." : "";
		owner->highlightedMod = static_cast<int>(i);
		owner->refreshMods();
		return 0;
	}
	if (who == kDefaults && owner->editMods) {
		const auto before = owner->working.mods;
		owner->working.mods = mc2::rules::newCampaignDefaults( owner->stockCampaign ).mods;	// without kChosenPacks: BT2018 and MW5 mount by themselves
		for (std::size_t i = kBuiltins; i < addons().size() + kBuiltins; ++i)	// the default compat-core holds the mechs of both older compat packs
			if (lockedOwned(i, before) && !mc2::inventory_restore::samePack(modId(i), kCompatCore) && !mc2::mods::selected(owner->working.mods, modId(i))) mc2::mods::toggle(owner->working.mods, modId(i));
		owner->refreshMods();
		return 0;
	}
	if (who >= kAiStock && who < kAiOption + mc2::rules::kTechBrainLevels) return 0;   // never an AI rule edit from the mods column
	return owner->handleMessage(0, who);
}

void GameRulesDialog::refreshMods()
{
	modsPanel.setDefsElementText("game.mcl_gamerules.text.title", modsTitle);
	modsPanel.setDefsElementVisible("game.mcl_gamerules.button.preset", false);
	for (std::size_t row = 0; row < kPageRows; ++row) {
		const auto i = row + modOffset;
		const bool used = row < kModRows && i < addons().size() + kBuiltins;
		modsPanel.setDefsElementVisible(sliderKey(row), false);
		modsPanel.setDefsElementVisible(valueKey(row), false);
		modsPanel.setDefsElementVisible(rowKey("text", row), used);
		modsPanel.setDefsElementVisible(rowKey("button", row), used);
		if (!used) continue;
		const bool on = modOn(working, modId(i));
		auto why = i < kBuiltins ? std::string{} : mc2::mods::conflict(addons()[i - kBuiltins], addons(), working.mods);
		why = why.substr(0, why.find(": "));
		for (std::size_t other = 0; other < addons().size(); ++other)
			if (why == addons()[other].name) { why = modName(other + kBuiltins); break; }
		const bool enabled = (editMods || modId(i) == "@purchase-vehicles") && !lockedBase(i) && !lockedOwned(i, working.mods) && (on || why.empty()) && (modId(i) != "@salvage-vehicles" || mc2::mods::selected(working.mods, "@salvage-all"));
		modsPanel.setDefsElementText(rowKey("text", row), modName(i));
		modsPanel.setDefsElementTextColor(rowKey("text", row), enabled ? kActiveColor : kGreyColor);
		modsPanel.setDefsElementText(rowKey("button", row), includedPack(i, working.mods).empty() ? (on ? "ON" : "OFF") : "INCLUDED (ON)");
		modsPanel.setDefsElementDisabled(rowKey("button", row), !enabled);
	}
	std::string description = modDescription(highlightedMod);
    if (highlightedMod >= static_cast<int>(kBuiltins)) {
        const auto& a = addons()[highlightedMod - kBuiltins];
        auto conflict = mc2::mods::conflict(a, addons(), working.mods);
        if (!conflict.empty()) {
            conflict = conflict.substr(0, conflict.find(": "));
            for (std::size_t j = 0; j < addons().size(); ++j) if (addons()[j].name == conflict) conflict = modName(j + kBuiltins);
            description = conflict + " is ON. Turn it OFF to enable this row.";
        }
    }
    if (const auto pack = includedPack(highlightedMod, working.mods); !pack.empty()) description = "Included in " + pack + " (ON). These mechs and models are already available.";
    if (inCampaign && highlightedMod >= static_cast<int>(kBuiltins) && modId(highlightedMod) != "@purchase-vehicles")
        description += " In a running campaign APPLY rebuilds the weapon list: a part that no longer exists or fits is removed from its mech and refunded.";
    if (lockedOwned(static_cast<std::size_t>(highlightedMod), working.mods)) description = "Your company owns mechs or vehicles of this pack, so it stays on.";
    const std::string modHelp = modNotice.empty() ? description : modNotice;
    const std::string modLabel = highlightedMod >= 0 ? modName(static_cast<std::size_t>(highlightedMod)) : std::string{};
    modsPanel.help = modLabel.empty() || modHelp.starts_with(modLabel) ? modHelp : modLabel + " - " + modHelp;
    modsPanel.setDefsElementText("game.mcl_gamerules.text.description", "");

}

void GameRulesDialog::cycleRow( std::size_t row )
{
	if ( row >= mc2::rules::kRuleCount ) return;
	const mc2::rules::Rule& r = mc2::rules::kRules[row];
	long v = mc2::rules::getLong( working, r );
	long step = 1;
	if ( r.kind == mc2::rules::Kind::Percent ) step = 25;
	else if ( r.kind == mc2::rules::Kind::Int && r.hi - r.lo >= 20 ) step = 5;
	v = v + step > r.hi ? r.lo : v + step;
	if (r.key == "AI" && v == 1 && !mc2::brainpolicy::profileInstalled()) v = 2;   // Magic Enhanced needs its installed profile
	mc2::rules::setLong( working, r, v );
	soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
}

int GameRulesDialog::handleMessage( unsigned long, unsigned long who )
{
	if ( bDone ) return 0;
	if ( fromOptions && !optionsOpen && ( who == YES || who == kBack || who == NO ) )
	{
		optionsOpen = true;	// the ADVANCED list goes back to the options screen with its changes
		aiOpen = false;
		options.returned();
		return 0;
	}
	const bool header = who == kRowBase + kDifficultySlot;	// the AI DIFFICULTY list's own header: opens or closes it
	if ( who >= kAiStock && who < kAiOption + mc2::rules::kTechBrainLevels || header )
	{
		using mc2::rules::AiMode;
		if ( who == kAiTech || header )	// the TechBrain box selects TechBrain and opens the level list; the header toggles the list
		{
			const bool wasTech = mc2::rules::aiMode( working.ai ) == AiMode::TechBrain;
			if ( who == kAiTech ) working.ai = mc2::rules::aiFromChoice( AiMode::TechBrain, techLevel );
			aiOpen = wasTech ? !aiOpen : true;
		}
		else
		{
			aiOpen = false;
			if ( who == kAiStock ) working.ai = mc2::rules::aiFromChoice( AiMode::Stock, techLevel );
			else if ( who == kAiMagic ) { if ( mc2::brainpolicy::profileInstalled() ) working.ai = mc2::rules::aiFromChoice( AiMode::Magic, techLevel ); }
			else { techLevel = static_cast<long>( who - kAiOption ); working.ai = mc2::rules::aiFromChoice( AiMode::TechBrain, techLevel ); }
		}
		aiHold = 8;
		soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
		refreshRows();
		return 0;
	}
	aiOpen = false;
	if ( who >= kRowBase && who < kRowBase + kPageRows )
	{
		const std::size_t slot = who - kRowBase;
		const std::size_t ri = ruleOfSlot( slot );
		if ( slot == kAmmoSlot ) ammoUnlimited = !ammoUnlimited;
		else if ( ri < mc2::rules::kRuleCount && !mc2::rules::isSlider( mc2::rules::kRules[ri] ) ) cycleRow( ri );
	}
	else if ( who == kDefaults )
	{
		auto mods = working.mods;
		working = mc2::rules::newCampaignDefaults( stockCampaign );
		working.mods = std::move(mods);
		if ( fromOptions ) options.reset();
	}
	else if ( who == kAdvanced )
	{
		openAdvanced();
		soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
	}
	else if ( who == kPreset )
	{
		auto mods = working.mods;
		working = mc2::rules::battleTechPreset();
		working.mods = std::move(mods);
	}
	else if ( who == kLaunch || who == YES )
	{
		if ( !inCampaign || mc2::mods::layerSelectionDiffers(working.mods, LogisticsData::instance->rules().mods) )
		{
			const auto addons = mc2::mods::catalogue("mods");
			for ( const auto& addon : addons )
				if ( mc2::mods::selected(working.mods, addon.id) && !mc2::mods::conflict(addon, addons, working.mods).empty() ) return 0;
		}
		// Mark an explicit empty choice so the next campaign does not substitute its defaults.
		if ( working.mods.empty() ) working.mods = "-";
		// AMMUNITION is a preference, not a rule: it applies on ACCEPT only, like the rows, and is saved with the options.
		if ( ammoUnlimited != prefs.useUnlimitedAmmo ) { prefs.useUnlimitedAmmo = ammoUnlimited; (void)prefs.save(); }
		if ( fromOptions && options.difficulty() != prefs.GameDifficulty ) { prefs.GameDifficulty = options.difficulty(); (void)prefs.save(); }
		status = YES;
		bDone = true;
	}
	else if ( who == kBack || who == NO )
	{
		if ( choosingCampaign ) backToChoice = true;	// New Campaign: one page back to the campaign choice
		status = NO;
		bDone = true;
	}
	refreshRows();
	return 0;
}

// The slider rows: the page's GuiSlider (drag + click) moved -> apply the nearest notch and put the slider on it.
void GameRulesDialog::pollSliders()
{
	for ( std::size_t i = 0; i < mc2::rules::kRuleCount; ++i )
	{
		const mc2::rules::Rule& r = mc2::rules::kRules[i];
		if ( !ruleActive( r.key ) || !mc2::rules::isSlider( r ) ) continue;
		const long pos = getDefsSliderValue( sliderKey( i ) );
		const auto value = mc2::rules::activeSliderValue( r, pos, lastSlider[i] );
		if ( !value ) continue;
		focusRow = static_cast<int>( i );
		showFocus = barFocus = false;	// pointer use: no outline
		const long v = *value;
		if ( v != mc2::rules::getLong( working, r ) )
		{
			mc2::rules::setLong( working, r, v );
			soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
		}
		refreshRows();	// re-snaps the slider and the value text
	}
}

// Up/Down (and Tab) pick which slider Left/Right move.
void GameRulesDialog::moveFocus( int dir )
{
	const int n = static_cast<int>( mc2::rules::kRuleCount );
	for ( int k = 1; k <= n; ++k )
	{
		const int i = ( ( focusRow < 0 ? ( dir > 0 ? -1 : 0 ) : focusRow ) + dir * k % n + n ) % n;
		if ( mc2::rules::isSlider( mc2::rules::kRules[i] ) && ruleActive( mc2::rules::kRules[i].key ) ) { focusRow = i; return; }
	}
}

int GameRulesDialog::barShift() const { return fromOptions ? kBarShift : 0; }

// The bar stands where the first row stood (the rows are moved down by barShift), from the left column's edge to the mods column's.
bool GameRulesDialog::barRect( float& x, float& y, float& w, float& h, float& unit )
{
	float rx, ry, rw, rh, mx, my, mw, mh;
	if ( !fromOptions || !getDefsElementScreenRect( rowKey( "text", 0 ), rx, ry, rw, rh ) || rh <= 0 || !modsPanel.getDefsElementScreenRect( rowKey( "button", 0 ), mx, my, mw, mh ) ) return false;
	unit = rh / 32.0f;
	x = rx - 8 * rw / 290;	// match the outline and leave 36 page units on each side
	y = ry - kBarShift * unit;
	w = mx + mw + 5 * rw / 290 - x;
	h = kBarHeight * unit;
	return true;
}

// One state with the first page (CampaignOptions): on = the campaign's own rules, off = the player's mix comes back.
void GameRulesDialog::flipVanilla()
{
	if ( !options.vanillaEnabled() ) return;	// a running campaign that keeps extra 'Mechs: greyed, the help line says why
	options.toggleVanilla();
	barSeen = working;
	aiOpen = false;
	soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
	refreshRows();
}

void GameRulesDialog::update()
{
	if ( bDone ) return;
	menuBackground.update();
	if ( optionsOpen )
	{
		modsWheel.reset();
		const auto pressed = options.step();
		if ( pressed == CampaignOptions::Pressed::None ) return;
		soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
		if ( pressed == CampaignOptions::Pressed::Advanced ) { optionsOpen = false; aiHold = 8; refreshRows(); }
		else handleMessage( 0, pressed == CampaignOptions::Pressed::Start ? kLaunch : kBack );
		return;
	}
	if ( advancedOpen )
	{
		modsWheel.reset();
		// Modal: the panel (drawAdvanced) owns the pointer; the page behind neither highlights nor clicks. Esc closes the panel, not the dialog.
		userInput->mouseOn();
		userInput->setMouseCursor( mState_NORMAL );
		if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_PRESSED && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput ) advancedEscapeField = true;
		if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED )
		{
			if ( advancedEscapeField ) advancedEscapeField = false;	// the text field took this Escape; the panel stays
			else advancedOpen = false;
		}
		return;
	}
	userInput->mouseOn();
	userInput->setMouseCursor( mState_NORMAL );
	if ( aiHold > 0 && --aiHold == 0 ) refreshAi();
	const bool listWasOpen = aiOpen;	// before the page's buttons: the click that opens the list is no outside click
	LogisticsScreen::update();
	modsPanel.update();
	const auto mouse = ImGui::GetIO().MousePos;
	const int modTotal = static_cast<int>(addons().size() + kBuiltins);
	const int maxOff = modTotal - static_cast<int>(kModRows);
	if (maxOff > 0) {
		float x, y, w, h, lx, ly, lw, lh;
		int offset = modOffset;
		bool overList = false;
		if (modsTrack(x, y, w, h) && modsPanel.getDefsElementScreenRect(rowKey("text", 0), lx, ly, lw, lh)) {
			const float thumbH = std::max(w, h * kModRows / modTotal);
			if (userInput->getMouseLeftButtonState() != MC2_MOUSE_DOWN) modsDrag = false;
			else if (userInput->isLeftClick() && mouse.x >= x - w && mouse.x <= x + 2 * w && mouse.y >= y && mouse.y <= y + h) modsDrag = true;
			if (modsDrag) offset = static_cast<int>((mouse.y - y - thumbH * 0.5f) / (h - thumbH) * maxOff + 0.5f);
			if (mouse.x >= lx && mouse.x <= x + 2 * w && mouse.y >= y && mouse.y <= y + h) {
				overList = true;
				const float notches = UiDefs::wheelNotches(input::getMouseInfo()->wheel_notches_);
				offset += modsWheel.add(notches);
			}
		}
		if (!overList) modsWheel.reset();
		offset = std::clamp(offset, 0, maxOff);
		if (offset != modOffset) { modOffset = offset; refreshMods(); }
	} else {
		modsWheel.reset();
	}
	for (std::size_t row = 0; row < kModRows && row + modOffset < addons().size() + kBuiltins; ++row) {
		float x, y, w, h;
		if (modsPanel.getDefsElementScreenRect(rowKey("text", row), x, y, w, h) && mouse.x >= x && mouse.x <= x + 540 * w / 290 && mouse.y >= y && mouse.y <= y + h) {
			if (highlightedMod != static_cast<int>(row) + modOffset) modNotice.clear();   // the toggle confirm line lasts until the pointer moves on
			highlightedMod = static_cast<int>(row) + modOffset;
			modsLit = true;
			if (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0) showFocus = false;
			refreshMods();
		}
	}
    // The open level list is modal (player 12-06: the rows behind it lit up while a level was picked). A click anywhere but the list
    // and its header closes it; inside it the pointer highlights the hovered entry only, never a row the list covers.
    float lx = 0, ly = 0, lw = 0, lh = 0, bx = 0, by = 0, bw = 0, bh = 0;
    const bool listUp = aiOpen && listRect(lx, ly, lw, lh);
    const Area listArea{lx, ly, lw, lh};
    const bool inList = listUp && mc2::dropdown::overList(true, listArea, mouse.x, mouse.y);
    const bool onHeader = getDefsElementScreenRect(rowKey("button", kDifficultySlot), bx, by, bw, bh) && mc2::dropdown::contains(Area{bx, by, bw, bh}, mouse.x, mouse.y);
    if (listUp && mc2::dropdown::outsideClick(listWasOpen, listArea, onHeader, mouse.x, mouse.y) && userInput->isLeftClick()) { aiOpen = false; refreshAi(); }
    if (inList) { highlightedRow = static_cast<int>(kDifficultySlot); showFocus = modsLit = false; }
    for (std::size_t slot = 0; slot < kPageRows && !inList; ++slot) {
        const auto ri = ruleOfSlot(slot);
        float x, y, w, h;
        if ((ri >= mc2::rules::kRuleCount && slot != kAmmoSlot) || (ri < mc2::rules::kRuleCount && !ruleActive(mc2::rules::kRules[ri].key)) || !getDefsElementScreenRect(rowKey("text", slot), x, y, w, h)) continue;
        const Area band{x, y, 540 * w / 290, h};
        if (listUp && mc2::dropdown::covers(true, listArea, band)) continue;   // under the open list: no highlight, no help switch
        if (mc2::dropdown::contains(band, mouse.x, mouse.y)) { highlightedRow = static_cast<int>(slot); showFocus = modsLit = false; }
    }
    // The AI option under the pointer, if any: the help line describes that option instead of the row's current choice.
    hoverOption = -1;
    for (int b = 0; b < 3; ++b)
        if (getDefsElementScreenRect(aiKey(kAiKeys[b]), bx, by, bw, bh) && mc2::dropdown::contains(Area{bx, by, bw, bh}, mouse.x, mouse.y)) { hoverOption = b; highlightedRow = static_cast<int>(aiSlot()); showFocus = modsLit = false; }
    if (onHeader && mc2::rules::aiMode(working.ai) == mc2::rules::AiMode::TechBrain) { hoverOption = kHeaderOption; highlightedRow = static_cast<int>(kDifficultySlot); showFocus = modsLit = false; }
    for (long l = 0; inList && l < mc2::rules::kTechBrainLevels; ++l)
        if (getDefsElementScreenRect(aiKey(kAiKeys[3 + l]), bx, by, bw, bh) && mc2::dropdown::contains(Area{bx, by, bw, bh}, mouse.x, mouse.y)) hoverOption = 10 + static_cast<int>(l);
    if (showFocus && focusRow >= 0) highlightedRow = static_cast<int>(slotOfRule(static_cast<std::size_t>(focusRow)));
	// The VANILLA ONLY bar: lit under the pointer or by the keyboard (barFocus), a click flips it; a row changed on the list switched it off.
	if ( fromOptions && working != barSeen ) { barSeen = working; options.followRules(); }
	{
		float vx, vy, vw, vh, vu;
		const bool over = barRect( vx, vy, vw, vh, vu ) && mc2::dropdown::contains( Area{ vx, vy, vw, vh }, mouse.x, mouse.y );
		const auto delta = ImGui::GetIO().MouseDelta;
		if ( over && ( !showFocus || delta.x != 0 || delta.y != 0 || userInput->isLeftClick() ) )
		{
			barFocus = showFocus = modsLit = false;
			if ( !listWasOpen && userInput->isLeftClick() ) flipVanilla();
		}
		barLit = showFocus ? barFocus : over;
	}
    // One help line only: the row under the pointer or with the focus, with its name in front (rowHelp/refreshMods).
    const bool modHelp = modsLit && !showFocus;
    setDefsElementText("game.mcl_gamerules.text.description", modHelp ? modsPanel.help : rowHelp());
	pollSliders();
	if ( focusRow >= 0 )
	{
		const mc2::rules::Rule& fr = mc2::rules::kRules[focusRow];
		const int dir = gos_GetKeyStatus( KEY_LEFT ) == KEY_RELEASED ? -1 : ( gos_GetKeyStatus( KEY_RIGHT ) == KEY_RELEASED ? 1 : 0 );
		if ( dir || gos_GetKeyStatus( KEY_UP ) == KEY_RELEASED || gos_GetKeyStatus( KEY_DOWN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_TAB ) == KEY_RELEASED )
			showFocus = true;
		if ( dir )
		{
			long nv = mc2::rules::nudgeValue( fr, mc2::rules::getLong( working, fr ), dir );
			if ( fr.key == "AI" && nv == 1 && !mc2::brainpolicy::profileInstalled() ) nv = dir > 0 ? 2 : 0;   // Magic Enhanced needs its profile
			mc2::rules::setLong( working, fr, nv );
			soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
			refreshRows();
		}
		if ( fromOptions ) {}	// below: the bar is one more stop of the same ring
		else if ( gos_GetKeyStatus( KEY_UP ) == KEY_RELEASED ) moveFocus( -1 );
		else if ( gos_GetKeyStatus( KEY_DOWN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_TAB ) == KEY_RELEASED ) moveFocus( 1 );
	}
	const bool up = gos_GetKeyStatus( KEY_UP ) == KEY_RELEASED, down = gos_GetKeyStatus( KEY_DOWN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_TAB ) == KEY_RELEASED;
	if ( fromOptions && ( up || down ) )
	{
		// Up and Down (Tab) walk the bar and then the sliders in a ring, as the first page walks its rows; the pad sends the same keys.
		const int before = focusRow;
		if ( barFocus ) { barFocus = false; focusRow = -1; moveFocus( up ? -1 : 1 ); }
		else if ( focusRow < 0 ) barFocus = true;
		else { moveFocus( up ? -1 : 1 ); if ( up ? focusRow >= before : focusRow <= before ) { barFocus = true; focusRow = -1; } }
		showFocus = true;
		barLit = barFocus;
	}
	if ( barFocus && showFocus && ( gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_SPACE ) == KEY_RELEASED ) ) flipVanilla();
	else if ( gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED ) handleMessage( 0, kLaunch );
	else if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED ) { if ( aiOpen ) { aiOpen = false; refreshAi(); } else handleMessage( 0, kBack ); }
}

void GameRulesDialog::render()
{
	MainMenu::renderPlanetBackground(menuBackground);
	gos_SetHudScaleExempt( true );
	GUI_RECT rect = { 0, 0, Environment.screenWidth, Environment.screenHeight };
	drawRect( rect, 0xaf000000 );
	if ( optionsOpen )
	{
		options.draw();
		gos_SetHudScaleExempt( false );
		return;
	}
	// BACK, PRESET and START in the colours of the first page: the two blue, START orange.
	setDefsElementTextColor( "game.mcl_gamerules.button.back", kActiveValueColor );
	setDefsElementTextColor( "game.mcl_gamerules.button.preset", kActiveValueColor );
	setDefsElementTextColor( "game.mcl_gamerules.button.accept", kActiveValueColor );
	LogisticsScreen::render( 0, 0 );
	// Default mark (orange tick above the groove) and the keyboard focus outline, per slider row.
	for ( std::size_t i = 0; i < mc2::rules::kRuleCount; ++i )
	{
		const mc2::rules::Rule& r = mc2::rules::kRules[i];
		float x, y, w, h;
		if ( !mc2::rules::isSlider( r ) || !ruleActive( r.key ) || !getDefsElementScreenRect( sliderKey( i ), x, y, w, h ) ) continue;
		const float thumbW = h * 0.55f > 8.0f ? h * 0.55f : 8.0f;
		const float frac = static_cast<float>( mc2::rules::sliderFromValue( r, mc2::rules::getLong( mc2::rules::GameRules{}, r ) ) ) / mc2::rules::kSliderRes;
		const float tickW = h * 0.12f > 2.0f ? h * 0.12f : 2.0f;
		drawDefsRect( x + frac * ( w - thumbW ) + ( thumbW - tickW ) * 0.5f, y - h * 0.22f, tickW, h * 0.3f, 0xffc66600, true );
		if ( showFocus && static_cast<int>( i ) == focusRow ) drawDefsRect( x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 0xff5C96C2, false );
	}
	// Selected AI box: a tinted fill and outline over the button; the difficulty header always carries the drop-down arrow, and the open
	// list one outline around its entries, drawn here so both sit above the page.
	{
		const mc2::rules::AiMode mode = mc2::rules::aiMode( working.ai );
		const char* const names[] = { "ai_stock", "ai_magic", "ai_tech" };
		float x, y, w, h;
		const int sel = static_cast<int>( mode );
		if ( getDefsElementScreenRect( aiKey( names[sel] ), x, y, w, h ) ) { drawDefsRect( x, y, w, h, 0x405C96C2, true ); drawDefsRect( x, y, w, h, 0xffc66600, false ); }
		if ( mode == mc2::rules::AiMode::TechBrain && getDefsElementScreenRect( rowKey( "button", kDifficultySlot ), x, y, w, h ) )
		{
			const float aw = h * 0.40f, ah = h * 0.06f, cx = x + w - h * 0.45f, cy = y + h * 0.42f;
			for ( int k = 0; k < 5; ++k ) drawDefsRect( cx - aw * 0.5f * ( 1.0f - k * 0.2f ), cy + k * ah, aw * ( 1.0f - k * 0.2f ), ah, 0xffffffff, true );
		}
		if ( aiOpen && listRect( x, y, w, h ) ) drawDefsRect( x, y, w, h, kActiveColor, false );
	}
    float hx = 0, hy = 0, hw = 0, hh = 0;
    // One frame on the page: in the mods column while the pointer was there last, else in the rules column.
	if ( float vx, vy, vw, vh, vu; barRect( vx, vy, vw, vh, vu ) ) options.drawVanilla( vx, vy, vw, vh, vu, barLit, barFocus && showFocus );
    if (!barLit && highlightedRow >= 0 && highlightedRow < static_cast<int>(kPageRows) && (!modsLit || showFocus) && getDefsElementScreenRect(rowKey("text", static_cast<std::size_t>(highlightedRow)), hx, hy, hw, hh))
        mc2::chrome::corners({hx - 8 * hw / 290, hy, 553 * hw / 290, hh});
	gos_SetHudScaleExempt( false );
	modsPanel.render(0, 0);
	drawAdvanced();
    if (!barLit && modsLit && !showFocus && highlightedMod >= modOffset && highlightedMod < modOffset + static_cast<int>(kModRows) && modsPanel.getDefsElementScreenRect(rowKey("text", highlightedMod - modOffset), hx, hy, hw, hh))
        mc2::chrome::corners({hx - 8 * hw / 290, hy, 553 * hw / 290, hh});
	float x, y, w, h;
	if (const int total = static_cast<int>(addons().size() + kBuiltins); total > static_cast<int>(kModRows) && modsTrack(x, y, w, h)) {
		const float thumbH = std::max(w, h * kModRows / total);
		const float thumbY = y + (h - thumbH) * modOffset / (total - static_cast<int>(kModRows));
		mc2::chrome::scroll({x, y, w, h}, {x + 2, thumbY + 2, w - 4, thumbH - 4}, {false, modsDrag});
	}
}

// The mods list's scroll track: beside the value column, spanning exactly its kModRows rows (owner 12-03: the old bar overhung them).
bool GameRulesDialog::modsTrack(float& x, float& y, float& w, float& h)
{
	float bx, by, bw, bh, lx, ly, lw, lh;
	if (!modsPanel.getDefsElementScreenRect(rowKey("button", 0), bx, by, bw, bh) ||
		!modsPanel.getDefsElementScreenRect(rowKey("button", kModRows - 1), lx, ly, lw, lh))
		return false;
	w = bh * 0.35f;
	x = bx + bw + bh * 0.2f;
	y = by;
	h = ly + lh - by;
	return true;
}

// ---- The Advanced panel -------------------------------------------------------------------------------------------------------------------
// WHAT: one slider per mc2::rules::kAdvancedRules entry (grouped, each with its stock value and a help line), Reset to stock, and Save / Load
// ruleset against <user data>/rulesets/<name>.cfg (the format of docs/game-rulesets.md, also a valid mod game_rules.cfg).
// WHY: a modal ImGui window over the page, so it adds no hit-testing boxes to the defs page; the page behind is idle while it is up.
namespace {
// The stock tick stands on the centre of the game slider's grip at that value (grip and end caps as mcui::slider lays them out).
float stockTick( float left, float right, float t, long )
{
	const float h = ImGui::GetFrameHeight(), grip = std::max( ImGui::GetStyle().GrabMinSize, h * 0.6f ), cap = mc2::chrome::sliderEnd( h );
	return left + cap + grip * 0.5f + std::clamp( t, 0.0f, 1.0f ) * std::max( 1.0f, right - left - 2.0f * cap - grip );
}
// An integer slider drawn by the game's art.
bool sliderInt( const char* id, int* v, int lo, int hi )
{
	float f = static_cast<float>( *v );
	if ( !mcui::slider( id, &f, static_cast<float>( lo ), static_cast<float>( hi ) ) ) return false;
	const int n = static_cast<int>( std::lround( f ) );
	if ( n == *v ) return false;
	*v = n;
	return true;
}
// The value beside such a slider: click it and type.
bool numberInt( const char* id, int* v, int lo, int hi, const std::string& shown, float w )
{
	float f = static_cast<float>( *v );
	if ( !mcui::number( id, &f, static_cast<float>( lo ), static_cast<float>( hi ), shown.c_str(), w ) ) return false;
	*v = static_cast<int>( std::lround( f ) );
	return true;
}
std::filesystem::path rulesetFolder() { return std::filesystem::path( mc2::net::userFile( "rulesets" ) ); }
std::string cleanName( std::string_view raw )
{
	std::string out;
	for ( const char c : raw )
		if ( std::isalnum( static_cast<unsigned char>( c ) ) || c == '-' || c == '_' || c == ' ' ) out += c;
	return out;
}
}  // namespace

void GameRulesDialog::openAdvancedSample()
{
	openAdvanced();
	std::vector<std::string> changed, problems;
	mc2::rules::applyModRulesText( working, "RangeLaserShort = 70\nRangeLaserMedium = 140\nRangeLaserLong = 260\nRangePPCLong = 300\nRangeLRMMedium = 200\nRangeAutocannonShort = 40\n"
		"RangeFlamerShort = 25\nDamageScale = 150\nHeatGeneration = 60\nHeatDissipation = 200\nBvExcess = 80\n", changed, problems );
	advancedTabWanted = 1;
}

// The gamesys.fit [WeaponRanges] windows in effect (the default the range rows compare against). The first Short/Medium/Long entries, as
// Mission::init reads them; the compiled-in 60/120/180 stands when the file cannot be read.
// WHY the mod check: a selected mod that ships its own gamesys.fit (MAGIC GAMESYS TWEAKS: 80/160/250) replaces the stock windows for the
// campaign, so the rows show and compare against the mod's numbers and name the mod, not "MC2 Default" (owner 2026-12-09).
namespace {
std::optional<mc2::rules::StockBands> readModBands( const std::filesystem::path& file )
{
	mc2::rules::StockBands s;
	std::ifstream in( file ); // data-path-seam: explicit path to a selected mod's gamesys.fit, read as a loose file // path-audit: loose-only
	if ( !in ) return std::nullopt;
	std::string line;
	bool inBlock = false, any = false;
	static const char* const kIds[mc2::rules::kRangeBands] = { "Short", "Medium", "Long" };
	while ( std::getline( in, line ) )
	{
		if ( !line.empty() && line.front() == '[' ) { if ( inBlock ) break; inBlock = line.rfind( "[WeaponRanges]", 0 ) == 0; continue; }
		if ( !inBlock ) continue;
		for ( int b = 0; b < mc2::rules::kRangeBands; ++b )
		{
			const auto at = line.find( std::string( kIds[b] ) + " =" );
			if ( at == std::string::npos || line.find( "f[2]" ) == std::string::npos ) continue;
			float lo = 0.0f, hi = 0.0f;
			if ( std::sscanf( line.c_str() + at + std::strlen( kIds[b] ) + 2, " %f , %f", &lo, &hi ) == 2 ) { s.lo[b] = lo; s.hi[b] = hi; any = true; }
		}
	}
	if ( !any ) return std::nullopt;
	return s;
}

mc2::rules::StockBands readStockBands( const mc2::rules::GameRules& g, std::string& source )
{
	mc2::rules::StockBands s;
	source = "MC2 Default";
	for ( std::size_t i = addons().size(); i-- > 0; )   // the last selected mod wins, as in the mount order
	{
		if ( !modOn( g, addons()[i].id ) ) continue;
		if ( const auto m = readModBands( std::filesystem::path( "mods" ) / addons()[i].id / "data" / "missions" / "gamesys.fit" ) )
		{
			std::string name = modName( i + kBuiltins );
			for ( auto& ch : name ) ch = static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) );
			bool up = true;
			for ( auto& ch : name ) { if ( up && std::isalpha( static_cast<unsigned char>( ch ) ) ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) ); up = ch == ' '; }
			source = name;
			return *m;
		}
	}
	FullPathFileName path;
	path.init( missionPath, "gamesys", ".fit" );
	FitIniFile file;
	if ( file.open( path ) != NO_ERR || file.seekBlock( "WeaponRanges" ) != NO_ERR ) return s;
	static const char* const kIds[mc2::rules::kRangeBands] = { "Short", "Medium", "Long" };
	for ( int b = 0; b < mc2::rules::kRangeBands; ++b )
	{
		float span[2] = {};
		if ( file.readIdFloatArray( kIds[b], span, 2 ) == NO_ERR ) { s.lo[b] = span[0]; s.hi[b] = span[1]; }
	}
	return s;
}
}  // namespace

// The window wears the look of the Mods window and the other new pages: the UI's own font (never under 15 px), black field, amber frame, no system title bar.
void GameRulesDialog::drawAdvanced()
{
	if ( !advancedOpen || !ImGui::GetCurrentContext() ) return;
	const auto* viewport = ImGui::GetMainViewport();
	const float s = std::max( 0.3f, viewport->WorkSize.y / 1080.0f );
	ImFont* const font = static_cast<ImFont*>( GuiRuntime::FindUiFont( "agency", std::max( 19, static_cast<int>( std::lround( 20.0f * s ) ) ) ) );
	const ImVec4 amber( 1.f, 0.54f, 0.f, 1.f ), amberDim( 1.f, 0.54f, 0.f, 0.45f ), field( 0.055f, 0.08f, 0.13f, 1.f ), hover( 0.24f, 0.13f, 0.f, 1.f ), press( 0.34f, 0.18f, 0.f, 1.f );
	ImGui::PushStyleColor( ImGuiCol_WindowBg, ImVec4( 0.f, 0.f, 0.f, 1.f ) );
	ImGui::PushStyleColor( ImGuiCol_Text, amber );
	ImGui::PushStyleColor( ImGuiCol_TextDisabled, ImVec4( 1.f, 0.54f, 0.f, 0.76f ) );
	const ImVec4 clear( 0.f, 0.f, 0.f, 0.f );   // the MC2 art of PlayerChrome (mcui::) is the frame of every control
	ImGui::PushStyleColor( ImGuiCol_FrameBg, clear );
	ImGui::PushStyleColor( ImGuiCol_Border, amber );
	ImGui::PushStyleColor( ImGuiCol_Button, clear );
	ImGui::PushStyleColor( ImGuiCol_ButtonHovered, clear );
	ImGui::PushStyleColor( ImGuiCol_ButtonActive, clear );
	ImGui::PushStyleColor( ImGuiCol_FrameBgHovered, clear );
	ImGui::PushStyleColor( ImGuiCol_FrameBgActive, clear );
	ImGui::PushStyleColor( ImGuiCol_Header, hover );
	ImGui::PushStyleColor( ImGuiCol_HeaderHovered, press );
	ImGui::PushStyleColor( ImGuiCol_Tab, field );
	ImGui::PushStyleColor( ImGuiCol_TabHovered, hover );
	ImGui::PushStyleColor( ImGuiCol_TabSelected, press );
	ImGui::PushStyleColor( ImGuiCol_SliderGrab, clear );
	ImGui::PushStyleColor( ImGuiCol_SliderGrabActive, clear );
	ImGui::PushStyleColor( ImGuiCol_Separator, amberDim );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );   // the steel frame is drawn by PlayerChrome
	ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 8.0f * s, 5.0f * s ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 18.0f * s, 14.0f * s ) );
	if ( font ) ImGui::PushFont( font );
	drawAdvancedBody( s );
	if ( font ) ImGui::PopFont();
	ImGui::PopStyleVar( 3 );
	ImGui::PopStyleColor( 18 );
}

static std::string_view advancedHelp;
void GameRulesDialog::drawAdvancedBody( float s )
{
	namespace rules = mc2::rules;
	const auto* viewport = ImGui::GetMainViewport();
	// Everything is sized in font heights, because the UI already scales its font with the display: a second window font scale made the panel
	// twice as tall as the screen at 4096x2160.
	const float em = ImGui::GetFontSize();
	float labelW = 0.0f;
	for ( std::size_t i = 0; i < rules::kAdvancedCount; ++i ) labelW = std::max( labelW, ImGui::CalcTextSize( std::string( rules::kAdvancedInfo[i].label ).c_str() ).x );
	labelW += 2.5f * em;
	const float sliderW = 14.0f * em;
	float panelW = std::max( labelW + sliderW + 16.0f * em, 78.0f * em );   // the Weapon ranges table is 11 + 3 x 21 em wide
	panelW = std::min( panelW, viewport->WorkSize.x * 0.95f );
	if ( !stockLoaded ) { stockBands = readStockBands( working, stockSource ); stockLoaded = true; }
	// A dimmed screen behind the panel, so the page's own text does not read through it.
	ImGui::GetBackgroundDrawList()->AddRectFilled( viewport->WorkPos, ImVec2( viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y ), IM_COL32( 0, 0, 0, 215 ) );
	ImGui::SetNextWindowPos( ImVec2( viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f ), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
	ImGui::SetNextWindowSizeConstraints( ImVec2( panelW, 0.0f ), ImVec2( panelW, viewport->WorkSize.y * 0.96f ) );
	ImGui::SetNextWindowBgAlpha( 1.0f );
	ImGui::Begin( "##gamerules_advanced", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize );
	{
		const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
		mc2::chrome::panel( { wp.x, wp.y, ws.x, ws.y }, ImGui::GetWindowDrawList() );
		ImFont* const bold = static_cast<ImFont*>( GuiRuntime::FindUiFont( "agency_bold", std::max( 24, static_cast<int>( std::lround( 40.0f * s ) ) ) ) );
		if ( bold ) ImGui::PushFont( bold );
		ImGui::TextUnformatted( "ADVANCED RULES" );
		if ( bold ) ImGui::PopFont();
	}
	advancedHelp = {};   // the rule under the mouse (or the keyboard) explains itself in the one help line below the list
	// Two steel tab buttons; the chosen one is amber.
	static int tab = 0;
	if ( advancedTabWanted >= 0 ) tab = advancedTabWanted;
	advancedTabWanted = -1;
	if ( mcui::button( "Combat and battle value", ImVec2( 0.0f, 0.0f ), tab == 0 ) ) tab = 0;
	ImGui::SameLine();
	if ( mcui::button( "Weapon ranges", ImVec2( 0.0f, 0.0f ), tab == 1 ) ) tab = 1;
	const rules::GameRules stock;
	// The rule list scrolls inside its own child; the Reset / Save / BACK rows below it stay on screen (sized from the last frame's heights).
	static float listH = 1.0e4f, footH = 0.0f, wholeH = 0.0f;   // wholeH: the last rule that fits whole (from the last frame)
	const float maxList = std::max( 4.0f * em, viewport->WorkSize.y * 0.96f - ImGui::GetCursorPosY() - ( footH > 0.0f ? footH : 9.0f * em ) - ImGui::GetStyle().WindowPadding.y - ImGui::GetStyle().ItemSpacing.y );
	ImGui::BeginChild( "##advanced_list", ImVec2( 0.0f, listH <= maxList ? listH : wholeH > 0.0f ? wholeH : maxList ), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar );
	wholeH = 0.0f;
	if ( tab == 0 )
	{
	// One line per rule in two columns: BATTLE VALUE stands beside the rules that change the fight; a narrow window puts them under each other.
	const float gap = ImGui::GetStyle().ItemSpacing.x, valueW = ImGui::CalcTextSize( "200%" ).x + 14.0f, rowW = labelW + sliderW + gap + valueW + gap + ImGui::CalcTextSize( "stock 100%" ).x;
	const bool twoColumns = ImGui::GetContentRegionAvail().x >= 2.0f * rowW + 2.0f * em;
	const ImVec2 top = ImGui::GetCursorPos();
	float bottom = top.y;
	for ( int column = 0; column < ( twoColumns ? 2 : 1 ); ++column )
	{
	ImGui::SetCursorPos( ImVec2( top.x + ( column ? rowW + 2.0f * em : 0.0f ), top.y ) );
	ImGui::BeginGroup();
	std::string_view group;
	for ( std::size_t i = 0; i < rules::kAdvancedCount; ++i )
	{
		const rules::Rule& r = rules::kAdvancedRules[i];
		const rules::AdvancedInfo& info = rules::kAdvancedInfo[i];
		if ( twoColumns && ( info.group == "BATTLE VALUE" ) != ( column == 1 ) ) continue;
		if ( info.group != group )
		{
			group = info.group;
			ImGui::Dummy( ImVec2( 0.0f, 0.4f * em ) );
			ImGui::TextColored( ImVec4( 0.78f, 0.40f, 0.0f, 1.0f ), "%s", std::string( group ).c_str() );
		}
		int v = static_cast<int>( rules::getLong( working, r ) );
		const long s = rules::getLong( stock, r );
		ImGui::PushID( static_cast<int>( i ) );
		const ImVec2 row = ImGui::GetCursorScreenPos();
		if ( ( ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) && ImGui::IsMouseHoveringRect( row, ImVec2( row.x + rowW, row.y + ImGui::GetFrameHeightWithSpacing() ) ) ) || ( advancedHelp.empty() && mcui::keyboardOn( "##v" ) ) )
			advancedHelp = info.help;
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted( info.label.data(), info.label.data() + info.label.size() );
		ImGui::SameLine( labelW );
		ImGui::SetNextItemWidth( sliderW );
		if ( sliderInt( "##v", &v, static_cast<int>( r.lo ), static_cast<int>( r.hi ) ) ) rules::setLong( working, r, v );
		if ( v != s )
		{	// A changed rule shows a small tick at its stock value.
			const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
			const float t = ( static_cast<float>( s ) - static_cast<float>( r.lo ) ) / static_cast<float>( r.hi - r.lo );
			const float x = stockTick( lo.x, hi.x, t, r.hi - r.lo );
			ImGui::GetWindowDrawList()->AddLine( ImVec2( x, lo.y + 0.62f * ( hi.y - lo.y ) ), ImVec2( x, lo.y + 0.85f * ( hi.y - lo.y ) ), IM_COL32( 150, 162, 176, 255 ), 2.0f );
		}
		const std::string value = std::to_string( v ) + "%";
		ImGui::SameLine( labelW + sliderW + gap );	// the number stands beside the slider: a handle never covers it
		if ( numberInt( "##n", &v, static_cast<int>( r.lo ), static_cast<int>( r.hi ), value, valueW ) ) rules::setLong( working, r, v );
		if ( v != s )
		{	// only a changed rule names its stock value
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled( "stock %ld%%", s );
		}
		if ( ImGui::GetCursorPosY() <= maxList ) wholeH = std::max( wholeH, ImGui::GetCursorPosY() );
		ImGui::PopID();
	}
	ImGui::EndGroup();
	bottom = std::max( bottom, ImGui::GetCursorPosY() );
	}
	ImGui::SetCursorPosY( bottom );
	ImGui::Dummy( ImVec2( 0.0f, 0.0f ) );
	}
	else
		drawRanges( em );
	{	// The list's own bar is off (it stood outside the frame): the game's track runs inside the right rail, the wheel still scrolls.
		const float range = ImGui::GetScrollMaxY();
		listH = ImGui::GetCursorPosY();   // the content's own height, so the page is no taller than its rules
		if ( range > 0.0f )
		{
			const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
			const float w = std::max( 8.0f, em * 0.7f );
			const mc2::chrome::Box track{ wp.x + ws.x - w, wp.y + 2.0f, w, ws.y - 4.0f };
			const float thumbH = std::max( w, track.h * ws.y / ( ws.y + range ) ), thumbY = track.y + ( track.h - thumbH ) * ImGui::GetScrollY() / range;
			const bool over = ImGui::IsMouseHoveringRect( ImVec2( track.x - 4.0f, track.y ), ImVec2( track.x + w + 4.0f, track.y + track.h ) );
			static bool dragging = false;
			if ( ImGui::IsMouseClicked( 0 ) && over ) dragging = true;
			if ( !ImGui::IsMouseDown( 0 ) ) dragging = false;
			if ( dragging ) ImGui::SetScrollY( std::clamp( ( ImGui::GetMousePos().y - track.y - thumbH * 0.5f ) / ( track.h - thumbH ), 0.0f, 1.0f ) * range );
			mc2::chrome::scroll( track, { track.x + 2.0f, thumbY + 2.0f, w - 4.0f, thumbH - 4.0f }, { over, dragging }, ImGui::GetWindowDrawList() );
		}
	}
	ImGui::EndChild();
	const float footStartY = ImGui::GetCursorPosY();
	{	// Two lines are always kept, so nothing moves while the text changes.
		const float y = ImGui::GetCursorPosY() + 0.4f * em;
		ImGui::SetCursorPosY( y );
		const std::string text( !advancedHelp.empty() ? std::string( advancedHelp ) : !advancedNotice.empty() ? std::string( advancedNotice ) :
			tab == 0 ? std::string( "Point at a rule to read what it does. Single player only." ) : "Longest reach in meters; the headings name the stock value (" + stockSource + "). Drag a slider or type a number. Single player only." );
		ImGui::PushTextWrapPos();
		ImGui::TextDisabled( "%s", text.c_str() );
		ImGui::PopTextWrapPos();
		ImGui::SetCursorPosY( y + 2.0f * ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y );
		ImGui::Dummy( ImVec2( 0.0f, 0.0f ) );
	}
	ImGui::Separator();
	if ( mcui::button( "BACK  (ESC)", ImVec2( 220.0f * s, 0.0f ) ) ) advancedOpen = false;
	ImGui::SameLine( 0.0f, 2.0f * em );
	if ( mcui::button( "Reset to stock", ImVec2( 0.0f, 0.0f ) ) ) { rules::resetAdvanced( working ); advancedNotice = "Advanced rules reset to stock."; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth( 14.0f * em );
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		mc2::chrome::edit( { at.x, at.y, ImGui::CalcItemWidth(), ImGui::GetFrameHeight() }, {}, ImGui::GetWindowDrawList() );
	}
	ImGui::InputText( "##name", rulesetName, sizeof( rulesetName ) );
	ImGui::SameLine();
	if ( mcui::button( "Save ruleset...", ImVec2( 0.0f, 0.0f ) ) )
	{
		const std::string name = cleanName( rulesetName );
		if ( name != rulesetName ) advancedNotice = "Use only letters, digits, spaces, hyphens and underscores.";
		else if ( name.empty() ) advancedNotice = "Type a file name first.";
		else
		{
			std::error_code ec;
			std::filesystem::create_directories( rulesetFolder(), ec );
			const auto path = rulesetFolder() / ( name + ".cfg" );
			const char* failed = mc2::io::writeRulesetFile( path, rules::rulesetText( working ) );
			advancedNotice = !failed ? "Saved " + path.string() : "Could not write " + path.string() + " (" + failed + "); the old file is untouched";
		}
	}
	std::error_code ec;
	int shown = 0;
	for ( const auto& entry : std::filesystem::directory_iterator( rulesetFolder(), ec ) )
	{
		if ( ec || entry.path().extension() != ".cfg" ) continue;
		const std::string name = entry.path().stem().string();
		if ( !shown++ ) { ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted( "Load:" ); }
		ImGui::SameLine();
		if ( ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize( name.c_str() ).x + 2.0f * ImGui::GetStyle().FramePadding.x ) ImGui::NewLine();
		if ( mcui::button( name.c_str(), ImVec2( 0.0f, 0.0f ) ) )
		{
			std::ifstream in( entry.path(), std::ios::binary ); // data-path-seam: the player's own saved ruleset in the user data folder // path-audit: loose-only
			std::stringstream text;
			text << in.rdbuf();
			std::error_code readError;
			if ( !in || text.bad() || text.view().size() != entry.file_size( readError ) || readError )
			{
				advancedNotice = "Could not read " + entry.path().filename().string();
				continue;
			}
			rules::GameRules loaded{};
			std::vector<std::string> changed, problems;
			rules::applyModRulesText( loaded, text.str(), changed, problems );
			const std::string keepMods = working.mods;
			working = loaded;
			working.mods = keepMods;
			refreshRows();
			advancedNotice = "Loaded " + entry.path().filename().string() + ": " + std::to_string( changed.size() ) + " rules" + ( problems.empty() ? "" : ", " + std::to_string( problems.size() ) + " bad line(s) skipped" );
		}
	}
	footH = ImGui::GetCursorPosY() - footStartY;
	ImGui::End();
}

// The WEAPON RANGES page: per weapon class the maximum reach of the Short, Medium and Long band, in meters (the unit the mech lab shows).
// A value at the game data's own number reads "MC2 Default (N m)"; one the player moved reads "N m (stock M)" and marks its row.
// Short < Medium < Long always: a slider stops one step short of its neighbour.
void GameRulesDialog::drawRanges( float em )
{
	namespace rules = mc2::rules;
	const ImVec4 orange( 0.78f, 0.40f, 0.0f, 1.0f );
	const ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;
	if ( !ImGui::BeginTable( "##weapon_ranges", 4, flags ) ) return;
	// The value text sits right of the slider so the grab handle never covers it. On a narrow page the sliders shrink, then go: the numbers stay.
	const float numberW = ImGui::CalcTextSize( "0000 m" ).x + 14.0f, gap = ImGui::GetStyle().ItemSpacing.x;
	const float space = ImGui::GetContentRegionAvail().x - 8.0f * ImGui::GetStyle().CellPadding.x;
	const bool roomy = space >= 53.5f * em;
	float nameW = 10.0f * em, sliderW = 7.0f * em, textW = 6.5f * em;
	if ( !roomy )
	{
		nameW = 0.0f;
		for ( const auto& label : rules::kRangeClassLabels ) nameW = std::max( nameW, ImGui::CalcTextSize( std::string( label ).c_str() ).x + 0.5f * em );
		textW = numberW + gap;
		sliderW = std::max( 0.0f, ( space - nameW ) / rules::kRangeBands - textW - em );
	}
	const bool sliders = sliderW >= 3.0f * em;
	if ( !sliders ) sliderW = 0.0f;
	ImGui::TableSetupColumn( "WEAPON", ImGuiTableColumnFlags_WidthFixed, nameW );
	for ( int b = 0; b < rules::kRangeBands; ++b )   // the default is named once, in the header: the cells carry only the number
		ImGui::TableSetupColumn( ( std::string( rules::kRangeBandLabels[b] ) + " (" + std::to_string( static_cast<long>( stockBands.hi[b] + 0.5f ) ) + " m)" ).c_str(), ImGuiTableColumnFlags_WidthFixed, sliderW + textW + em );
	ImGui::PushStyleColor( ImGuiCol_TableHeaderBg, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
	ImGui::TableHeadersRow();
	ImGui::PopStyleColor();
	static const long kSliderMax[rules::kRangeBands] = { 300, 450, rules::kRangeMax };
	for ( int c = 0; c < rules::kRangeClassCount; ++c )
	{
		ImGui::TableNextRow();
		ImGui::PushID( c );
		const bool changed = !rules::rangeClassIsStock( working.weaponRange, c );
		const rules::ClassReach reach = rules::resolveClassReach( working.weaponRange, c, stockBands );
		ImGui::TableSetColumnIndex( 0 );
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored( changed ? orange : ImGui::GetStyle().Colors[ImGuiCol_Text], "%s", std::string( rules::kRangeClassLabels[c] ).c_str() );
		if ( ImGui::IsItemHovered() ) advancedHelp = rules::kRangeClassHelp[c];
		for ( int b = 0; b < rules::kRangeBands; ++b )
		{
			ImGui::TableSetColumnIndex( 1 + b );
			const std::size_t slot = static_cast<std::size_t>( rules::rangeSlot( c, b ) );
			const bool atStock = working.weaponRange[slot] == 0;
			const long stockHi = static_cast<long>( stockBands.hi[b] + 0.5f );
			int v = static_cast<int>( reach.hi[b] + 0.5f );
			// A value the Short < Medium < Long rule moved off what is stored is not the game's own number, whatever the slot says.
			const long wanted = atStock ? stockHi : working.weaponRange[slot];
			const bool forced = v != wanted;
			std::string label;
			label = std::to_string( v ) + " m";
			ImGui::PushID( b );
			if ( sliders ) ImGui::SetNextItemWidth( sliderW );
			if ( sliders && sliderInt( "##r", &v, static_cast<int>( rules::kRangeMin ), static_cast<int>( kSliderMax[b] ) ) )
				working.weaponRange[slot] = rules::editedRangeValue( v, b, reach.hi, stockBands.hi[b] );
			if ( sliders && v != stockHi )
			{	// A tick at the stock value, as on the percent knobs.
				const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
				const float t = ( static_cast<float>( stockHi ) - static_cast<float>( rules::kRangeMin ) ) / static_cast<float>( kSliderMax[b] - rules::kRangeMin );
				const float x = stockTick( lo.x, hi.x, t, kSliderMax[b] - rules::kRangeMin );
				ImGui::GetWindowDrawList()->AddLine( ImVec2( x, lo.y + 0.62f * ( hi.y - lo.y ) ), ImVec2( x, lo.y + 0.85f * ( hi.y - lo.y ) ), IM_COL32( 150, 162, 176, 255 ), 2.0f );
			}
			if ( sliders ) ImGui::SameLine();
			if ( numberInt( "##n", &v, static_cast<int>( rules::kRangeMin ), static_cast<int>( kSliderMax[b] ), label, numberW ) )
				working.weaponRange[slot] = rules::editedRangeValue( v, b, reach.hi, stockBands.hi[b] );
			if ( forced && roomy ) { ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextColored( orange, "raised" ); }
			ImGui::PopID();
		}
		ImGui::PopID();
	}
	ImGui::EndTable();
}
