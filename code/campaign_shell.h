#pragma once
// Between-mission screens a campaign mod brings itself (docs/campaign-shell.md): data/ui/shell/<screen>.fit names the picture, places, texts and
// clicks of the original's screen; code/campaign_shell.cpp draws it and calls the logistics code we already have. No file = our own screen.
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "mc2str.h"

class LogisticsScreen;
class BattleMech;
class LogisticsVariant;

namespace mc2::shell {

// A restored lance can have a hole where a pack update removed a chassis.
// Preserve the other saved positions, even when the list is out of slot order.
inline int firstFreeSlot( const auto& lance, int places )
{
	for ( int slot = 1; slot <= places; ++slot )
		if ( std::ranges::none_of( lance, [slot]( auto* unit ) { return unit->getForceGroup() == slot; } ) )
			return slot;
	return 0;
}

enum class Kind { Bad, Image, Text, Button, List, Bar, Map, Model, Rect, Movie, Thumb };   // Thumb: the moving part of a scroll bar, for the list or text named by Source

struct Item
{
	Kind kind = Kind::Bad;
	std::string name, row, source, text, file, art, artOver, action, show;
	std::string alt;                        // Image: words in its place when the picture is missing
	std::string font, help;                 // letters of this name (letters.fit) instead of the page's; what `{hover}` says while the mouse is on it
	std::string where;                      // List: only entries this rule holds for
	std::string drag, drop, right;          // List: picture that follows the mouse while an entry is dragged; "list>action;list>action" for what is let go here; action of a right click
	long x = 0, y = 0, w = 0, h = 0;
	long rowW = 0, rowH = 0, cols = 1;      // List: size of one cell, cells per line
	long size = 10, align = 0, max = 100;   // text height in page pixels; 0 left, 1 right, 2 centre; Bar: value that fills it
	std::uint32_t color = 0xffffffff;
	bool shadow = false;
};

// The original's own letters: a picture of 16 x 16 square cells, one per character, and the width of each.
struct Letters
{
	long height = 0, cell = 0;
	std::string art, name;                  // with a name: only for items whose Font says so
	std::array<std::uint8_t, 256> width{};
	long wide( std::string_view words ) const { long n = 0; for ( const char c : words ) n += width[static_cast<std::uint8_t>( c )]; return n; }
};

// Lines of at most `room`, broken at blanks; a word longer than a line is cut.
inline std::vector<std::string> wrapWords( std::string_view words, float room, const Letters& font )
{
	std::vector<std::string> out;
	do
	{
		std::size_t end = 0, blank = 0;
		for ( long n = 0; end < words.size(); ++end )
		{
			if ( words[end] == ' ' && end > 0 && words[end - 1] != ' ' ) blank = end;
			n += font.width[static_cast<std::uint8_t>( words[end] )];
			if ( end > 0 && words[end] != ' ' && static_cast<float>( n ) > room ) break;
		}
		if ( end < words.size() && blank > 0 && words[end] != ' ' ) end = blank;
		out.emplace_back( words.substr( 0, end ) );
		words.remove_prefix( end );
		if ( const auto next = words.find_first_not_of( ' ' ); next != words.npos ) words.remove_prefix( next );
		else words = {};
	} while ( !words.empty() );
	return out;
}

// A one-line list cell cut from a longer text ends in "...": drop letters from the end until the dots fit in `room` letter widths.
inline std::string withDots( std::string text, float room, const Letters& font )
{
	while ( !text.empty() && static_cast<float>( font.wide( text + "..." ) ) > room )
	{
		while ( !text.empty() && ( static_cast<unsigned char>( text.back() ) & 0xc0 ) == 0x80 ) text.pop_back();
		if ( !text.empty() ) text.pop_back();
	}
	return text + "...";
}

// What letting go of an entry of list `from` does: "ready>deploy;own>sell" and from = "own" give "sell".
inline std::string_view dropAction( std::string_view rules, std::string_view from )
{
	while ( !rules.empty() )
	{
		const auto end = std::min( rules.find( ';' ), rules.size() );
		const std::string_view rule = rules.substr( 0, end );
		if ( const auto to = rule.find( '>' ); to != rule.npos && rule.substr( 0, to ) == from ) return rule.substr( to + 1 );
		rules.remove_prefix( std::min( end + 1, rules.size() ) );
	}
	return {};
}

struct Page
{
	long width = 640, height = 480, music = -1;
	bool recover = true;                   // allow automatic salvage when this page settles
	bool workshop = false;                 // one page-local equipment transaction
	bool salvage = false;                   // result: the page settles the mission itself, our salvage and pilot pages stay away
	std::string background, skip, include, font = "roboto", escape = "mainmenu";
	std::string edit;                       // typed letters go into this `var.`
	std::string start, startShow, bullet = "- ";   // action done when the page opens (if startShow holds); stands before each part in the keys `short` ... `other`
	std::vector<Letters> letters;           // the original's letters in every size it has; none = `font`
	std::vector<Item> items;
	const Letters* face( long size, std::string_view named = {} ) const  // the size nearest to the one asked for
	{
		const Letters* best = nullptr;
		for ( const Letters& l : letters )
			if ( l.name == named && ( !best || std::abs( l.height - size ) < std::abs( best->height - size ) ) ) best = &l;
		return best;
	}
};

struct Rect { float x = 0, y = 0, w = 0, h = 0; bool has( float px, float py ) const { return px >= x && py >= y && px < x + w && py < y + h; } };

struct Marker { float x, y; std::size_t number; };

// Hallor04 assigns two objectives to one nav. Give both rows the same pin
// before sorting them, so one number cannot paint over another.
inline std::string debriefMarker( std::vector<Marker>& pins, float x, float y )
{
	if ( !( x >= 0 && x <= 1 && y >= 0 && y <= 1 ) ) return {};
	for ( const auto& pin : pins )
		if ( pin.x == x && pin.y == y ) return std::to_string( pin.number ) + ". ";
	pins.push_back( { x, y, pins.size() + 1 } );
	return std::to_string( pins.back().number ) + ". ";
}

// Scroll of a thumb pulled to the mouse: `seen` lines in sight and `last` the furthest top line, as thumb() has them
inline long thumbScroll( float mouseY, float grab, const Rect& track, long seen, long last )
{
	if ( last < 1 || track.h <= 0 || seen + last <= 0 ) return 0;
	const long at = std::lround( ( mouseY - grab - track.y ) / track.h * static_cast<float>( seen + last ) );
	return std::clamp( at, 0L, last );
}

// The place an arrow key goes to from `from` (none = the top left one): the nearest in that direction, sideways steps count double. places.size() = there is none.
inline std::size_t nextPlace( const std::vector<Rect>& places, const std::optional<Rect>& from, float dx, float dy )
{
	std::size_t best = places.size();
	float least = 0;
	for ( std::size_t i = 0; i < places.size(); ++i )
	{
		const Rect& p = places[i];
		const float px = p.x + p.w / 2 - ( from ? from->x + from->w / 2 : 0 ), py = p.y + p.h / 2 - ( from ? from->y + from->h / 2 : 0 );
		const float ahead = from ? px * dx + py * dy : px + py, aside = from ? std::abs( px * dy ) + std::abs( py * dx ) : 0;
		if ( from && ahead < 1 ) continue;
		if ( const float way = ahead + 2 * aside; best == places.size() || way < least ) { best = i; least = way; }
	}
	return best;
}

// A part several pages share (the original's menu column) lies under the page's own items.
inline void include( Page& page, Page part )
{
	part.items.insert( part.items.end(), std::make_move_iterator( page.items.begin() ), std::make_move_iterator( page.items.end() ) );
	page.items = std::move( part.items );
}

// A line of a text may begin with its own colour, "#ff8000 words", or colour and centring, "#ff8000|words", or colour and a band behind the line, "#ffffff@006000 words".
struct Paragraph { std::string_view text; std::uint32_t color; int align; std::uint32_t band = 0; };
inline Paragraph paragraph( std::string_view line, std::uint32_t color, int align )
{
	const Paragraph plain{ line, color, align };
	const auto rgb = [&line]( std::size_t at, std::uint32_t& out ) { const char* p = line.data() + at; const auto r = std::from_chars( p, p + 6, out, 16 ); return r.ec == std::errc() && r.ptr == p + 6; };
	std::uint32_t words = 0, band = 0;
	if ( line.size() < 8 || line[0] != '#' || !rgb( 1, words ) ) return plain;
	if ( line[7] == '@' ) return line.size() >= 15 && line[14] == ' ' && rgb( 8, band ) ? Paragraph{ line.substr( 15 ), 0xff000000u | words, align, 0xff000000u | band } : plain;
	if ( line[7] != ' ' && line[7] != '|' ) return plain;
	return { line.substr( 8 ), 0xff000000u | words, line[7] == '|' ? 2 : align };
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
	constexpr std::string_view names[] = { "", "image", "text", "button", "list", "bar", "map", "model", "rect", "movie", "thumb" };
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

// "250000" -> "250,000"; anything else stays as it is.
inline std::string grouped( std::string number )
{
	const std::size_t sign = number.starts_with( '-' ) ? 1 : 0;
	if ( number.size() == sign || number.find_first_not_of( "0123456789", sign ) != number.npos ) return number;
	for ( std::size_t at = number.size(); at > sign + 3; ) number.insert( at -= 3, "," );
	return number;
}

using Entry = std::map<std::string, std::string, std::less<>>;

// A table of the mod: [Table] `st Keys = "id,name"`, then [Row0], [Row1], ... with a text for each key. The rows end at the first missing number.
template <class File> std::vector<Entry> readTable( File& f )
{
	std::vector<Entry> out;
	if ( !f.seekBlock( "Table" ) ) return out;
	std::vector<std::string> keys;
	const std::string all = f.str( "Keys" );
	for ( std::size_t at = 0; at < all.size(); )
	{
		const std::size_t end = std::min( all.find( ',', at ), all.size() );
		if ( end > at ) keys.push_back( all.substr( at, end - at ) );
		at = end + 1;
	}
	for ( int i = 0; i < 4096 && f.seekBlock( "Row" + std::to_string( i ) ); ++i )
	{
		Entry& row = out.emplace_back();
		for ( const std::string& key : keys )
			if ( std::string v = f.str( key ); !v.empty() ) row[key] = std::move( v );
	}
	return out;
}

// Show="{tab}=mechs", "!{pilot}", "{pilot}" or "{week}<=5" (numbers), or several with & between them; empty = always.
template <class Look> bool shown( std::string_view rule, Look&& look )
{
	if ( rule.empty() ) return true;
	if ( const auto both = rule.find( '&' ); both != rule.npos ) return shown( rule.substr( 0, both ), look ) && shown( rule.substr( both + 1 ), look );
	const bool no = rule.front() == '!';
	if ( no ) rule.remove_prefix( 1 );
	bool yes;
	if ( const auto le = rule.find( "<=" ); le != rule.npos )
		yes = std::atol( expand( rule.substr( 0, le ), look ).c_str() ) <= std::atol( expand( rule.substr( le + 2 ), look ).c_str() );
	else if ( const auto eq = rule.find( '=' ); eq != rule.npos )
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
	page.recover = f.num( "Recover", 1 ) != 0;
	page.workshop = f.num( "Workshop", 0 ) != 0;
	page.salvage = f.num( "Salvage", 0 ) != 0;
	page.background = f.str( "Background" );
	page.skip = f.str( "Skip" );
	page.include = f.str( "Include" );
	if ( const std::string font = f.str( "Font" ); !font.empty() ) page.font = font;
	if ( const std::string escape = f.str( "Escape" ); !escape.empty() ) page.escape = escape;
	if ( const std::string bullet = f.str( "Bullet" ); !bullet.empty() ) page.bullet = bullet;
	page.edit = f.str( "Edit" );
	page.start = f.str( "Start" );
	page.startShow = f.str( "StartShow" );
	if ( page.width < 1 || page.height < 1 || page.width > 8192 || page.height > 8192 ) { why = "bad Width or Height"; return false; }
	for ( int i = 0; i < 1024 && f.seekBlock( "Item" + std::to_string( i ) ); ++i )
	{
		Item it;
		it.kind = kindOf( f.str( "Type" ) );
		if ( it.kind == Kind::Bad ) { why = "Item" + std::to_string( i ) + ": unknown Type"; return false; }
		it.name = f.str( "Name" );     it.row = f.str( "Row" );         it.source = f.str( "Source" );
		it.text = f.str( "Text" );     it.file = f.str( "File" );       it.show = f.str( "Show" );
		it.art = f.str( "Art" );       it.artOver = f.str( "ArtOver" ); it.action = f.str( "Action" );
		it.alt = f.str( "Alt" );       it.drag = f.str( "Drag" );       it.drop = f.str( "Drop" );     it.right = f.str( "Right" );
		it.font = f.str( "Font" );     it.help = f.str( "Help" );       it.where = f.str( "Where" );
		it.shadow = f.num( "Shadow", 0 ) != 0;
		it.x = f.num( "X", 0 );        it.y = f.num( "Y", 0 );          it.w = f.num( "W", 0 );   it.h = f.num( "H", 0 );
		it.cols = std::max( 1L, f.num( "Cols", 1 ) );
		it.rowW = f.num( "RowW", it.w / it.cols );
		it.rowH = f.num( "RowH", 0 );
		it.size = f.num( "Size", 10 ); it.align = f.num( "Align", 0 );  it.max = std::max( 1L, f.num( "Max", 100 ) );
		it.color = static_cast<std::uint32_t>( std::clamp( f.num( "Alpha", 255 ), 0L, 255L ) ) << 24 | static_cast<std::uint32_t>( f.num( "Color", 0xffffff ) & 0xffffff );
		if ( it.w < 1 || it.h < 1 || ( it.kind == Kind::List && ( it.rowH < 1 || it.rowW < 1 ) ) ) { why = "Item" + std::to_string( i ) + ": no size"; return false; }
		page.items.push_back( std::move( it ) );
	}
	if ( page.items.empty() ) { why = "no [Item0]"; return false; }
	return true;
}

// letters.fit: [Letters0], ... with `l Height`, `l Cell`, `st Art` and `st Widths0` ... `Widths3`, two hexadecimal digits for each of 64 characters.
template <class File> std::vector<Letters> readLetters( File& f )
{
	std::vector<Letters> out;
	for ( int i = 0; i < 32 && f.seekBlock( "Letters" + std::to_string( i ) ); ++i )
	{
		Letters l;
		l.height = f.num( "Height", 0 );
		l.cell = f.num( "Cell", 0 );
		l.art = f.str( "Art" );
		l.name = f.str( "Name" );
		std::string widths;   // in four parts: a line of a FIT file holds 254 characters
		for ( const char* part : { "Widths0", "Widths1", "Widths2", "Widths3" } ) widths += f.str( part );
		for ( std::size_t c = 0; c < 256 && 2 * c + 2 <= widths.size(); ++c )
		{
			unsigned v = 0;
			std::from_chars( widths.data() + 2 * c, widths.data() + 2 * c + 2, v, 16 );
			l.width[c] = static_cast<std::uint8_t>( std::min<long>( v, l.cell ) );
		}
		if ( l.height > 0 && l.cell >= l.height && !l.art.empty() ) out.push_back( std::move( l ) );
	}
	return out;
}

// Old MC1 cards used the generic lab verb. Components and ammo are already restored
// on deployment. Lost structure can still disable the mounted equipment.
inline std::string_view cardAction( std::string_view verb, bool mc1 )
{
	return mc1 && verb == "refit" ? "repair" : verb;
}

// The condition bars on earlier MC1 cards have only their display binding.
inline void serviceBars( Page& page )
{
	for ( Item& it : page.items )
		if ( it.kind == Kind::Bar && it.action.empty() )
			for ( const std::string system : { "armor", "internal", "engine" } )
				if ( it.text == "{cond." + system + "}" || it.text == "{sel.cond." + system + "}" )
					it.action = "mend:" + system;
}

// Earlier MW4 pages put a second button over each shortcut when no contract was taken.
inline void commandCenter( Page& page )
{
	const auto shortcut = []( const Item& it ) { return it.art == "nav_market.png" || it.art == "nav_mechlab.png"; };
	std::erase_if( page.items, [&]( const Item& it ) {
		return shortcut( it ) && it.show == "!{var.view}=star&!{keep.taken}";
	} );
	for ( Item& it : page.items )
		if ( shortcut( it ) && it.show == "!{var.view}=star&{keep.taken}" ) it.show = "!{var.view}=star";
}

// Only the shortcut's outer screen returns directly. A purchase opened inside the bay still returns to the bay.
inline bool shortcutDone( int entryRow, int x, int y, bool horizontal, bool down )
{
	return x == 2 && y == entryRow && ( ( y == 0 && down ) || ( y == 1 && horizontal ) );
}

// The screen `name` of the running solo campaign's mod; null when the mod brings none (then ours is used) or its file is bad (logged).
std::unique_ptr<LogisticsScreen> open( std::string_view name, bool lost = false );
enum class LossChoice { Ask, Retry, Skip };
LossChoice lossChoice( const LogisticsScreen* page );
bool settles( const LogisticsScreen* page );   // settlement or retry is handled by this page alone
LogisticsVariant* salvageVariant( BattleMech* m );   // shared by the MC1 field list and automatic settlement
void grantStart();                             // units, pilots and money of data/ui/shell/start.fit, block [<first mission>]

inline void debriefButton( Page& page, long x, const std::string& label, const std::string& action, const std::string& show = {} )
{
	Item button;
	button.kind = Kind::Rect;
	button.x = x; button.y = 552; button.w = 135; button.h = 23;
	button.show = show;
	button.color = 0xff18302c;
	page.items.push_back( button );
	button.kind = Kind::Button;
	button.color = 0xffffffff;
	button.text = label; button.action = action;
	button.size = 14; button.align = 2; button.shadow = true;
	page.items.push_back( button );
}

// A debrief can pass the exit check with only the small close icon. Reuse its
// whole action so the clock and contract selection advance exactly as on Escape.
inline void debriefContinue( Page& page )
{
	const auto leaves = []( std::string_view action ) { return action == "next" || action.ends_with( ";next" ); };
	// Current imports already switch between Continue, Try Again and Go On at this position.
	if ( page.salvage || page.width != 800 || page.height != 600 || page.background != "debrief.png" ) return;
	// Both colours of the 0.2.0 goal label predate the numbered map. Use
	// the pin shared by co-located goals, not the row's position after sorting.
	for ( Item& it : page.items )
	{
		if ( it.kind == Kind::Text && it.row == "goals" && it.text == "{name}" )
			it.text = "{marker}{name}";
	}
	std::string action = leaves( page.escape ) ? page.escape : "";
	for ( const Item& it : page.items )
	{
		if ( !it.row.empty() || !leaves( it.action ) ) continue;
		if ( it.kind == Kind::Button && it.show.empty() && !it.text.empty() &&
		     it.w > 0 && it.h > 0 && it.x >= 0 && it.y >= 0 && it.x <= page.width - it.w && it.y <= page.height - it.h ) return;
		if ( action.empty() && it.art == "close.png" && it.show.empty() ) action = it.action;
	}
	if ( !action.empty() ) debriefButton( page, 646, "Continue", action );
}

// Older MW4 imports put the victory transaction on every exit, including Escape.
// Replace the entire chain before the shell can execute any part of it.
inline void debriefRetry( Page& page )
{
	page.start.clear();  // No on-entry victory actions from an older page.
	page.escape = "retry;next";
	for ( Item& it : page.items )
		if ( it.action == "next" || it.action.ends_with( ";next" ) )
		{
			it.action = page.escape;
			if ( it.kind == Kind::Button ) it.text = "Retry";
		}
	// Retry bypasses the usual loss dialog. Keep its unpaid advance available
	// on the 0.2.0 debrief without running the victory actions on either exit.
	if ( page.width == 800 && page.height == 600 && page.background == "debrief.png" )
		debriefButton( page, 501, "Go On (no pay)", "skip;next", "{canskip}" );
}

// A page must have a button that leaves it: `next` on the result page, `launch`, `mainmenu` or `go:` on the others.
inline bool hasWayOut( const Page& page, bool result )
{
	return std::ranges::any_of( page.items, [result]( const Item& it ) {
		std::string_view actions = it.action;
		for ( ;; )
		{
			const auto end = actions.find( ';' );
			const auto a = actions.substr( 0, end );
			if ( result ? a == "next" : a == "launch" || a == "mainmenu" || a.starts_with( "go:" ) || a.starts_with( "page:" ) ) return true;
			if ( end == actions.npos ) return false;
			actions.remove_prefix( end + 1 );
		}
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

inline long jumpingSkill( auto& skills, const std::string& pilot, auto&& read )
{
	// 0.2.0 put the value beside the bay portraits. Cache misses too, so
	// selecting a pilot never probes the filesystem on every HUD frame.
	auto [entry, missing] = skills.try_emplace( pilot, 0 );
	if ( missing && pilot.starts_with( "mc1_" ) && inFolder( pilot ) )
	{
		const std::string text = read( "data/ui/shell/jumping_" + pilot + ".txt" );
		long value = 0;
		const auto end = text.data() + text.size();
		const auto parsed = std::from_chars( text.data(), end, value );
		if ( parsed.ec == std::errc{} && parsed.ptr == end )
			entry->second = std::clamp( value, 0L, 100L );
	}
	return entry->second;
}

std::string_view nameOfCell( int x, int y );   // logistics grid cell -> screen name, "" = never from a mod
struct Cell { int x = -1, y = -1; };
Cell takeJump();                               // where a finished shell screen goes next (LogisticsScreen::JUMP)
struct MenuChoice { std::string what, name; }; // what the campaign's own menu page asked of our main menu ("save", "load", "options" ...), and the save's name
MenuChoice takeMenuChoice();

}  // namespace mc2::shell
