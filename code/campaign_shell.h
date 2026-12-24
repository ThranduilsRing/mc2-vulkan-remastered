#pragma once
// Between-mission screens a campaign mod brings itself (docs/campaign-shell.md): data/ui/shell/<screen>.fit names the picture, places, texts and
// clicks of the original's screen; code/campaign_shell.cpp draws it and calls the logistics code we already have. No file = our own screen.
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "mc2str.h"

class LogisticsScreen;

namespace mc2::shell {

enum class Kind { Bad, Image, Text, Button, List, Bar, Map, Model, Rect };

struct Item
{
	Kind kind = Kind::Bad;
	std::string name, row, source, text, file, art, artOver, action, show;
	long x = 0, y = 0, w = 0, h = 0;
	long rowW = 0, rowH = 0, cols = 1;      // List: size of one cell, cells per line
	long size = 10, align = 0, max = 100;   // text height in page pixels; 0 left, 1 right, 2 centre; Bar: value that fills it
	std::uint32_t color = 0xffffffff;
};

struct Page
{
	long width = 640, height = 480, music = -1;
	bool salvage = false;                   // result: the page settles the mission itself, our salvage and pilot pages stay away
	std::string background, skip, include, font = "roboto";
	std::vector<Item> items;
};

struct Rect { float x = 0, y = 0, w = 0, h = 0; bool has( float px, float py ) const { return px >= x && py >= y && px < x + w && py < y + h; } };

// A part several pages share (the original's menu column) lies under the page's own items.
inline void include( Page& page, Page part )
{
	part.items.insert( part.items.end(), std::make_move_iterator( page.items.begin() ), std::make_move_iterator( page.items.end() ) );
	page.items = std::move( part.items );
}

// A line of a text may begin with its own colour, "#ff8000 words", or colour and centring, "#ff8000|words".
struct Paragraph { std::string_view text; std::uint32_t color; int align; };
inline Paragraph paragraph( std::string_view line, std::uint32_t color, int align )
{
	if ( line.size() < 8 || line[0] != '#' || ( line[7] != ' ' && line[7] != '|' ) ) return { line, color, align };
	std::uint32_t rgb = 0;
	if ( const auto r = std::from_chars( line.data() + 1, line.data() + 7, rgb, 16 ); r.ec != std::errc() || r.ptr != line.data() + 7 ) return { line, color, align };
	return { line.substr( 8 ), 0xff000000u | rgb, line[7] == '|' ? 2 : align };
}

// The page keeps its own shape in the middle of the window.
struct Fit
{
	float scale = 1, ox = 0, oy = 0;
	Rect at( float x, float y, float w, float h ) const { return { ox + x * scale, oy + y * scale, w * scale, h * scale }; }
};
inline Fit fitPage( long width, long height, float windowW, float windowH )
{
	if ( width <= 0 || height <= 0 || windowW <= 0 || windowH <= 0 ) return {};
	const float s = std::min( windowW / static_cast<float>( width ), windowH / static_cast<float>( height ) );
	return { s, ( windowW - static_cast<float>( width ) * s ) / 2, ( windowH - static_cast<float>( height ) * s ) / 2 };
}

inline Kind kindOf( std::string_view t )
{
	constexpr std::string_view names[] = { "", "image", "text", "button", "list", "bar", "map", "model", "rect" };
	for ( int i = 1; i < static_cast<int>( std::size( names ) ); ++i )
		if ( t == names[i] ) return static_cast<Kind>( i );
	return Kind::Bad;
}

// "{key}" becomes look( key ); an open brace without its partner stays as it is.
template <class Look> std::string expand( std::string_view in, Look&& look )
{
	std::string out;
	while ( !in.empty() )
	{
		const auto a = in.find( '{' ), b = in.find( '}', a == in.npos ? 0 : a );
		if ( a == in.npos || b == in.npos ) return out.append( in );
		out.append( in.substr( 0, a ) ).append( look( in.substr( a + 1, b - a - 1 ) ) );
		in.remove_prefix( b + 1 );
	}
	return out;
}

// Show="{tab}=mechs", "!{pilot}" or "{pilot}"; empty = always.
template <class Look> bool shown( std::string_view rule, Look&& look )
{
	if ( rule.empty() ) return true;
	const bool no = rule.front() == '!';
	if ( no ) rule.remove_prefix( 1 );
	bool yes;
	if ( const auto eq = rule.find( '=' ); eq != rule.npos )
		yes = expand( rule.substr( 0, eq ), look ) == expand( rule.substr( eq + 1 ), look );
	else
	{
		const std::string v = expand( rule, look );
		yes = !v.empty() && v != "0";
	}
	return yes != no;
}

// File: seekBlock( name ) -> bool, str( key ) -> string, num( key, fallback ) -> long. The items end at the first missing number.
template <class File> bool readPage( File& f, Page& page, std::string& why )
{
	page = {};
	if ( !f.seekBlock( "Shell" ) ) { why = "no [Shell] block"; return false; }
	page.width = f.num( "Width", 640 );
	page.height = f.num( "Height", 480 );
	page.music = f.num( "Music", -1 );
	page.salvage = f.num( "Salvage", 0 ) != 0;
	page.background = f.str( "Background" );
	page.skip = f.str( "Skip" );
	page.include = f.str( "Include" );
	if ( const std::string font = f.str( "Font" ); !font.empty() ) page.font = font;
	if ( page.width < 1 || page.height < 1 || page.width > 8192 || page.height > 8192 ) { why = "bad Width or Height"; return false; }
	for ( int i = 0; i < 1024 && f.seekBlock( "Item" + std::to_string( i ) ); ++i )
	{
		Item it;
		it.kind = kindOf( f.str( "Type" ) );
		if ( it.kind == Kind::Bad ) { why = "Item" + std::to_string( i ) + ": unknown Type"; return false; }
		it.name = f.str( "Name" );     it.row = f.str( "Row" );         it.source = f.str( "Source" );
		it.text = f.str( "Text" );     it.file = f.str( "File" );       it.show = f.str( "Show" );
		it.art = f.str( "Art" );       it.artOver = f.str( "ArtOver" ); it.action = f.str( "Action" );
		it.x = f.num( "X", 0 );        it.y = f.num( "Y", 0 );          it.w = f.num( "W", 0 );   it.h = f.num( "H", 0 );
		it.cols = std::max( 1L, f.num( "Cols", 1 ) );
		it.rowW = f.num( "RowW", it.w / it.cols );
		it.rowH = f.num( "RowH", 0 );
		it.size = f.num( "Size", 10 ); it.align = f.num( "Align", 0 );  it.max = std::max( 1L, f.num( "Max", 100 ) );
		it.color = 0xff000000u | static_cast<std::uint32_t>( f.num( "Color", 0xffffff ) );
		if ( it.w < 1 || it.h < 1 || ( it.kind == Kind::List && ( it.rowH < 1 || it.rowW < 1 ) ) ) { why = "Item" + std::to_string( i ) + ": no size"; return false; }
		page.items.push_back( std::move( it ) );
	}
	if ( page.items.empty() ) { why = "no [Item0]"; return false; }
	return true;
}

// The screen `name` of the running solo campaign's mod; null when the mod brings none (then ours is used) or its file is bad (logged).
std::unique_ptr<LogisticsScreen> open( std::string_view name, bool lost = false );
bool settles( const LogisticsScreen* page );   // a result page with Salvage = 1: nothing of ours follows it
void grantStart();                             // units, pilots and money of data/ui/shell/start.fit, block [<first mission>]
// A page must have a button that leaves it: `next` on the result page, `launch`, `mainmenu` or `go:` on the others.
inline bool hasWayOut( const Page& page, bool result )
{
	return std::ranges::any_of( page.items, [result]( const Item& it ) {
		return result ? it.action == "next" : it.action == "launch" || it.action == "mainmenu" || it.action.starts_with( "go:" );
	} );
}

// [Variants] of a purchase file: a listed chassis that has a name here is sold in the named variants only.
struct NamedVariants
{
	std::vector<std::string> names;
	bool has( const auto& v ) const { return std::ranges::any_of( names, [&]( const std::string& n ) { return mc2::str::iequals( n, v.getName() ); } ); }
	bool sells( const auto& v, const auto& all ) const
	{
		return names.empty() || has( v ) || std::ranges::none_of( all, [&]( const auto& o ) { return mc2::str::iequals( o->getFileName(), v.getFileName() ) && has( *o ); } );
	}
	void mark( auto& v ) const { v.named = v.named || has( v ); }   // several files may be on sale at once: a name in one of them counts
};

// Pictures, texts and included pages stay in the mod's data/ui/shell.
inline bool inFolder( std::string_view file )
{
	return file.find( ".." ) == file.npos && file.find( ':' ) == file.npos && !file.starts_with( '/' ) && !file.starts_with( '\\' );
}

std::string_view nameOfCell( int x, int y );   // logistics grid cell -> screen name, "" = never from a mod
struct Cell { int x = -1, y = -1; };
Cell takeJump();                               // where a finished shell screen goes next (LogisticsScreen::JUMP)

}  // namespace mc2::shell
