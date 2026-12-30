// See campaign_options.h.
#include "campaign_options.h"
#include "brain_execution_policy.h"
#include "imgui.h"
#include "mclib.h"
#include "prefs.h"
#include "gamesound.h"
#include "sounds.h"
#include "../GuiRuntime/GuiRuntime.h"
#include <algorithm>
#include <utility>

extern CPrefs prefs;
using mc2::choices::Tick;

namespace {
constexpr long kMountX = 169, kMountY = 200;   // as the Game Rules dialog
constexpr unsigned long kStart = 90, kBack = 93, kAdvanced = 94;
constexpr unsigned int kOrange = 0xffc66600, kBlue = 0xff5C96C2, kGrey = 0xff858585, kDimOrange = 0xffa05a14, kBar = 0xffa85200, kWhite = 0xffffffff, kHelp = 0xffe4bc91, kFill = 0xff101c28;
constexpr std::size_t kUnitRows = 6;
const char* const kLevels[] = { "GREEN", "REGULAR", "VETERAN", "ELITE" };
std::string key( const char* name ) { return std::string( "game.mcl_campaign_options." ) + name; }
const char* const kFooter[] = { "button.back", "button.preset", "button.accept" };
const mc2::rules::Rule* pilotRule()
{
	for ( const auto& r : mc2::rules::kRules ) if ( r.key == "PilotOnly" ) return &r;
	return nullptr;
}
}  // namespace

bool CampaignOptions::init()
{
	return tryInitDefsOnly( "mcl_campaign_options.fit" ) && useSoloMissionFrame( kMountX, kMountY, false );
}

void CampaignOptions::open( mc2::rules::GameRules& target, mc2::choices::Campaign from, bool newCampaign, bool stock )
{
	rules = &target;
	campaign = std::move( from );
	boxes = mc2::choices::unitBoxes( campaign );
	stockCampaign = stock;
	if ( newCampaign ) mc2::choices::nameAutoPacks( campaign, target );
	mc2::choices::keepUnits( campaign, target );
	mc2::choices::dropBarred( campaign, target );
	custom = target;
	vanillaOn = newCampaign || mc2::choices::isVanilla( campaign, target );
	if ( newCampaign ) target = mc2::choices::vanilla( campaign );
	level = std::clamp( prefs.GameDifficulty, 0L, 3L );
	setDefsElementText( key( "text.title" ), newCampaign ? "NEW CAMPAIGN" : "CAMPAIGN OPTIONS" );
	setDefsElementText( key( "button.accept" ), newCampaign ? "START" : "APPLY" );
	moveTo( kMountX, kMountY );
	focus = 0;
	showFocus = false;
	returned();
}

void CampaignOptions::reset()
{
	mc2::choices::reset( campaign, *rules );
	custom = *rules;
	vanillaOn = mc2::choices::isVanilla( campaign, *rules );
}

void CampaignOptions::returned()
{
	vanillaOn = mc2::choices::returnedVanilla( campaign, *rules, custom, vanillaOn );
	notice.clear();
	pressed = Pressed::None;
	hold = 8;
	arrived = true;
	refresh();
}

void CampaignOptions::refresh()
{
	namespace ch = mc2::choices;
	rows.clear();
	const bool canSwitch = vanillaOn || ch::canBeVanilla( campaign, *rules );
	rows.push_back( { Kind::Vanilla, 0, 0, 0, "VANILLA ONLY", "",
		canSwitch ? ( stockCampaign ? "On: the original mechs, weapons, enemies and rules, nothing else. Off: choose below what to add." : "On: this campaign exactly as its makers shipped it, with every pack it needs. Off: choose below what to change." )
			: "This campaign was started with extra mechs, and they stay in it. The boxes below still work.",
		vanillaOn ? Tick::On : Tick::Off, canSwitch } );
	std::size_t shown = 0;
	for ( ; shown < boxes.size() && shown < kUnitRows; ++shown )
	{
		const auto& box = boxes[shown];
		const bool need = ch::needed( campaign, box ), barred = ch::barredBox( campaign, box ), fixed = !barred && ch::fixedByStart( campaign, *rules, box );
		rows.push_back( { Kind::Units, shown, 0, static_cast<int>( shown ), box.name, need ? "NEEDED BY THIS CAMPAIGN" : barred ? "NOT IN THIS CAMPAIGN" : fixed ? "FIXED SINCE THE START" : "",
			need ? "This campaign uses these units and cannot run without them." : barred ? "These mechs are from MechCommander 2 and do not belong in a MechCommander 1 or MechWarrior 4 campaign, so they are always off here." : fixed ? "Chosen when this campaign was started. Your company can own these mechs, so it stays as it is." : box.help,
			ch::unitTick( campaign, *rules, box ), !vanillaOn && !need && !fixed && !barred } );
	}
	quiet = boxes.size() > shown ? std::to_string( boxes.size() - shown ) + " more under ADVANCED." : boxes.empty() ? "No extra mechs installed. A mech pack placed in the mods folder shows up here."
		: shown < kUnitRows ? "Another mech pack placed in the mods folder shows up here." : "";
	int line = 0;
	auto add = [&]( Kind kind, const char* label, std::string help, Tick tick, bool enabled ) { rows.push_back( { kind, 0, 1, line++, label, "", std::move( help ), tick, enabled } ); };
	add( Kind::Difficulty, "DIFFICULTY", "How well both sides shoot and how hard they hit. The original game's own setting, also under Options; it applies to every game.", Tick::Off, true );
	const bool magic = mc2::brainpolicy::profileInstalled();
	add( Kind::Ai, "SMARTER ENEMIES", !magic ? "The Magic AI is not installed." : rules->ai > 1 ? "Another enemy AI is chosen under ADVANCED. A click picks the Magic AI instead."
		: "Enemies use the Magic mod's AI in campaigns built for it.", ch::aiTick( rules->ai ), !vanillaOn && magic );
	if ( vanillaOn && rules->ai == 1 ) rows.back().note = "SET BY THIS CAMPAIGN";
	if ( std::ranges::any_of( ch::kMagicPacks, [&]( auto id ) { return campaign.installed( id ); } ) )
		add( Kind::Weapons, "REBALANCED WEAPONS", std::string( "The Magic mod's weapon sizes, ranges, sensors and extra parts instead of the original ones." ) +
			( campaign.running ? " APPLY removes and refunds parts that no longer exist or fit." : "" ), ch::weaponsTick( campaign, *rules ), !vanillaOn );
	add( Kind::Vehicles, "BUY GROUND VEHICLES", "Ground vehicles are for sale in the vehicle bay.", rules->purchaseVehicles ? Tick::On : Tick::Off, !vanillaOn );
	if ( const auto* pilot = pilotRule() )
		add( Kind::Pilot, "PILOT ONLY", mc2::rules::ruleDescription( *pilot, 1 ), mc2::rules::getLong( *rules, *pilot ) ? Tick::On : Tick::Off, !vanillaOn );
	const int more = ch::advancedChanges( campaign, *rules );
	setDefsElementText( key( "button.preset" ), more ? "ADVANCED (" + std::to_string( more ) + " CHANGED)" : "ADVANCED" );
}

void CampaignOptions::press( std::size_t index, int step )
{
	namespace ch = mc2::choices;
	const Row row = rows[index];
	notice.clear();
	if ( !row.enabled ) return;
	const bool on = row.tick != Tick::On;	// a mixed box becomes ticked
	const auto previousMods = rules->mods;
	switch ( row.kind )
	{
		case Kind::Vanilla:
			if ( on ) { custom = *rules; *rules = ch::vanilla( campaign ); }
			else *rules = custom;
			vanillaOn = on;
			break;
		case Kind::Units: ch::setUnits( campaign, *rules, boxes[row.box], on ); break;
		case Kind::Difficulty: level = ( level + step + 4 ) % 4; break;
		case Kind::Ai: rules->ai = on ? 1 : 0; break;
		case Kind::Weapons: ch::setWeapons( campaign, *rules, on ); break;
		case Kind::Vehicles: rules->purchaseVehicles = on; break;
		case Kind::Pilot: mc2::rules::setLong( *rules, *pilotRule(), on ); break;
	}
	// Two packs that replace the same file cannot both be mounted: the new tick is taken back and the help line says why.
	for ( const auto& addon : campaign.addons )
	{
		if ( !on || !mc2::mods::selected( rules->mods, addon.id ) ) continue;
		const auto clash = mc2::mods::conflict( addon, campaign.addons, rules->mods );
		if ( clash.empty() ) continue;
		if ( row.kind == Kind::Units || row.kind == Kind::Weapons ) rules->mods = previousMods;
		notice = addon.name + " and " + clash.substr( 0, clash.find( ": " ) ) + " change the same files. Only one of them can be on.";
		break;
	}
	soundSystem->playDigitalSample( LOG_MAINMENUBUTTON );
	refresh();
}

int CampaignOptions::handleMessage( unsigned long, unsigned long who )
{
	if ( who == kStart ) pressed = Pressed::Start;
	else if ( who == kAdvanced ) pressed = Pressed::Advanced;
	else if ( who == kBack ) pressed = Pressed::Back;
	return 0;
}

// The body of the page is 1264 x 586 units.
bool CampaignOptions::place( const Row& row, Place& at )
{
	float x, y, w, h;
	if ( !getDefsElementScreenRect( key( "text.body" ), x, y, w, h ) || w <= 0 ) return false;
	scale = std::min( w / 1264.0f, h / 586.0f );
	const float sx = w / 1264.0f, sy = h / 586.0f;
	at = row.kind == Kind::Vanilla ? Place{ x + 44 * sx, y, 1176 * sx, 84 * sy } : Place{ x + ( row.column ? 666 : 44 ) * sx, y + ( 154 + 46 * row.line ) * sy, 554 * sx, 40 * sy };
	return true;
}

bool CampaignOptions::footer( std::size_t index, Place& at ) { return getDefsElementScreenRect( key( kFooter[index] ), at.x, at.y, at.w, at.h ); }

void CampaignOptions::moveFocus( int k )
{
	const std::size_t n = rows.size(), all = n + 3;
	showFocus = true;
	if ( k == KEY_DOWN || k == KEY_TAB ) focus = ( focus + 1 ) % all;
	else if ( k == KEY_UP ) focus = ( focus + all - 1 ) % all;
	else if ( focus >= n ) focus = n + ( focus - n + ( k == KEY_RIGHT ? 1 : 2 ) ) % 3;
	else if ( rows[focus].kind == Kind::Difficulty ) press( focus, k == KEY_RIGHT ? 1 : -1 );
	else if ( rows[focus].kind != Kind::Vanilla )
	{
		const Row from = rows[focus];
		std::size_t best = focus;
		for ( std::size_t i = 1; i < n; ++i )
			if ( rows[i].column != from.column && ( best == focus || std::abs( rows[i].line - from.line ) < std::abs( rows[best].line - from.line ) ) ) best = i;
		focus = best;
	}
}

CampaignOptions::Pressed CampaignOptions::step()
{
	userInput->mouseOn();
	userInput->setMouseCursor( mState_NORMAL );
	if ( hold > 0 ) { --hold; return Pressed::None; }
	pressed = Pressed::None;
	LogisticsScreen::update();
	// The game's pointer, as the buttons use it: a game pad moves that one, ImGui's follows the mouse only.
	const auto screen = ImGui::GetIO().DisplaySize;
	const ImVec2 mouse( static_cast<float>( userInput->getMouseX() ) * screen.x / static_cast<float>( std::max( 1, static_cast<int>( Environment.screenWidth ) ) ),
		static_cast<float>( userInput->getMouseY() ) * screen.y / static_cast<float>( std::max( 1, static_cast<int>( Environment.screenHeight ) ) ) );
	const bool moved = mouse.x != pointerX || mouse.y != pointerY;
	pointerX = mouse.x;
	pointerY = mouse.y;
	const bool first = std::exchange( arrived, false );	// the page opened under the pointer: that one thing is lit, not the one from before
	const bool click = userInput->isLeftClick() || userInput->isLeftDoubleClick();	// quick clicks on two boxes arrive as a double click
	for ( std::size_t i = 0; i < rows.size() + 3; ++i )
	{
		Place at{};
		if ( !( i < rows.size() ? place( rows[i], at ) : footer( i - rows.size(), at ) ) ) continue;
		if ( mouse.x < at.x || mouse.x > at.x + at.w || mouse.y < at.y || mouse.y > at.y + at.h ) continue;
		if ( first || moved || click )
		{
			if ( focus != i ) notice.clear();
			focus = i;
			showFocus = false;
		}
		if ( click && i < rows.size() )
		{
			const float left = at.x + 300 * scale;
			const bool back = rows[i].kind == Kind::Difficulty && mouse.x >= left && mouse.x < left + ( at.w - 308 * scale ) / 2;
			press( i, back ? -1 : 1 );
		}
		break;
	}
	for ( const int k : { KEY_UP, KEY_DOWN, KEY_TAB, KEY_LEFT, KEY_RIGHT } )
		if ( gos_GetKeyStatus( static_cast<gosEnum_KeyIndex>( k ) ) == KEY_RELEASED ) { notice.clear(); moveFocus( k ); }
	if ( gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED || gos_GetKeyStatus( KEY_SPACE ) == KEY_RELEASED )
	{
		// Enter starts the campaign, as on the full list, until the arrow keys pick something else.
		if ( !showFocus && gos_GetKeyStatus( KEY_RETURN ) == KEY_RELEASED ) pressed = Pressed::Start;
		else if ( focus < rows.size() ) press( focus );
		else pressed = focus == rows.size() ? Pressed::Back : focus == rows.size() + 1 ? Pressed::Advanced : Pressed::Start;
	}
	if ( gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED ) pressed = Pressed::Back;
	return pressed;
}

void CampaignOptions::draw()
{
	for ( std::size_t i = 0; i < 3; ++i )
		setDefsElementTextColor( key( kFooter[i] ), focus == rows.size() + i ? kWhite : i == 2 ? kOrange : kBlue );
	LogisticsScreen::render( 0, 0 );
	Place top{};
	if ( rows.empty() || !place( rows[0], top ) ) return;
	const float s = scale;
	auto text = [&]( float x, float y, float w, float h, const std::string& t, unsigned int color, float size, int align = 0, const char* font = "Agency Regular" ) {
		const int px = std::max( 8, static_cast<int>( size * s + 0.5f ) );
		GuiRuntime::DrawUiText( x, align == 2 ? y : y + ( h - static_cast<float>( px ) ) * 0.5f, w, h, t.c_str(), color, px, align, font );
	};
	auto box = [&]( float x, float y, float size, Tick tick, unsigned int color ) {
		drawDefsRect( x, y, size, size, kFill, true );
		drawDefsRect( x, y, size, size, color, false );
		if ( tick == Tick::Mixed ) drawDefsRect( x + size * 0.25f, y + size * 0.42f, size * 0.5f, size * 0.16f, color, true );
		if ( tick != Tick::On ) return;
		const ImU32 c = IM_COL32( color >> 16 & 255, color >> 8 & 255, color & 255, 255 );
		const ImVec2 line[] = { { x + size * 0.2f, y + size * 0.5f }, { x + size * 0.42f, y + size * 0.74f }, { x + size * 0.82f, y + size * 0.24f } };
		ImGui::GetBackgroundDrawList()->AddPolyline( line, 3, c, 0, std::max( 2.0f, size * 0.12f ) );
	};
	for ( std::size_t i = 0; i < rows.size(); ++i )
	{
		const Row& row = rows[i];
		Place at{};
		place( row, at );
		const bool lit = focus == i;
		if ( lit ) drawDefsRect( at.x, at.y, at.w, at.h, 0x305C96C2, true );
		if ( lit && showFocus ) drawDefsRect( at.x, at.y, at.w, at.h, kWhite, false );
		if ( row.kind == Kind::Vanilla )
		{
			// On = a filled bar with white text, off = a dim outline: the two must differ at one glance.
			const bool on = row.tick == Tick::On;
			const unsigned int ink = on ? kWhite : row.enabled ? kDimOrange : kGrey;
			if ( on ) drawDefsRect( at.x, at.y, at.w, at.h, kBar, true );
			drawDefsRect( at.x, at.y, at.w, at.h, lit && showFocus ? kWhite : on ? kOrange : ink, false );
			const float size = 48 * s;
			box( at.x + 18 * s, at.y + ( at.h - size ) * 0.5f, size, row.tick, ink );
			text( at.x + 88 * s, at.y + 6 * s, at.w * 0.7f, 42 * s, row.label, ink, 36, 0, "Agency Bold" );
			text( at.x + 88 * s, at.y + 48 * s, at.w * 0.8f, 28 * s, !on ? "Your own mix, chosen below." : stockCampaign ? "The game as Microsoft shipped it." : "This campaign as its makers shipped it.", on ? kWhite : kGrey, 20 );
			text( at.x, at.y, at.w - 24 * s, at.h, on ? "ON" : "OFF", ink, 30, 1, "Agency Bold" );
			continue;
		}
		const unsigned int color = row.enabled ? kOrange : kGrey;
		if ( row.kind == Kind::Difficulty )
		{
			text( at.x + 8 * s, at.y, 260 * s, at.h, row.label, color, 21 );
			drawDefsRect( at.x + 300 * s, at.y + 3 * s, at.w - 308 * s, at.h - 6 * s, kFill, true );
			drawDefsRect( at.x + 300 * s, at.y + 3 * s, at.w - 308 * s, at.h - 6 * s, kBlue, false );
			text( at.x + 300 * s, at.y + 3 * s, at.w - 308 * s, at.h - 6 * s, std::string( "<   " ) + kLevels[level] + "   >", kBlue, 21, 2 );
			continue;
		}
		const float size = 26 * s;
		box( at.x + 8 * s, at.y + ( at.h - size ) * 0.5f, size, row.tick, row.enabled ? kBlue : kGrey );
		text( at.x + 48 * s, at.y, at.w - 56 * s, at.h, row.label, color, 21 );
		if ( !row.note.empty() ) text( at.x, at.y, at.w - 10 * s, at.h, row.note, kHelp, 16, 1 );
		else if ( row.tick == Tick::Mixed ) text( at.x, at.y, at.w - 10 * s, at.h, "SEE ADVANCED", kHelp, 16, 1 );
	}
	text( top.x + 8 * s, top.y + 108 * s, 540 * s, 34 * s, "EXTRA MECHS AND VEHICLES", vanillaOn ? kGrey : kBlue, 24, 0, "Agency Bold" );
	text( top.x + 630 * s, top.y + 108 * s, 540 * s, 34 * s, "GAMEPLAY", kBlue, 24, 0, "Agency Bold" );
	const auto lines = static_cast<float>( std::min( boxes.size(), kUnitRows ) );
	if ( !quiet.empty() ) text( top.x + 8 * s, top.y + ( 154 + 46 * lines ) * s, 546 * s, 34 * s, quiet, kGrey, 17 );
	std::string help = !notice.empty() ? notice : focus < rows.size() ? rows[focus].help
		: focus == rows.size() + 1 ? "More rules and mods." : "";
	if ( vanillaOn && focus < rows.size() && !rows[focus].enabled && rows[focus].note.empty() && rows[focus].kind != Kind::Vanilla ) help = "Switch VANILLA ONLY off to change this. " + help;
	drawDefsRect( top.x, top.y + 494 * s, top.w, 1, kGrey, true );
	if ( !help.empty() ) GuiRuntime::DrawUiText( top.x + 8 * s, top.y + 506 * s, top.w - 16 * s, 64 * s, help.c_str(), kHelp, std::max( 8, static_cast<int>( 21 * s + 0.5f ) ), 0, "Agency Regular" );
}
