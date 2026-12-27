#include "campaign_hud.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include "campaign_shell.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "call_in_rp.h"
#include "controlgui.h"
#include "forcegroupbar.h"
#include "gametacmap.h"
#include "inifile.h"
#include "logisticsdata.h"
#include "mechicon.h"
#include "mech.h"
#include "mover.h"
#include "missiongui.h"
#include "objmgr.h"
#include "team.h"
#include "warrior.h"
#include "gvehicl.h"
#include "logisticsvariant.h"
#include "salvagemecharea.h"
#include "mc2fmt.h"
#include "multplyr.h"
#include "render_view.h"
#include "texture_assets.h"
#include "texture_ref.h"
#include "userinput.h"
#include "Gates/render_options.h"

namespace {
constexpr const char* kDir = "data/ui/hud/";
struct Rc { float l = 0, t = 0, r = 0, b = 0; bool has( int x, int y ) const { return x >= l && x < r && y >= t && y < b; } };
enum class K { Image, Map, Strike, Push, Squad, Text, Tab, Palette, Cmd, Sub, Rep, Pilot, Skills, List, Scroll };
struct It { K k = K::Image; float x = 0, y = 0, w = 0, h = 0; long arg = 0, mask = 0, gap = 0, flagW = 0, flagH = 0; std::string art, over, off, down, action, flag, colors, words, tab; std::uint32_t color = 0xffffffff; Rc at; };

struct Fit
{
	FitIniFile f;
	bool seekBlock( const std::string& n ) { return NO_ERR == f.seekBlock( n.c_str() ); }
	std::string str( std::string_view k ) { char v[2048] = ""; return NO_ERR == f.readIdString( k, v, sizeof v - 1 ) ? v : ""; }
	long num( std::string_view k, long d ) { long v = 0; return NO_ERR == f.readIdLong( k, v ) ? v : d; }
};

std::vector<It> g_items;
std::vector<mc2::shell::Letters> g_font;
std::map<std::string, mc2::TextureRef> g_tex;
std::map<std::string, long, std::less<>> g_jumping;
bool g_on = false, g_known = false;
int g_scale = 1, g_tab = 0, g_sub = 0, g_scroll = 0;   // the tab (MAP DATA BRIEFING SALVAGE), the DATA view (ARMOR FRONT PAYLOAD REAR), the first line shown in a list
bool g_open = false;   // the command palette
float g_fx = 1, g_fy = 1;   // logical canvas per window pixel: everything is laid out in window pixels and converted where it is drawn or handed to the game
std::vector<std::uint32_t> g_damage;   // armour left >= 76%, 51%, 26%, less, destroyed
int mouseX() { return static_cast<int>( userInput->getMouseX() / g_fx ); }
int mouseY() { return static_cast<int>( userInput->getMouseY() / g_fy ); }
Rc g_map, g_squad, g_frame;   // the places the mouse does not pass through
std::vector<Rc> g_hot;

bool wanted()
{
	if ( MPlayer || mc2::options::current().missionDisplay == 1 ) return false;
	return fileExists( ( std::string( kDir ) + "hud.fit" ).c_str() );
}

DWORD tex( const std::string& art )
{
	if ( art.empty() ) return 0;
	auto [it, isNew] = g_tex.try_emplace( art );
	if ( isNew )
	{
		const std::string path = kDir + art;
		if ( const DWORD node = fileExists( path.c_str() ) ? mc2::textures::load( path.c_str(), gos_Texture_Alpha, 0, 0, 0x2 ) : 0 ) it->second.reset( node );
	}
	return it->second ? it->second.get() : 0;
}

// A picture (or the part u0..u1 x v0..v1 of one) at screen pixels, sharp.
void quad( DWORD t, float x, float y, float w, float h, std::uint32_t argb = 0xffffffff, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1 )
{
	gos_VERTEX v[4] = {};
	for ( auto& p : v ) { p.rhw = 1; p.argb = argb; }
	v[0].x = v[1].x = std::round( x ) * g_fx; v[2].x = v[3].x = std::round( x + w ) * g_fx;
	v[0].y = v[3].y = std::round( y ) * g_fy; v[1].y = v[2].y = std::round( y + h ) * g_fy;
	v[0].u = v[1].u = u0; v[2].u = v[3].u = u1; v[0].v = v[3].v = v0; v[1].v = v[2].v = v1;
	gos_SetRenderState( gos_State_Texture, t ? mc2::textures::sourceId( t ) : 0 );
	gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_AlphaInvAlpha );
	gos_SetRenderState( gos_State_Filter, gos_FilterNone );
	gos_SetRenderState( gos_State_AlphaTest, true );
	gos_SetRenderState( gos_State_TextureAddress, gos_TextureClamp );
	gos_DrawQuads( v, 4 );
}

void text( float x, float y, std::string_view words, std::uint32_t color )
{
	if ( g_font.empty() ) return;
	const auto& f = g_font[0];
	const DWORD t = tex( f.art );
	if ( !t ) return;
	const float cell = 1.f / 16, k = static_cast<float>( g_scale ), high = cell * static_cast<float>( f.height ) / static_cast<float>( f.cell );
	for ( const char ch : words )
	{
		const auto c = static_cast<std::uint8_t>( ch );
		const float wide = static_cast<float>( f.width[c] ), u = static_cast<float>( c % 16 ) * cell, v = static_cast<float>( c / 16 ) * cell;
		if ( c != ' ' && wide > 0 ) quad( t, x, y, wide * k, static_cast<float>( f.height ) * k, color, u, v, u + cell * wide / static_cast<float>( f.cell ), v + high );
		x += wide * k;
	}
}

std::uint32_t lineColor( const It& sq, int group )   // "aarrggbb,..." of the file: F1, F2 ...
{
	std::size_t at = 0;
	for ( int i = 1; i < group && at != std::string::npos; ++i ) { at = sq.colors.find( ',', at ); if ( at != std::string::npos ) ++at; }
	return at == std::string::npos ? 0xffe02020u : static_cast<std::uint32_t>( std::strtoul( sq.colors.c_str() + at, nullptr, 16 ) );
}
}   // namespace

// The chassis the baked MC1 files are named by: the appearance of the unit, in lower case.
static std::string chassisName( Mover* unit )
{
	std::string name;
	if ( auto* type = unit->getObjectType() ) if ( const char* n = type->getAppearanceTypeName() ) name = n;
	name = std::filesystem::path( name ).stem().string();
	for ( char& ch : name ) ch = static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) );
	return name;
}

// Both MC1 vehicle sheets use the engine's Front, Left, Right, Rear, Turret order.
// The mech front faces us, so the first silhouette of each pair is its right.
enum class Facing { Both, Front, Rear };

static int partLevel( Mover* unit, int i, Facing view )
{
	float left;
	bool gone = false;
	const bool mech = unit->getObjectClass() == BATTLEMECH;
	if ( mech || ( unit->getObjectClass() == GROUNDVEHICLE && i < NUM_GROUNDVEHICLE_LOCATIONS ) )
	{
		if ( mech && view != Facing::Rear && i >= 2 ) i ^= 1;
		const auto fraction = [unit]( int part ) {
			const auto& a = unit->armor[part];
			return a.maxArmor > 0 ? static_cast<float>( a.curArmor ) / static_cast<float>( a.maxArmor ) : 0.f;
		};
		left = fraction( i );
		if ( mech && i >= 1 && i <= 3 )
		{
			// ARMOR and the squad picture summarise both facings like MechIcon.
			if ( view == Facing::Rear ) left = fraction( i + 7 );
			else if ( view == Facing::Both && unit->armor[i + 7].maxArmor > 0 ) left = ( left + fraction( i + 7 ) ) * 0.5f;
		}
		gone = unit->body[i].damageState == IS_DAMAGE_DESTROYED;
	}
	else left = std::clamp( mc2::render_view::hud().mover( unit ).health, 0.f, 1.f );
	return gone ? 4 : left >= 0.76f ? 0 : left >= 0.51f ? 1 : left >= 0.26f ? 2 : 3;
}

// MC1's damage picture of a unit: its eight parts, each in the colour of the armour it has left (the file is baked from the player's own MC1 art)
static void damagePicture( ForceGroupIcon& ic, Mover* unit, float x, float y, float s )
{
	const std::string name = chassisName( unit );
	const DWORD t = name.empty() ? 0 : tex( "dmg_" + name + ".png" );
	if ( !t )
	{
		static std::map<std::string, bool> told;
		if ( !told[name] ) { told[name] = true; mc2::fmt::print_out( "[MC1HUD] no damage picture for '{}'\n", name ); }
		ic.renderUnitIcon( x * g_fx, y * g_fy, ( x + 25 * s ) * g_fx, ( y + 30 * s ) * g_fy );
		return;
	}
	for ( int i = 0; i < 8; ++i ) quad( t, x, y, 25 * s, 30 * s, g_damage[partLevel( unit, i, Facing::Both )], i / 8.f, 0, ( i + 1 ) / 8.f, 1 );
}

// The width of words in the small font, in 1x pixels, and a text cut into lines of at most `wide` of them.
static int measure( std::string_view words )
{
	int w = 0;
	if ( !g_font.empty() ) for ( const char ch : words ) w += g_font[0].width[static_cast<std::uint8_t>( ch )];
	return w;
}

static std::vector<std::string> wrap( const std::string& words, int wide )
{
	std::vector<std::string> lines;
	std::string line, word;
	auto flush = [&] { if ( !word.empty() ) { if ( !line.empty() && measure( line + " " + word ) > wide ) { lines.push_back( line ); line.clear(); } line += ( line.empty() ? "" : " " ) + word; word.clear(); } };
	for ( const char ch : words ) { if ( ch == ' ' ) flush(); else word += ch; }
	flush();
	if ( !line.empty() ) lines.push_back( line );
	return lines;
}

int CampaignHud::groupOf( const ForceGroupIcon* ic )
{
	if ( !ic || !ic->unit ) return -1;
	int g = -1;
	for ( int i = 0; i < 10; ++i ) if ( mc2::render_view::hud().mover( ic->unit ).groups & ( 1u << i ) ) g = i == 0 ? 10 : i;
	return g;
}

namespace {
GUI_RECT logical( const Rc& r ) { return { static_cast<long>( r.l * g_fx ), static_cast<long>( r.t * g_fy ), static_cast<long>( r.r * g_fx ), static_cast<long>( r.b * g_fy ) }; }
const It* find( K k ) { for ( const auto& it : g_items ) if ( it.k == k ) return &it; return nullptr; }
}   // namespace

bool CampaignHud::active() { return g_on; }

void CampaignHud::load()
{
	g_on = false; g_items.clear(); g_font.clear(); g_hot.clear(); g_damage.clear(); g_tab = g_sub = g_scroll = 0; g_open = false;
	g_jumping.clear();
	g_tex.clear();   // a previous campaign can have cached a miss for this chassis
	if ( !wanted() ) return;
	Fit f;
	if ( NO_ERR != f.f.open( ( std::string( kDir ) + "hud.fit" ).c_str() ) ) return;
	for ( int i = 0; f.seekBlock( "Item" + std::to_string( i ) ); ++i )
	{
		It it;
		const std::string kind = f.str( "Kind" );
		it.k = kind == "map" ? K::Map : kind == "strike" ? K::Strike : kind == "push" ? K::Push : kind == "squad" ? K::Squad : kind == "text" ? K::Text : kind == "tab" ? K::Tab
				: kind == "palette" ? K::Palette : kind == "cmd" ? K::Cmd : kind == "sub" ? K::Sub : kind == "rep" ? K::Rep : kind == "pilot" ? K::Pilot : kind == "skills" ? K::Skills : kind == "list" ? K::List : kind == "scroll" ? K::Scroll : K::Image;
		it.x = static_cast<float>( f.num( "X", 0 ) ); it.y = static_cast<float>( f.num( "Y", 0 ) );
		it.w = static_cast<float>( f.num( "W", 0 ) ); it.h = static_cast<float>( f.num( "H", 0 ) );
		it.arg = f.num( "Arg", 0 ); it.mask = f.num( "Mask", 0 ); it.gap = f.num( "Gap", 1 ); it.flagW = f.num( "FlagW", 0 ); it.flagH = f.num( "FlagH", 0 );
		if ( it.k == K::Tab ) it.arg = std::clamp( it.arg, 0L, 3L );
		else if ( it.k == K::Sub ) it.arg = std::clamp( it.arg, 0L, 31L );
		else if ( it.k == K::Strike ) it.arg = std::clamp( it.arg, 0L, static_cast<long>( ControlGui::LAST_VEHICLE - 1 ) );
		it.art = f.str( "Art" ); it.over = f.str( "ArtOver" ); it.off = f.str( "ArtOff" ); it.action = f.str( "Action" ); it.flag = f.str( "Flag" ); it.colors = f.str( "Colors" );
			it.down = f.str( "ArtDown" ); it.words = f.str( "Text" ); it.tab = f.str( "Tab" ); it.color = static_cast<std::uint32_t>( f.num( "Color", 0xffffffff ) );
		g_items.push_back( std::move( it ) );
	}
	for ( int i = 0; i < 1024 && f.seekBlock( "Skill" + std::to_string( i ) ); ++i )
		g_jumping[f.str( "Pilot" )] = std::clamp( f.num( "Jumping", 0 ), 0L, 100L );
	Fit l;
	if ( f.seekBlock( "Hud" ) )
			for ( std::size_t at = 0, e = 0; at < f.str( "Damage" ).size(); at = e + 1 )
			{
				const std::string list = f.str( "Damage" );
				e = std::min( list.find( ',', at ), list.size() );
				g_damage.push_back( static_cast<std::uint32_t>( std::strtoul( list.substr( at, e - at ).c_str(), nullptr, 16 ) ) );
			}
	if ( g_damage.size() < 5 ) g_damage = { 0xff00e0a0, 0xfff0e040, 0xfff08020, 0xffe02020, 0xff606060 };
	if ( f.seekBlock( "Hud" ) && NO_ERR == l.f.open( ( std::string( kDir ) + f.str( "Letters" ) ).c_str() ) ) g_font = mc2::shell::readLetters( l );
	g_on = find( K::Map ) && find( K::Squad ) && !g_font.empty();
	if ( !g_on ) g_items.clear();
}

void CampaignHud::place( ControlGui& gui )
{
	const int W = std::max( 1, Environment.drawableWidth ), H = std::max( 1, Environment.drawableHeight );   // window pixels; the game's canvas may be another size
	g_fx = static_cast<float>( Environment.screenWidth ) / static_cast<float>( W );
	g_fy = static_cast<float>( Environment.screenHeight ) / static_cast<float>( H );
	g_scale = std::max( 1, static_cast<int>( std::lround( H / 540.0 ) ) );
	const float s = static_cast<float>( g_scale );
	g_hot.clear();
	g_frame = {};
	// MC2's support buttons that the file does not place are gone: their stock rects would be invisible and still take clicks
	for ( int i = 0; i < ControlGui::LAST_VEHICLE; ++i )
		for ( auto& corner : gui.vehicleButtons[i].location ) corner.x = corner.y = -100.f;
	for ( auto& it : g_items )
	{
		it.at = { it.x * s, it.y * s, ( it.x + it.w ) * s, ( it.y + it.h ) * s };
		if ( it.k == K::Image && it.art == "mfdmwn00.png" ) g_frame = it.at;
		if ( it.k == K::Image && it.art.starts_with( "tabs_" ) ) g_hot.push_back( it.at );
		if ( it.k == K::Map )
		{
			g_map = it.at;
			const GUI_RECT r = g_tab == 0 ? logical( it.at ) : GUI_RECT{ 0, 0, 0, 0 };
			gui.tacMap.setPos( r );
		}
		if ( it.k == K::Strike )
		{
			auto& b = gui.vehicleButtons[it.arg];
							const GUI_RECT r = logical( it.at );
				b.location[0].x = b.location[1].x = static_cast<float>( r.left ); b.location[2].x = b.location[3].x = static_cast<float>( r.right );
				b.location[0].y = b.location[3].y = static_cast<float>( r.top ); b.location[1].y = b.location[2].y = static_cast<float>( r.bottom );
		}
	}
	g_hot.push_back( g_frame );
	// the squad bar: bottom left, a run for each force group, a flag over each run
	if ( const It* sq = find( K::Squad ) )
	{
		const float cw = sq->w * s, ch = sq->h * s, gap = static_cast<float>( sq->gap ) * s, top = H - ch;
		float x = 0;
		int last = -2;
		auto& bar = gui.forceGroupBar;
		g_squad = { 0, top - ( sq->flagH + 2 ) * s, 0, static_cast<float>( H ) };
		for ( int i = 0; i < MAX_ICONS; ++i )
		{
			const int g = i < bar.iconCount ? groupOf( bar.icons[i] ) : last;
			if ( i && g != last ) x += 3 * s;
			last = g;
			ForceGroupIcon::selectionRect[i] = logical( { x, top, x + cw, top + ch } );
			x += cw + gap;
			if ( i < bar.iconCount ) g_squad.r = x;
		}
		g_hot.push_back( g_squad );
	}
}

// What an item shows: its tab, the DATA view and the palette's state.
static bool shown( const It& it )
{
	if ( !it.tab.empty() && it.tab != std::string( 1, "mdbs"[g_tab] ) ) return false;
	if ( ( it.mask & 15 ) && !( ( it.mask >> g_sub ) & 1 ) ) return false;
	return !( ( it.mask & 16 ) && !g_open );
}

// what a palette click did, for the proof logs: the first selected unit's range and the three toggles
static void logOrders( ControlGui& gui, int cmd )
{
	int range = -9, n = 0, queued = -1;
	if ( Team::home )
		for ( int i = 0; i < Team::home->getRosterSize(); ++i )
			if ( Mover* m = Team::home->getMover( i ); m && m->isSelected() && n++ == 0 ) { range = m->attackRange; if ( m->getPilot() ) queued = m->getPilot()->getNumTacOrdersQueued(); }
	mc2::fmt::print_out( "[MC1HUD] cmd {} selected={} range={} guard={} run={} jump={} queued={}\n", cmd, n, range, gui.getGuard() ? 1 : 0, gui.getRun() ? 1 : 0, gui.getJump() ? 1 : 0, queued );
}

void CampaignHud::update( ControlGui& gui )
{
	const int mx = mouseX(), my = mouseY();
	// a click (the button released, no drag): the tabs, the palette, the DATA views, the list arrows
	if ( userInput->leftMouseReleased() && !userInput->isLeftDrag() && !userInput->wasLeftDrag() )
		for ( auto it = g_items.rbegin(); it != g_items.rend(); ++it )   // the last drawn is on top
		{
			if ( !shown( *it ) || !it->at.has( mx, my ) ) continue;
			bool used = true;
			if ( it->k == K::Tab ) { g_tab = static_cast<int>( it->arg ); g_scroll = 0; }
			else if ( it->k == K::Palette ) g_open = !g_open;
			else if ( it->k == K::Cmd )   // STOP has no button here (MC2's sits at a place the display does not draw): shift + the magnifier is the same order
			{
				const bool stop = it->arg == ControlGui::INFO_COMMAND && ( userInput->getKeyDown( KEY_LSHIFT ) || userInput->getKeyDown( KEY_RSHIFT ) );
				const int cmd = stop ? static_cast<int>( ControlGui::STOP_COMMAND ) : static_cast<int>( it->arg );
				gui.handleClick( cmd );
				logOrders( gui, cmd );
			}
			else if ( it->k == K::Sub ) { g_sub = static_cast<int>( it->arg ); g_scroll = 0; }
			else if ( it->k == K::Scroll ) g_scroll = std::max( 0, g_scroll + 2 * static_cast<int>( it->arg ) );
			else used = false;
			if ( used ) break;
		}
	// the map pad: the arrows scroll and the two round buttons zoom, while the button is held (what the keys do every frame)
	const bool held = gos_GetKeyStatus( KEY_LMOUSE ) == KEY_PRESSED || gos_GetKeyStatus( KEY_LMOUSE ) == KEY_HELD;
	if ( !held ) return;
	auto* mgr = MissionInterfaceManager::instance();
	for ( auto it = g_items.rbegin(); it != g_items.rend(); ++it )   // only the topmost shown item takes the press
	{
		if ( !shown( *it ) || !it->at.has( mx, my ) ) continue;
		if ( it->k != K::Push ) return;
		if ( it->action == "up" ) mgr->scrollUp(); else if ( it->action == "down" ) mgr->scrollDown();
		else if ( it->action == "left" ) mgr->scrollLeft(); else if ( it->action == "right" ) mgr->scrollRight();
		else if ( it->action == "zoom_in" ) mgr->zoomIn(); else if ( it->action == "zoom_out" ) mgr->zoomOut();
		return;
	}
}

bool CampaignHud::inRegion( int x, int y )
{
		return std::ranges::any_of( g_hot, [&]( const Rc& r ) { return r.has( static_cast<int>( x / g_fx ), static_cast<int>( y / g_fy ) ); } );
}

bool CampaignHud::overMap( int x, int y ) { return g_tab == 0 && g_map.has( static_cast<int>( x / g_fx ), static_cast<int>( y / g_fy ) ); }

void CampaignHud::render( ControlGui& gui )
{
	const bool prevExempt = gos_GetHudScaleExempt();
	const int prevCanvas = gos_GetHudCanvasExemptMode();
	gos_SetHudScaleExempt( true );
	gos_SetHudCanvasExemptMode( 1 );
	const float s = static_cast<float>( g_scale );
	const int mx = mouseX(), my = mouseY();
	const mc2::StrikeCounts& strikes = LogisticsData::instance->strikes;

	if ( g_tab == 0 ) gui.tacMap.render();
	auto& bar0 = gui.forceGroupBar;
	ForceGroupIcon* chosen = nullptr;   // the first selected unit: the DATA tab shows it
	for ( int i = 0; i < bar0.iconCount && !chosen; ++i )
		if ( bar0.icons[i] && bar0.icons[i]->unit && mc2::render_view::hud().mover( bar0.icons[i]->unit ).selected ) chosen = bar0.icons[i];
	for ( const auto& it : g_items )
	{
		const float w = it.at.r - it.at.l, h = it.at.b - it.at.t;
		if ( !shown( it ) ) continue;
		const bool in = it.at.has( mx, my );
		if ( it.k == K::Image ) quad( tex( it.art ), it.at.l, it.at.t, w, h );
		else if ( it.k == K::Text ) text( it.at.l, it.at.t, it.words, it.color );
		else if ( it.k == K::Strike )
		{
			auto& b = gui.vehicleButtons[it.arg];
			const bool on = strikes.left[it.arg] > 0 && ( b.isEnabled() || ( b.state & ControlButton::PRESSED ) );   // lit with a count to call, dark without
			quad( tex( on ? it.art : it.off ), it.at.l, it.at.t, w, h );
			char n[8];
			std::snprintf( n, sizeof n, "%02ld", std::clamp( strikes.left[it.arg], 0L, 99L ) );
			text( it.at.l + 18 * s, it.at.t + 7 * s, n, on ? 0xffffffff : 0xff3a8080 );
		}
		else if ( it.k == K::Push )
		{
			const bool held = gos_GetKeyStatus( KEY_LMOUSE ) == KEY_HELD || gos_GetKeyStatus( KEY_LMOUSE ) == KEY_PRESSED;
			quad( tex( in && held && !it.down.empty() ? it.down : in ? it.over : it.art ), it.at.l, it.at.t, w, h );
		}
		else if ( it.k == K::Palette )   // the arrow at the bar's left: right = closed, down = open
			quad( tex( g_open ? it.over : it.art ), it.at.l + 6 * s, it.at.t + 4 * s, 9 * s, 9 * s );
		else if ( it.k == K::Cmd )   // a button of the palette: lit while its order is on
		{
			auto* b = gui.getButton( static_cast<int>( it.arg ) );
			const bool on = b && ( b->state & ControlButton::PRESSED ), able = b && b->isEnabled();
			quad( tex( on || ( in && able ) ? it.down : it.art ), it.at.l, it.at.t, w, h, able ? 0xffffffff : 0xff707070 );
		}
		else if ( it.k == K::Sub )
			quad( tex( g_sub == it.arg ? it.down : it.art ), it.at.l, it.at.t, w, h );
		else if ( it.k == K::Pilot && chosen )
			chosen->renderPilotIcon( it.at.l * g_fx, it.at.t * g_fy, it.at.r * g_fx, it.at.b * g_fy );
		else if ( it.k == K::Skills && chosen && chosen->unit->getPilot() )   // GUNNERY PILOTING JUMPING SENSORS: the bars' left ends are at X, a bar is W wide at 100
		{
			auto* pilot = chosen->unit->getPilot();
			const auto jump = mc2::shell::jumpingSkill( g_jumping, mc2::str::ascii_lower( pilot->getPortraitKey() ), []( const std::string& path ) {
				File file;
				if ( !fileExists( path.c_str() ) || file.open( path.c_str() ) != NO_ERR || file.fileSize() > 12 ) return std::string{};
				const long size = static_cast<long>( file.fileSize() );
				unsigned char text[12];
				if ( size <= 0 || file.read( text, size ) != size ) return std::string{};
				return std::string( reinterpret_cast<const char*>( text ), size );
			} );
			const float v[4] = { pilot->getSkill( MWS_GUNNERY ) / 100.f, pilot->getSkill( MWS_PILOTING ) / 100.f,
				jump / 100.f, pilot->getSkill( MWS_SENSORS ) / 100.f };
			for ( int k = 0; k < 4; ++k ) quad( 0, it.at.l, it.at.t + k * it.arg * s, w * std::clamp( v[k], 0.f, 1.f ), h, g_damage[0] );
		}
		else if ( it.k == K::Rep && chosen )   // the unit's drawing: the base lines, then its parts in the colour of their armour
		{
			const std::string name = chassisName( chosen->unit );
			const DWORD base = tex( "rep_" + name + ".png" );
			if ( !base )
			{
				static std::map<std::string, bool> told;
				if ( !told[name] ) { told[name] = true; mc2::fmt::print_out( "[MC1HUD] no chassis drawing for '{}'\n", name ); }
			}
			else
			{
				quad( base, it.at.l, it.at.t, w, h );
				if ( const DWORD t = tex( "repp_" + name + ".png" ) )
					for ( int i = 0; i < 8; ++i )   // a whole part stays the line colour, as in MC1; only hurt parts take theirs
						if ( const int lv = partLevel( chosen->unit, i, g_sub == 3 ? Facing::Rear : g_sub == 1 ? Facing::Front : Facing::Both ) ) quad( t, it.at.l, it.at.t, w, h, g_damage[lv], i / 8.f, 0, ( i + 1 ) / 8.f, 1 );
			}
		}
		else if ( it.k == K::List )   // BRIEFING: the objectives with their state; SALVAGE: what the mission has left to take
		{
			std::vector<std::pair<std::string, std::uint32_t>> rows;
			if ( g_tab == 2 )
			{
				ObjectiveUiRow ob[100];
				for ( int i = 0, n = gui.gatherObjectiveRows( ob, 100 ); i < n; ++i )
				{
					std::string d = ob[i].description;
					for ( char& ch : d ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) );
					rows.emplace_back( ( ob[i].primary ? "* " : "- " ) + d + ( ob[i].succeeded ? "  DONE" : ob[i].failed ? "  FAILED" : "" ), ob[i].succeeded ? g_damage[0] : ob[i].failed ? g_damage[3] : 0xffe0e0e0u );
				}
			}
			else if ( g_tab == 1 )   // PAYLOAD: the selected unit's weapons
			{
				if ( chosen && chosen->unit && chosen->unit->isMover() )
				{
					Mover* mv = static_cast<Mover*>( chosen->unit );
					for ( int w = mv->numOther; w < mv->numOther + mv->numWeapons && w < MAX_MOVER_INVENTORY_ITEMS; ++w )
					{
						const int id = mv->inventory[w].masterID;
						if ( id < 0 || id >= MasterComponent::numComponents ) continue;
						std::string d = MasterComponent::masterList[id].getName();
						for ( char& ch : d ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) );
						rows.emplace_back( d, mv->inventory[w].disabled ? g_damage[3] : 0xffe0e0e0u );
					}
				}
			}
			else
			{
				// MC1 settles only enemy 'Mechs. The ordinary salvage screen's
				// optional vehicle rows never reach this campaign's inventory.
				const bool mc1 = PlayerFrontEnd::activeModId() == "mc1_campaign" && !LogisticsData::instance->isSingleMission();
				for ( int i = 0; i < ObjectManager->numMechs; ++i )
				{
					BattleMech* m = ObjectManager->getMech( i );
					if ( !m ) continue;
					if ( mc1 )
					{
						if ( !mc2::shell::salvageVariant( m ) ) continue;
					}
					else
					{
						LogisticsVariant* v = LogisticsData::instance->getVariant( m->variantName ).transform( []( auto ref ) { return &ref.get(); } ).value_or( nullptr );
						if ( m->prizeWreck || m->moveLevel == 2 || !mc2wreck::salvageable( m->isDisabled(), m->isDestroyed(), m->causeOfDeath, false ) || LogisticsData::instance->footHidden( v ) ) continue;
					}
					std::string d = m->variantName;
					for ( char& ch : d ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) );
					rows.emplace_back( d, g_damage[0] );
				}
				for ( int i = 0; !mc1 && i < ObjectManager->numVehicles; ++i )
					if ( LogisticsVariant* v = SalvageMechScreen::vehicleRowVariant( ObjectManager->getVehicle( i ) ) )
					{
						std::string d = v->getName();
						for ( char& ch : d ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) );
						rows.emplace_back( d, g_damage[0] );
					}
			}
			const int step = ( g_font.empty() ? 8 : g_font[0].height ) + 2, room = static_cast<int>( it.h ) / step;
			std::vector<std::pair<std::string, std::uint32_t>> lines;
			for ( const auto& [t, c] : rows ) for ( const auto& l : wrap( t, static_cast<int>( it.w ) ) ) lines.emplace_back( l, c );
			g_scroll = std::clamp( g_scroll, 0, std::max( 0, static_cast<int>( lines.size() ) - room ) );
			for ( int i = 0; i < room && g_scroll + i < static_cast<int>( lines.size() ); ++i )
				text( it.at.l, it.at.t + i * step * s, lines[g_scroll + i].first, lines[g_scroll + i].second );
		}
	}

	// the squad bar
	if ( const It* sq = find( K::Squad ) )
	{
		auto& bar = gui.forceGroupBar;
		int last = -2;
		for ( int i = 0; i < bar.iconCount; ++i )
		{
			ForceGroupIcon* ic = bar.icons[i];
			if ( !ic || !ic->unit ) continue;
			const auto& row = mc2::render_view::hud().mover( ic->unit );
			// the cell in window pixels (selectionRect holds the game's canvas)
			const float x = static_cast<float>( ForceGroupIcon::selectionRect[i].left ) / g_fx, y = static_cast<float>( ForceGroupIcon::selectionRect[i].top ) / g_fy;
			const int g = groupOf( ic );
			const std::uint32_t col = lineColor( *sq, g );
			if ( g != last && g >= 1 && g <= 4 )   // the flag over the first cell of a run; its line runs from the flag's edge over the run's cells
			{
				const float fy = y - ( sq->flagH + 2 ) * s;
				quad( tex( sq->flag + std::to_string( g ) + ".png" ), x, fy, sq->flagW * s, sq->flagH * s );
				int j = i; while ( j + 1 < bar.iconCount && groupOf( bar.icons[j + 1] ) == g ) ++j;
				const float end = static_cast<float>( ForceGroupIcon::selectionRect[j].right ) / g_fx;
				quad( 0, x + sq->flagW * s, fy + ( sq->flagH - 3 ) * s / 2, end - x - sq->flagW * s, 3 * s, col );
			}
			last = g;
			quad( tex( sq->art ), x, y, sq->w * s, sq->h * s );
			quad( 0, x + 2 * s, y + 2 * s, 48 * s, 8 * s, g >= 1 && g <= 4 ? col : 0xfffc0000 );
			quad( 0, x + 2 * s, y + 11 * s, 24 * s, 2 * s, 0xff000000 );
			quad( 0, x + 2 * s, y + 11 * s, 24 * s * std::clamp( row.health, 0.f, 1.f ), s, 0xff00a400 );
			quad( 0, x + 2 * s, y + 12 * s, 24 * s * std::clamp( row.health, 0.f, 1.f ), s, 0xff006400 );
			if ( row.pilotWounds >= 0 )   // the pilot's wounds: six pips, one gone for each
				for ( int k = 0; k < 6; ++k ) quad( 0, x + ( 28 + 3 * k ) * s, y + 11 * s, 2 * s, 2 * s, k < 6 - std::min<int>( 6, row.pilotWounds ) ? col : 0xff0c2828 );
			std::string name = row.pilotName;
			for ( char& ch : name ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) );
			text( x + 4 * s, y + 2 * s, name.substr( 0, 8 ), 0xffffffff );
			const float shade = row.shutdown ? 0.4f : 1.f;
			damagePicture( *ic, ic->unit, x + 2 * s, y + 14 * s, s );
			ic->renderPilotIcon( x * g_fx + 28 * s * g_fx, ( y + 14 * s ) * g_fy, x * g_fx + 50 * s * g_fx, ( y + 44 * s ) * g_fy );
			if ( row.shutdown ) quad( 0, x + 2 * s, y + 14 * s, 48 * s, 30 * s, static_cast<std::uint32_t>( 255 * ( 1 - shade ) ) << 24 );
			if ( row.selected )
			{
				const std::uint32_t w = 0xffffffff;
				quad( 0, x, y, sq->w * s, s, w ); quad( 0, x, y + ( sq->h - 1 ) * s, sq->w * s, s, w );
				quad( 0, x, y, s, sq->h * s, w ); quad( 0, x + ( sq->w - 1 ) * s, y, s, sq->h * s, w );
			}
		}
	}
	gos_SetHudCanvasExemptMode( prevCanvas );
	gos_SetHudScaleExempt( prevExempt );
}
