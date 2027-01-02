// Draws the campaign mod's own between-mission screens (campaign_shell.h, docs/campaign-shell.md) and turns clicks into calls of LogisticsData.
// Every price, limit and refusal comes from LogisticsData; this file decides nothing about the game.
#include "campaign_shell.h"
#include "campaign_mounts.h"
#include "package_chassis.h"
#include "campaign_extra_game.h"
#include "economy_rules.h"
#include "logisticsmissioninfo.h"
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include "Platform/FileSystem.hpp"
#include "logisticsscreen.h"
#include "logistics.h"
#include "logisticsdialog.h"
#include "save_delete_target.h"
#include "logisticsdata.h"
#include "logisticserrors.h"
#include "menu_save.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "logisticsmech.h"
#include "logisticspilot.h"
#include "logisticscomponent.h"
#include "missionbriefingscreen.h"
#include "simplecamera.h"
#include "inifile.h"
#include "userinput.h"
#include "gamesound.h"
#include "multplyr.h"
#include "objective.h"
#include "team.h"
#include "tacmap.h"
#include "objmgr.h"
#include "mech.h"
#include "mech_death_policy.h"
#include "gvehicl.h"
#include "prefs.h"
#include "mc2str.h"
#include "mc2fmt.h"
#include "utils/mc2log.h"
#include "texture_assets.h"
#include "mc2movie.h"
#include "paths.h"
#include "../GameOS/gameos/ui_texture.h"
#include "../GameOS/gameos/gos_render.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "../res/strings.res.h"
#include "loading_detail.h"

namespace mc2::shell {
namespace {

constexpr std::string_view kDir = "data/ui/shell/";
constexpr int kLanceSlots = 12;
constexpr float kArrowWait = 0.35f, kArrowStep = 0.06f;
Cell g_jump;
bool g_afterResult = false;   // a result page opened: the next other page tidies the lance once

struct NamedCell { std::string_view name; Cell cell; };
constexpr NamedCell kCells[] = { { "selection", { 0, 1 } }, { "briefing", { 1, 1 } }, { "purchase", { 2, 0 } },
	{ "mechbay", { 2, 1 } }, { "loadout", { 2, 2 } }, { "pilots", { 3, 1 } } };

struct FitReader
{
	FitIniFile fit;
	bool seekBlock( const std::string& name ) { return NO_ERR == fit.seekBlock( name.c_str() ); }
	std::string str( std::string_view key ) { char v[2048] = ""; return NO_ERR == fit.readIdString( key, v, sizeof( v ) - 1 ) ? v : ""; }
	long num( std::string_view key, long fallback ) { long v = 0; return NO_ERR == fit.readIdLong( key, v ) ? v : fallback; }
};

MenuChoice g_menu;
std::optional<Page> readWhole( std::string_view name );

std::string whole( float v ) { return std::to_string( std::lround( v ) ); }

struct Row
{
	std::map<std::string, std::string, std::less<>> value;
	LogisticsVariant* variant = nullptr;
	LogisticsMech* mech = nullptr;
	LogisticsPilot* pilot = nullptr;
	long offer = -1;
	long x = -1, y = -1;   // fitted weapon cell
	struct Part { int id = -1; long slot = -1; };
	Part part;
	std::map<std::string, std::vector<Part>, std::less<>> payloadParts;
	std::size_t objective = 0;
	std::filesystem::file_time_type stamp{};
};

void addPilot( Row& r, LogisticsPilot* p )
{
	if ( !p ) return;
	char rank[64] = "";
	cLoadString( p->getRank() != 4 ? IDS_GREEN + p->getRank() : IDS_ACE, rank, 63 );
	r.pilot = p;
	r.value["pilot"] = p->getName();
	std::ranges::transform( std::string( r.value["pilot"] ), std::back_inserter( r.value["callsign"] ), []( unsigned char c ) { return static_cast<char>( std::toupper( c ) ); } );
	r.value["pilotfile"] = mc2::str::file_stem( p->getFileName() );
	r.value["rank"] = rank;
	if ( p->isDead() ) r.value["dead"] = "1";
	if ( p->wounds ) r.value["wounds"] = std::to_string( p->wounds );
	r.value["health"] = std::to_string( mc2::extra::maxWounds + 1 - p->wounds );
	r.value["gunnery"] = whole( p->getGunnery() );
	r.value["piloting"] = whole( p->getPiloting() );
	r.value["kills"] = std::to_string( p->getMechKills() + p->getVehicleKills() + p->getInfantryKills() );
}

// The number its pictures and name carry in the chassis file. A unit the player rebuilt in the lab (and every one a save brings back) has none:
// it takes the number of the variant of its chassis that differs from it in the fewest parts. Every page row takes the number from here.
int pictureVariant( LogisticsVariant* v )
{
	if ( v->isDesignerMech() ) return v->getFileID();
	LogisticsComponent* parts[256];
	long count = 256;
	if ( 0 != v->getComponents( count, parts ) ) return v->getFileID();
	LogisticsVariant* same[64];
	int found = 64, best = v->getFileID(), fewest = std::numeric_limits<int>::max();
	(void)LogisticsData::instance->getChassisVariants( v->getChassis(), same, found );
	for ( int s = 0; s < std::min( found, 64 ); ++s )
	{
		LogisticsComponent* other[256];
		long n = 256;
		if ( !same[s]->isDesignerMech() || 0 != same[s]->getComponents( n, other ) ) continue;
		std::vector<std::string_view> left;
		for ( long i = 0; i < count; ++i ) left.emplace_back( parts[i]->getName() );
		int shared = 0;
		for ( long i = 0; i < n; ++i )
			if ( const auto hit = std::ranges::find( left, std::string_view( other[i]->getName() ) ); hit != left.end() ) { left.erase( hit ); ++shared; }
		if ( const int apart = static_cast<int>( count ) + static_cast<int>( n ) - 2 * shared; apart < fewest ) { fewest = apart; best = same[s]->getFileID(); }
	}
	return best;
}

void addVariant( Row& r, LogisticsVariant* v, const std::string& bullet )
{
	r.variant = v;
	r.value["mech"] = v->getName();
	r.value["chassis"] = v->getChassisDisplayName();
	r.value["mechfile"] = mc2::str::file_stem( v->getFileName() );
	r.value["tons"] = whole( v->getMaxWeight() );
	r.value["cost"] = std::to_string( v->getCost() );
	r.value["armor"] = std::to_string( v->getArmor() );
	r.value["speed"] = std::to_string( v->getSpeed() );
	r.value["jump"] = std::to_string( v->getJumpRange() );
	r.value["class"] = v->getMechClass();
	// The display class can be translated or a weight class even for a vehicle CSV.
	r.value["isvehicle"] = v->getChassis()->isVehicle() ? "1" : "";
	r.value["variant"] = std::to_string( pictureVariant( v ) );
	r.value["load"] = std::to_string( v->getWeight() ) + "/" + whole( v->getMaxWeight() );
	LogisticsComponent* parts[256];
	long count = 256;
	std::string& payload = r.value["payload"];
	if ( 0 != v->getComponents( count, parts ) ) return;
	for ( long i = 0; i < count; ++i ) payload.append( parts[i]->getName() ).append( "\n" );
	std::vector<std::pair<std::string, int>> kinds;   // "4 SR Missile Pack", as the original's shop writes it
	for ( long i = 0; i < count; ++i )
		if ( const auto same = std::ranges::find( kinds, std::string( parts[i]->getName() ), &std::pair<std::string, int>::first ); same != kinds.end() ) ++same->second;
		else kinds.emplace_back( parts[i]->getName(), 1 );
	for ( const auto& [name, many] : kinds ) r.value["counted"].append( std::to_string( many ) ).append( " " ).append( name ).append( "\n" );
	// The same by reach, weakest first, as the original lists them: short, medium, long, and what is no weapon.
	std::vector<long> slots;
	for ( long i = 0; i < count; ++i ) slots.push_back( i );
	std::ranges::stable_sort( slots, {}, [&]( long i ) { return parts[i]->getDamage(); } );
	for ( long i : slots )
	{
		const int reach = parts[i]->isWeapon() ? std::clamp<int>( parts[i]->getRangeType(), 0, 2 ) : 3;
		const auto section = std::array{ "short", "medium", "long", "other" }[reach];
		r.value[section].append( bullet ).append( parts[i]->getName() ).append( "\n" );
		r.payloadParts[section].push_back( { parts[i]->getID(), i } );
	}
}

// One page-local transaction. The live unit, inventory and save writer cannot
// see a half-finished refit. A component is addressed by cell, never by name.
struct Workshop
{
	LogisticsMech* unit = nullptr;
	std::unique_ptr<LogisticsVariant> draft;
	std::vector<Bank> banks;
	std::map<int, Entry> specs;
	mc2::extra::Store store;
	std::vector<Row> fitted, armor;
	Entry summary;

	static int number( const Entry& e, const char* key )
	{
		const auto it = e.find( key );
		return it == e.end() ? -1 : std::atoi( it->second.c_str() );
	}

	std::string begin( LogisticsMech* m, const std::vector<Entry>& places, const std::vector<Entry>& weapons )
	{
		*this = {};
		if ( !m || !m->getVariant()->getChassis()->getPackage() ) return "Select a unit to refit.";
		const std::string file = mc2::str::file_stem( m->getFileName() );
		for ( const auto& e : places )
		{
			const int slots = number( e, "slots" );
			if ( slots > 0 && slots <= 12 && e.contains( "mechfile" ) && mc2::str::iequals( file, e.at( "mechfile" ) )
				&& e.contains( "region" ) && e.contains( "zone" ) && e.contains( "kind" ) )
				banks.push_back( { e.at( "region" ), e.at( "zone" ), e.at( "kind" ), slots } );
		}
		for ( const auto& e : weapons )
			if ( e.contains( "kind" ) && number( e, "size" ) > 0 ) specs[number( e, "id" )] = e;
		if ( banks.empty() || specs.empty() ) return "No mount data for this chassis.";
		unit = m;
		draft = std::make_unique<LogisticsVariant>( *m->getVariant() );
		store = LogisticsData::instance->extra.parts;
		refresh();
		return {};
	}

	void refresh()
	{
		auto& v = *draft;
		fitted.clear();
		armor.clear();
		for ( auto& bank : banks ) bank.used = 0;
		const auto& pc = *v.getChassis()->getPackage();
		float mass = pc.emptyMass, fire = 0;
		const auto record = v.locationRecord();
		LogisticsComponent* parts[64];
		long count = 64;
		v.getComponents( count, parts );
		for ( long i = 0; i < count; ++i )
		{
			auto& c = *parts[i];
			mass += c.getWeight();
			if ( !c.isWeapon() ) continue;
			fire += c.getDamage() * c.getMissilesOnHit();
			const auto& item = record.items[i];
			const auto* region = mc2pkg::regionForFootprint( pc, item.x, item.y, c.getComponentWidth(), c.getComponentHeight() );
			auto& row = fitted.emplace_back();
			auto& e = row.value;
			e = specs[c.getID()];
			e["part"] = c.getName();
			e["range"] = std::array{ "Short", "Medium", "Long" }[std::clamp<int>( c.getRangeType(), 0, 2 )];
			e["id"] = std::to_string( c.getID() );
			e["cell"] = std::format( "{},{}", item.x, item.y );
			e["region"] = region ? region->location : "";
			const int b = occupy( banks, e["region"], e["kind"], number( e, "size" ) );
			e["zone"] = b < 0 ? e["region"] : banks[b].zone;
			if ( b < 0 ) e["legacy"] = "1";
			row.x = item.x;
			row.y = item.y;
		}
		const auto points = v.armorAllocation();
		for ( int i = 0; i < 11; ++i )
		{
			auto& e = armor.emplace_back().value;
			e["area"] = std::to_string( i );
			e["location"] = i < 8 ? mc2pkg::locationNames[i] : std::string( mc2pkg::locationNames[i - 7] ) + " rear";
			e["points"] = std::to_string( points[i] );
		}
		summary = { { "name", v.getChassisDisplayName() }, { "mechfile", mc2::str::file_stem( v.getFileName() ) },
			{ "mass", std::format( "{:.1f}", mass ) }, { "max", whole( v.getMaxWeight() ) },
			{ "free", std::format( "{:.1f}", v.getMaxWeight() - mass ) }, { "fire", whole( fire ) },
			{ "armor", std::to_string( mc2::armor::total( points ) ) }, { "maxarmor", std::to_string( v.getMaxArmor() ) },
			{ "spare", std::to_string( v.getArmor() - mc2::armor::total( points ) ) },
			{ "speed", std::to_string( v.getSpeed() ) }, { "heat", std::to_string( v.getHeat() ) },
			{ "cool", std::to_string( v.getMaxHeat() ) }, { "cost", std::to_string( v.getCost() ) } };
	}

	std::string change( std::string_view verb, const Row& picked, const Row& target )
	{
		if ( !draft ) return "Select a unit to refit.";
		if ( verb == "commitfit" ) return LogisticsData::instance->saveRefit( unit, *draft );
		auto next = std::make_unique<LogisticsVariant>( *draft );
		auto stock = store;
		if ( verb == "plate" || verb == "unplate" )
		{
			auto record = next->locationRecord();
			record.armor = next->armorAllocation();
			if ( !next->getChassis()->armorEditable || next->omniRulesApply() || !mc2::armor::step( record.armor, number( picked.value, "area" ),
				verb == "plate" ? 1 : -1, next->armorCapacity(), next->getArmor() ) ) return "Fixed armor, no spare points or location limit.";
			record.armorExplicit = true;
			if ( !next->restoreLocationRecord( std::move( record ) ) ) return "Cannot change armor.";
		}
		else if ( verb == "mount" )
		{
			const int id = number( picked.value, "id" ), index = number( target.value, "bank" );
			if ( index < 0 || index >= std::ssize( banks ) ) return "Drop on a bank.";
			if ( id < 0 || stock[std::to_string( id )] <= 0 || !specs.contains( id ) ) return "No spare weapon.";
			const auto& bank = banks[index];
			if ( !bank.accepts( specs[id]["kind"], number( specs[id], "size" ) ) ) return "Wrong type or not enough free slots.";
			auto part = LogisticsData::instance->getComponent( id );
			if ( !part || !part->get().isWeapon() ) return "No such weapon.";
			const auto& regions = next->getChassis()->getPackage()->regions;
			const auto at = std::ranges::find( regions, bank.region, &mc2pkg::Region::location );
			if ( at == regions.end() ) return "No combat socket here.";
			auto place = next->packageLocationPlace( &part->get(), static_cast<int>( at - regions.begin() ) );
			if ( !place.legal ) return place.reason;
			if ( next->addComponent( &part->get(), place.x, place.y ) != 0 ) return "Check heat, weight and space.";
			// The legacy mapper numbers a new item from zero. Surviving items
			// already have slots, so use the first actual vacancy in this region.
			auto record = next->locationRecord();
			auto& last = record.items.back();
			last.location = mc2pkg::locationIndex( bank.region ).value_or( -1 );
			last.slot = 0;
			while ( std::any_of( record.items.begin(), record.items.end() - 1,
				[&]( const auto& other ) { return other.location == last.location && other.slot == last.slot; } ) ) ++last.slot;
			last.hardpoint = 0;
			record.edited = true;
			if ( !next->restoreLocationRecord( std::move( record ) ) ) return "Cannot place weapon.";
			if ( const char* reason = next->mechLabSaveRefusal() ) return reason;
			--stock[std::to_string( id )];
		}
		else
		{
			bool removed = false;
			for ( const Row& row : fitted )
			{
				if ( verb != "strip" && ( row.x != picked.x || row.y != picked.y ) ) continue;
				if ( !next->removeComponent( row.x, row.y ) ) return "Cannot remove this weapon.";
				++stock[row.value.at( "id" )];
				removed = true;
			}
			if ( !removed ) return "Select a fitted weapon.";
		}
		draft = std::move( next );
		store.swap( stock );
		refresh();
		return {};
	}
};


class Screen final : public LogisticsScreen
{
public:
	// Defined first: clang (Linux, macOS) refuses a deduced return type that is used by an earlier member.
	auto look( const Row* row = nullptr ) { return [this, row]( std::string_view key ) { return value( key, row ); }; }
	Screen( std::string name, Page page, bool lost ) : name_( std::move( name ) ), page_( std::move( page ) ), home_( page_ ), lost_( lost ) {}
	LossChoice choice = LossChoice::Ask;
	// A retry-only debrief also ends here, without salvage or pilot review.
	bool settles() const { return page_.salvage || choice == LossChoice::Retry; }
	static void forgetFilm() { seenFilm_.clear(); }   // a new campaign shows its operation film again

	void begin() override
	{
		status = RUNNING;
		lab_ = {};
		if ( name_ == "loading" ) return;   // display only, no mission selection, audio or input
		page_ = home_;
		overlay_ = false;
		confirm_.clear();
		vars_["ask"].clear();
		if ( name_ == "selection" && PlayerFrontEnd::activeModId() == "mw4_campaign" ) vars_["view"].clear();
		selected_ = {};
		lastMech_ = nullptr;
		scroll_.clear();
		note_.clear();
		auto* ld = LogisticsData::instance;
		// Both legacy Retry and the current conditional buttons can return
		// to this contract. Do not change the company before that choice.
		const bool failedContract = lost_ && PlayerFrontEnd::activeModId() == "mw4_campaign";
		if ( !failedContract ) ld->giveStartParts();   // a part-store campaign opens with its start parts, once
		if ( name_ != "result" )
		{
			const char* missions[64] = {};
			long count = 64;
			if ( 0 == ld->getAvailableMissions( missions, count ) && count > 0 && !ld->getMissionAvailable( ld->getCurrentMission().c_str() ) )
			{
				for ( long m = 0; m < count && m < 64; m++ )	// a refused mission (missing purchase file) is passed over
					if ( ld->setCurrentMission( missions[m] ) )
						break;
			}
			if ( !page_.skip.empty() && count == 1 ) go( page_.skip );
		}
		if ( name_ != "result" )
		{
			note_ = ld->takeLoadNotice();   // what a loaded game lost, once
			// The first page after a result: a rescued unit without a pilot waits in the Ready Area instead of standing in the lance,
			// and the lance closes up behind it in slot order.
			if ( g_afterResult )
			{
				auto lance = ld->getForceGroup();
				std::ranges::stable_sort( lance, []( LogisticsMech* a, LogisticsMech* b ) { return a->getForceGroup() < b->getForceGroup(); } );
				const bool removed = std::ranges::any_of( lance, [&]( LogisticsMech* m ) { return !m->getPilot() && !ld->isVehicleUnit( m ); } );
				int next = 1;
				for ( LogisticsMech* m : lance )
				{
					if ( !m->getPilot() && !ld->isVehicleUnit( m ) ) m->setForceGroup( 0 );
					else if ( removed ) m->setForceGroup( next++ );
				}
				g_afterResult = false;
			}
		}
		else g_afterResult = !failedContract;
		readMission();
		if ( name_ == "result" && page_.salvage ) settle();
		if ( page_.music >= 0 ) soundSystem->playDigitalMusic( page_.music );
		else if ( name_ != "result" ) soundSystem->playDigitalMusic( ld->getCurrentMissionTune().value_or( -1 ) );
		drag_ = {};
		arrow_ = {};
		pull_ = {};
		focus_.reset();
		film_.reset();
		// Expand each step after the preceding init/set has run, just as for a click.
		startPage();
	}

	void startPage()
	{
		if ( page_.start.empty() || !shown( page_.startShow, look() ) ) return;
		if ( startDepth_ >= 16 ) { refused_ = true; note_ = "Too many page redirects."; return; }
		++startDepth_;
		act( page_.start );
		--startDepth_;
	}
	void end() override { status = DONE; lab_ = {}; film_.reset(); camera_.setMech( nullptr ); shownModel_.clear(); drag_ = {}; arrow_ = {}; pull_ = {}; }   // a finished page draws nothing behind the next screen

	void update() override
	{
		userInput->setMouseCursor( mState_NORMAL );
		userInput->mouseOn();
		if ( status != RUNNING || !place() ) return;
		if ( pull_.key.empty() )
		{
			hover_.clear();
			for ( const Item& it : page_.items )
				if ( !it.help.empty() && it.row.empty() && over( it, 0, 0 ) && shown( it.show, look() ) ) hover_ = it.help;   // the topmost one
			if ( const long wheel = userInput->getMouseWheelDelta() ) turnWheel( wheel > 0 ? -1 : 1 );
		}
		if ( !shownModel_.empty() ) camera_.update();
		if ( film_ ) film_->update();
		if ( !pull_.key.empty() )
		{
			if ( gos_WindowUnfocused() || gos_GetKeyStatus( KEY_ESCAPE ) == KEY_PRESSED ) { pull_ = {}; return; }
			if ( pull_.service )
			{
				if ( userInput->getMouseLeftButtonState() != MC2_MOUSE_DOWN ) releaseBar();
				return;
			}
			if ( userInput->getMouseLeftButtonState() != MC2_MOUSE_DOWN ) pull_ = {};
			else { pullThumb(); return; }
		}
		if ( !drag_.from.empty() ) { follow(); return; }
		if ( !arrow_.action.empty() )
		{
			if ( userInput->getMouseLeftButtonState() != MC2_MOUSE_DOWN || gos_WindowUnfocused() || !arrow_.at.has( mouseX_, mouseY_ ) ) arrow_ = {};
			else if ( userInput->getMouseLeftHeld() >= arrow_.next )
			{
				act( arrow_.action );
				arrow_.next = userInput->getMouseLeftHeld() + kArrowStep;
			}
		}
		if ( keys() ) return;
		if ( userInput->isRightClick() ) rightClick();
		else if ( userInput->isLeftClick() ) click();
	}

	void render() override { render( 0, 0 ); }
	void render( int, int ) override
	{
		if ( ( status != RUNNING && !( status == NEXT && name_ == "result" ) ) || !place() ) return;   // a closed result page stays drawn behind the question of a lost mission
		float w = 0, h = 0;
		GuiRuntime::GetDisplaySize( w, h );
		GuiRuntime::DrawUiRect( 0, 0, w, h, 0xff000000, true );
		if ( !page_.background.empty() ) image( page_.background, fit_.at( 0, 0, static_cast<float>( page_.width ), static_cast<float>( page_.height ) ) );
		for ( const Item& it : page_.items )
			if ( it.row.empty() && shown( it.show, look() ) ) draw( it, 0, 0, nullptr );
		if ( focus_ ) frame( *focus_ );
		if ( drag_.moving )
		{
			const float side = 32 * fit_.scale;
			image( expand( drag_.art, look( &drag_.row ) ), { mouseX_ - side / 2, mouseY_ - side / 2, side, side } );
		}
	}

private:
	// ---- mouse, keys and pad (the pad arrives as keys and pointer) ----
	void click()
	{
		// Topmost first: later items lie over earlier ones.
		for ( auto i = page_.items.rbegin(); i != page_.items.rend(); ++i )
		{
			if ( !i->row.empty() || !shown( i->show, look() ) ) continue;
			if ( i->kind == Kind::List )
			{
				if ( clickList( *i ) ) return;
			}
			else if ( i->kind == Kind::Thumb && over( *i, 0, 0 ) )   // hold the thumb, or one page above or below it
			{
				clickThumb( *i, i->source, 0, 0 );
				return;
			}
			else if ( !i->action.empty() && over( *i, 0, 0 ) )
			{
				const std::string action = i->action;
				const Rect r = at( i->x, i->y, i->w, i->h );
				activate( action, r );
				if ( status == RUNNING ) holdArrow( action, r );
				return;
			}
		}
	}

	void activate( std::string_view action, Rect r )
	{
		if ( !action.starts_with( "mend:" ) ) return act( action );
		if ( selected_.mech && r.w > 0 && PlayerFrontEnd::activeModId() == "mc1_campaign" )
		{
			pull_ = { std::string( action.substr( 5 ) ), 0, r, true };
			arrow_ = {};
			if ( keyed_ ) releaseBar( true );
		}
	}

	void releaseBar( bool full = false )
	{
		const auto bar = std::exchange( pull_, {} );
		const float amount = bar.track.h > bar.track.w
			? ( bar.track.y + bar.track.h - mouseY_ ) / std::max( 1.f, bar.track.h - 1.f )
			: ( mouseX_ - bar.track.x ) / std::max( 1.f, bar.track.w - 1.f );
		const int percent = full ? 100 : static_cast<int>( std::round( 100 * std::clamp( amount, 0.f, 1.f ) ) );
		auto* ld = LogisticsData::instance;
		const auto before = ld->getCBills();
		if ( !ld->repair( *selected_.mech, bar.key, percent ) ) note_ = "You cannot pay for this repair.";
		else { reselect(); note_ = "Repair: " + std::to_string( before - ld->getCBills() ) + " RP"; }
	}

	// Calls to( list, entry, its index, x, y ) for every entry in sight, the topmost list first, until one returns true.
	template <class To> bool eachEntry( To&& to )
	{
		for ( auto i = page_.items.rbegin(); i != page_.items.rend(); ++i )
		{
			if ( i->kind != Kind::List || !i->row.empty() || !shown( i->show, look() ) ) continue;
			const auto all = entries( *i );
			for ( std::size_t n = 0; n < all.size(); ++n )
				if ( long x = 0, y = 0; cell( *i, n, all.size(), x, y ) && to( *i, all[n], n, x, y ) ) return true;
		}
		return false;
	}

	// A list or a text scrolls when it has a name; a text inside a list keeps its place per entry.
	void turnWheel( long by )
	{
		const bool inside = eachEntry( [&]( const Item& list, const Row& r, std::size_t n, long x, long y ) {
			for ( const Item& it : page_.items )
			{
				if ( it.row != list.name || !over( it, x, y ) || !shown( it.show, look( &r ) ) ) continue;
				const bool text = it.kind == Kind::Text && !it.name.empty();
				const bool bar = it.kind == Kind::Thumb && !it.source.empty();
				if ( !text && !bar ) continue;
				const std::string key = ( text ? it.name : it.source ) + "#" + std::to_string( n );
				long& s = scroll_[key];
				const long before = s;
				s = std::clamp( s + by, 0L, std::max( 0L, lastLine_[key] ) );
				return s != before;   // at its end the list itself moves on
			}
			return false; } );
		if ( inside ) return;
		for ( const Item& it : page_.items )
		{
			if ( !it.row.empty() || !shown( it.show, look() ) || !over( it, 0, 0 ) ) continue;
			if ( ( it.kind == Kind::List || it.kind == Kind::Text ) && !it.name.empty() ) scroll_[it.name] += by;
			else if ( it.kind == Kind::Thumb && !it.source.empty() ) scroll_[it.source] += by;
		}
	}

	void rightClick()
	{
		eachEntry( [&]( const Item& list, const Row& r, std::size_t n, long x, long y ) {
			for ( const Item& it : page_.items )   // a handle inside the entry (the portrait, the payload) has its own right click
				if ( it.row == list.name && !it.right.empty() && over( it, x, y ) && shown( it.show, look( &r ) ) )
				{
					pick( r );
					if ( it.name == "load" ) selected_.part = partAt( it, x, y, r, n );
					act( it.right );
					return true;
				}
			if ( list.right.empty() || !over( list.rowW, list.rowH, x, y ) ) return false;
			pick( r );
			act( list.right );
			return true; } );
	}

	// Keep the track of the actual row under the pointer, including its scroll offset.
	void clickThumb( const Item& it, std::string key, long dx, long dy )
	{
		const Rect track = at( it.x + dx, it.y + dy, it.w, it.h );
		const Rect t = thumb( it, track, key );
		if ( t.h <= 0 ) return;
		if ( t.has( mouseX_, mouseY_ ) ) { pull_ = { std::move( key ), mouseY_ - t.y, track }; arrow_ = {}; }
		else scroll_[key] += mouseY_ < t.y ? -seen_[key] : seen_[key];
	}

	void pullThumb()
	{
		scroll_[pull_.key] = thumbScroll( mouseY_, pull_.grab, pull_.track, seen_[pull_.key], lastLine_[pull_.key] );
	}

	void holdArrow( const std::string& action, const Rect& r )
	{
		if ( action.starts_with( "up:" ) || action.starts_with( "down:" ) ) arrow_ = { action, r, kArrowWait };
	}

	// The button is down on an entry: it follows the mouse, or was only clicked.
	void follow()
	{
		if ( std::hypot( mouseX_ - drag_.x, mouseY_ - drag_.y ) > 4 * fit_.scale ) drag_.moving = true;
		if ( userInput->getMouseLeftButtonState() == MC2_MOUSE_DOWN ) return;
		const Drag was = std::exchange( drag_, {} );
		if ( !was.moving ) { if ( !was.again.empty() ) act( was.again ); return; }
		for ( auto i = page_.items.rbegin(); i != page_.items.rend(); ++i )
		{
			const std::string_view what = dropAction( i->drop, was.from );
			if ( what.empty() || !i->row.empty() || !over( *i, 0, 0 ) || !shown( i->show, look() ) ) continue;
			// Let go on a unit, the thing goes to that unit.
			dropMech_ = nullptr;
			dropRow_ = {};
			eachEntry( [&]( const Item& list, const Row& r, std::size_t, long x, long y ) {
				if ( &list != &*i || !over( list.rowW, list.rowH, x, y ) ) return false;
				dropRow_ = r;
				if ( r.mech ) lastMech_ = dropMech_ = r.mech;
				return true; } );
			selected_ = was.row;
			dropping_ = true;
			act( what );
			dropping_ = false;
			return;
		}
	}

	// Arrow keys go to the next thing that can be clicked, Enter clicks it, Escape leaves. True = a key was used.
	bool keys()
	{
		const auto hit = []( gosEnum_KeyIndex k ) { return gos_GetKeyStatus( k ) == KEY_PRESSED; };
		if ( std::hypot( mouseX_ - restX_, mouseY_ - restY_ ) > 2 ) { focus_.reset(); restX_ = mouseX_; restY_ = mouseY_; }
		if ( !confirm_.empty() )
		{
			if ( hit( KEY_RETURN ) )
			{
				auto* ld = LogisticsData::instance;
				if ( confirm_ == "quit" ) gos_TerminateApplication();
				// Restart gets a new playthrough id on purpose: its after-mission saves never replace the run it restarts.
				else if ( const mc2::rules::GameRules loadedRules = ld->rules();   // a copy: the start clears the campaign it came from
					ld->startNewCampaign( mc2::str::file_stem( ld->getCampaignName() ).c_str(), true, &loadedRules ) ) status = RESTART;
				else note_ = "Could not start the campaign.";
				confirm_.clear();
				return true;
			}
			if ( hit( KEY_ESCAPE ) ) { confirm_.clear(); note_.clear(); return true; }
		}
		if ( hit( KEY_ESCAPE ) )
		{
			if ( !vars_["ask"].empty() ) act( "set:ask=" );
			else if ( name_ == "selection" && vars_["view"] == "star" ) act( "set:view=" );
			else act( page_.escape );
			return true;
		}
		if ( !page_.edit.empty() && vars_["ask"].empty() )
		{
			std::string& words = vars_[page_.edit];
			const char c = static_cast<char>( gos_GetKey() & 0xff );
			if ( c == '\b' ) { if ( !words.empty() ) words.pop_back(); }
			else if ( words.size() < 20 && ( std::isalnum( static_cast<unsigned char>( c ) ) || c == ' ' || c == '-' || c == '_' ) ) words += c;   // it becomes a file name
		}
		if ( focus_ && hit( KEY_RETURN ) )
		{
			mouseX_ = focus_->x + focus_->w / 2;
			mouseY_ = focus_->y + focus_->h / 2;
			keyed_ = true;
			click();
			keyed_ = false;
			if ( !drag_.from.empty() ) { const Drag was = std::exchange( drag_, {} ); if ( !was.again.empty() ) act( was.again ); }
			return true;
		}
		const float dx = static_cast<float>( hit( KEY_RIGHT ) - hit( KEY_LEFT ) ), dy = static_cast<float>( hit( KEY_DOWN ) - hit( KEY_UP ) );
		if ( dx == 0 && dy == 0 ) return false;
		std::vector<Rect> places;
		eachEntry( [&]( const Item& list, const Row& r, std::size_t, long x, long y ) {
			places.push_back( at( x, y, list.rowW, list.rowH ) );
			for ( const Item& it : page_.items )
				if ( it.row == list.name && !it.action.empty() && shown( it.show, look( &r ) ) ) places.push_back( at( x + it.x, y + it.y, it.w, it.h ) );
			return false; } );
		for ( const Item& it : page_.items )
			if ( it.row.empty() && it.kind != Kind::List && !it.action.empty() && shown( it.show, look() ) ) places.push_back( at( it.x, it.y, it.w, it.h ) );
		if ( const auto next = nextPlace( places, focus_, dx, dy ); next < places.size() ) focus_ = places[next];
		return true;
	}

	void frame( const Rect& r ) const
	{
		const float t = std::max( 1.f, fit_.scale );
		for ( const Rect& side : { Rect{ r.x, r.y, r.w, t }, Rect{ r.x, r.y + r.h - t, r.w, t }, Rect{ r.x, r.y, t, r.h }, Rect{ r.x + r.w - t, r.y, t, r.h } } )
			GuiRuntime::DrawUiRect( side.x, side.y, side.w, side.h, 0xffffffff, true );
	}

	void pick( const Row& r )
	{
		if ( vars_["ask"] == "delete" && !same( r ) ) vars_["ask"].clear();
		selected_ = r;
		if ( r.mech ) lastMech_ = r.mech;
		if ( !r.value.contains( "savetime" ) ) return;
		// A saved game: what is in it is read only now, not for every line of the list.
		if ( !page_.edit.empty() ) vars_[page_.edit] = selected_.value["file"];
		FitReader f;
		if ( NO_ERR != f.fit.open( savePathOf( selected_.value["file"] ).c_str(), READ, 50, true ) || !f.seekBlock( "General" ) ) return;
		selected_.value["savemission"] = f.str( "MissionName" );
		selected_.value["savemissionfile"] = f.str( "MissionFileName" );
		selected_.value["savecbills"] = std::to_string( f.num( "CBills", 0 ) );
		{	// absent (a save from before the record) ran under the mounted mod; "-" is stock
			const std::string recorded = f.str( "ActiveMod" );
			selected_.value["savemod"] = std::string( mc2::saveLabelMod( recorded, !recorded.empty(), PlayerFrontEnd::activeModId() ) );
		}
	}

	std::string savePathOf( const std::string& name ) const { return std::string( savePath ) + mc2::saveLeaf( saveLeaves_, name ); }

	void readSaves()
	{
		saves_.clear();
		saveLeaves_ = mc2::saveLeaves( mc2::platform::GlobLooseFiles( savePath, "*" ) );
		for ( const std::string& leaf : saveLeaves_ )
		{
			const std::string name = mc2::listedSaveStem( leaf ), path = std::string( savePath ) + leaf;
			if ( mc2::saveLeaf( saveLeaves_, name ) != leaf ) continue;
			if ( !isCorrectVersionCampaignSave( path ) ) continue;
			std::error_code none;
			// libc++ has no clock_cast: move the file clock's time to the system clock by the difference of the two "now"s.
			const auto stamp = std::filesystem::last_write_time( std::filesystem::u8path( path ), none );
			const auto when = std::chrono::system_clock::now() + ( stamp - std::filesystem::file_time_type::clock::now() );
			const std::time_t t = std::chrono::system_clock::to_time_t( std::chrono::time_point_cast<std::chrono::system_clock::duration>( when ) );
			char date[32] = "";
			if ( const std::tm* local = std::localtime( &t ); local && !none ) std::strftime( date, sizeof( date ), "%Y-%m-%d %H:%M", local );
			saves_.emplace_back().value = { { "file", name }, { "savetime", date } };
			saves_.back().stamp = stamp;
		}
		std::ranges::sort( saves_, std::greater{}, &Row::stamp );
	}

	// The save with this name in the list, as it is written on disk; empty = there is none.
	std::string savedAs( const std::string& name ) const
	{
		std::vector<std::string> listed;
		for ( const Row& r : saves_ ) listed.push_back( r.value.at( "file" ) );
		return mc2::save_delete::resolve( name, listed ).value_or( std::string() );
	}

	// As in the original: every enemy 'Mech left standing is yours, free of charge, and a pilot's new rank needs no page of its own.
	void settle()
	{
		if ( lost_ ) return;   // the same mission comes again, with the force and money it had
		auto* ld = LogisticsData::instance;
		for ( const Row& r : rows( "flown" ) )
			if ( r.pilot && !r.pilot->isDead() ) (void)r.pilot->promotePilot();
		if ( !page_.recover || ld->skipSalvageScreen() || !ObjectManager ) return;
		for ( int i = 0; i < ObjectManager->numMechs; ++i )
		{
			BattleMech* m = ObjectManager->getMech( i );
			LogisticsVariant* v = salvageVariant( m );
			if ( !v ) continue;
			ld->addMechToInventory( v, static_cast<LogisticsPilot*>( nullptr ), 0 );
			if ( ld->campaignInfo().linear().damage && !ld->getInventory().empty() ) ld->getInventory().back()->damage = mc2::extra::damageOf( *m );
			addVariant( salvage_.emplace_back(), v, page_.bullet );
		}
		mc2::fmt::print_out( "[CAMPAIGN_SHELL] salvage={} reward={} cbills={}\n", salvage_.size(), reward_, ld->getCBills() );
	}

	// ---- values ----

	std::string value( std::string_view key, const Row* row ) const
	{
		const auto in = []( const Row& r, std::string_view k ) { const auto f = r.value.find( k ); return f == r.value.end() ? std::string() : f->second; };
		if ( key.starts_with( '#' ) ) return grouped( value( key.substr( 1 ), row ) );   // {#cbills} = 250,000
		if ( key.starts_with( "keep." ) ) return LogisticsData::instance->extra.get( key.substr( 5 ) );
		if ( key.starts_with( "lab." ) )
		{
			const auto f = lab_.summary.find( key.substr( 4 ) );
			return f == lab_.summary.end() ? std::string() : f->second;
		}
		if ( key.starts_with( "sel." ) ) return in( selected_, key.substr( 4 ) );
		if ( key.starts_with( "var." ) ) { const auto f = vars_.find( key.substr( 4 ) ); return f == vars_.end() ? std::string() : f->second; }
		if ( row )
			if ( const auto f = row->value.find( key ); f != row->value.end() ) return f->second;
		auto* ld = LogisticsData::instance;
		if ( key == "cbills" ) return std::to_string( ld->getCBills() );
		if ( key == "weight" ) return std::to_string( ld->getCurrentDropWeight() );
		if ( key.starts_with( "tons." ) )   // tons.4 = the weight of force group 2 (its first place is 4)
		{
			const int first = std::atoi( std::string( key.substr( 5 ) ).c_str() );
			float sum = 0;
			for ( LogisticsMech* m : ld->getForceGroup() )
				if ( m->getForceGroup() > first && m->getForceGroup() <= first + 4 ) sum += m->getMaxWeight();
			return whole( sum );
		}
		if ( key == "phase" ) return std::string( graphics::loading_label( graphics::loading_phase() ) );
		if ( key == "limit" ) return std::to_string( ld->getMaxDropWeight() );
		if ( key == "canskip" ) return lost_ && ld->maySkipLostMission() ? "1" : "";
		if ( key == "places" ) return std::to_string( ld->getPlaces() );
		if ( key == "mission" ) return name_ == "result" && !lost_ ? ld->getLastMission() : ld->getCurrentMission();
		if ( key == "missionname" ) return name_ == "result" && !lost_ ? ld->getMissionFriendlyName( ld->getLastMission().c_str() ) : ld->getCurrentMissionFriendlyName();
		if ( key == "description" ) return ld->getCurrentMissionDescription();
		if ( key == "clock" )
		{
			char now[16] = "";
			const std::time_t t = std::time( nullptr );
			if ( const std::tm* local = std::localtime( &t ) ) std::strftime( now, sizeof( now ), "%H:%M:%S", local );
			return now;
		}
		if ( key == "movie" ) return filmName();
		if ( key == "newmovie" ) return filmName() == seenFilm_ ? std::string() : filmName();
		if ( key == "onlysale" )
		{
			std::vector<LogisticsVariant*> pool( 2048 );
			int count = static_cast<int>( pool.size() );
			ld->getPurchasableMechs( pool.data(), count );
			pool.resize( std::clamp( count, 0, 2048 ) );
			return !pool.empty() && std::ranges::all_of( pool, []( const LogisticsVariant* v ) { return v->getChassis()->isVehicle(); } ) ? "vehicles" : "";
		}
		if ( key == "note" )
		{
			if ( !note_.empty() ) return note_;
			// a grey launch button says why on the page's own refusal line
			const bool hasLaunch = std::ranges::any_of( page_.items, []( const Item& it ) { return it.action.contains( "launch" ); } );
			return hasLaunch ? launchRefusal() : std::string();
		}
		if ( key == "hover" ) return hover_;
		if ( key == "screen" ) return name_;
		if ( key.starts_with( "lost." ) ) { const auto f = lost_units_.find( key.substr( 5 ) ); return std::to_string( f == lost_units_.end() ? 0 : f->second ); }
		if ( key == "canlaunch" ) return launchRefusal().empty() ? "1" : "";
		if ( key == "won" ) return won_ ? "1" : "";
		if ( key == "bonus" ) return ld->extra.lastBonus ? std::to_string( ld->extra.lastBonus ) : "";
		if ( key == "repairallcost" )
		{
			long long sum = 0;
			for ( LogisticsMech* m : ld->getInventory() ) sum += ld->repairCost( *m );
			return sum ? std::to_string( sum ) : "";
		}
		if ( key == "reward" ) return std::to_string( reward_ );
		return {};
	}

	// Units out of action after the mission: lost.enemy, lost.enemymechs, lost.own, lost.ownmechs.
	// Counted when the page opens: the mission's units are gone while it is up.
	static long losses( std::string_view which )
	{
		long n = 0;
		if ( !ObjectManager || !Team::home ) return 0;
		const bool own = which.starts_with( "own" );
		const auto lossTeam = []( Mover* m ) { return m->prizeWreck ? m->prizeLossTeam : m->getTeam(); };
		const auto count = [&]( Mover* m ) {
			if ( !m || !( m->isDisabled() || m->isDestroyed() ) ) return;
			auto* team = lossTeam( m );
			if ( own ? team == Team::home : team && Team::home->isEnemy( team ) ) ++n;
		};
		if ( which == "enemypilots" )
		{
			for ( int i = 0; i < ObjectManager->numMechs; ++i )
				if ( BattleMech* m = ObjectManager->getMech( i ); m && lossTeam( m ) && Team::home->isEnemy( lossTeam( m ) ) && m->getPilot() && m->getPilot()->getStatus() == WARRIOR_STATUS_DEAD ) ++n;
			return n;
		}
		for ( int i = 0; i < ObjectManager->numMechs; ++i ) count( ObjectManager->getMech( i ) );
		if ( !which.ends_with( "mechs" ) )
			for ( int i = 0; i < ObjectManager->numVehicles; ++i ) count( ObjectManager->getVehicle( i ) );
		return n;
	}

	// The rows of a mod's table file, read once; those of `missions.fit` also add their keys to the campaign's missions (key `file`).
	const std::vector<Entry>& table( std::string_view name )
	{
		const auto [found, isNew] = tables_.try_emplace( std::string( name ) );
		const std::string path = std::string( kDir ) + std::string( name ) + ".fit";
		if ( FitReader r; isNew && inFolder( name ) && fileExists( path.c_str() ) && NO_ERR == r.fit.open( path.c_str() ) ) found->second = readTable( r );
		return found->second;
	}

	// What a list shows: the entries of its source that its Where lets through.
	std::vector<Row> entries( const Item& list )
	{
		std::vector<Row> out;
		if ( list.source.starts_with( "table:" ) )
		{
			Row r;
			for ( const Entry& e : table( std::string_view( list.source ).substr( 6 ) ) )
			{
				const auto own = [&]( std::string_view key ) { const auto f = e.find( key ); return f == e.end() ? value( key, nullptr ) : f->second; };
				if ( !shown( list.where, own ) ) continue;
				r.value = e;
				out.push_back( r );
			}
			return out;
		}
		out = rows( list.source );
		if ( !list.where.empty() ) std::erase_if( out, [&]( const Row& r ) { return !shown( list.where, look( &r ) ); } );
		return out;
	}

	std::vector<Row> rows( std::string_view source )
	{
		auto* ld = LogisticsData::instance;
		std::vector<Row> out;
		if ( source == "missions" )
		{
			const char* names[64] = {};
			long count = 64;
			if ( 0 != ld->getAvailableMissions( names, count ) ) count = 0;
			for ( long i = 0; i < count; ++i )
			{
				out.emplace_back().value = { { "file", names[i] }, { "name", ld->getMissionFriendlyName( names[i] ) },
					{ "current", mc2::str::iequals( ld->getCurrentMission(), std::string_view( names[i] ) ) ? "1" : "" } };
				for ( const Entry& e : table( "missions" ) )
					if ( const auto f = e.find( "file" ); f != e.end() && mc2::str::iequals( f->second, std::string_view( names[i] ) ) ) out.back().value.insert( e.begin(), e.end() );
			}
		}
		else if ( source.starts_with( "market" ) )
		{
			std::vector<LogisticsVariant*> pool( 2048 );
			int count = static_cast<int>( pool.size() );
			ld->getPurchasableMechs( pool.data(), count );
			for ( int i = 0; i < count && i < static_cast<int>( pool.size() ); ++i )
			{
				addVariant( out.emplace_back(), pool[i], page_.bullet );
				if ( const auto left = ld->extra.stock.find( pool[i]->getName() ); left != ld->extra.stock.end() ) out.back().value["avail"] = std::to_string( left->second );
				out.back().value["affordable"] = ld->canPurchaseMech( pool[i] ) ? "1" : "";
			}
		}
		else if ( source.starts_with( "units" ) || source == "bay" || source.starts_with( "lance" ) )
		{
			// lance = all twelve places, lance:4 = the four places of the second force group, and so on.
			const bool lance = source.starts_with( "lance" );
			const int first = source.size() > 6 ? std::atoi( std::string( source.substr( 6 ) ).c_str() ) : 0;
			if ( lance ) out.resize( source.size() > 6 ? 4 : kLanceSlots );
			if ( lance )
				for ( int i = std::max( 0, ld->getPlaces() - first ); i < static_cast<int>( out.size() ); ++i ) out[i].value["closed"] = "1";
			for ( LogisticsMech* m : ld->getInventory() )
			{
				const int group = m->getForceGroup(), place = group - 1 - first;
				if ( lance ? group == 0 || place < 0 || place >= static_cast<int>( out.size() ) : source == "bay" && group != 0 ) continue;
				Row& r = lance ? out[place] : out.emplace_back();
				r.mech = m;
				addVariant( r, m->getVariant(), page_.bullet );
				if ( !group ) r.value["reserve"] = "1";
				addPilot( r, m->getPilot() );
				if ( m->damage.any() ) r.value.insert( { { "damaged", "1" }, { "repaircost", std::to_string( ld->repairCost( *m ) ) } } );
				const auto part = []( int lost, int full ) { return std::to_string( full > 0 ? std::max( 0, 100 - 100 * lost / full ) : 100 ); };
				r.value["cond.armor"] = part( m->damage.armorLost(), m->damage.armorFull );
				r.value["cond.internal"] = part( m->damage.structureLost(), m->damage.structureFull );
				r.value["cond.engine"] = part( m->damage.engine, 3 );
			}
		}
		else if ( source == "pilots" || source == "pilots:free" || source == "flown" )
		{
			ld->ensureMechBayDataLoaded("campaign-shell");
			long count = ld->getPilotCount();
			std::vector<LogisticsPilot*> p( static_cast<size_t>( count > 0 ? count : 0 ) );
			if ( 0 != ld->getPilots( p.data(), count ) ) count = 0;
			for ( long i = 0; i < count; ++i )
			{
				if ( source == "flown" ? !p[i]->isUsed() || ( p[i]->isDead() && !p[i]->justDied() ) : !p[i]->isAvailable() ) continue;
				if ( source == "pilots:free" && std::ranges::any_of( ld->getInventory(), [&]( LogisticsMech* m ) { return m->getPilot() == p[i]; } ) ) continue;   // in a 'Mech: on its card
				addPilot( out.emplace_back(), p[i] );
				for ( LogisticsMech* m : ld->getInventory() )
					if ( m->getPilot() == p[i] )
					{
						out.back().value["mech"] = m->getName();
						if ( source != "flown" ) continue;
						out.back().value["mechfile"] = mc2::str::file_stem( m->getVariant()->getFileName() );
						out.back().value["variant"] = std::to_string( pictureVariant( m->getVariant() ) );
					}
			}
		}
		else if ( source == "banks" )
		{
			for ( const auto& b : lab_.banks )
			{
				const auto index = std::to_string( out.size() );
				out.emplace_back().value = { { "bank", index }, { "zone", b.zone }, { "kind", b.kind },
					{ "slots", std::to_string( b.slots ) }, { "free", std::to_string( b.slots - b.used ) },
					{ "used", std::to_string( b.used ) }, { "region", b.region } };
			}
		}
		else if ( source == "fitted" ) return lab_.fitted;
		else if ( source == "armor" ) return lab_.armor;
		else if ( ( source == "weapons" || source == "armory" ) && ld->campaignInfo().linear().packageLab )
		{
			const auto& stock = lab_.draft ? lab_.store : ld->extra.parts;
			for ( const Entry& e : table( "weapons" ) )
			{
				const int id = Workshop::number( e, "id" );
				const auto key = std::to_string( id );
				const auto sale = ld->extra.offers.find( id );
				const long count = source == "armory" ? ( stock.contains( key ) ? stock.at( key ) : 0 )
					: ( sale == ld->extra.offers.end() ? 0 : sale->second.count );
				if ( count <= 0 || id < 0 ) continue;
				auto part = ld->getComponent( id );
				if ( !part || !part->get().isWeapon() ) continue;
				auto& c = part->get();
				auto& r = out.emplace_back();
				r.offer = id;
				r.value = e;
				r.value["side"] = source;
				r.value["part"] = c.getName();
				r.value["count"] = std::to_string( count );
				r.value["weight"] = std::format( "{:.1f}", c.getWeight() );
				r.value["heat"] = whole( c.getHeat() );
				r.value["cost"] = std::to_string( source == "armory" ? c.getCost() / 2 : c.getCost() );
			}
		}
		else if ( source == "partshop" && ld->partsByWeight() )
		{
			for ( const auto& [id, o] : ld->extra.offers )
			{
				auto part = ld->getComponent( o.component );
				if ( o.count <= 0 || !part ) continue;
				auto& r = out.emplace_back();
				r.offer = id;
				// Offers have source prices, but bought pieces share a bin by fitted component.
				const char* name = part->get().getName();
				long owned = 0;
				if ( const auto bin = ld->extra.parts.find( extra::partKey( part->get().getID() ) ); bin != ld->extra.parts.end() )
				{
					const auto& [partName, pieces] = *bin;
					owned = pieces;
				}
				r.value = { { "part", name }, { "count", std::to_string( o.count ) }, { "cost", std::to_string( o.price ) },
					{ "owned", std::to_string( owned ) },
					{ "weight", std::format( "{}", part->get().getWeight() ) }, { "affordable", o.charge( ld->getCBills() ) ? "1" : "" } };
			}
		}
		else if ( source == "parts" )
		{
			int count = 0;
			ld->getAllComponents( nullptr, count );
			std::vector<LogisticsComponent*> all( count );
			ld->getAllComponents( all.data(), count );
			for ( auto* part : all )
			{
				const auto bin = ld->extra.parts.find( extra::partKey( part->getID() ) );
				if ( bin == ld->extra.parts.end() || bin->second <= 0 ) continue;
				const char* name = part->getName();
				Row& r = out.emplace_back();
				r.part.id = part->getID();
				r.value = { { "part", name }, { "count", std::to_string( bin->second ) }, { "name", name } };
				r.value["weight"] = whole( part->getWeight() );
			}
			std::ranges::stable_sort( out, {}, []( const Row& r ) -> const auto& { return r.value.at( "part" ); } );
		}
		else if ( source == "saves" ) return saves_;
		else if ( source == "objectives" ) return objectives_;
		else if ( source == "salvage" ) return salvage_;
		if ( const bool cars = source.ends_with( ":vehicles" ); cars || source.ends_with( ":mechs" ) )
			std::erase_if( out, [cars]( const Row& r ) { return !r.variant || r.variant->getChassis()->isVehicle() != cars; } );
		return out;
	}

	void readMission()
	{
		objectives_.clear();
		won_ = !lost_;   // the mission's own verdict: a script may end a contract as won with a goal still open
		reward_ = 0;
		const bool mw4 = PlayerFrontEnd::activeModId() == "mw4_campaign";
		auto add = [this, mw4]( CObjectives& all, float mapW, float mapH, bool result, bool turned )
		{
			for ( CObjective* o : all )
			{
				if ( o->IsHiddenTrigger() || !o->IsActive() ) continue;
				// MW4 pays the contract on a hidden goal. A visible secondary can be worth zero.
				if ( result && !mw4 && o->Priority() != 1 && o->ResourcePoints() == 0 ) continue;
				const bool done = result && o->ReportedStatus() == OS_SUCCESSFUL;
				// Every row shows what the payout rules credit (the same scaling endMission applies).
				const int shown = mc2::rules::payoutScaled( o->ResourcePoints(), result ? mc2::rules::current().cbillMultiplier : LogisticsData::instance->rules().cbillMultiplier );	// before the mission: the multiplier its start publishes
				if ( done ) reward_ += shown;
				Row& r = objectives_.emplace_back();
				r.objective = objectives_.size();
				r.value = { { "name", o->LocalizedDescription() }, { "number", std::to_string( objectives_.size() ) }, { "primary", o->Priority() == 1 ? "1" : "" },
					{ "reward", std::to_string( shown ) }, { "done", done ? "1" : "" } };
				if ( o->DisplayMarker() && mapW > 0 && mapH > 0 )
				{
					float x = ( o->MarkerX() / mapW + 1 ) / 2, y = ( 1 - o->MarkerY() / mapH ) / 2;
					if ( turned ) TacMap::turn45( x, y );
					if ( result && mw4 ) r.value["marker"] = debriefMarker( markers_, x, y );
					else markers_.push_back( { x, y, objectives_.size() } );
				}
			}
		};
		markers_.clear();
		// On the debrief the current contract has already advanced. Read only the
		// completed map's geometry from disk, keeping the live mission's verdicts.
		FitIniFile fit;
		float w = 0, h = 0;
		long turned = 0;
		if ( name_ != "result" || mw4 )
		{
			const std::string mission = value( "mission", nullptr );
			FullPathFileName path;
			path.init( missionPath, mission.c_str(), ".fit" );
			if ( mission.empty() || NO_ERR != fit.open( path ) )
			{
				if ( name_ != "result" ) return;
			}
			else
			{
				if ( NO_ERR == fit.seekBlock( "Terrain" ) ) { fit.readIdFloat( "TerrainMinX", w ); fit.readIdFloat( "TerrainMinY", h ); }
				if ( NO_ERR == fit.seekBlock( "TacMap" ) ) fit.readIdLong( "Rotate45", turned );
			}
		}
		if ( name_ == "result" )
		{
			for ( const char* key : { "enemy", "enemymechs", "enemypilots", "own", "ownmechs" } ) lost_units_[key] = losses( key );
			if ( Team::home ) add( Team::home->objectives, std::fabs( w ), std::fabs( h ), true, turned == 1 );
			if ( mw4 || won_ )
				reward_ = won_ ? LogisticsData::instance->objectivePayment : 0;
			std::ranges::stable_sort( objectives_, {}, []( const Row& r ) { return r.value.at( "primary" ).empty(); } );
			if ( const auto second = std::ranges::find_if( objectives_, []( const Row& r ) { return r.value.at( "primary" ).empty(); } ); second != objectives_.end() && second != objectives_.begin() )
			{
				Row heading;
				heading.value["secondary"] = "1";
				objectives_.insert( second, std::move( heading ) );
			}
			return;
		}
		if ( NO_ERR != fit.seekBlock( "Team0Objectives" ) ) return;
		CObjectives all( 0 );
		all.Read( &fit );
		mc2::loaddetail::cacheGoalsFrom( all, value( "mission", nullptr ) );
		add( all, w != 0 ? std::fabs( w ) : 120.f * 128, h != 0 ? std::fabs( h ) : 120.f * 128, false, turned == 1 );
	}

	// ---- clicks ----
	std::string launchRefusal() const
	{
		auto* ld = LogisticsData::instance;
		const auto lance = ld->getForceGroup();
		if ( lance.empty() ) return "Deploy at least one unit.";
		if ( std::ssize( lance ) > ld->getPlaces() )
			return "Too many units for this mission. Move some to reserve.";
		if ( ld->isOverDropLimit() ) return "The drop weight is over the limit.";
		for ( LogisticsMech* m : lance )
		{
			if ( !m->getPilot() ) return m->getName() + " has no pilot.";
			if ( m->damage.wreck ) return m->getName() + " must be repaired first.";
		}
		return {};
	}

	void go( std::string_view to )
	{
		// A menu can occupy the briefing cell. Return to Game must reopen its home page.
		if ( to == name_ && !overlay_ ) return;
		for ( const auto& c : kCells )
			if ( c.name == to ) { g_jump = c.cell; status = JUMP; pull_ = {}; arrow_ = {}; return; }
	}

	// The lance has no holes: what stands behind a freed slot moves up, as on our own bay screen.
	void closeLance()
	{
		int next = 1;
		for ( const Row& r : rows( "lance" ) )
			if ( r.mech ) r.mech->setForceGroup( next++ );
	}

	// Keep the campaign's own menu on screen. Restrict in-place loads to the mounted campaign layers.
	void companyMenu( std::string_view action, std::string name, bool overwrite )
	{
		auto* ld = LogisticsData::instance;
		if ( action == "new" || action == "quit" )
		{
			confirm_ = action;
			note_ = action == "new" ? "Restart campaign? Enter: yes   Esc: no" : "Quit game? Enter: yes   Esc: no";
		}
		else if ( action == "opening" )
		{
			FullPathFileName path;
			path.init( moviePath, "mc1_opening", ".bik" );
			if ( !logistics || !fileExists( path ) ) note_ = "Opening movie missing. Reimport with OPENING.SMK.";
			else
			{
				// Logistics owns full-screen playback and returns to this menu on skip or EOF.
				film_.reset();
				logistics->playFullScreenVideo( "mc1_opening" );
			}
		}
		else if ( action == "save" )
		{
			FitIniFile file;
			mc2::platform::CreateSaveDirectory( savePath );
			if ( !mc2::saveLogisticsFile( savePathOf( name ), file,
				[ld]( FitIniFile& f ) { return ld->save( f ); },
				[overwrite]( const auto& from, const auto& to ) { return mc2::platform::ReplaceNativeFile( std::filesystem::u8path( from ), std::filesystem::u8path( to ), overwrite ); },
				[]( std::string_view s ) { mc2::platform::RemovePath( std::string( s ).c_str() ); } ) )
				note_ = "Save failed. Earlier save unchanged.";
			else go( name_ );
		}
		else if ( action == "load" )
		{
			FitReader f;
			if ( savedAs( name ).empty() || NO_ERR != f.fit.open( savePathOf( name ).c_str(), READ, 50, true ) || !f.seekBlock( "General" ) )
				note_ = "Cannot open this save.";
			else if ( f.str( "ActiveMod" ) != "mc1_campaign" || PlayerFrontEnd::loadModField( f.str( "ModDeps" ) ) != PlayerFrontEnd::activeModDeps() )
				note_ = "Load other mods from the title screen.";
			else if ( const auto loaded = ld->load( f.fit ); loaded ) status = RESTART;
			else note_ = loaded.error() == CAMPAIGN_SAVE_FINISHED ? "Campaign complete. Pick an earlier save." : "Could not load this save.";
		}
		else note_ = "Restart the game and use the title screen.";
	}

	void act( std::string_view what )
	{
		if ( const auto next = what.find( ';' ); next != what.npos )   // "set:ask=;buy": one after the other
		{
			const std::string all( what );
			refused_ = false;
			act( std::string_view( all ).substr( 0, next ) );
			if ( refused_ ) return;   // `pay` without the money: nothing behind it happens
			return act( std::string_view( all ).substr( next + 1 ) );
		}
		const std::string filled = expand( what, look() );   // "pay:{sel.cost}"
		what = filled;
		auto* ld = LogisticsData::instance;
		const auto colon = what.find( ':' );
		const bool mc1 = PlayerFrontEnd::activeModId() == "mc1_campaign";
		const auto verb = cardAction( what.substr( 0, colon ), mc1 );
		const std::string_view arg = colon == what.npos ? std::string_view() : what.substr( colon + 1 );
		note_.clear();
		confirm_.clear();
		soundSystem->playDigitalSample( LOG_SELECT );
		if ( verb == "go" && arg != "loadout" ) go( arg );   // our 'Mech lab opens only for a picked 'Mech, by refit
		else if ( verb == "retry" && lost_ ) choice = LossChoice::Retry;
		else if ( verb == "skip" && lost_ ) choice = ld->maySkipLostMission() ? LossChoice::Skip : LossChoice::Retry;
		else if ( verb == "next" && name_ == "result" ) status = NEXT;
		else if ( verb == "mainmenu" )
		{
			if ( mc1 ) act( "page:menu" );
			else status = MAINMENU;
		}
		else if ( verb == "set" || verb == "init" || verb == "add" )
		{
			const auto eq = arg.find( '=' );
			if ( eq == arg.npos ) return;
			const std::string_view name = arg.substr( 0, eq );
			std::string now( arg.substr( eq + 1 ) );
			if ( mc1 && name == "ask" && now == "sell" && ( !selected_.mech || selected_.mech->getForceGroup() ) )
			{
				note_ = "Select a reserve unit to sell.";
				return;
			}
			if ( mc1 && name == "ask" && now == "buy" && value( "sel.affordable", nullptr ).empty() )
			{
				note_ = "You cannot buy this unit.";
				return;
			}
			const bool keep = name.starts_with( "keep." );   // stays with the campaign and its saves; the others with the page
			const std::string before = value( keep ? std::string( name ) : "var." + std::string( name ), nullptr );
			if ( verb == "init" && !before.empty() ) return;
			if ( verb == "add" ) now = std::to_string( std::atol( before.c_str() ) + std::atol( now.c_str() ) );
			if ( !keep ) vars_[std::string( name )] = now;
			else if ( !ld->extra.set( name.substr( 5 ), now ) ) MC2_LOG(Core, Warn, "campaign page: {} cannot be kept", name);
		}
		else if ( verb == "pay" )
		{
			const long price = std::max( 0L, std::atol( std::string( arg ).c_str() ) );
			if ( price > ld->getCBills() ) { note_ = "You do not have " + grouped( std::to_string( price ) ) + " C-Bills."; refused_ = true; }
			else ld->addCBills( -static_cast<int>( price ) );
		}
		else if ( verb == "page" )   // another page in this one's place, as the original's own menu
		{
			const std::string name( arg );   // `what` lies in the page that goes
			if ( auto next = readWhole( name ) )
			{
				if ( next->workshop && !lab_.draft ) { note_ = "Pick a unit first."; refused_ = true; return; }
				if ( !next->workshop ) lab_ = {};
				page_ = std::move( *next );
				if ( mc1 && name == "menu" )   // the old message line is behind QUIT
					for ( Item& it : page_.items )
						if ( it.text == "{note}" && it.y == 374 ) it.y = 400;
				overlay_ = true;
				pull_ = {};
				arrow_ = {};
				vars_["ask"].clear();
				if ( !page_.edit.empty() ) vars_[page_.edit].clear();
				selected_ = {};
				if ( ld->campaignInfo().linear().packageLab ) lastMech_ = nullptr;
				focus_.reset();
				if ( !ld->campaignInfo().linear().packageLab || std::ranges::any_of( page_.items, []( const Item& it ) { return it.source == "saves"; } ) ) readSaves();
				startPage();
			}
			else
			{
				if ( !page_.workshop ) lab_ = {};
				note_ = "Couldn't open page " + name;
				refused_ = true;
			}
		}
		else if ( verb == "menu" )   // our main menu does it: it has the checks and the messages
		{
			std::string name = arg == "load" ? selected_.value["file"] : arg == "save" ? vars_["savename"] : std::string();
			while ( name.ends_with( ' ' ) ) name.pop_back();
			if ( ( arg == "load" || arg == "save" ) && name.empty() ) { note_ = arg == "load" ? "Pick a saved game." : "Type a name."; return; }
			if ( arg == "save" && mc2::saveFileName( name ).empty() ) { note_ = "Type a file name without folders."; return; }
			if ( arg == "save" ) name = mc2::saveStem( name );
			bool overwrite = false;
			// The main menu asks again. Save directly from either campaign that has its own prompt.
			const bool ownSave = arg == "save" && ( mc1 || ld->campaignInfo().linear().packageLab );
			if ( ownSave )
			{
				// On a case-sensitive disk an unreadable Alpha.fit can coexist with a listed alpha.fit.
				if ( const auto stored = savedAs( name ); !stored.empty() && stored != name &&
				     mc2::saveExists( savePathOf( name ) ) == false ) name = stored;
				const auto path = savePathOf( name );
				if ( vars_["ask"] != "over" ) overwritePath_.clear();
				const auto decision = mc2::companySaveDecision( path, overwritePath_ );
				if ( decision == mc2::SaveDecision::failed )
				{
					overwritePath_.clear();
					vars_["ask"].clear();
					note_ = mc2::kSaveFailedText;
					return;
				}
				if ( decision == mc2::SaveDecision::ask )
				{
					overwritePath_ = path;
					vars_["savename"] = name;
					vars_["ask"] = "over";
					return;
				}
				overwrite = decision == mc2::SaveDecision::replace;
				overwritePath_.clear();
			}
			vars_["ask"].clear();
			if ( mc1 || ownSave ) return companyMenu( arg, std::move( name ), overwrite );
			g_menu = { std::string( arg ), std::move( name ) };
			status = MAINMENU;
		}
		else if ( verb == "delete" )
		{
			const std::string name = savedAs( selected_.value["file"] );
			if ( vars_["ask"] != "delete" )
			{
				deleteName_ = name;
				if ( !name.empty() ) vars_["ask"] = "delete";
				else note_ = "Pick a saved game.";
				return;
			}
			vars_["ask"].clear();
			if ( !mc2::save_delete::confirmed( deleteName_, name ) ) return;
			mc2::platform::RemovePath( savePathOf( deleteName_ ).c_str() );
			deleteName_.clear();
			selected_ = {};
			readSaves();
		}
		else if ( verb == "replay" ) { if ( film_ ) film_->restart(); }
		else if ( verb == "up" ) --scroll_[std::string( arg )];
		else if ( verb == "down" ) ++scroll_[std::string( arg )];
		else if ( verb == "launch" )
		{
			note_ = launchRefusal();
			if ( note_.empty() ) { g_jump = { 4, 1 }; status = JUMP; }
		}
		else if ( verb == "mission" )
		{
			if ( selected_.value.contains( "file" ) && ld->setCurrentMission( selected_.value.at( "file" ).c_str() ) ) readMission();
			else { refused_ = true; note_ = "Choose an available mission."; }
		}
		else if ( verb == "clear" ) { selected_ = {}; lastMech_ = nullptr; }
		else if ( verb == "trade" )
		{
			const auto& side = selected_.value["side"];
			if ( lab_.draft || ( side != "armory" && side != "weapons" ) || arg != side ) note_ = "Select a weapon on the correct side.";
			else note_ = ld->tradeWeapon( static_cast<int>( selected_.offer ), side == "weapons" );
			selected_ = {};
		}
		else if ( verb == "workshop" )
		{
			if ( !ld->campaignInfo().linear().packageLab ) note_ = "No workshop.";
			else note_ = lab_.begin( selected_.mech, table( "banks" ), table( "weapons" ) );
			refused_ = !note_.empty();
		}
		else if ( verb == "commitfit" || verb == "strip" || verb == "detach" || verb == "mount" || verb == "plate" || verb == "unplate" )
		{
			note_ = lab_.change( verb, selected_, dropRow_ );
			refused_ = !note_.empty();
			selected_ = {};
		}
		else if ( verb == "refit" && selected_.mech && !ld->isVehicleUnit( selected_.mech ) )
		{
			if ( ld->setMechToModify( selected_.mech ) ) go( "loadout" );
		}
		else if ( verb == "buypart" && selected_.offer >= 0 )
		{
			const auto before = ld->getCBills();
			note_ = ld->buyPart( selected_.offer );
			if ( mc1 && note_.empty() ) note_ = "Bought 1 for " + std::to_string( before - ld->getCBills() ) + " RP.";
			selected_ = {};
		}
		else if ( verb == "buy" && selected_.variant && !selected_.mech )
		{
			if ( !ld->purchaseMech( selected_.variant ) ) note_ = "You cannot pay for this unit.";
			if ( ld->campaignInfo().linear().packageLab ) selected_ = {};
		}
		else if ( verb == "repair" && selected_.mech )
		{
			if ( !selected_.mech->damage.any() ) note_ = "No repairs needed.";
			else if ( ld->repair( *selected_.mech ) ) { reselect(); note_ = "Repairs complete."; }
			else note_ = "You cannot pay for this repair.";
		}
		else if ( verb == "repairall" )
		{
			if ( const long long total = ld->repairAll() )
				note_ = "Repairing everything costs " + std::to_string( total ) + ", you have " + std::to_string( ld->getCBills() ) + ". Nothing was repaired.";
			reselect();
		}
		else if ( verb == "sell" )
		{
			if ( !selected_.mech ) note_ = "Select a unit you own.";
			else if ( selected_.mech->getForceGroup() ) note_ = "Remove this unit from its group first.";
			else if ( ld->campaignInfo().keepsLastUnit() && ld->getInventory().size() <= 1 ) note_ = "Keep at least one unit.";
			else if ( ld->sellMech( selected_.mech ) ) { selected_ = {}; lastMech_ = nullptr; }
		}
		else if ( verb == "deploy" && selected_.mech && !selected_.mech->getForceGroup() )
		{
			LogisticsMech* m = selected_.mech;
			if ( dropping_ && ld->campaignInfo().linear().packageLab && ( dropRow_.value.contains( "closed" ) || dropMech_ ) )
			{
				note_ = "Drop on an open place. The lance fills in order.";
				return;
			}
			const int slot = firstFreeSlot( ld->getForceGroup(), std::min( kLanceSlots, ld->getPlaces() ) );
			if ( !slot || !ld->canAddMechToForceGroup( m ) ) { note_ = !slot ? "No place is free in this mission." : "The drop weight limit does not allow this unit."; return; }
			(void)ld->addMechToForceGroup( m, slot );
			if ( !m->getPilot() && ld->isVehicleUnit( m ) ) m->setPilot( ld->getVehiclePilot() );
			else if ( !m->getPilot() )
				for ( const Row& r : rows( "pilots" ) )
					if ( r.pilot && !r.value.contains( "mech" ) ) { m->setPilot( r.pilot ); break; }   // the first one without a 'Mech
			reselect();
		}
		else if ( verb == "remove" && selected_.mech && selected_.mech->getForceGroup() )
		{
			(void)ld->removeMechFromForceGroup( selected_.mech, true );
			closeLance();
			reselect();
		}
		else if ( LogisticsMech* to = dropping_ ? dropMech_ : lastMech_; verb == "assign" && selected_.pilot )
		{
			if ( mc1 && name_ == "purchase" ) return;   // old imports: the shop roster is inspection only
			if ( !to || ld->isVehicleUnit( to ) ) { note_ = "Pick a 'Mech first."; return; }
			if ( ld->campaignInfo().linear().packageLab && !to->getForceGroup() ) { note_ = "Select a deployed unit."; return; }
			for ( LogisticsMech* m : ld->getInventory() )
				if ( m->getPilot() == selected_.pilot ) m->setPilot( nullptr );
			to->setPilot( selected_.pilot );   // the one who sat there stands in the list again
		}
		else if ( verb == "unseat" && selected_.mech && !ld->isVehicleUnit( selected_.mech ) )
		{
			selected_.mech->setPilot( nullptr );
			reselect();
		}
		else if ( verb == "swap" && selected_.mech && dropping_ )
		{
			seatPilot( selected_.mech, dropMech_ );
			reselect();
		}
		else if ( verb == "takepart" || verb == "fitpart" || verb == "movepart" ) movePart( verb );
	}

	void reselect()   // the selected unit's values changed
	{
		for ( Row& r : rows( "units" ) )
			if ( r.mech && r.mech == selected_.mech ) { selected_ = std::move( r ); return; }
	}

	// The pilots of two units change seats; a vehicle keeps its crew.
	void seatPilot( LogisticsMech* from, LogisticsMech* to )
	{
		auto* ld = LogisticsData::instance;
		if ( !from || !to || from == to || ld->isVehicleUnit( from ) || ld->isVehicleUnit( to ) ) return;
		LogisticsPilot* mine = from->getPilot();
		LogisticsPilot* theirs = to->getPilot();
		from->setPilot( nullptr );
		to->setPilot( mine );
		from->setPilot( theirs );
	}

	// A part goes between the store and a unit, or from one unit to another; the refusal stands in red on the page.
	void movePart( std::string_view verb )
	{
		auto* ld = LogisticsData::instance;
		const auto part = selected_.part;
		LogisticsMech* target = dropping_ ? dropMech_ : lastMech_;
		LogisticsMech *from = nullptr, *to = nullptr;
		if ( verb == "takepart" ) from = selected_.mech;
		else if ( verb == "fitpart" ) to = target;
		else { from = selected_.mech; to = dropMech_; }
		if ( verb == "fitpart" && !to ) { note_ = "Pick a 'Mech first."; return; }
		if ( verb == "movepart" && ( !dropping_ || !to || to == from ) ) return;
		if ( part.id < 0 ) return;
		note_ = ld->movePart( from, to, part.id, part.slot );
		refused_ = !note_.empty();
		reselect();
	}

	bool same( const Row& a ) const
	{
		if ( a.objective || selected_.objective ) return a.objective == selected_.objective;
		if ( a.value.contains( "cell" ) ) return a.value.at( "cell" ) == value( "sel.cell", nullptr );
		if ( a.offer >= 0 ) return a.offer == selected_.offer && ( !a.value.contains( "side" ) || a.value.at( "side" ) == value( "sel.side", nullptr ) );
		if ( !a.mech && a.part.id >= 0 ) return !selected_.mech && a.part.id == selected_.part.id;
		if ( !selected_.mech && !a.mech && a.value.contains( "part" ) ) return a.value.at( "part" ) == value( "sel.part", nullptr );
		if ( a.mech || selected_.mech ) return a.mech == selected_.mech;
		if ( a.variant || selected_.variant ) return a.variant == selected_.variant;
		if ( a.pilot || selected_.pilot ) return a.pilot == selected_.pilot;
		return !a.value.empty() && !selected_.value.empty() && a.value.contains( "file" ) && a.value.at( "file" ) == value( "sel.file", nullptr );
	}

	bool clickList( const Item& list )
	{
		const auto all = entries( list );
		for ( std::size_t i = 0; i < all.size(); ++i )
		{
			long x = 0, y = 0;
			if ( !cell( list, i, all.size(), x, y ) || !over( list.rowW, list.rowH, x, y ) || !over( list, 0, 0 ) ) continue;
			const bool again = same( all[i] );
			for ( const Item& it : page_.items )
				if ( it.kind == Kind::Thumb && it.row == list.name && over( it, x, y ) && shown( it.show, look( &all[i] ) ) )
				{
					clickThumb( it, it.source + "#" + std::to_string( i ), x, y );
					return true;
				}
			pick( all[i] );
			for ( const Item& it : page_.items )
				if ( it.row == list.name && !it.action.empty() && over( it, x, y ) && shown( it.show, look( &all[i] ) ) )
				{
					const bool arrow = it.action.starts_with( "up:" ) || it.action.starts_with( "down:" );
					const std::string action = arrow ? it.action + "#" + std::to_string( i ) : it.action;   // the text of this entry
					const Rect r = at( it.x + x, it.y + y, it.w, it.h );
					activate( action, r );
					if ( arrow ) holdArrow( action, r );
					return true;
				}
			for ( const Item& it : page_.items )   // a handle inside the entry: the portrait drags the pilot, the payload box one part
				if ( it.row == list.name && !it.drag.empty() && over( it, x, y ) && shown( it.show, look( &all[i] ) ) )
				{
					Row row = all[i];
					if ( it.name == "load" && ( row.part = partAt( it, x, y, row, i ) ).id < 0 ) continue;
					drag_ = { list.name + "." + it.name, {}, it.drag, std::move( row ), mouseX_, mouseY_, false };
					return true;
				}
			// "again:deploy": the first click shows the entry, the second acts.
			std::string_view what = list.action;
			if ( what.starts_with( "again:" ) ) what = again ? what.substr( 6 ) : std::string_view();
			if ( !list.drag.empty() ) { drag_ = { list.name, std::string( what ), list.drag, all[i], mouseX_, mouseY_, false }; what = {}; }   // the action waits: this may become a drag
			if ( !what.empty() ) act( what );
			else soundSystem->playDigitalSample( LOG_SELECT );
			return true;
		}
		return false;
	}

	// ---- drawing ----
	bool place()
	{
		float w = 0, h = 0;
		if ( !GuiRuntime::GetDisplaySize( w, h ) || w <= 0 || h <= 0 ) return false;
		// The menus' area of the window: all drawing is cut to it, and the mouse counts from its corner.
		int bx = 0, by = 0, bw = 0, bh = 0;
		gos_ComputeUiCanvasBox( static_cast<int>( w ), static_cast<int>( h ), &bx, &by, &bw, &bh );
		const float ox = static_cast<float>( bx ), oy = static_cast<float>( by ), cw = static_cast<float>( bw ), ch = static_cast<float>( bh );
		fit_ = fitPage( page_.width, page_.height, cw, ch );
		fit_.ox += ox;
		fit_.oy += oy;
		mouseX_ = ox + userInput->normMouseX() * cw;
		mouseY_ = oy + userInput->normMouseY() * ch;
		return true;
	}
	bool over( long w, long h, long x, long y ) const { return at( x, y, w, h ).has( mouseX_, mouseY_ ); }
	bool over( const Item& it, long dx, long dy ) const { return over( it.w, it.h, it.x + dx, it.y + dy ); }
	Rect at( long x, long y, long w, long h ) const { return fit_.at( static_cast<float>( x ), static_cast<float>( y ), static_cast<float>( w ), static_cast<float>( h ) ); }

	// Page place of entry i, false when it is scrolled out; keeps the scroll inside the list.
	bool cell( const Item& list, std::size_t i, std::size_t count, long& x, long& y )
	{
		const long lines = ( static_cast<long>( count ) + list.cols - 1 ) / list.cols, seen = std::max( 1L, list.h / list.rowH );
		long& top = scroll_[list.name];
		top = std::clamp( top, 0L, std::max( 0L, lines - seen ) );
		lastLine_[list.name] = std::max( 0L, lines - seen );
		seen_[list.name] = seen;
		const long line = static_cast<long>( i ) / list.cols - top;
		x = list.x + static_cast<long>( i ) % list.cols * list.rowW;
		y = list.y + line * list.rowH;
		return line >= 0 && line < seen;
	}

	// 0 = the mod has no such picture.
	DWORD texture( const std::string& art )
	{
		if ( art.empty() || !inFolder( art ) ) return 0;
		auto [it, isNew] = textures_.try_emplace( art );
		if ( isNew )
		{
			const std::string path = std::string( kDir ) + art;
			if ( const DWORD node = fileExists( path.c_str() ) ? mc2::textures::load( path.c_str(), gos_Texture_Alpha, 0, 0, 0x2 ) : 0 ) it->second.reset( node );
		}
		return it->second ? it->second.get() : 0;
	}

	bool image( const std::string& art, const Rect& r, float part = 1 )
	{
		const DWORD t = texture( art );
		if ( !t ) return false;
		if ( const auto id = mc2::textures::uiId( t ) ) GuiRuntime::DrawUiImage( id, r.x, r.y, r.w, r.h, 0, 0, part, 1, 0xffffffff );
		return true;
	}

	// Words in the original's letters, `k` screen pixels to one of its pixels.
	void glyphs( const Letters& font, float x, float y, float k, std::string_view words, std::uint32_t color )
	{
		const DWORD t = texture( font.art );
		const auto id = t ? mc2::textures::uiId( t ) : 0;
		if ( !id ) return;
		const float cell = 1.f / 16, high = cell * static_cast<float>( font.height ) / static_cast<float>( font.cell );
		x = std::round( x );
		y = std::round( y );
		for ( const char ch : words )
		{
			const auto c = static_cast<std::uint8_t>( ch );
			const float wide = static_cast<float>( font.width[c] ), u = static_cast<float>( c % 16 ) * cell, v = static_cast<float>( c / 16 ) * cell;
			if ( c != ' ' && wide > 0 ) GuiRuntime::DrawUiImage( id, x, y, wide * k, static_cast<float>( font.height ) * k, u, v, u + cell * wide / static_cast<float>( font.cell ), v + high, color );
			x += wide * k;
		}
	}

	// ---- the film of the operation ----
	static std::string filmName()
	{
		const std::string stem = mc2::str::file_stem( LogisticsData::instance->getCurrentVideoFileName() );
		FullPathFileName path;
		path.init( moviePath, stem.c_str(), ".bik" );
		return !stem.empty() && fileExists( path ) ? stem : std::string();
	}

	void movie( const Rect& r )
	{
		const std::string stem = filmName();
		if ( stem.empty() ) return;
		if ( !film_ )
		{
			FullPathFileName path;
			path.init( moviePath, stem.c_str(), ".bik" );
			film_ = std::make_unique<MC2Movie>();
			film_->init( path, RECT{ static_cast<LONG>( r.x ), static_cast<LONG>( r.y ), static_cast<LONG>( r.x + r.w ), static_cast<LONG>( r.y + r.h ) }, true );
			seenFilm_ = stem;
		}
		if ( const DWORD frame = film_->getTextureHandle() )
			if ( const auto id = gos_GetUiTextureId( frame ) ) GuiRuntime::DrawUiImage( id, r.x, r.y, r.w, r.h, 0, 0, 1, 1, 0xffffffff );
	}

	// The part of the track that shows which lines are in sight; nothing when all of them are.
	Rect thumb( const Item& it, const Rect& track, const std::string& key )
	{
		const float seen = static_cast<float>( seen_[key] ), all = seen + static_cast<float>( lastLine_[key] );
		if ( lastLine_[key] < 1 || all <= 0 ) return {};
		return { track.x, track.y + track.h * static_cast<float>( scroll_[key] ) / all, track.w, track.h * seen / all };
	}

	std::string textOf( const Item& it, const Row* row )
	{
		const auto fromText = [&]
		{
			std::string words = it.text;   // "\n" written out in the page file starts a new line
			for ( std::size_t at = 0; ( at = words.find( "\\n", at ) ) != words.npos; ++at ) words.replace( at, 2, "\n" );
			return expand( words, look( row ) );
		};
		if ( it.file.empty() ) return fromText();
		const std::string name = expand( it.file, look( row ) );
		if ( !inFolder( name ) ) return {};
		const std::string path = std::string( kDir ) + name;
		auto [found, isNew] = files_.try_emplace( path );
		if ( File f; isNew && fileExists( path.c_str() ) && NO_ERR == f.open( path.c_str() ) )
		{
			found->second.resize( f.fileSize() );
			f.read( reinterpret_cast<unsigned char*>( found->second.data() ), static_cast<unsigned long>( found->second.size() ) );
			std::erase( found->second, '\r' );
		}
		return found->second.empty() ? fromText() : found->second;   // no such file: the item's own words
	}

	struct Line { std::string text; std::uint32_t color; int align; std::uint32_t band; };
	struct Laid { std::vector<Line> lines; const Letters* font = nullptr; float k = 1, line = 0; int px = 6; };

	// The lines a text breaks into inside `r`; false = the words cannot be set.
	bool lay( const Item& it, const Rect& r, const std::string& words, Laid& out )
	{
		out.font = page_.face( it.font.empty() ? it.size : std::lround( static_cast<float>( it.size ) * fit_.scale ), it.font );   // named letters come in the sizes a screen needs
		out.k = out.font ? fit_.scale * static_cast<float>( it.size ) / static_cast<float>( out.font->height ) : 1.f;
		out.px = std::max( 6, static_cast<int>( std::lround( static_cast<float>( it.size ) * fit_.scale ) ) );
		out.line = out.font ? static_cast<float>( out.font->height + 1 ) * out.k : static_cast<float>( out.px ) * 1.15f;
		for ( std::size_t at = 0; at <= words.size(); )
		{
			const std::size_t end = std::min( words.find( '\n', at ), words.size() );
			std::vector<std::string> wrapped;
			const Paragraph p = paragraph( std::string_view( words ).substr( at, end - at ), it.color, static_cast<int>( it.align ) );
			if ( out.font ) wrapped = wrapWords( p.text, r.w / out.k, *out.font );
			else if ( !GuiRuntime::CalcUiTextWrapLines( std::string( p.text ).c_str(), r.w, out.px, page_.font.c_str(), wrapped ) ) return false;
			for ( auto& w : wrapped ) out.lines.push_back( { std::move( w ), p.color, p.align, p.band } );
			at = end + 1;
		}
		while ( out.lines.size() > 1 && out.lines.back().text.empty() ) out.lines.pop_back();
		return true;
	}

	// Match the bullet to its original slot in the order the page expands the range sections.
	Row::Part partAt( const Item& it, long x, long y, const Row& row, std::size_t entry )
	{
		const Rect r = at( it.x + x, it.y + y, it.w, it.h );
		Laid L;
		if ( !r.has( mouseX_, mouseY_ ) || !lay( it, r, textOf( it, &row ), L ) ) return {};
		const long line = static_cast<long>( ( mouseY_ - r.y ) / L.line ) + ( it.name.empty() ? 0 : scroll_[it.name + "#" + std::to_string( entry )] );
		if ( line < 0 || line >= static_cast<long>( L.lines.size() ) ) return {};
		const auto bullet = [&]( const Line& l ) { return paragraph( l.text, 0, 0 ).text.starts_with( page_.bullet ); };
		if ( !bullet( L.lines[line] ) ) return {};
		auto index = std::count_if( L.lines.begin(), L.lines.begin() + line, bullet );
		Row::Part hit;
		expand( it.text, [&]( std::string_view key ) {
			if ( const auto group = row.payloadParts.find( key ); group != row.payloadParts.end() )
				for ( auto part : group->second ) if ( index-- == 0 ) hit = part;
			return std::string();
		} );
		return hit;
	}

	void text( const Item& it, const Rect& r, const std::string& words, const Row* row )
	{
		if ( words.empty() ) return;
		Laid laid;
		if ( !lay( it, r, words, laid ) ) return;
		const Letters* font = laid.font;
		const float k = laid.k, line = laid.line;
		const int px = laid.px;
		std::vector<Line>& lines = laid.lines;
		const long seen = std::max( 1L, static_cast<long>( ( r.h + 1 ) / line ) );
		long top = 0;
		if ( !it.name.empty() )
		{
			const std::string key = row ? it.name + "#" + std::to_string( entry_ ) : it.name;
			long& s = scroll_[key];
			lastLine_[key] = std::max( 0L, static_cast<long>( lines.size() ) - seen );
			seen_[key] = seen;
			top = s = std::clamp( s, 0L, lastLine_[key] );
		}
		// The words of a button stand in its middle.
		const float down = it.kind == Kind::Button ? std::max( 0.f, ( r.h - line * static_cast<float>( std::min<long>( seen, static_cast<long>( lines.size() ) ) ) ) / 2 ) : 0.f;
		const bool clip = GuiRuntime::PushUiClipRect( r.x, r.y, r.w, r.h );
		for ( long i = 0; i < seen && top + i < static_cast<long>( lines.size() ); ++i )
		{
			const Line& l = lines[top + i];
			std::string shown = l.text;
			if ( row && it.name.empty() && seen == 1 && lines.size() > 1 )
			{
				if ( font ) shown = mc2::shell::withDots( l.text, r.w / k, *font );
				else
				{
					std::vector<std::string> wrapped;
					while ( !shown.empty() && GuiRuntime::CalcUiTextWrapLines( ( shown + "..." ).c_str(), r.w, px, page_.font.c_str(), wrapped ) && wrapped.size() > 1 )
					{
						while ( !shown.empty() && ( static_cast<unsigned char>( shown.back() ) & 0xc0 ) == 0x80 ) shown.pop_back();
						if ( !shown.empty() ) shown.pop_back();
					}
					shown += "...";
				}
			}
			const float y = r.y + down + static_cast<float>( i ) * line;
			if ( l.band ) GuiRuntime::DrawUiRect( r.x, y, r.w, line, l.band, true );
			if ( !font )
			{
				GuiRuntime::DrawUiText( r.x, y, r.w, line * 1.2f, shown.c_str(), l.color, px, l.align, page_.font.c_str() );
				continue;
			}
			const float x = r.x + ( r.w - static_cast<float>( font->wide( shown ) ) * k ) * ( l.align == 1 ? 1.f : l.align == 2 ? 0.5f : 0.f );
			if ( it.shadow ) glyphs( *font, x + k, y + k, k, shown, 0xff000000 );
			glyphs( *font, x, y, k, shown, l.color );
		}
		if ( clip ) GuiRuntime::PopUiClipRect();
	}

	void map( const Item& it, const Rect& r )
	{
		const std::string mission = value( "mission", nullptr );
		if ( mission != mapMission_ ) { mapMission_ = mission; map_.reset( static_cast<DWORD>( MissionBriefingScreen::getMissionTGA( mission.c_str(), true ) ) ); }
		if ( map_ )
			if ( const auto id = mc2::textures::uiId( map_.get() ) ) GuiRuntime::DrawUiImage( id, r.x, r.y, r.w, r.h, 0, 1, 1, 0, 0xffffffff );
		for ( const Marker& m : markers_ )
		{
			const float size = static_cast<float>( it.size ) * fit_.scale, x = r.x + m.x * r.w, y = r.y + m.y * r.h;
			GuiRuntime::DrawUiCircle( x, y, size * 0.75f, 0xffffffff, true );
			GuiRuntime::DrawUiCircle( x, y, size * 0.65f, it.color, true );
			GuiRuntime::DrawUiText( x - size, y - size * 0.6f, size * 2, size * 1.2f, std::to_string( m.number ).c_str(), 0xffffffff, static_cast<int>( size ), 2, page_.font.c_str() );
		}
	}

	void model( const Rect& r )
	{
		const auto* view = lab_.draft ? lab_.draft.get() : selected_.variant;
		if ( !view ) return;
		float sx = 1, sy = 1, ox = 0, oy = 0;
		aObject::getCanvasTransform( sx, sy, ox, oy );
		camera_.init( ( r.x - ox ) / sx, ( r.y - oy ) / sy, ( r.x + r.w - ox ) / sx, ( r.y + r.h - oy ) / sy );
		if ( const std::string file = lab_.draft ? lab_.summary["mechfile"] : selected_.value["mechfile"]; file != shownModel_ )
		{
			shownModel_ = file;
			if ( view->getChassis()->isVehicle() ) camera_.setVehicle( file.c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor );
			else camera_.setMech( file.c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor );
			camera_.setScale( view->getChassis()->getScale() );
			if ( camera_.hasObject() ) camera_.setFramedPose( 0.8f, -35.f, 15.f );   // like the stock MechLab: front three-quarter, 80% of the panel height, whatever the chassis
		}
		if ( !camera_.hasObject() ) return;
		camera_.setPreviewOffscreen( true );
		if ( LogisticsData::instance->campaignInfo().linear().packageLab ) camera_.fitPreviewToPanel();
		camera_.render();
		camera_.drawPreviewToPanel( r.x, r.y, r.w, r.h );
	}

	void draw( const Item& it, long dx, long dy, const Row* row )
	{
		const Rect r = at( it.x + dx, it.y + dy, it.w, it.h );
		const std::string art = expand( !it.artOver.empty() && r.has( mouseX_, mouseY_ ) ? it.artOver : it.art, look( row ) );
		switch ( it.kind )
		{
		case Kind::Image: if ( !image( art, r ) && !it.alt.empty() ) text( it, r, expand( it.alt, look( row ) ), row ); break;
		case Kind::Button: image( art, r ); text( it, r, textOf( it, row ), row ); break;
		case Kind::Text: text( it, r, textOf( it, row ), row ); break;
		case Kind::Movie: movie( r ); break;
		case Kind::Rect: GuiRuntime::DrawUiRect( r.x, r.y, r.w, r.h, it.color, true ); break;
		case Kind::Thumb:
			if ( const Rect t = thumb( it, r, row ? it.source + "#" + std::to_string( entry_ ) : it.source ); t.h > 0 )
			{
				const float edge = std::max( 1.f, fit_.scale );
				GuiRuntime::DrawUiRect( t.x, t.y, t.w, t.h, 0xff505050, true );
				GuiRuntime::DrawUiRect( t.x, t.y, t.w - edge, t.h - edge, 0xffc8c8c8, true );
				GuiRuntime::DrawUiRect( t.x + edge, t.y + edge, t.w - 2 * edge, t.h - 2 * edge, it.color, true );
			}
			break;
		case Kind::Bar:
		{
			// "40" of Max, or "40/85".
			const std::string v = textOf( it, row );
			const auto slash = v.find( '/' );
			const double full = slash == v.npos ? static_cast<double>( it.max ) : std::atof( v.c_str() + slash + 1 );
			const float part = full > 0 ? static_cast<float>( std::clamp( std::atof( v.c_str() ) / full, 0., 1. ) ) : 0.f;
			if ( it.h > it.w ) GuiRuntime::DrawUiRect( r.x, r.y + r.h * ( 1 - part ), r.w, r.h * part, it.color, true );   // an upright one fills from below
			else if ( art.empty() ) GuiRuntime::DrawUiRect( r.x, r.y, r.w * part, r.h, it.color, true );
			else image( art, { r.x, r.y, r.w * part, r.h }, part );
			break;
		}
		case Kind::Map: if ( !image( art, r ) ) map( it, r ); break;   // the original's own map has its markers drawn in
		case Kind::Model: model( r ); break;
		case Kind::List:
		{
			auto all = entries( it );
			for ( std::size_t i = 0; i < all.size(); ++i )
			{
				long x = 0, y = 0;
				if ( !cell( it, i, all.size(), x, y ) ) continue;
				all[i].value["selected"] = same( all[i] ) ? "1" : "";
				entry_ = i;
				for ( const Item& part : page_.items )
					if ( part.row == it.name && !it.name.empty() && shown( part.show, look( &all[i] ) ) ) draw( part, x, y, &all[i] );
			}
			break;
		}
		case Kind::Bad: break;
		}
	}

	std::string name_;
	Page page_, home_;                      // home_: the page this screen opens with
	bool overlay_ = false;
	std::string confirm_;
	std::string overwritePath_;
	std::string deleteName_;
	int startDepth_ = 0;
	Fit fit_;
	float mouseX_ = 0, mouseY_ = 0;
	Row selected_, dropRow_;
	Workshop lab_;
	struct Drag { std::string from, again, art; Row row; float x = 0, y = 0; bool moving = false; } drag_;
	struct Pull { std::string key; float grab = 0; Rect track; bool service = false; } pull_;
	struct Arrow { std::string action; Rect at; float next = 0; } arrow_;   // the arrow button held by the mouse
	bool keyed_ = false;                    // Return is clicking the focused place; a mouse click is not
	std::optional<Rect> focus_;            // what the arrow keys stand on; a moved mouse takes over
	float restX_ = 0, restY_ = 0;
	std::size_t entry_ = 0;                 // the list entry being drawn
	std::map<std::string, long, std::less<>> lastLine_, seen_;   // of every list and text with a name: the last line that can be on top, lines in sight
	std::unique_ptr<MC2Movie> film_;
	inline static std::string seenFilm_;    // it starts by itself only once
	LogisticsMech* lastMech_ = nullptr;
	LogisticsMech* dropMech_ = nullptr;     // the unit a drag ended on
	bool dropping_ = false;                 // an action runs for a drop
	std::map<std::string, long, std::less<>> scroll_;
	std::map<std::string, std::string, std::less<>> vars_, files_;
	std::map<std::string, mc2::TextureRef, std::less<>> textures_;
	std::vector<Row> objectives_, salvage_, saves_;
	std::vector<std::string> saveLeaves_;
	std::map<std::string, long, std::less<>> lost_units_;
	std::vector<Marker> markers_;
	bool won_ = true, lost_ = false;
	long long reward_ = 0;
	mc2::TextureRef map_;
	std::string mapMission_, note_, shownModel_, hover_;
	std::map<std::string, std::vector<Entry>, std::less<>> tables_;
	bool refused_ = false;
	SimpleCamera camera_;
};

// The page `name` with what it includes and the letters; nothing (and a line in the log) when it cannot be used.
std::optional<Page> readWhole( std::string_view name )
{
	const std::string path = std::string( kDir ) + std::string( name ) + ".fit";
	if ( !fileExists( path.c_str() ) ) return std::nullopt;
	Page page, part;
	std::string why = "cannot be opened";
	const auto read = [&why]( const std::string& file, Page& out ) { FitReader r; return fileExists( file.c_str() ) && NO_ERR == r.fit.open( file.c_str() ) && readPage( r, out, why ); };
	if ( !read( path, page ) || ( !page.include.empty() && ( !inFolder( page.include ) || !read( std::string( kDir ) + page.include, part ) ) ) )
	{
		mc2::fmt::print_err( "[CAMPAIGN_SHELL] {} is not used: {}\n", path, why );
		return std::nullopt;
	}
	include( page, std::move( part ) );
	if ( name == "result" && PlayerFrontEnd::activeModId() == "mw4_campaign" ) debriefContinue( page );
	const std::string letters = std::string( kDir ) + "letters.fit";
	if ( FitReader r; fileExists( letters.c_str() ) && NO_ERR == r.fit.open( letters.c_str() ) ) page.letters = readLetters( r );
	// A page with holes is worse than ours: every picture it names outright must be there. One with a {key} may be missing for a single entry.
	std::vector<std::string> pictures{ page.background };
	for ( const Letters& l : page.letters ) pictures.push_back( l.art );
	for ( const Item& it : page.items ) { pictures.push_back( it.art ); pictures.push_back( it.artOver ); }
	for ( const std::string& art : pictures )
		if ( !art.empty() && art.find( '{' ) == art.npos && ( !inFolder( art ) || !fileExists( ( std::string( kDir ) + art ).c_str() ) ) )
		{
			mc2::fmt::print_err( "[CAMPAIGN_SHELL] {} is not used: no picture {}\n", path, art );
			return std::nullopt;
		}
	if ( name != "loading" && !hasWayOut( page, name == "result" ) )
	{
		mc2::fmt::print_err( "[CAMPAIGN_SHELL] {} is not used: no button leaves the page\n", path );
		return std::nullopt;
	}
	return page;
}

}  // namespace

std::string_view nameOfCell( int x, int y )
{
	for ( const auto& c : kCells )
		if ( c.cell.x == x && c.cell.y == y && c.name != "loadout" ) return c.name;   // the 'Mech lab is always ours
	return {};
}

Cell takeJump() { return std::exchange( g_jump, Cell{} ); }

MenuChoice takeMenuChoice() { return std::exchange( g_menu, MenuChoice{} ); }

std::unique_ptr<LogisticsScreen> open( std::string_view name, bool lost )
{
	auto* ld = LogisticsData::instance;
	if ( name.empty() || MPlayer || !ld || !ld->hasCampaignRules() || ld->isSingleMission() || ld->career.active() ) return nullptr;
	auto page = readWhole( name );
	if ( !page ) return nullptr;
	if ( name == "selection" && PlayerFrontEnd::activeModId() == "mw4_campaign" ) commandCenter( *page );
	if ( ( name == "briefing" || name == "mechbay" ) && PlayerFrontEnd::activeModId() == "mc1_campaign" ) serviceBars( *page );
	mc2::fmt::print_out( "[CAMPAIGN_SHELL] screen={} items={}\n", name, page->items.size() );
	const bool retry = lost && name == "result" && !page->salvage && PlayerFrontEnd::activeModId() == "mw4_campaign";
	if ( retry ) debriefRetry( *page );
	auto screen = std::make_unique<Screen>( std::string( name ), std::move( *page ), lost );
	if ( retry ) screen->choice = LossChoice::Retry;
	return screen;
}

LossChoice lossChoice( const LogisticsScreen* page ) { return page ? static_cast<const Screen*>( page )->choice : LossChoice::Ask; }
bool settles( const LogisticsScreen* page ) { return page && static_cast<const Screen*>( page )->settles(); }

LogisticsVariant* salvageVariant( BattleMech* m )
{
	if ( !m || m->prizeWreck || m->moveLevel == 2 || !Team::home || !m->getTeam() || !Team::home->isEnemy( m->getTeam() ) ||
		!mc2wreck::salvageable( m->isDisabled(), m->isDestroyed(), m->causeOfDeath, false ) ) return nullptr;
	auto* ld = LogisticsData::instance;
	auto v = ld->getVariant( m->variantName );
	return v && !ld->footHidden( &v->get() ) ? &v->get() : nullptr;
}

void grantStart()
{
	auto* ld = LogisticsData::instance;
	Screen::forgetFilm();
	if ( ld && !MPlayer ) ld->giveStartParts();
	const std::string path = std::string( kDir ) + "start.fit";
	FitReader f;
	if ( MPlayer || !ld || !fileExists( path.c_str() ) || NO_ERR != f.fit.open( path.c_str() ) || !f.seekBlock( ld->getCurrentMission() ) ) return;
	int units = 0;
	for ( int i = 0; i < kLanceSlots; ++i )
	{
		LogisticsPilot* pilot = nullptr;
		if ( const std::string who = f.str( "Pilot" + std::to_string( i ) ); !who.empty() )
		{
			ld->ensureMechBayDataLoaded("campaign-shell");
			long count = ld->getPilotCount();
			std::vector<LogisticsPilot*> all( static_cast<size_t>( count > 0 ? count : 0 ) );
			if ( 0 != ld->getPilots( all.data(), count ) ) count = 0;
			for ( long p = 0; p < count; ++p )
				if ( mc2::str::iequals( mc2::str::file_stem( all[p]->getFileName() ), who ) ) { pilot = all[p]; pilot->setAvailable( true ); ld->hiredPilots.insert( pilot->getFileName() ); }   // stays when no shop list names them
		}
		// "commando|firemoth": the first chassis this install has.
		std::string wanted = f.str( "Unit" + std::to_string( i ) );
		LogisticsVariant* v = nullptr;
		while ( !v && !wanted.empty() )
		{
			const auto bar = wanted.find( '|' );
			v = ld->variantOfFile( std::string_view( wanted ).substr( 0, bar ), static_cast<int>( f.num( "Variant" + std::to_string( i ), 0 ) ) );
			if ( !v ) MC2_LOG(Core, Warn, "campaign start: no chassis file {}", wanted.substr( 0, bar ));
			wanted = bar == wanted.npos ? std::string() : wanted.substr( bar + 1 );
		}
		if ( !v ) continue;
		const auto before = ld->getInventory().size();
		ld->addMechToInventory( v, pilot, 0 );
		const auto now = ld->getInventory();   // without foot infantry the campaign does not sell
		if ( now.size() == before ) continue;
		LogisticsMech* m = now.back();
		if ( !m->getPilot() && ld->isVehicleUnit( m ) ) m->setPilot( ld->getVehiclePilot() );
		if ( ld->canAddMechToForceGroup( m ) ) (void)ld->addMechToForceGroup( m, ++units );
	}
	// Without its units the campaign needs the money its own file gives.
	if ( units > 0 ) ld->addCBills( static_cast<int>( f.num( "CBills", ld->getCBills() ) ) - ld->getCBills() );
	mc2::fmt::print_out( "[CAMPAIGN_SHELL] start units={} cbills={}\n", units, ld->getCBills() );
}

}  // namespace mc2::shell
