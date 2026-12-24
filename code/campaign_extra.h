#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// What an original's campaign remembers and MC2 does not: lasting damage, wounds, counted stock, the last weight bonus (docs/campaign-shell.md).
// It rides as one block [CampaignExtra] in the campaign save, and only when the campaign file says SaveExtra in [Linear]. Policy:
//  * A campaign without that line writes nothing: its save is byte-identical to one from a build without this file.
//  * A missing or damaged block never refuses a load: what cannot be read has its default.
//  * Lines this build does not know (a newer build's) are written back as they are, up to maxUnread bytes; more is dropped with a log line.
namespace mc2::extra {
inline constexpr long blockVersion = 1;
inline constexpr std::size_t maxUnread = 64 * 1024;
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
	long cost( const Rates& r ) const { return armorLost() * r.armor + structureLost() * r.structure + engine * r.engine; }
	bool operator==( const Damage& ) const = default;
};

struct MechRow { long entry = 0; std::string variant; Damage damage; };   // entry = the unit's number among the save's inventory blocks

struct State
{
	long version = blockVersion;
	std::vector<MechRow> mechs;                       // only damaged ones; built for the save, used up by the load
	std::map<std::string, long, std::less<>> wounds;  // pilot file -> points, only hurt ones; as mechs
	std::map<std::string, long, std::less<>> stock;   // variant name -> pieces left in the shop
	std::map<std::string, std::string, std::less<>> values;   // the campaign's own notes, such as week = 3 (set())
	std::string addedFor;                             // the purchase file whose pieces were added last
	long lastBonus = 0;
	std::string unread;                               // lines of a newer build
	int bad = 0;                                      // lines that could not be used (not saved)
	bool dropped = false;                             // unread was larger than maxUnread (not saved)

	std::string get( std::string_view name ) const { const auto f = values.find( name ); return f == values.end() ? std::string() : f->second; }
	// An empty value removes the note. False = a name with a space, a quote or a line end, too long, or too many notes.
	bool set( std::string_view name, std::string_view value )
	{
		if ( name.empty() || name.size() > 64 || value.size() > 256 || name.find_first_of( " \"\r\n" ) != name.npos || value.find_first_of( "\"\r\n" ) != value.npos ) return false;
		if ( value.empty() ) { if ( const auto f = values.find( name ); f != values.end() ) values.erase( f ); return true; }
		if ( values.size() >= 256 && !values.contains( name ) ) return false;
		values[std::string( name )] = value;
		return true;
	}
};

inline std::string write( const State& s )
{
	std::string out = std::format( "l Version = {}\r\nst AddedFor = \"{}\"\r\nl LastBonus = {}\r\n", std::max( s.version, blockVersion ), s.addedFor, s.lastBonus );
	int n = 0;
	for ( const MechRow& m : s.mechs )
	{
		out += std::format( "st Mech{} = \"{}", n++, m.entry );
		for ( const int p : m.damage.armor ) out += std::format( " {}", p );
		for ( const int p : m.damage.structure ) out += std::format( " {}", p );
		out += std::format( " {} {} {} {} {}\"\r\n", m.damage.engine, m.damage.wreck, m.damage.armorFull, m.damage.structureFull, m.variant );
	}
	n = 0;
	for ( const auto& [name, points] : s.wounds ) out += std::format( "st Pilot{} = \"{} {}\"\r\n", n++, points, name );
	n = 0;
	for ( const auto& [name, count] : s.stock ) out += std::format( "st Shop{} = \"{} {}\"\r\n", n++, count, name );
	n = 0;
	for ( const auto& [name, value] : s.values ) out += std::format( "st Value{} = \"{} {}\"\r\n", n++, name, value );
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
		if ( line.ends_with( '\r' ) ) line.remove_suffix( 1 );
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
		else if ( key == "AddedFor" ) { if ( text ) s.addedFor = value; else ++s.bad; }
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
		else if ( detail::numbered( key, "Value" ) )
		{
			const auto gap = value.find( ' ' );
			if ( !text || gap == value.npos || gap + 1 == value.size() || !s.set( value.substr( 0, gap ), value.substr( gap + 1 ) ) ) ++s.bad;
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
