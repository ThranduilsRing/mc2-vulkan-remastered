// Trigger: code/campaign_extra.h, code/career_archive.h (captureRaw), LogisticsData::saveExtra/loadExtra.
#include "doctest.h"
#include "campaign_extra.h"

using namespace mc2::extra;

TEST_CASE( "campaign parts: infinite money waives the price but not stock or validity" )
{
	Offer o{ 12, 1, 75 };
	CHECK( o.charge( 75, false ) == 75 );
	CHECK_FALSE( o.charge( 74, false ) );
	CHECK( o.charge( 0, true ) == 0 );
	o.count = 0;
	CHECK_FALSE( o.charge( 75, true ) );
	o = { 12, 1, -1 };
	CHECK_FALSE( o.charge( 0, true ) );
}

TEST_CASE( "campaign extra: a condition bar buys only missing points in one system" )
{
	Damage d;
	d.armorFull = 100;
	d.armor[2] = 11;
	d.armor[3] = 9;
	d.structure[4] = 8;
	d.engine = 2;
	d.wreck = 1;
	const Rates rates{ 3, 7, 13 };
	CHECK( d.repaired( "armor", 75 ) == d );
	const auto half = d.repaired( "armor", 90 );
	CHECK( half.armorLost() == 10 );
	CHECK( d.cost( rates, half ) == 30 );
	CHECK( half.repaired( "armor", 90 ) == half );
	CHECK( half.repaired( "internal", 90 ) == half ); // missing maximum
	const auto structural = half.repaired( "internal", 100 );
	CHECK( structural.structureLost() == 0 );
	CHECK( structural.wreck == 1 );
	CHECK( half.cost( rates, structural ) == 56 );
	const auto running = structural.repaired( "engine", 100 );
	CHECK( running.wreck == 0 );
	CHECK( structural.cost( rates, running ) == 26 );
	CHECK( running.cost( rates ) == 30 );
	CHECK_FALSE( running.repaired( "armor", 100 ).any() );
	CHECK_FALSE( d.repaired( "", 100 ).any() );
}

TEST_CASE( "campaign extra: damage, wounds and stock come back; a newer build's lines are kept" )
{
	State s;
	s.stockStages = 3;
	s.lastBonus = 4000;
	MechRow m{ 7, "Hollander BZK-A MC1", {} };
	m.damage.armor[2] = 12;
	m.damage.structure[7] = 3;
	m.damage.engine = 1;
	m.damage.wreck = 1;
	m.damage.armorFull = 200;
	s.mechs.push_back( m );
	s.wounds["mc1_pmw00051"] = 2;
	s.stock["Raven RVN-3L"] = 0;
	const std::string wild = "[General] = \"x\"\r\nFITend % \xe4";
	std::string longNote;
	while ( longNote.size() < 1000 ) longNote += "\r\n[Block] ";
	CHECK( s.set( "two words", wild ) );
	CHECK( s.set( "system", longNote ) );
	State full;
	int notes = 0;
	while ( full.set( std::to_string( notes ), std::string( maxNote, '[' ) ) ) ++notes;
	CHECK( notes == 15 );
	CHECK( write( full ).size() < 1024 * 1024 );
	CHECK_FALSE( s.set( "big", std::string( maxNote + 1, 'x' ) ) );
	const std::string text = write( s );
	CHECK( text.find( '[' ) == text.npos );
	for ( std::size_t at = 0, end = 0; ( end = text.find( '\n', at ) ) != text.npos; at = end + 1 ) CHECK( end - at < maxLine );
	const State back = read( text + "st Part0 = \"4 Laser\"\r\n" );
	REQUIRE( back.mechs.size() == 1 );
	CHECK( back.mechs[0].entry == 7 );
	CHECK( back.mechs[0].variant == m.variant );
	CHECK( back.mechs[0].damage == m.damage );
	CHECK( back.mechs[0].damage.cost( { 40, 50, 750 } ) == 12 * 40 + 3 * 50 + 750 );
	CHECK( back.wounds == s.wounds );
	CHECK( back.stock == s.stock );
	CHECK( back.stockStages == 3 );
	CHECK( back.get( "system" ) == longNote );
	CHECK( back.get( "two words" ) == wild );
	CHECK( back.bad == 0 );
	CHECK( write( back ) == text + "st Part0 = \"4 Laser\"\r\n" );
	std::string onDisk;   // as the game's text files have it
	for ( const char c : text ) onDisk += c == '\n' ? "\r\n" : std::string( 1, c );
	const State fromDisk = read( onDisk );
	CHECK( fromDisk.bad == 0 );
	CHECK( write( fromDisk ) == text );
}

TEST_CASE( "campaign extra: a damaged or oversized block gives defaults, never a refusal" )
{
	CHECK( read( "" ).mechs.empty() );
	const State s = read( "l Version = x\r\nst Mech0 = \"1 2 3\"\r\nst Pilot0 = \"99 who\"\r\nst Pilot1 = \"-4 other\"\r\nst Shop0 = \"\"\r\nst Value0 = \"alone\"\r\nst Value1 = \"week %4\"\r\ngarbage" );
	CHECK( s.version == blockVersion );
	CHECK( s.mechs.empty() );
	CHECK( s.wounds.at( "who" ) == maxWounds );
	CHECK( s.wounds.at( "other" ) == 0 );
	CHECK( s.bad == 5 );
	CHECK( s.unread == "garbage\r\n" );
	std::string big;
	while ( big.size() <= maxUnread ) big += "l Unknown = 1\r\n";
	const State dropped = read( big + "l LastBonus = 5\r\n" );
	CHECK( dropped.dropped );
	CHECK( dropped.unread.empty() );
	CHECK( dropped.lastBonus == 5 );
}

TEST_CASE( "campaign extra: events, profiles, refits, slots and offers come back; a 0.2.0 block has none" )
{
	State s;
	s.mw4Events = { "styk01_done", "talon_won" };
	s.profiles = { { 0, "PM208100" }, { 5, "PM208200" } };
	s.refits = { { "Raven [A]=x \"b\" 100%", "PM208100" }, { "plain", "PM208200" } };
	s.slots = { { 0, 0 }, { 3, 0 }, { 5, 12 } };   // zero = reserve
	s.offers = { { 7, { 11, 9999, 4000 } }, { 9, { 2, 1, 0 } } };
	s.offerStages = 4;
	const std::string text = write( s );
	CHECK( text.find( '[' ) == text.npos );
	const State back = read( text );
	CHECK( back.bad == 0 );
	CHECK( back.mw4Events == s.mw4Events );
	CHECK( back.profiles == s.profiles );
	CHECK( back.refits == s.refits );
	CHECK( back.slots == s.slots );
	CHECK( back.offerStages == 4 );
	REQUIRE( back.offers.size() == 2 );
	CHECK( back.offers.at( 7 ).count == 9999 );
	CHECK( back.offers.at( 7 ).price == 4000 );
	CHECK( back.offers.at( 9 ).component == 2 );
	CHECK( write( back ) == text );
	const State old = read( "l Version = 1\r\nl StockStages = 2\r\nl LastBonus = 100\r\nst Shop0 = \"3 Raven RVN-3L\"\r\n" );
	CHECK( old.bad == 0 );
	CHECK( old.mw4Events.empty() );
	CHECK( old.profiles.empty() );
	CHECK( old.refits.empty() );
	CHECK( old.slots.empty() );
	CHECK( old.offers.empty() );
	CHECK( old.offerStages == 0 );
}

TEST_CASE( "campaign extra: the part store comes back, an old block has none, an unused store adds no line" )
{
	State plain;
	plain.stock["Raven RVN-3L"] = 1;
	const std::string before = write( plain );
	CHECK( before.find( "Store" ) == before.npos );
	CHECK_FALSE( read( before ).partsGiven );
	CHECK( read( before ).parts.empty() );
	State s = plain;
	s.parts["Medium Laser"] = 3;
	s.parts["Machine Gun"] = 0;
	s.partsGiven = true;
	const std::string text = write( s );
	CHECK( text.find( "Machine Gun" ) == text.npos );   // none left: no line
	const State back = read( text );
	CHECK( back.partsGiven );
	CHECK( back.parts.size() == 1 );
	CHECK( back.parts.at( "Medium Laser" ) == 3 );
	CHECK( back.bad == 0 );
	CHECK( write( back ) == text );
	const State odd = read( "st Store0 = \"x Laser\"\r\nst Store1 = \"-2 Laser\"\r\n" );
	CHECK( odd.bad >= 1 );
	for ( const auto& [name, count] : odd.parts ) CHECK( count == 0 );   // a damaged line never gives a part
}

TEST_CASE( "PartStore keeps separate bins for components with the same display name" )
{
	State s;
	s.parts[partKey( 67 )] = 1;
	s.parts[partKey( 105 )] = 2;
	s.parts["Machine Gun"] = 3;
	REQUIRE( s.parts.size() == 3 );
	CHECK( read( write( s ) ).parts == s.parts );
}

TEST_CASE( "package lab: buying, fitting duplicates, refusing an overdraw and selling survive a save" )
{
	State s;
	s.parts["101"] = 1;
	s.offers[140] = { 140, 2, 500 };
	s.offerStages = 1;
	auto& count = s.offers.at( 140 ).count;
	REQUIRE( exchangeWeapon( s.parts["140"], count, true ) );
	REQUIRE( transferLoadout( s.parts, { 140, 145 }, { 140, 140 } ) );
	CHECK_FALSE( transferLoadout( s.parts, { 140, 140 }, { 145, 145 } ) );
	auto back = read( write( s ) );
	CHECK( back.bad == 0 );
	CHECK( back.offerStages == 1 );
	CHECK( back.parts.at( "101" ) == 1 );
	CHECK( back.parts.at( "145" ) == 1 );
	CHECK_FALSE( back.parts.contains( "140" ) );
	CHECK( back.offers.at( 140 ).count == 1 );
	auto& remaining = back.offers.at( 140 ).count;
	REQUIRE( exchangeWeapon( back.parts["145"], remaining, false ) );
	CHECK_FALSE( exchangeWeapon( back.parts["145"], remaining, false ) );
	CHECK( remaining == 2 );
	CHECK_FALSE( exchangeWeapon( remaining, back.parts["145"] = 9999, false ) );
	CHECK( remaining == 2 );
}
