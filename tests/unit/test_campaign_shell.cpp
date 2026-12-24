#include "doctest.h"
#include "../../code/campaign_shell.h"
#include <map>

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
