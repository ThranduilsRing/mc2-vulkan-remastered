// Trigger: code/campaign_extra.h, code/career_archive.h (captureRaw), LogisticsData::saveExtra/loadExtra.
#include "doctest.h"
#include "campaign_extra.h"

using namespace mc2::extra;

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
