#include "campaign_hud.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>
#include "campaign_shell.h"
#include "call_in_rp.h"
#include "controlgui.h"
#include "forcegroupbar.h"
#include "gametacmap.h"
#include "inifile.h"
#include "logisticsdata.h"
#include "mechicon.h"
#include "missiongui.h"
#include "multplyr.h"
#include "render_view.h"
#include "texture_assets.h"
#include "texture_ref.h"
#include "userinput.h"
#include "Gates/render_options.h"

namespace {
constexpr const char* kDir = "data/ui/hud/";
struct Rc { float l = 0, t = 0, r = 0, b = 0; bool has( int x, int y ) const { return x >= l && x < r && y >= t && y < b; } };
enum class K { Image, Map, Strike, Push, Squad };
struct It { K k = K::Image; float x = 0, y = 0, w = 0, h = 0; long arg = 0, gap = 0, flagW = 0, flagH = 0; std::string art, over, off, action, flag, colors; Rc at; };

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
bool g_on = false, g_known = false;
int g_scale = 1;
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
	v[0].x = v[1].x = std::round( x ); v[2].x = v[3].x = std::round( x + w );
	v[0].y = v[3].y = std::round( y ); v[1].y = v[2].y = std::round( y + h );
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

int CampaignHud::groupOf( const ForceGroupIcon* ic )
{
	if ( !ic || !ic->unit ) return -1;
	int g = -1;
	for ( int i = 0; i < 10; ++i ) if ( mc2::render_view::hud().mover( ic->unit ).groups & ( 1u << i ) ) g = i == 0 ? 10 : i;
	return g;
}

namespace {
const It* find( K k ) { for ( const auto& it : g_items ) if ( it.k == k ) return &it; return nullptr; }
}   // namespace

bool CampaignHud::active() { return g_on; }

void CampaignHud::load()
{
	g_on = false; g_items.clear(); g_font.clear(); g_hot.clear();
	if ( !wanted() ) return;
	Fit f;
	if ( NO_ERR != f.f.open( ( std::string( kDir ) + "hud.fit" ).c_str() ) ) return;
	for ( int i = 0; f.seekBlock( "Item" + std::to_string( i ) ); ++i )
	{
		It it;
		const std::string kind = f.str( "Kind" );
		it.k = kind == "map" ? K::Map : kind == "strike" ? K::Strike : kind == "push" ? K::Push : kind == "squad" ? K::Squad : K::Image;
		it.x = static_cast<float>( f.num( "X", 0 ) ); it.y = static_cast<float>( f.num( "Y", 0 ) );
		it.w = static_cast<float>( f.num( "W", 0 ) ); it.h = static_cast<float>( f.num( "H", 0 ) );
		it.arg = f.num( "Arg", 0 ); it.gap = f.num( "Gap", 1 ); it.flagW = f.num( "FlagW", 0 ); it.flagH = f.num( "FlagH", 0 );
		it.art = f.str( "Art" ); it.over = f.str( "ArtOver" ); it.off = f.str( "ArtOff" ); it.action = f.str( "Action" ); it.flag = f.str( "Flag" ); it.colors = f.str( "Colors" );
		g_items.push_back( std::move( it ) );
	}
	Fit l;
	if ( f.seekBlock( "Hud" ) && NO_ERR == l.f.open( ( std::string( kDir ) + f.str( "Letters" ) ).c_str() ) ) g_font = mc2::shell::readLetters( l );
	g_on = find( K::Map ) && find( K::Squad ) && !g_font.empty();
	if ( !g_on ) g_items.clear();
}

void CampaignHud::place( ControlGui& gui )
{
	const int H = Environment.screenHeight;
	g_scale = std::max( 1, static_cast<int>( std::lround( H / 540.0 ) ) );
	const float s = static_cast<float>( g_scale );
	g_hot.clear();
	g_frame = {};
	for ( auto& it : g_items )
	{
		it.at = { it.x * s, it.y * s, ( it.x + it.w ) * s, ( it.y + it.h ) * s };
		if ( it.k == K::Image && it.art == "mfdmwn00.png" ) g_frame = it.at;
		if ( it.k == K::Image && it.art.starts_with( "tabs_" ) ) g_hot.push_back( it.at );
		if ( it.k == K::Map )
		{
			g_map = it.at;
			const GUI_RECT r = { static_cast<long>( it.at.l ), static_cast<long>( it.at.t ), static_cast<long>( it.at.r ), static_cast<long>( it.at.b ) };
			gui.tacMap.setPos( r );
		}
		if ( it.k == K::Strike )
		{
			auto& b = gui.vehicleButtons[it.arg];
			b.location[0].x = b.location[1].x = it.at.l; b.location[2].x = b.location[3].x = it.at.r;
			b.location[0].y = b.location[3].y = it.at.t; b.location[1].y = b.location[2].y = it.at.b;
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
			ForceGroupIcon::selectionRect[i] = { static_cast<long>( x ), static_cast<long>( top ), static_cast<long>( x + cw ), static_cast<long>( top + ch ) };
			x += cw + gap;
			if ( i < bar.iconCount ) g_squad.r = x;
		}
		g_hot.push_back( g_squad );
	}
}

void CampaignHud::update( ControlGui& gui )
{
	// the map pad: the arrows scroll and the two round buttons zoom, while the button is held (what the keys do every frame)
	const bool held = gos_GetKeyStatus( KEY_LMOUSE ) == KEY_PRESSED || gos_GetKeyStatus( KEY_LMOUSE ) == KEY_HELD;
	if ( !held ) return;
	auto* mgr = MissionInterfaceManager::instance();
	for ( const auto& it : g_items )
		if ( it.k == K::Push && it.at.has( userInput->getMouseX(), userInput->getMouseY() ) )
		{
			if ( it.action == "up" ) mgr->scrollUp(); else if ( it.action == "down" ) mgr->scrollDown();
			else if ( it.action == "left" ) mgr->scrollLeft(); else if ( it.action == "right" ) mgr->scrollRight();
			else if ( it.action == "zoom_in" ) mgr->zoomIn(); else if ( it.action == "zoom_out" ) mgr->zoomOut();
		}
}

bool CampaignHud::inRegion( int x, int y )
{
	return std::ranges::any_of( g_hot, [&]( const Rc& r ) { return r.has( x, y ); } );
}

bool CampaignHud::overMap( int x, int y ) { return g_map.has( x, y ); }

void CampaignHud::render( ControlGui& gui )
{
	const bool prevExempt = gos_GetHudScaleExempt();
	const int prevCanvas = gos_GetHudCanvasExemptMode();
	gos_SetHudScaleExempt( true );
	gos_SetHudCanvasExemptMode( 1 );
	const float s = static_cast<float>( g_scale );
	const int mx = userInput->getMouseX(), my = userInput->getMouseY();
	const mc2::StrikeCounts& strikes = LogisticsData::instance->strikes;

	gui.tacMap.render();
	for ( const auto& it : g_items )
	{
		if ( it.k == K::Image ) quad( tex( it.art ), it.at.l, it.at.t, it.at.r - it.at.l, it.at.b - it.at.t );
		else if ( it.k == K::Strike )
		{
			auto& b = gui.vehicleButtons[it.arg];
			const bool off = !b.isEnabled() && !( b.state & ControlButton::PRESSED );
			const bool lit = !off && ( ( b.state & ControlButton::PRESSED ) || it.at.has( mx, my ) );
			quad( tex( off ? it.off : lit ? it.over : it.art ), it.at.l, it.at.t, it.at.r - it.at.l, it.at.b - it.at.t );
			char n[8];
			std::snprintf( n, sizeof n, "%02ld", std::clamp( strikes.left[it.arg], 0L, 99L ) );
			text( it.at.l + 16 * s, it.at.t + 7 * s, n, off ? 0xff30a0a0 : 0xffffffff );
		}
		else if ( it.k == K::Push )
		{
			const bool lit = it.at.has( mx, my ) && ( gos_GetKeyStatus( KEY_LMOUSE ) == KEY_HELD || gos_GetKeyStatus( KEY_LMOUSE ) == KEY_PRESSED );
			quad( tex( lit ? it.over : it.art ), it.at.l, it.at.t, it.at.r - it.at.l, it.at.b - it.at.t );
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
			const GUI_RECT& c = ForceGroupIcon::selectionRect[i];
			const float x = static_cast<float>( c.left ), y = static_cast<float>( c.top );
			const int g = groupOf( ic );
			const std::uint32_t col = lineColor( *sq, g );
			if ( g != last && g >= 1 && g <= 4 )   // the flag over the first cell of a run, the run's line over the cells
			{
				quad( tex( sq->flag + std::to_string( g ) + ".png" ), x, y - ( sq->flagH + 2 ) * s, sq->flagW * s, sq->flagH * s );
				int j = i; while ( j + 1 < bar.iconCount && groupOf( bar.icons[j + 1] ) == g ) ++j;
				quad( 0, x, y - 2 * s, static_cast<float>( ForceGroupIcon::selectionRect[j].right ) - x, 2 * s, col );
			}
			last = g;
			quad( tex( sq->art ), x, y, sq->w * s, sq->h * s );
			quad( 0, x + 2 * s, y + 2 * s, 48 * s, 8 * s, g >= 1 && g <= 4 ? col : 0xfffc0000 );
			quad( 0, x + 2 * s, y + 11 * s, 48 * s, 2 * s, 0xff000000 );
			quad( 0, x + 2 * s, y + 11 * s, 46 * s * std::clamp( row.health, 0.f, 1.f ), s, 0xff00a400 );
			quad( 0, x + 2 * s, y + 12 * s, 46 * s * std::clamp( row.health, 0.f, 1.f ), s, 0xff006400 );
			std::string name = row.pilotName;
			for ( char& ch : name ) ch = static_cast<char>( std::toupper( static_cast<unsigned char>( ch ) ) );
			text( x + 4 * s, y + 2 * s, name.substr( 0, 8 ), 0xffffffff );
			const float shade = row.shutdown ? 0.4f : 1.f;
			ic->renderUnitIcon( x + 2 * s, y + 14 * s, x + 27 * s, y + 44 * s );
			ic->renderPilotIcon( x + 28 * s, y + 14 * s, x + 50 * s, y + 44 * s );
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
