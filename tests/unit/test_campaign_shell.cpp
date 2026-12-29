#include <ostream>
#include "doctest.h"
#include "../../code/campaign_mounts.h"
#include "../../code/campaign_shell.h"
#include "../../code/economy_rules.h"
#include <map>
#include <ostream>

namespace {
struct FakeFile
{
	std::map<std::string, std::map<std::string, std::string, std::less<>>> blocks;
	std::string at;
	bool seekBlock( const std::string& name ) { at = name; return blocks.contains( name ); }
	std::string str( std::string_view key ) { const auto f = blocks[at].find( key ); return f == blocks[at].end() ? "" : f->second; }
	long num( std::string_view key, long fallback ) { const std::string v = str( key ); return v.empty() ? fallback : std::stol( v ); }
};
}

TEST_CASE( "MC1 result rows show the scaled payout and add up to the credited total" )
{
	int total = 0;
	for ( const int base : { 3000, 3000, 4000 } )
		total += mc2::rules::payoutScaled( base, 50 );
	CHECK( mc2::rules::payoutScaled( 3000, 50 ) == 1500 );
	CHECK( mc2::rules::payoutScaled( 4000, 50 ) == 2000 );
	CHECK( total == 5000 );
}

TEST_CASE( "MC1 DATA reads legacy jumping once and respects a current zero" )
{
	std::map<std::string, long> skills{ { "mc1_pmw00065", 0 } };
	int reads = 0;
	auto read = [&]( const std::string& path ) {
		++reads;
		CHECK( path == "data/ui/shell/jumping_mc1_pmw00051.txt" );
		return std::string( "73" );
	};
	for ( int frame = 0; frame < 2; ++frame )
		CHECK( mc2::shell::jumpingSkill( skills, "mc1_pmw00051", read ) == 73 );
	CHECK( mc2::shell::jumpingSkill( skills, "mc1_pmw00065", read ) == 0 );
	CHECK( reads == 1 );
}

TEST_CASE( "MW4 debrief numbers places, including a shared nav, and ignores off-map points" )
{
	std::vector<mc2::shell::Marker> pins;
	CHECK( debriefMarker( pins, .3f, .4f ) == "1. " );
	CHECK( debriefMarker( pins, 1.1f, .2f ).empty() );
	CHECK( debriefMarker( pins, .7f, .4f ) == "2. " );
	CHECK( debriefMarker( pins, .3f, .4f ) == "1. " );
	CHECK( pins.size() == 2 );
	using namespace mc2::shell;
	Page page;
	page.width = 800; page.height = 600; page.background = "debrief.png";
	auto& goal = page.items.emplace_back();
	goal.kind = Kind::Text; goal.row = "goals"; goal.text = "{name}";
	debriefContinue( page );
	CHECK( page.items.front().text == "{marker}{name}" );
}

TEST_CASE( "MW4 debrief with only a close icon gets one visible exit with the same bookkeeping" )
{
	using namespace mc2::shell;
	Page page;
	page.width = 800; page.height = 600; page.background = "debrief.png";
	debriefContinue( page );
	CHECK( page.items.empty() );
	auto& close = page.items.emplace_back();
	close.kind = Kind::Image; close.art = "close.png"; close.action = "add:keep.week=1;set:keep.taken=;next";
	page.salvage = true;
	debriefContinue( page );
	CHECK( page.items.size() == 1 );
	page.salvage = false;
	debriefContinue( page );
	REQUIRE( page.items.back().kind == Kind::Button );
	CHECK( page.items.back().action == page.items.front().action );
	CHECK( page.items.back().y + page.items.back().h <= page.height );
	const auto count = page.items.size();
	debriefContinue( page );
	CHECK( page.items.size() == count );
}

TEST_CASE( "campaign shell: deploy into an empty saved position without hiding another unit" )
{
	struct Unit { int slot; int getForceGroup() const { return slot; } } a{ 3 }, b{ 1 };
	const std::array lance{ &a, &b };
	CHECK( mc2::shell::firstFreeSlot( lance, 4 ) == 2 );
	a.slot = 2;
	CHECK( mc2::shell::firstFreeSlot( lance, 4 ) == 3 );
	CHECK( mc2::shell::firstFreeSlot( lance, 2 ) == 0 );
}

TEST_CASE( "MW4 defeat keeps the week and contract across button, close and Escape" )
{
	using namespace mc2::shell;
	Page page;
	page.width = 800; page.height = 600; page.background = "debrief.png";
	page.start = "add:keep.week=1";
	page.escape = "add:keep.week=1;set:keep.taken=;next";
	auto& close = page.items.emplace_back();
	close.kind = Kind::Image; close.art = "close.png"; close.action = page.escape;
	Item button{ Kind::Button };
	button.text = "Continue"; button.action = page.escape;
	button.x = 646; button.y = 552; button.w = 135; button.h = 23;
	page.items.push_back( button );
	debriefContinue( page );
	debriefRetry( page );
	CHECK( page.start.empty() );
	CHECK( page.escape == "retry;next" );
	CHECK( page.items.front().action == page.escape );
	CHECK( page.items[1].action == page.escape );
	CHECK( page.items[1].text == "Retry" );
	CHECK( page.items.back().action == "skip;next" );
	CHECK( page.items.back().show == "{canskip}" );
	CHECK_FALSE( shown( page.items.back().show, []( auto ) { return std::string{}; } ) );
	CHECK( shown( page.items.back().show, []( auto ) { return std::string( "1" ); } ) );
	CHECK( page.items.back().x + page.items.back().w <= page.items[1].x );
	CHECK( hasWayOut( page, true ) );
}

TEST_CASE( "campaign shell: a page file is read, a bad one is refused with its reason" )
{
	FakeFile f{ { { "Shell", { { "Width", "800" }, { "Height", "600" }, { "Skip", "briefing" } } },
		{ "Item0", { { "Type", "list" }, { "Name", "bay" }, { "W", "200" }, { "H", "90" }, { "Cols", "2" }, { "RowH", "30" } } },
		{ "Item1", { { "Type", "button" }, { "W", "10" }, { "H", "10" }, { "Action", "launch" }, { "Color", "255" } } } } };
	mc2::shell::Page page;
	std::string why;
	REQUIRE( mc2::shell::readPage( f, page, why ) );
	CHECK( page.width == 800 );
	CHECK( page.skip == "briefing" );
	CHECK_FALSE( page.salvage );
	REQUIRE( page.items.size() == 2 );
	CHECK( page.items[0].rowW == 100 );
	CHECK( page.items[1].color == 0xff0000ffu );
	mc2::shell::Page part;
	part.items.emplace_back().name = "menu";
	mc2::shell::include( page, part );
	REQUIRE( page.items.size() == 3 );
	CHECK( page.items[0].name == "menu" );
	CHECK( mc2::shell::hasWayOut( page, false ) );
	CHECK_FALSE( mc2::shell::hasWayOut( page, true ) );   // `launch` does not close a result page
	page.items.back().action = "set:tab=ready;go:mechbay";
	CHECK( mc2::shell::hasWayOut( page, false ) );
	CHECK( mc2::shell::inFolder( "pilot_a.png" ) );
	for ( const char* out : { "../a.png", "b/..\\a.png", "/a.png", "\\a.png", "C:a.png" } ) CHECK_FALSE( mc2::shell::inFolder( out ) );
	f.blocks["Item1"]["Type"] = "window";
	CHECK_FALSE( mc2::shell::readPage( f, page, why ) );
	CHECK( why == "Item1: unknown Type" );
	f.blocks["Item0"].erase( "RowH" );
	CHECK_FALSE( mc2::shell::readPage( f, page, why ) );
	CHECK( why == "Item0: no size" );
	f.blocks.clear();
	CHECK_FALSE( mc2::shell::readPage( f, page, why ) );
}

TEST_CASE( "campaign shell: MC1 cards service the selected unit in place" )
{
	using mc2::shell::cardAction;
	CHECK( cardAction( "refit", true ) == "repair" );
	CHECK( cardAction( "repairall", true ) == "repairall" );
	CHECK( cardAction( "fitpart", true ) == "fitpart" );
	CHECK( cardAction( "refit", false ) == "refit" );
	using namespace mc2::shell;
	Page p;
	p.items.push_back( Item{ .kind = Kind::Bar, .text = "{sel.cond.armor}" } );
	p.items.push_back( Item{ .kind = Kind::Bar, .text = "{cond.engine}" } );
	p.items.push_back( Item{ .kind = Kind::Bar, .text = "{cost}" } );
	serviceBars( p );
	CHECK( p.items[0].action == "mend:armor" );
	CHECK( p.items[1].action == "mend:engine" );
	CHECK( p.items[2].action.empty() );
}

TEST_CASE( "campaign shell: legacy command center shortcuts work with or without a contract" )
{
	using namespace mc2::shell;
	Page p;
	for ( const char* art : { "nav_market.png", "nav_mechlab.png" } )
	{
		p.items.push_back( Item{ .art = art, .action = "go:bay", .show = "!{var.view}=star&{keep.taken}" } );
		p.items.push_back( Item{ .art = art, .action = "set:view=star", .show = "!{var.view}=star&!{keep.taken}" } );
	}
	commandCenter( p );
	REQUIRE( p.items.size() == 2 );
	for ( const auto& it : p.items )
	{
		CHECK( it.action == "go:bay" );
		CHECK( shown( it.show, []( auto ) { return ""; } ) );
		CHECK( shown( it.show, []( std::string_view k ) { return k == "keep.taken" ? "contract" : ""; } ) );
		CHECK_FALSE( shown( it.show, []( auto ) { return "star"; } ) );
	}
	CHECK( shortcutDone( 0, 2, 0, false, true ) );
	CHECK( shortcutDone( 1, 2, 1, true, false ) );
	CHECK_FALSE( shortcutDone( -1, 2, 1, true, false ) ); // normal briefing route
	CHECK_FALSE( shortcutDone( 1, 2, 0, false, true ) ); // shopping from the bay
	CHECK_FALSE( shortcutDone( 1, 2, 1, false, true ) ); // modify
}

TEST_CASE( "campaign shell: the page keeps its shape in the middle of the window" )
{
	const auto wide = mc2::shell::fitPage( 640, 480, 1920, 960 );
	CHECK( wide.scale == 2 );
	CHECK( wide.ox == 320 );
	CHECK( wide.oy == 0 );
	CHECK( wide.at( 640, 480, 0, 0 ).x == 1600 );
	CHECK( mc2::shell::fitPage( 640, 480, 640, 960 ).oy == 240 );
}

TEST_CASE( "campaign shell: text keys and show rules" )
{
	const auto look = []( std::string_view key ) -> std::string { return key == "tab" ? "mechs" : key == "none" ? "0" : ""; };
	CHECK( mc2::shell::expand( "a {tab} {x}b {open", look ) == "a mechs b {open" );
	CHECK( mc2::shell::shown( "", look ) );
	const auto p = mc2::shell::paragraph( "#ff8000|Hello", 0xffffffff, 0 );
	CHECK( ( p.text == "Hello" && p.color == 0xffff8000u && p.align == 2 ) );
	CHECK( mc2::shell::paragraph( "#12 is not a colour", 7, 1 ).text == "#12 is not a colour" );
	CHECK( mc2::shell::shown( "{tab}=mechs", look ) );
	CHECK_FALSE( mc2::shell::shown( "!{tab}=mechs", look ) );
	CHECK_FALSE( mc2::shell::shown( "{none}", look ) );
	CHECK( mc2::shell::shown( "{tab}&!{none}", look ) );
	CHECK_FALSE( mc2::shell::shown( "{tab}&{none}", look ) );
	const auto band = mc2::shell::paragraph( "#ffffff@006000 Short", 0, 0 );
	CHECK( ( band.text == "Short" && band.band == 0xff006000u ) );
	CHECK( mc2::shell::shown( "9<=10", look ) );   // numbers, not letters
	CHECK_FALSE( mc2::shell::shown( "{tab}=mechs&11<=10", look ) );
	CHECK( mc2::shell::grouped( "1250000" ) == "1,250,000" );
	CHECK( mc2::shell::grouped( "-250" ) == "-250" );
	CHECK( mc2::shell::grouped( "3050 AD" ) == "3050 AD" );
	FakeFile f{ { { "Table", { { "Keys", "id,cost" } } }, { "Row0", { { "id", "eaton" }, { "cost", "1000" } } }, { "Row1", { { "id", "styk" } } }, { "Row3", {} } } };
	const auto rows = mc2::shell::readTable( f );
	REQUIRE( rows.size() == 2 );
	CHECK( rows[0].at( "cost" ) == "1000" );
	CHECK_FALSE( rows[1].contains( "cost" ) );
}

TEST_CASE( "campaign shell: the original's letters, drag and drop, arrow keys" )
{
	FakeFile f{ { { "Letters0", { { "Height", "8" }, { "Cell", "16" }, { "Art", "a.png" }, { "Widths1", "0004FF" } } } } };   // B is 4 wide, C is cut to the cell
	f.blocks["Letters0"]["Widths0"] = std::string( 128, '0' );
	const auto letters = mc2::shell::readLetters( f );
	REQUIRE( letters.size() == 1 );
	CHECK( letters[0].wide( "ABC" ) == 20 );
	mc2::shell::Letters one;
	one.width.fill( 1 );
	CHECK( mc2::shell::wrapWords( "two words", 5, one ) == std::vector<std::string>{ "two", "words" } );
	CHECK( mc2::shell::wrapWords( "longword", 4, one ) == std::vector<std::string>{ "long", "word" } );
	CHECK( mc2::shell::wrapWords( "", 4, one ).size() == 1 );
	CHECK( mc2::shell::wrapWords( "a", 0, one ).size() == 1 );   // no room at all still ends
	CHECK( mc2::shell::withDots( "mc1campaignoperation3mission2before", 10, one ) == "mc1camp..." );   // the dots fit in the cell
	CHECK( mc2::shell::withDots( "short", 20, one ) == "short..." );
	CHECK( mc2::shell::dropAction( "ready>deploy;own>set:ask=sell", "own" ) == "set:ask=sell" );
	CHECK( mc2::shell::dropAction( "ready>deploy", "own" ).empty() );
	const std::vector<mc2::shell::Rect> places{ { 0, 0, 10, 10 }, { 0, 50, 10, 10 }, { 60, 0, 10, 10 } };
	CHECK( mc2::shell::nextPlace( places, std::nullopt, 0, 1 ) == 0 );
	CHECK( mc2::shell::nextPlace( places, places[0], 1, 0 ) == 2 );
	CHECK( mc2::shell::nextPlace( places, places[0], 0, 1 ) == 1 );
	CHECK( mc2::shell::nextPlace( places, places[0], -1, 0 ) == places.size() );
}

TEST_CASE( "campaign shell: a scroll bar thumb pulled by the mouse follows it" )
{
	const mc2::shell::Rect track{ 10, 100, 8, 200 };
	CHECK( mc2::shell::thumbScroll( 100, 0, track, 10, 10 ) == 0 );     // top
	CHECK( mc2::shell::thumbScroll( 200, 0, track, 10, 10 ) == 10 );    // middle
	CHECK( mc2::shell::thumbScroll( 300, 0, track, 10, 10 ) == 10 );    // bottom: the last line
	CHECK( mc2::shell::thumbScroll( 200, 40, track, 10, 10 ) == 6 );    // grab point kept
	CHECK( mc2::shell::thumbScroll( 400, 0, track, 10, 10 ) == 10 );    // pulled past the bottom stays there
	CHECK( mc2::shell::thumbScroll( 50, 0, track, 10, 10 ) == 0 );      // pulled past the top stays there
	CHECK( mc2::shell::thumbScroll( 300, 0, track, 5, 0 ) == 0 );       // text shorter than the window
}

TEST_CASE( "campaign shop: a hidden variant that one purchase file names stays on sale after a file that does not" )
{
	struct Unit
	{
		std::string name; bool named = false;
		const std::string& getName() const { return name; }
		std::string getFileName() const { return "commando.csv"; }
	} hidden{ "COM-A" };
	const mc2::shell::NamedVariants extra{ { "com-a" } }, bare;
	const std::vector<const Unit*> all{ &hidden };
	extra.mark( hidden );
	REQUIRE( bare.sells( hidden, all ) );
	bare.mark( hidden );
	CHECK( hidden.named );
}

TEST_CASE( "campaign lab: never pool small banks, prefer typed slots, preserve a refusal" )
{
	using namespace mc2::shell;
	std::vector<Bank> banks{ { "LeftArm", "pod", "Omni", 2 }, { "LeftArm", "arm", "Energy", 2 },
		{ "RightArm", "arm", "Ballistic", 5 } };
	CHECK( occupy( banks, "LeftArm", "Energy", 3 ) == -1 );
	CHECK( occupy( banks, "LeftArm", "Energy", 1 ) == 1 );
	CHECK( occupy( banks, "LeftArm", "Missile", 2 ) == 0 );
	CHECK( occupy( banks, "LeftArm", "Ballistic", 1 ) == -1 );
	CHECK( occupy( banks, "RightArm", "Energy", 1 ) == -1 );
	CHECK( occupy( banks, "RightArm", "Ballistic", 0 ) == -1 );
	CHECK( occupy( banks, "RightArm", "Ballistic", 5 ) == 2 );
	CHECK( banks[1].used == 1 );
	CHECK( banks[2].used == 5 );
}

TEST_CASE( "campaign result: settlement without free recovery, a reachable exit and all font sizes" )
{
	using namespace mc2::shell;
	FakeFile f;
	f.blocks["Shell"] = { { "Salvage", "1" }, { "Recover", "0" } };
	f.blocks["Item0"] = { { "Type", "button" }, { "Action", "retry;next" }, { "W", "135" }, { "H", "23" } };
	Page page;
	std::string why;
	REQUIRE( readPage( f, page, why ) );
	CHECK( page.salvage );
	CHECK_FALSE( page.recover );
	CHECK( hasWayOut( page, true ) );
	for ( int i = 0; i < 18; ++i )
		f.blocks["Letters" + std::to_string( i )] = { { "Name", "plain" }, { "Cell", "72" }, { "Height", std::to_string( 10 + i * 3 ) }, { "Art", "font.png" } };
	page.letters = readLetters( f );
	REQUIRE( page.letters.size() == 18 );
	CHECK( page.face( 60, "plain" )->height == 61 );
	for ( int k : { 1, 2 } )
	{
		const auto fit = fitPage( 800, 600, 1920.f * k, 1080.f * k );
		CHECK( fit.ox == doctest::Approx( 240 * k ) );
		CHECK( fit.oy == doctest::Approx( 0 ) );
		CHECK( fit.at( 646, 552, 135, 23 ).has( 1520.f * k, 1015.f * k ) );
	}
}

TEST_CASE( "campaign workshop: drop rules distinguish the source list and a portrait, and both market tabs are reachable" )
{
	using namespace mc2::shell;
	CHECK( dropAction( "reserve>deploy;alpha.face>swap", "alpha" ).empty() );
	CHECK( dropAction( "reserve>deploy;alpha.face>swap", "alpha.face" ) == "swap" );
	CHECK( dropAction( "spares>mount", "spares" ) == "mount" );
	CHECK( dropAction( "offers>trade:weapons", "offers" ) == "trade:weapons" );
	const auto tab = []( std::string_view k ) { return std::string( k == "var.market" ? "guns" : "" ); };
	CHECK( shown( "{var.market}=guns&!{note}", tab ) );
	CHECK_FALSE( shown( "!{var.market}=guns", tab ) );
	FakeFile f;
	f.blocks["Shell"] = { { "Workshop", "1" }, { "Escape", "page:mechbay" } };
	f.blocks["Item0"] = { { "Type", "button" }, { "W", "135" }, { "H", "23" }, { "Action", "page:mechbay" } };
	Page page;
	std::string why;
	REQUIRE( readPage( f, page, why ) );
	CHECK( page.workshop );
	CHECK( hasWayOut( page, false ) );
	CHECK( page.escape == "page:mechbay" );
}
