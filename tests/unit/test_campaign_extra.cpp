// Trigger: code/campaign_extra.h, code/career_archive.h (captureRaw), LogisticsData::saveExtra/loadExtra.
#include "doctest.h"
#include "campaign_extra.h"

using namespace mc2::extra;

TEST_CASE( "campaign extra: damage, wounds and stock come back; a newer build's lines are kept" )
{
	State s;
	s.addedFor = "mc1_base_purchase03";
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
	CHECK( s.set( "system", "eaton prime" ) );
	CHECK_FALSE( s.set( "two words", "1" ) );
	const std::string text = write( s );
	const State back = read( text + "st Part0 = \"4 Laser\"\r\n" );
	REQUIRE( back.mechs.size() == 1 );
	CHECK( back.mechs[0].entry == 7 );
	CHECK( back.mechs[0].variant == m.variant );
	CHECK( back.mechs[0].damage == m.damage );
	CHECK( back.mechs[0].damage.cost( { 40, 50, 750 } ) == 12 * 40 + 3 * 50 + 750 );
	CHECK( back.wounds == s.wounds );
	CHECK( back.stock == s.stock );
	CHECK( back.get( "system" ) == "eaton prime" );
	CHECK( back.bad == 0 );
	CHECK( write( back ) == text + "st Part0 = \"4 Laser\"\r\n" );
}

TEST_CASE( "campaign extra: a damaged or oversized block gives defaults, never a refusal" )
{
	CHECK( read( "" ).mechs.empty() );
	const State s = read( "l Version = x\r\nst Mech0 = \"1 2 3\"\r\nst Pilot0 = \"99 who\"\r\nst Pilot1 = \"-4 other\"\r\nst Shop0 = \"\"\r\nst Value0 = \"alone\"\r\ngarbage" );
	CHECK( s.version == blockVersion );
	CHECK( s.mechs.empty() );
	CHECK( s.wounds.at( "who" ) == maxWounds );
	CHECK( s.wounds.at( "other" ) == 0 );
	CHECK( s.bad == 4 );
	CHECK( s.unread == "garbage\r\n" );
	std::string big;
	while ( big.size() <= maxUnread ) big += "l Unknown = 1\r\n";
	const State dropped = read( big + "l LastBonus = 5\r\n" );
	CHECK( dropped.dropped );
	CHECK( dropped.unread.empty() );
	CHECK( dropped.lastBonus == 5 );
}
