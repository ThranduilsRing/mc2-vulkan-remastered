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

// "PilotSkillWeight" -> "PILOT SKILL WEIGHT", "CBillMultiplier" -> "C BILL MULTIPLIER".
std::string labelFor( std::string_view key )
{
	if ( key == "AI" ) return "AI BEHAVIOUR";	// its other half is the AI DIFFICULTY row below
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
	if (a.id == kCompatCore) return "MCO/MC2X MECHS";
	if (a.id == "mc2x-compat") return "MC2X MECHS AND MODELS";   // fallback rows when compat-core is not installed
	if (a.id == "mco-compat") return "MCO MECHS AND MODELS";
	if (a.id == "core_unlocks") return "RARE WEAPONS";
	if (a.id == "sample_equipment") return "HOT MEDIUM LASER";
	if (a.id == "sample_new_variant") return "ATLAS SAMPLER";
	if (a.id == "sample_variant") return "ATLAS LASERBOAT";
	if (a.id == "magic-ballistic-weapons") return "MAGIC BALLISTIC WEAPONS (REBALANCE)";
	if (a.id == "magic-gamesys-tweaks") return "MAGIC GAMESYS TWEAKS (REBALANCE)";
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
	if (a.id == "magic-ballistic-weapons") return "Changes stock weapon sizes and stats and adds or restores parts (Mk II ECM, advanced sensors). OFF = stock MechCommander 2 weapons and parts.";
	if (a.id == "magic-gamesys-tweaks") return "Retunes weapon ranges, sensors and AI pilot skills. OFF = stock MechCommander 2 values.";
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
struct Area { float x, y, w, h; };
constexpr unsigned int kActiveColor = 0xffc66600, kGreyColor = 0xff6b6b6b, kActiveValueColor = 0xff5C96C2;
std::string modsTitle = "MODS";
UiDefs::WheelRows modsWheel;
std::string campaignBase;   // the running campaign's own compat base: the other compat row is locked off
bool campaignOtherGame = false;   // an MC1 or MW4 campaign: the MC2 mech packs stay off, except those the running one has
std::set<std::string> campaignKept;
bool lockedBase(std::size_t i) { return i >= kBuiltins && ((!campaignBase.empty() && mc2::mods::compatBase(modId(i)) && modId(i) != campaignBase) || (campaignOtherGame && mc2::choices::mc2MechPack(modId(i)) && !campaignKept.contains(modId(i)))); }
// The packs the mechs and vehicles of the running campaign's company come from (begin). Such a pack cannot be switched off: a reload without it drops them.
std::set<std::string> ownedPacks;
bool lockedOwned(std::size_t i, std::string_view mods) {
	return i >= kBuiltins && mc2::mods::selected(mods, modId(i)) && std::ranges::any_of(ownedPacks, [&](const auto& pack) { return mc2::inventory_restore::samePack(pack, modId(i)); });
}
}  // namespace

GameRulesDialog::GameRulesDialog() = default;
GameRulesDialog::~GameRulesDialog() = default;

bool GameRulesDialog::init()
{
	if ( s_instance ) return true;
	for ( std::size_t i = 0; i < mc2::rules::kRuleCount; ++i )
		if ( mc2::rules::kRules[i].key != "PurchaseVehicles" && slotOfRule( i ) == kRows )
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
	// As the ADVANCED list of the campaign options screen this page has BACK, one RESET and the BattleTech preset; that screen has the START button.
	setDefsElementVisible( "game.mcl_gamerules.button.accept", !fromOptions );
	setDefsElementDisabled( "game.mcl_gamerules.button.accept", fromOptions );
	modsPanel.setDefsElementVisible( "game.mcl_gamerules.button.defaults", !fromOptions );
	modsPanel.setDefsElementDisabled( "game.mcl_gamerules.button.defaults", fromOptions );
	setDefsElementText( "game.mcl_gamerules.button.defaults", fromOptions ? "RESET ALL" : "DEFAULTS" );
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
		const int shift = state.shift;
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
	if ( hoverOption >= 0 && hoverOption < 3 ) return std::string( mc2::rules::aiBehaviourHelp( hoverOption, mc2::brainpolicy::profileInstalled() ) );
	if ( hoverOption == kHeaderOption ) return std::string( mc2::rules::kAiDifficultyHelp );
	if ( highlightedRow == static_cast<int>( kDifficultySlot ) )
	{
		if ( mc2::rules::aiMode( working.ai ) != mc2::rules::AiMode::TechBrain ) return std::string( mc2::rules::kAiNoLevelHelp );
		return std::string( mc2::rules::aiLevelHelp( hoverOption >= 10 ? hoverOption - 10 : techLevel ) );
	}
	if ( highlightedRow == static_cast<int>( kAmmoSlot ) )
		return ammoUnlimited ? "AMMUNITION UNLIMITED - weapons never run out of ammo. This is the original game's default."
			: "AMMUNITION LIMITED - weapons use up the ammo loaded in the Mech Lab and can run dry in battle, as in the original game's option.";
	const std::size_t ri = ruleOfSlot( highlightedRow < 0 ? 0 : static_cast<std::size_t>( highlightedRow ) );
	if ( ri >= mc2::rules::kRuleCount ) return {};
	const mc2::rules::Rule& r = mc2::rules::kRules[ri];
	return ( ruleActive( r.key ) ? std::string{} : std::string( "Not active yet. " ) ) + mc2::rules::ruleDescription( r, mc2::rules::getLong( working, r ) );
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
    modsPanel.setDefsElementText("game.mcl_gamerules.text.description", modNotice.empty() ? description : modNotice);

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
	if ( fromOptions && !optionsOpen && ( who == kLaunch || who == YES || who == kBack || who == NO ) )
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
		const auto addons = mc2::mods::catalogue("mods");
		for ( const auto& addon : addons )
			if ( mc2::mods::selected(working.mods, addon.id) && !mc2::mods::conflict(addon, addons, working.mods).empty() ) return 0;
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
		showFocus = false;	// pointer use: no outline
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
		if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED ) advancedOpen = false;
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
    if (inList) { highlightedRow = static_cast<int>(kDifficultySlot); showFocus = false; }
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
        if (getDefsElementScreenRect(aiKey(kAiKeys[b]), bx, by, bw, bh) && mc2::dropdown::contains(Area{bx, by, bw, bh}, mouse.x, mouse.y)) { hoverOption = b; highlightedRow = static_cast<int>(aiSlot()); showFocus = false; }
    if (onHeader && mc2::rules::aiMode(working.ai) == mc2::rules::AiMode::TechBrain) { hoverOption = kHeaderOption; highlightedRow = static_cast<int>(kDifficultySlot); showFocus = false; }
    for (long l = 0; inList && l < mc2::rules::kTechBrainLevels; ++l)
        if (getDefsElementScreenRect(aiKey(kAiKeys[3 + l]), bx, by, bw, bh) && mc2::dropdown::contains(Area{bx, by, bw, bh}, mouse.x, mouse.y)) hoverOption = 10 + static_cast<int>(l);
    if (showFocus && focusRow >= 0) highlightedRow = static_cast<int>(slotOfRule(static_cast<std::size_t>(focusRow)));
    setDefsElementText("game.mcl_gamerules.text.description", rowHelp());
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
		if ( gos_GetKeyStatus( KEY_UP ) == KEY_RELEASED ) moveFocus( -1 );
		else if ( gos_GetKeyStatus( KEY_DOWN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_TAB ) == KEY_RELEASED ) moveFocus( 1 );
	}
	if ( gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED ) handleMessage( 0, kLaunch );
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
    if (highlightedRow >= 0 && highlightedRow < static_cast<int>(kPageRows) && (!modsLit || showFocus) && getDefsElementScreenRect(rowKey("text", static_cast<std::size_t>(highlightedRow)), hx, hy, hw, hh))
        drawDefsRect(hx - 8, hy, 540 * hw / 290 + 10, hh, kActiveValueColor, false);
	gos_SetHudScaleExempt( false );
	modsPanel.render(0, 0);
	drawAdvanced();
    if (modsLit && !showFocus && highlightedMod >= modOffset && highlightedMod < modOffset + static_cast<int>(kModRows) && modsPanel.getDefsElementScreenRect(rowKey("text", highlightedMod - modOffset), hx, hy, hw, hh))
        drawDefsRect(hx - 8, hy, 540 * hw / 290 + 10, hh, kActiveValueColor, false);
	float x, y, w, h;
	if (const int total = static_cast<int>(addons().size() + kBuiltins); total > static_cast<int>(kModRows) && modsTrack(x, y, w, h)) {
		const float thumbH = std::max(w, h * kModRows / total);
		const float thumbY = y + (h - thumbH) * modOffset / (total - static_cast<int>(kModRows));
		drawDefsRect(x, y, w, h, kActiveColor, false);
		drawDefsRect(x + 2, thumbY + 2, w - 4, thumbH - 4, modsDrag ? kActiveValueColor : kActiveColor, true);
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

void GameRulesDialog::drawAdvanced()
{
	if ( !advancedOpen || !ImGui::GetCurrentContext() ) return;
	namespace rules = mc2::rules;
	const auto* viewport = ImGui::GetMainViewport();
	// Everything is sized in font heights, because the UI already scales its font with the display: a second window font scale made the panel
	// twice as tall as the screen at 4096x2160.
	const float em = ImGui::GetFontSize();
	float labelW = 0.0f;
	for ( std::size_t i = 0; i < rules::kAdvancedCount; ++i ) labelW = std::max( labelW, ImGui::CalcTextSize( std::string( rules::kAdvancedInfo[i].label ).c_str() ).x );
	labelW += em;
	const float sliderW = 30.0f * em;
	float panelW = std::max( labelW + sliderW + 14.0f * em, 92.0f * em );   // the Weapon ranges table is 12 + 3 x 25 em wide
	panelW = std::min( panelW, viewport->WorkSize.x * 0.95f );
	if ( !stockLoaded ) { stockBands = readStockBands( working, stockSource ); stockLoaded = true; }
	// A dimmed screen behind the panel, so the page's own text does not read through it.
	ImGui::GetBackgroundDrawList()->AddRectFilled( viewport->WorkPos, ImVec2( viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y ), IM_COL32( 0, 0, 0, 215 ) );
	ImGui::SetNextWindowPos( ImVec2( viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f ), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
	ImGui::SetNextWindowSizeConstraints( ImVec2( panelW, 0.0f ), ImVec2( panelW, viewport->WorkSize.y * 0.96f ) );
	ImGui::SetNextWindowBgAlpha( 1.0f );
	ImGui::Begin( "ADVANCED RULES##gamerules_advanced", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize );
	ImGui::TextWrapped( "Fine tuning for single player. Multiplayer always uses the original rules." );
	if ( !ImGui::BeginTabBar( "##advanced_tabs" ) ) { ImGui::End(); return; }
	const int wanted = advancedTabWanted;
	advancedTabWanted = -1;
	const rules::GameRules stock;
	if ( ImGui::BeginTabItem( "Combat and battle value", nullptr, wanted == 0 ? ImGuiTabItemFlags_SetSelected : 0 ) )
	{
	ImGui::TextDisabled( "As a percent of stock." );
	std::string_view group;
	for ( std::size_t i = 0; i < rules::kAdvancedCount; ++i )
	{
		const rules::Rule& r = rules::kAdvancedRules[i];
		const rules::AdvancedInfo& info = rules::kAdvancedInfo[i];
		if ( info.group != group )
		{
			group = info.group;
			ImGui::Spacing();
			ImGui::TextColored( ImVec4( 0.78f, 0.40f, 0.0f, 1.0f ), "%s", std::string( group ).c_str() );
		}
		int v = static_cast<int>( rules::getLong( working, r ) );
		const long s = rules::getLong( stock, r );
		ImGui::PushID( static_cast<int>( i ) );
		ImGui::AlignTextToFramePadding();
		ImGui::Text( "%s", std::string( info.label ).c_str() );
		ImGui::SameLine( labelW );
		ImGui::SetNextItemWidth( sliderW );
		if ( ImGui::SliderInt( "##v", &v, static_cast<int>( r.lo ), static_cast<int>( r.hi ), "%d%%" ) ) rules::setLong( working, r, v );
		{	// A tick at the stock value: the ranges differ per knob, so equal handle positions would mean different things.
			const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
			const float t = ( static_cast<float>( s ) - static_cast<float>( r.lo ) ) / static_cast<float>( r.hi - r.lo );
			const float x = lo.x + 2.0f + t * ( hi.x - lo.x - 4.0f );
			ImGui::GetWindowDrawList()->AddLine( ImVec2( x, lo.y + 1.0f ), ImVec2( x, hi.y - 1.0f ), IM_COL32( 255, 255, 255, 200 ), 2.0f );
		}
		ImGui::SameLine();
		ImGui::TextDisabled( "stock %ld%%", s );
		if ( v != s ) { ImGui::SameLine(); ImGui::TextColored( ImVec4( 0.78f, 0.40f, 0.0f, 1.0f ), "changed" ); }
		ImGui::PushTextWrapPos();
		ImGui::TextDisabled( "%s", std::string( info.help ).c_str() );
		ImGui::PopTextWrapPos();
		ImGui::PopID();
	}
	ImGui::EndTabItem();
	}
	if ( ImGui::BeginTabItem( "Weapon ranges", nullptr, wanted == 1 ? ImGuiTabItemFlags_SetSelected : 0 ) )
	{
		drawRanges( em );
		ImGui::EndTabItem();
	}
	ImGui::EndTabBar();
	ImGui::Separator();
	if ( ImGui::Button( "Reset to stock" ) ) { rules::resetAdvanced( working ); advancedNotice = "Advanced rules reset to stock."; }
	ImGui::SameLine();
	ImGui::SetNextItemWidth( 14.0f * em );
	ImGui::InputText( "##name", rulesetName, sizeof( rulesetName ) );
	ImGui::SameLine();
	if ( ImGui::Button( "Save ruleset..." ) )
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
	ImGui::Text( "Saved rulesets (click to load):" );
	std::error_code ec;
	int shown = 0;
	for ( const auto& entry : std::filesystem::directory_iterator( rulesetFolder(), ec ) )
	{
		if ( ec || entry.path().extension() != ".cfg" ) continue;
		++shown;
		if ( ImGui::Selectable( entry.path().stem().string().c_str() ) )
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
			rules::GameRules loaded = working;
			std::vector<std::string> changed, problems;
			rules::applyModRulesText( loaded, text.str(), changed, problems );
			const std::string keepMods = working.mods;
			working = loaded;
			working.mods = keepMods;
			refreshRows();
			advancedNotice = "Loaded " + entry.path().filename().string() + ": " + std::to_string( changed.size() ) + " rules" + ( problems.empty() ? "" : ", " + std::to_string( problems.size() ) + " bad line(s) skipped" );
		}
	}
	if ( !shown ) ImGui::TextDisabled( "none yet" );
	if ( !advancedNotice.empty() ) ImGui::TextWrapped( "%s", advancedNotice.c_str() );
	ImGui::Separator();
	if ( ImGui::Button( "Close (Esc)" ) ) advancedOpen = false;
	ImGui::End();
}

// The WEAPON RANGES page: per weapon class the maximum reach of the Short, Medium and Long band, in meters (the unit the mech lab shows).
// A value at the game data's own number reads "MC2 Default (N m)"; one the player moved reads "N m (stock M)" and marks its row.
// Short < Medium < Long always: a slider stops one step short of its neighbour.
void GameRulesDialog::drawRanges( float em )
{
	namespace rules = mc2::rules;
	const ImVec4 orange( 0.78f, 0.40f, 0.0f, 1.0f );
	ImGui::PushTextWrapPos();
	ImGui::TextDisabled( "Maximum reach in meters of each weapon class's Short, Medium and Long range. Each weapon keeps its own band; its minimum range scales with the "
		"band. Weapons a mod adds follow their band." );
	ImGui::PopTextWrapPos();
	const ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX;
	if ( !ImGui::BeginTable( "##weapon_ranges", 4, flags ) ) return;
	const float sliderW = 8.0f * em;   // the value text sits to the right of the slider so the grab handle never covers it
	const float textW = 16.0f * em;
	ImGui::TableSetupColumn( "WEAPON", ImGuiTableColumnFlags_WidthFixed, 12.0f * em );
	for ( int b = 0; b < rules::kRangeBands; ++b ) ImGui::TableSetupColumn( std::string( rules::kRangeBandLabels[b] ).c_str(), ImGuiTableColumnFlags_WidthFixed, sliderW + textW + em );
	ImGui::TableHeadersRow();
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
		if ( ImGui::IsItemHovered() ) ImGui::SetTooltip( "%s", std::string( rules::kRangeClassHelp[c] ).c_str() );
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
			if ( forced ) label = std::to_string( v ) + " m (raised above " + std::string( rules::kRangeBandLabels[b > 0 ? b - 1 : 0] ) + ")";
			else if ( atStock ) label = stockSource + " (" + std::to_string( v ) + " m)";
			else label = std::to_string( v ) + " m (default " + std::to_string( stockHi ) + ")";
			ImGui::PushID( b );
			ImGui::SetNextItemWidth( sliderW );
			if ( ImGui::SliderInt( "##r", &v, static_cast<int>( rules::kRangeMin ), static_cast<int>( kSliderMax[b] ), "" ) )
				working.weaponRange[slot] = rules::editedRangeValue( v, b, reach.hi, stockBands.hi[b] );
			{	// A tick at the stock value, as on the percent knobs.
				const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
				const float t = ( static_cast<float>( stockHi ) - static_cast<float>( rules::kRangeMin ) ) / static_cast<float>( kSliderMax[b] - rules::kRangeMin );
				const float x = lo.x + 2.0f + std::clamp( t, 0.0f, 1.0f ) *( hi.x - lo.x - 4.0f );
				ImGui::GetWindowDrawList()->AddLine( ImVec2( x, lo.y + 1.0f ), ImVec2( x, hi.y - 1.0f ), IM_COL32( 255, 255, 255, 200 ), 2.0f );
			}
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			if ( forced ) ImGui::TextColored( orange, "%s", label.c_str() );
			else ImGui::TextUnformatted( label.c_str() );
			ImGui::PopID();
		}
		ImGui::PopID();
	}
	ImGui::EndTable();
	ImGui::PushTextWrapPos();
	ImGui::TextDisabled( "Ctrl+click a slider to type a number. The Short, Medium and Long range-specialist pilot bonuses and the Short/Medium/Long attack orders keep their fixed distances." );
	ImGui::PopTextWrapPos();
}
