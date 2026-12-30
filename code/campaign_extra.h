#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// What an original's campaign remembers and MC2 does not: lasting damage, wounds, counted stock, the last weight bonus (docs/campaign-shell.md).
// It rides as one block [CampaignExtra] in the campaign save, and only when the campaign file says SaveExtra in [Linear]. Policy:
//  * A campaign without that line writes nothing: its save is byte-identical to one from a build without this file.
//  * A missing or damaged block never refuses a load: what cannot be read has its default.
//  * A line never grows new fields (an older build would misread it): new data gets a new key. No line is longer than maxLine, the file
//    reader cuts longer ones and could then take the rest for a block header.
//  * Lines this build does not know (a newer build's) are written back as they are, up to maxUnread bytes; more is dropped with a log line.
namespace mc2::extra {
inline constexpr long blockVersion = 1;
inline constexpr std::size_t maxUnread = 64 * 1024;
inline constexpr std::size_t maxLine = 240, maxNote = 4096, maxNotes = 64 * 1024;   // the last one = all notes together
inline constexpr int maxWounds = 5;   // the sixth kills

struct Rates { long armor = 0, structure = 0, engine = 0; };   // C-Bills for one point, one hit

// Lost points, not points left: a changed loadout or a changed 'Mech file never makes a whole unit damaged.
struct Damage
{
	std::array<int, 11> armor{};
	std::array<int, 8> structure{};
	int engine = 0;
	int wreck = 0;   // 1 = it cannot take the field before a repair (engine, leg, head or centre gone)
	int armorFull = 0, structureFull = 0;   // points of the whole unit, for the page's bars
	static int sum( const auto& points ) { int n = 0; for ( const int p : points ) n += p; return n; }
	int armorLost() const { return sum( armor ); }
	int structureLost() const { return sum( structure ); }
	bool any() const { return armorLost() || structureLost() || engine || wreck; }
	// A condition bar buys points up to a target, never sells them back. Old saves
	// without a maximum can still use the right end of the bar for a full repair.
	Damage repaired( std::string_view system, int percent ) const
	{
		if ( system.empty() ) return {};
		Damage left = *this;
		const auto points = [percent]( int lost, int full ) {
			if ( percent >= 100 ) return lost;
			if ( full <= 0 || percent <= 0 ) return 0;
			return std::max( 0, lost - ( full * ( 100 - percent ) + 99 ) / 100 );
		};
		const auto mend = [&]( auto& damage, int full ) {
			int count = points( sum( damage ), full );
			for ( int& loss : damage )
			{
				const int n = std::min( count, loss );
				loss -= n;
				count -= n;
			}
		};
		if ( system == "armor" ) mend( left.armor, armorFull );
		else if ( system == "internal" ) mend( left.structure, structureFull );
		else if ( system == "engine" ) left.engine -= points( engine, 3 );
		else return *this;
		// The save does not distinguish an engine wreck from a lost critical section.
		if ( !left.structureLost() && !left.engine && ( structureLost() || engine ) ) left.wreck = 0;
		return left;
	}
	long cost( const Rates& r ) const { return cost( r, {} ); }
	long cost( const Rates& r, const Damage& left ) const
	{
		const long long c = static_cast<long long>( armorLost() - left.armorLost() ) * r.armor
			+ static_cast<long long>( structureLost() - left.structureLost() ) * r.structure
			+ static_cast<long long>( engine - left.engine ) * r.engine;
		return static_cast<long>( std::clamp( c, 0LL, 2'000'000'000LL ) );
	}
	bool operator==( const Damage& ) const = default;
};

struct MechRow { long entry = 0; std::string variant; Damage damage; };   // entry = the unit's number among the save's inventory blocks

struct Offer
{
	long component = 0, count = 0, price = 0;
	// Infinite money waives the price, never the stock limit or an invalid offer.
	std::optional<long> charge( long balance ) const;
	std::optional<long> charge( long balance, bool infinite ) const
	{
		if ( price < 0 || count <= 0 ) return std::nullopt;
		if ( infinite ) return 0;
		if ( balance < price ) return std::nullopt;
		return price;
	}
};

// Stable ordinals in a package lab avoid collisions between equally named parts.
// Only apply a complete exchange. Both columns have to fit the save format.
inline bool exchangeWeapon( long& store, long& market, bool buy )
{
	auto& from = buy ? market : store;
	auto& to = buy ? store : market;
	if ( from <= 0 || to >= 9999 ) return false;
	--from;
	++to;
	return true;
}
using Store = std::map<std::string, long, std::less<>>;
inline std::string partKey( int id ) { return std::format( "@{}", id ); }
inline bool transferLoadout( Store& store, const std::vector<int>& before, const std::vector<int>& after )
{
	auto copy = store;
	for ( int id : before ) ++copy[std::to_string( id )];
	for ( int id : after ) --copy[std::to_string( id )];
	for ( const auto& [key, n] : copy ) if ( n < 0 || n > 9999 ) return false;
	store.swap( copy );
	return true;
}

struct State
{
	long version = blockVersion;
	std::set<std::string> mw4Events;
	std::map<long, std::string> profiles;   // saved inventory entry -> original design
	std::map<std::string, std::string> refits;   // custom design name -> original design
	std::map<long, long> slots;   // inventory entry -> force group slot, including zero for reserve
	std::vector<MechRow> mechs;                       // only damaged ones; built for the save, used up by the load
	std::map<std::string, long, std::less<>> wounds;  // pilot file -> points, only hurt ones; as mechs
	std::map<std::string, long, std::less<>> stock;   // variant name -> pieces left in the shop
	std::map<std::string, std::string, std::less<>> values;   // the campaign's own notes, such as week = 3 (set())
	Store parts;   // PartStore keys are @id or legacy names, PackageLab uses decimal ids
	bool partsGiven = false;                          // the start parts are in the store; without it a load gives them once
	std::map<long, Offer> offers; // source ID -> mapped component, remaining pieces, RP
	long offerStages = 0;
	long stockStages = 0;                            // so many stages of the campaign have added their pieces to the stock
	long lastBonus = 0;
	std::string unread;                               // lines of a newer build
	int bad = 0;                                      // lines that could not be used (not saved)
	bool dropped = false;                             // unread was larger than maxUnread (not saved)

	std::string get( std::string_view name ) const { const auto f = values.find( name ); return f == values.end() ? std::string() : f->second; }
	// An empty value removes the note; any character is allowed. False = the name or value is too long, or there are too many notes.
	bool set( std::string_view name, std::string_view value )
	{
		if ( name.empty() || name.size() > 48 || value.size() > maxNote ) return false;
		if ( value.empty() ) { if ( const auto f = values.find( name ); f != values.end() ) values.erase( f ); return true; }
		if ( values.size() >= 256 && !values.contains( name ) ) return false;
		std::size_t all = name.size() + value.size();
		for ( const auto& [n, v] : values ) if ( n != name ) all += n.size() + v.size();
		if ( all > maxNotes ) return false;
		values[std::string( name )] = value;
		return true;
	}
};

namespace detail {
// Notes are written as plain letters; everything the file format could trip over is %XX.
inline std::string escaped( unsigned char c )
{
	const bool plain = c > ' ' && c < 0x7f && c != '%' && c != '[' && c != ']' && c != '"' && c != '=';
	return plain ? std::string( 1, static_cast<char>( c ) ) : std::format( "%{:02X}", c );
}
inline bool unescape( std::string_view text, std::string& out )
{
	for ( std::size_t i = 0; i < text.size(); ++i )
	{
		if ( text[i] != '%' ) { out += text[i]; continue; }
		unsigned c = 0;
		if ( i + 2 >= text.size() ) return false;
		if ( const auto r = std::from_chars( text.data() + i + 1, text.data() + i + 3, c, 16 ); r.ec != std::errc() || r.ptr != text.data() + i + 3 ) return false;
		out += static_cast<char>( c );
		i += 2;
	}
	return true;
}
}

inline std::string write( const State& s )
{
	std::string out = std::format( "l Version = {}\r\nl StockStages = {}\r\nl LastBonus = {}\r\n", std::max( s.version, blockVersion ), s.stockStages, s.lastBonus );
	const auto add = [&out]( const std::string& line ) { if ( line.size() <= maxLine ) out += line; };
	int n = 0;
	for ( const auto& name : s.mw4Events )
		add( std::format( "st Event{} = \"{}\"\r\n", n++, name ) );
	n = 0;
	for ( const auto& [entry, id] : s.profiles )
		add( std::format( "st Profile{} = \"{} {}\"\r\n", entry, entry, id ) );
	for ( const auto& [name, id] : s.refits )
	{
		std::string encoded;
		for ( const unsigned char c : name ) encoded += detail::escaped( c );
		add( std::format( "st Refit{} = \"{} {}\"\r\n", n++, id, encoded ) );
	}
	n = 0;
	for ( const auto& [entry, slot] : s.slots )
		add( std::format( "st Slot{} = \"{} {}\"\r\n", entry, entry, slot ) );
	for ( const MechRow& m : s.mechs )
	{
		std::string line = std::format( "st Mech{} = \"{}", n++, m.entry );
		for ( const int p : m.damage.armor ) line += std::format( " {}", p );
		for ( const int p : m.damage.structure ) line += std::format( " {}", p );
		add( line + std::format( " {} {} {} {} {}\"\r\n", m.damage.engine, m.damage.wreck, m.damage.armorFull, m.damage.structureFull, m.variant ) );
	}
	n = 0;
	for ( const auto& [name, points] : s.wounds ) add( std::format( "st Pilot{} = \"{} {}\"\r\n", n++, points, name ) );
	n = 0;
	for ( const auto& [name, count] : s.stock ) add( std::format( "st Shop{} = \"{} {}\"\r\n", n++, count, name ) );
	n = 0;
	for ( const auto& [name, count] : s.parts ) if ( count > 0 ) add( std::format( "st Store{} = \"{} {}\"\r\n", n++, count, name ) );
	if ( s.offerStages ) out += std::format( "l OfferStages = {}\r\n", s.offerStages );
	for ( const auto& [id, o] : s.offers )
		add( std::format( "st Offer{} = \"{} {} {} {}\"\r\n", id, id, o.component, o.count, o.price ) );
	if ( s.partsGiven ) out += "l StoreGiven = 1\r\n";
	n = 0;
	for ( const auto& [name, value] : s.values )   // a long note takes several lines of the same name
	{
		std::string key, piece;
		for ( const unsigned char c : name ) key += detail::escaped( c );
		for ( std::size_t i = 0; i < value.size(); ++i )
		{
			piece += detail::escaped( static_cast<unsigned char>( value[i] ) );
			if ( i + 1 < value.size() && key.size() + piece.size() < 210 ) continue;
			add( std::format( "st Value{} = \"{} {}\"\r\n", n++, key, piece ) );
			piece.clear();
		}
	}
	return out + s.unread;
}

namespace detail {
// Takes the next number of "3 0 12 Name"; what is left after the last one is the name.
inline bool take( std::string_view& text, long low, long high, long& out )
{
	const auto [end, error] = std::from_chars( text.data(), text.data() + text.size(), out );
	if ( error != std::errc() || end == text.data() + text.size() || *end != ' ' ) return false;
	text.remove_prefix( static_cast<std::size_t>( end - text.data() ) + 1 );
	out = std::clamp( out, low, high );
	return true;
}
inline bool numbered( std::string_view key, std::string_view stem )
{
	return key.size() > stem.size() && key.starts_with( stem ) && key.find_first_not_of( "0123456789", stem.size() ) == key.npos;
}
}

inline State read( std::string_view body )
{
	State s;
	while ( !body.empty() )
	{
		const auto eol = body.find( '\n' );
		std::string_view line = body.substr( 0, eol );
		body.remove_prefix( eol == body.npos ? body.size() : eol + 1 );
		while ( line.ends_with( '\r' ) ) line.remove_suffix( 1 );   // the save writer leaves two before each line feed
		if ( line.empty() ) continue;
		const auto space = line.find( ' ' ), equals = line.find( " = " );
		const std::string_view key = space < equals && equals != line.npos ? line.substr( space + 1, equals - space - 1 ) : std::string_view();
		std::string_view value = key.empty() ? std::string_view() : line.substr( equals + 3 );
		const bool text = line.starts_with( "st " ) && value.size() >= 2 && value.front() == '"' && value.back() == '"';
		if ( text ) value = value.substr( 1, value.size() - 2 );
		long n = 0;
		const auto number = [&]( long low, long high, long& out )
		{
			const auto [end, error] = std::from_chars( value.data(), value.data() + value.size(), n );
			if ( error != std::errc() || end != value.data() + value.size() ) { ++s.bad; return; }
			out = std::clamp( n, low, high );
		};
		if ( key == "Version" ) number( blockVersion, 1'000'000, s.version );
		else if ( key == "LastBonus" ) number( 0, 100'000'000, s.lastBonus );
		else if ( key == "StockStages" ) number( 0, 9999, s.stockStages );
		else if ( detail::numbered( key, "Event" ) )
		{
			if ( !text || value.empty() || value.size() > 60 || value.find_first_not_of( "abcdefghijklmnopqrstuvwxyz0123456789_" ) != value.npos )
				++s.bad;
			else s.mw4Events.emplace( value );
		}
		else if ( detail::numbered( key, "Profile" ) )
		{
			if ( !text || !detail::take( value, 0, 1'000'000, n ) || value.empty() ) { ++s.bad; continue; }
			s.profiles[n] = value;
		}
		else if ( detail::numbered( key, "Refit" ) )
		{
			const auto gap = value.find( ' ' );
			std::string name;
			if ( !text || gap == value.npos || !gap || !detail::unescape( value.substr( gap + 1 ), name ) || name.empty() ) { ++s.bad; continue; }
			s.refits[name] = value.substr( 0, gap );
		}
		else if ( detail::numbered( key, "Slot" ) )
		{
			long entry = 0, slot = 0;
			if ( !text || !detail::take( value, 0, 1'000'000, entry ) ) { ++s.bad; continue; }
			const int bad = s.bad;
			number( 0, 12, slot );
			if ( bad == s.bad ) s.slots[entry] = slot;
		}
		else if ( detail::numbered( key, "Mech" ) )
		{
			MechRow m;
			bool ok = text && detail::take( value, 0, 1'000'000, m.entry );
			for ( int& p : m.damage.armor ) if ( ( ok = ok && detail::take( value, 0, 9999, n ) ) ) p = static_cast<int>( n );
			for ( int& p : m.damage.structure ) if ( ( ok = ok && detail::take( value, 0, 9999, n ) ) ) p = static_cast<int>( n );
			if ( ( ok = ok && detail::take( value, 0, 99, n ) ) ) m.damage.engine = static_cast<int>( n );
			if ( ( ok = ok && detail::take( value, 0, 1, n ) ) ) m.damage.wreck = static_cast<int>( n );
			for ( int* full : { &m.damage.armorFull, &m.damage.structureFull } ) if ( ( ok = ok && detail::take( value, 0, 99'999, n ) ) ) *full = static_cast<int>( n );
			if ( !ok || value.empty() ) { ++s.bad; continue; }
			m.variant = value;
			s.mechs.push_back( std::move( m ) );
		}
		else if ( key == "OfferStages" ) number( 0, 9999, s.offerStages );
		else if ( detail::numbered( key, "Offer" ) )
		{
			long id = 0;
			Offer o;
			if ( !text || !detail::take( value, 0, 65535, id ) || !detail::take( value, 0, 65535, o.component )
				|| !detail::take( value, 0, 9999, o.count ) ) { ++s.bad; continue; }
			const int bad = s.bad;
			number( 0, 100'000'000, o.price );
			if ( bad == s.bad ) s.offers[id] = o;
		}
		else if ( key == "StoreGiven" ) { long given = 0; number( 0, 1, given ); s.partsGiven = given != 0; }
		else if ( detail::numbered( key, "Store" ) )
		{
			if ( !text || !detail::take( value, 0, 9999, n ) || value.empty() ) { ++s.bad; continue; }
			s.parts[std::string( value )] += n;
		}
		else if ( detail::numbered( key, "Value" ) )
		{
			const auto gap = value.find( ' ' );
			std::string name, note;
			if ( !text || gap == value.npos || gap + 1 == value.size() || !detail::unescape( value.substr( 0, gap ), name ) || !detail::unescape( value.substr( gap + 1 ), note )
				|| !s.set( name, s.get( name ) + note ) ) ++s.bad;
		}
		else if ( detail::numbered( key, "Pilot" ) || detail::numbered( key, "Shop" ) )
		{
			const bool pilot = key.front() == 'P';
			if ( !text || !detail::take( value, 0, pilot ? maxWounds : 9999, n ) || value.empty() ) { ++s.bad; continue; }
			( pilot ? s.wounds : s.stock )[std::string( value )] = n;
		}
		else if ( !s.dropped ) s.unread.append( line ).append( "\r\n" );
		if ( s.unread.size() > maxUnread ) { s.unread.clear(); s.dropped = true; }
	}
	return s;
}
}
