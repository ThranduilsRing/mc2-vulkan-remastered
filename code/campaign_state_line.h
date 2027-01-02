#pragma once
// One diagnostic line of the campaign state, printed after a campaign save is written and after one is loaded, so a script can tell
// whether the two agree. Pure: no game headers. Units, pilots and parts are sorted before hashing, so their order in memory is no part of it.
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mc2::campaignstate {

struct Unit { std::string chassis, variant; int damagePct = 0; std::string pilot, damage, loadout; int group = 0; };   // damage: every stored loss, damagePct its rounded total

struct State
{
	std::string campaign, mission;
	long missionNum = 0;
	long cbills = 0, resourcePoints = 0;
	std::vector<Unit> units;
	std::vector<std::string> pilots;
	std::vector<std::pair<std::string, int>> parts;   // installed component id and how many are installed
};

namespace detail {

inline std::uint64_t fnv( std::uint64_t h, std::string_view s )
{
	for ( const unsigned char c : s ) { h ^= c; h *= 1099511628211ull; }
	h ^= 0x1f; h *= 1099511628211ull;   // a field end, so "ab","c" and "a","bc" differ
	return h;
}

inline std::string key( const Unit& u ) { return u.chassis + '\x1e' + u.variant + '\x1e' + std::to_string( u.damagePct ) + '\x1e' + u.pilot + '\x1e' + u.damage + '\x1e' + u.loadout + '\x1e' + std::to_string( u.group ); }
inline std::string key( const std::string& p ) { return p; }
inline std::string key( const std::pair<std::string, int>& p ) { return p.first + '\x1e' + std::to_string( p.second ); }

template <class T>
std::uint64_t listDigest( const std::vector<T>& items )
{
	std::vector<std::string> keys;
	keys.reserve( items.size() );
	for ( const auto& item : items ) keys.push_back( key( item ) );
	std::ranges::sort( keys );
	std::uint64_t h = 14695981039346656037ull;
	for ( const auto& k : keys ) h = fnv( h, k );
	return h;
}

inline std::string hex16( std::uint64_t v )
{
	static constexpr char digits[] = "0123456789abcdef";
	std::string out( 16, '0' );
	for ( int i = 15; i >= 0; --i, v >>= 4 ) out[static_cast<std::size_t>( i )] = digits[v & 15];
	return out;
}

// A value holds no space, so the line splits on spaces.
inline std::string value( std::string_view s )
{
	std::string out( s );
	for ( char& c : out )
		if ( c == ' ' || c == '\t' || c == '\r' || c == '\n' ) c = '_';
	return out.empty() ? std::string( "-" ) : out;
}

} // namespace detail

// What the save stores of a unit's damage: nothing for a unit with no loss, engine hit or wreck (the totals are written only with damage), so an
// undamaged unit and a fully repaired one read alike before and after a load.
inline std::string damageText( const std::vector<int>& armorLost, const std::vector<int>& structureLost, int engine, int wreck, int armorFull, int structureFull )
{
	bool any = engine || wreck;
	for ( const int p : armorLost ) any = any || p;
	for ( const int p : structureLost ) any = any || p;
	if ( !any ) return {};
	std::string out;
	for ( const int p : armorLost ) out += std::to_string( p ) + ',';
	for ( const int p : structureLost ) out += std::to_string( p ) + ',';
	return out + std::to_string( engine ) + ',' + std::to_string( wreck ) + ',' + std::to_string( armorFull ) + ',' + std::to_string( structureFull );
}

// Wounds are stored for a living pilot only; a dead pilot loads back with none.
inline int storedWounds( bool dead, int wounds ) { return dead ? 0 : wounds; }

inline std::uint64_t unitsDigest( const State& s ) { return detail::listDigest( s.units ); }
inline std::uint64_t pilotsDigest( const State& s ) { return detail::listDigest( s.pilots ); }
inline std::uint64_t partsDigest( const State& s ) { return detail::listDigest( s.parts ); }

inline std::uint64_t digest( const State& s )
{
	std::uint64_t h = 14695981039346656037ull;
	h = detail::fnv( h, s.campaign );
	h = detail::fnv( h, s.mission );
	h = detail::fnv( h, std::to_string( s.missionNum ) );
	h = detail::fnv( h, std::to_string( s.cbills ) );
	// resourcePoints is printed but not hashed: a load starts it at zero, so it never survives a save and load.
	h = detail::fnv( h, detail::hex16( unitsDigest( s ) ) );
	h = detail::fnv( h, detail::hex16( pilotsDigest( s ) ) );
	h = detail::fnv( h, detail::hex16( partsDigest( s ) ) );
	return h;
}

inline std::string line( std::string_view when, const State& s )
{
	using detail::hex16;
	using detail::value;
	return "[CAMPAIGN_STATE v1] when=" + value( when ) + " campaign=" + value( s.campaign ) + " mission=" + value( s.mission )
		+ " num=" + std::to_string( s.missionNum ) + " cbills=" + std::to_string( s.cbills ) + " rp=" + std::to_string( s.resourcePoints )
		+ " units=" + std::to_string( s.units.size() ) + " pilots=" + std::to_string( s.pilots.size() ) + " parts=" + std::to_string( s.parts.size() )
		+ " digest=" + hex16( digest( s ) ) + " unitsDigest=" + hex16( unitsDigest( s ) ) + " pilotsDigest=" + hex16( pilotsDigest( s ) )
		+ " partsDigest=" + hex16( partsDigest( s ) );
}

} // namespace mc2::campaignstate
