// Draws the campaign mod's own between-mission screens (campaign_shell.h, docs/campaign-shell.md) and turns clicks into calls of LogisticsData.
// Every price, limit and refusal comes from LogisticsData; this file decides nothing about the game.
#include "campaign_shell.h"
#include <cmath>
#include <map>
#include <utility>
#include "logisticsscreen.h"
#include "logisticsdata.h"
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
#include "../GuiRuntime/GuiRuntime.h"
#include "../res/resource.h"

namespace mc2::shell {
namespace {

constexpr std::string_view kDir = "data/ui/shell/";
constexpr int kLanceSlots = 12;
Cell g_jump;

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

std::string whole( float v ) { return std::to_string( std::lround( v ) ); }

struct Row
{
	std::map<std::string, std::string, std::less<>> value;
	LogisticsVariant* variant = nullptr;
	LogisticsMech* mech = nullptr;
	LogisticsPilot* pilot = nullptr;
};

void addPilot( Row& r, LogisticsPilot* p )
{
	if ( !p ) return;
	char rank[64] = "";
	cLoadString( p->getRank() != 4 ? IDS_GREEN + p->getRank() : IDS_ACE, rank, 63 );
	r.pilot = p;
	r.value["pilot"] = p->getName();
	r.value["pilotfile"] = mc2::str::file_stem( p->getFileName() );
	r.value["rank"] = rank;
	if ( p->isDead() ) r.value["dead"] = "1";
	r.value["gunnery"] = whole( p->getGunnery() );
	r.value["piloting"] = whole( p->getPiloting() );
	r.value["kills"] = std::to_string( p->getMechKills() + p->getVehicleKills() + p->getInfantryKills() );
}

void addVariant( Row& r, LogisticsVariant* v )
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
	LogisticsComponent* parts[256];
	long count = 256;
	std::string& payload = r.value["payload"];
	if ( 0 == v->getComponents( count, parts ) )
		for ( long i = 0; i < count; ++i ) payload.append( parts[i]->getName() ).append( "\n" );
}

class Screen final : public LogisticsScreen
{
public:
	Screen( std::string name, Page page, bool lost ) : name_( std::move( name ) ), page_( std::move( page ) ), lost_( lost ) {}
	bool settles() const { return page_.salvage; }

	void begin() override
	{
		status = RUNNING;
		selected_ = {};
		lastMech_ = nullptr;
		scroll_.clear();
		note_.clear();
		auto* ld = LogisticsData::instance;
		if ( name_ != "result" )
		{
			const char* missions[64] = {};
			long count = 64;
			if ( 0 == ld->getAvailableMissions( missions, count ) && count > 0 && !ld->getMissionAvailable( ld->getCurrentMission().c_str() ) )
				(void)ld->setCurrentMission( missions[0] );
			if ( !page_.skip.empty() && count == 1 ) go( page_.skip );
		}
		if ( name_ != "result" ) note_ = ld->takeLoadNotice();   // what a loaded game lost, once
		readMission();
		if ( name_ == "result" && page_.salvage ) settle();
		if ( page_.music >= 0 ) soundSystem->playDigitalMusic( page_.music );
		else if ( name_ != "result" ) soundSystem->playDigitalMusic( ld->getCurrentMissionTune().value_or( -1 ) );
	}
	void end() override { status = DONE; camera_.setMech( nullptr ); shownModel_.clear(); }   // a finished page draws nothing behind the next screen

	void update() override
	{
		userInput->setMouseCursor( mState_NORMAL );
		userInput->mouseOn();
		if ( status != RUNNING || !place() ) return;
		if ( const long wheel = userInput->getMouseWheelDelta() )
			for ( const Item& it : page_.items )
				if ( ( it.kind == Kind::List || it.kind == Kind::Text ) && !it.name.empty() && over( it, 0, 0 ) )
					scroll_[it.name] += wheel > 0 ? -1 : 1;
		if ( !shownModel_.empty() ) camera_.update();
		if ( !userInput->isLeftClick() ) return;
		// Topmost first: later items lie over earlier ones.
		for ( auto i = page_.items.rbegin(); i != page_.items.rend(); ++i )
		{
			if ( !i->row.empty() || !shown( i->show, look() ) ) continue;
			if ( i->kind == Kind::List )
			{
				if ( clickList( *i ) ) return;
			}
			else if ( !i->action.empty() && over( *i, 0, 0 ) ) { act( i->action ); return; }
		}
	}

	void render() override { render( 0, 0 ); }
	void render( int, int ) override
	{
		if ( status != RUNNING || !place() ) return;
		float w = 0, h = 0;
		GuiRuntime::GetDisplaySize( w, h );
		GuiRuntime::DrawUiRect( 0, 0, w, h, 0xff000000, true );
		if ( !page_.background.empty() ) image( page_.background, fit_.at( 0, 0, static_cast<float>( page_.width ), static_cast<float>( page_.height ) ) );
		for ( const Item& it : page_.items )
			if ( it.row.empty() && shown( it.show, look() ) ) draw( it, 0, 0, nullptr );
	}

private:
	// As in the original: every enemy 'Mech left standing is yours, free of charge, and a pilot's new rank needs no page of its own.
	void settle()
	{
		if ( lost_ ) return;   // the same mission comes again, with the force and money it had
		auto* ld = LogisticsData::instance;
		for ( const Row& r : rows( "flown" ) )
			if ( r.pilot && !r.pilot->isDead() ) (void)r.pilot->promotePilot();
		if ( ld->skipSalvageScreen() || !ObjectManager ) return;
		for ( int i = 0; i < ObjectManager->numMechs; ++i )
		{
			BattleMech* m = ObjectManager->getMech( i );
			if ( !m || m->moveLevel == 2 || !Team::home || !m->getTeam() || !Team::home->isEnemy( m->getTeam() ) ||
				!mc2wreck::salvageable( m->isDisabled(), m->isDestroyed(), m->causeOfDeath, false ) ) continue;
			LogisticsVariant* v = ld->getVariant( m->variantName ).transform( []( auto ref ) { return &ref.get(); } ).value_or( nullptr );
			if ( !v || ld->footHidden( v ) ) continue;
			ld->addMechToInventory( v, static_cast<LogisticsPilot*>( nullptr ), 0 );
			addVariant( salvage_.emplace_back(), v );
		}
		mc2::fmt::print_out( "[CAMPAIGN_SHELL] salvage={} reward={} cbills={}\n", salvage_.size(), reward_, ld->getCBills() );
	}

	// ---- values ----
	auto look( const Row* row = nullptr ) { return [this, row]( std::string_view key ) { return value( key, row ); }; }

	std::string value( std::string_view key, const Row* row ) const
	{
		const auto in = []( const Row& r, std::string_view k ) { const auto f = r.value.find( k ); return f == r.value.end() ? std::string() : f->second; };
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
		if ( key == "limit" ) return std::to_string( ld->getMaxDropWeight() );
		if ( key == "mission" ) return name_ == "result" ? ld->getLastMission() : ld->getCurrentMission();
		if ( key == "missionname" ) return ld->getCurrentMissionFriendlyName();
		if ( key == "description" ) return ld->getCurrentMissionDescription();
		if ( key == "note" ) return note_;
		if ( key == "screen" ) return name_;
		if ( key.starts_with( "lost." ) ) { const auto f = lost_units_.find( key.substr( 5 ) ); return std::to_string( f == lost_units_.end() ? 0 : f->second ); }
		if ( key == "canlaunch" ) return launchRefusal().empty() ? "1" : "";
		if ( key == "won" ) return won_ ? "1" : "";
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
		const auto count = [&]( Mover* m ) { if ( m && ( m->isDisabled() || m->isDestroyed() ) && ( own ? m->getTeam() == Team::home : m->getTeam() && Team::home->isEnemy( m->getTeam() ) ) ) ++n; };
		if ( which == "enemypilots" )
		{
			for ( int i = 0; i < ObjectManager->numMechs; ++i )
				if ( BattleMech* m = ObjectManager->getMech( i ); m && m->getTeam() && Team::home->isEnemy( m->getTeam() ) && m->getPilot() && m->getPilot()->getStatus() == WARRIOR_STATUS_DEAD ) ++n;
			return n;
		}
		for ( int i = 0; i < ObjectManager->numMechs; ++i ) count( ObjectManager->getMech( i ) );
		if ( !which.ends_with( "mechs" ) )
			for ( int i = 0; i < ObjectManager->numVehicles; ++i ) count( ObjectManager->getVehicle( i ) );
		return n;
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
				out.emplace_back().value = { { "file", names[i] }, { "name", ld->getMissionFriendlyName( names[i] ) },
					{ "current", mc2::str::iequals( ld->getCurrentMission(), std::string_view( names[i] ) ) ? "1" : "" } };
		}
		else if ( source.starts_with( "market" ) )
		{
			std::vector<LogisticsVariant*> pool( 2048 );
			int count = static_cast<int>( pool.size() );
			ld->getPurchasableMechs( pool.data(), count );
			for ( int i = 0; i < count && i < static_cast<int>( pool.size() ); ++i )
			{
				addVariant( out.emplace_back(), pool[i] );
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
				addVariant( r, m->getVariant() );
				addPilot( r, m->getPilot() );
			}
		}
		else if ( source == "pilots" || source == "flown" )
		{
			LogisticsPilot* p[256];
			long count = 256;
			if ( 0 != ld->getPilots( p, count ) ) count = 0;
			for ( long i = 0; i < count; ++i )
			{
				if ( source == "flown" ? !p[i]->isUsed() || ( p[i]->isDead() && !p[i]->justDied() ) : !p[i]->isAvailable() ) continue;
				addPilot( out.emplace_back(), p[i] );
				for ( LogisticsMech* m : ld->getInventory() )
					if ( m->getPilot() == p[i] ) out.back().value["mech"] = m->getName();
			}
		}
		else if ( source == "objectives" ) return objectives_;
		else if ( source == "salvage" ) return salvage_;
		if ( const bool cars = source.ends_with( ":vehicles" ); cars || source.ends_with( ":mechs" ) )
			std::erase_if( out, [cars]( const Row& r ) { return !r.variant || r.variant->getChassis()->isVehicle() != cars; } );
		return out;
	}

	void readMission()
	{
		objectives_.clear();
		won_ = !lost_;
		reward_ = 0;
		auto add = [this]( CObjectives& all, float mapW, float mapH, bool result, bool turned )
		{
			for ( CObjective* o : all )
			{
				if ( o->IsHiddenTrigger() || !o->IsActive() ) continue;
				if ( result && o->Priority() != 1 && o->ResourcePoints() == 0 ) continue;   // only a map marker
				const bool done = result && o->ReportedStatus() == OS_SUCCESSFUL;
				if ( done ) reward_ += o->ResourcePoints();
				if ( result && !done && o->Priority() == 1 && !page_.salvage ) won_ = false;   // a page that settles is told: lost_
				Row& r = objectives_.emplace_back();
				r.value = { { "name", o->LocalizedDescription() }, { "number", std::to_string( objectives_.size() ) }, { "primary", o->Priority() == 1 ? "1" : "" },
					{ "reward", std::to_string( o->ResourcePoints() ) }, { "done", done ? "1" : "" } };
				if ( o->DisplayMarker() && mapW > 0 && mapH > 0 )
				{
					float x = ( o->MarkerX() / mapW + 1 ) / 2, y = ( 1 - o->MarkerY() / mapH ) / 2;
					if ( turned ) TacMap::turn45( x, y );
					markers_.push_back( { x, y, objectives_.size() } );
				}
			}
		};
		markers_.clear();
		if ( name_ == "result" )
		{
			for ( const char* key : { "enemy", "enemymechs", "enemypilots", "own", "ownmechs" } ) lost_units_[key] = losses( key );
			if ( Team::home ) add( Team::home->objectives, 0, 0, true, false );
			std::ranges::stable_sort( objectives_, {}, []( const Row& r ) { return r.value.at( "primary" ).empty(); } );
			if ( const auto second = std::ranges::find_if( objectives_, []( const Row& r ) { return r.value.at( "primary" ).empty(); } ); second != objectives_.end() && second != objectives_.begin() )
			{
				Row heading;
				heading.value["secondary"] = "1";
				objectives_.insert( second, std::move( heading ) );
			}
			return;
		}
		const std::string mission = LogisticsData::instance->getCurrentMission();
		FullPathFileName path;
		path.init( missionPath, mission.c_str(), ".fit" );
		FitIniFile fit;
		if ( mission.empty() || NO_ERR != fit.open( path ) ) return;
		float w = 0, h = 0;
		if ( NO_ERR == fit.seekBlock( "Terrain" ) ) { fit.readIdFloat( "TerrainMinX", w ); fit.readIdFloat( "TerrainMinY", h ); }
		long turned = 0;
		if ( NO_ERR == fit.seekBlock( "TacMap" ) ) fit.readIdLong( "Rotate45", turned );
		if ( NO_ERR != fit.seekBlock( "Team0Objectives" ) ) return;
		CObjectives all( 0 );
		all.Read( &fit );
		add( all, w != 0 ? std::fabs( w ) : 120.f * 128, h != 0 ? std::fabs( h ) : 120.f * 128, false, turned == 1 );
	}

	// ---- clicks ----
	std::string launchRefusal() const
	{
		auto* ld = LogisticsData::instance;
		const auto lance = ld->getForceGroup();
		if ( lance.empty() ) return "Deploy at least one unit.";
		if ( ld->isOverDropLimit() ) return "The drop weight is over the limit.";
		for ( LogisticsMech* m : lance )
			if ( !m->getPilot() && !ld->isVehicleUnit( m ) ) return "Every 'Mech needs a pilot.";
		return {};
	}

	void go( std::string_view to )
	{
		for ( const auto& c : kCells )
			if ( c.name == to ) { g_jump = c.cell; status = JUMP; return; }
	}

	// The lance has no holes: what stands behind a freed slot moves up, as on our own bay screen.
	void closeLance()
	{
		int next = 1;
		for ( const Row& r : rows( "lance" ) )
			if ( r.mech ) r.mech->setForceGroup( next++ );
	}

	void act( std::string_view what )
	{
		auto* ld = LogisticsData::instance;
		const auto colon = what.find( ':' );
		const std::string_view verb = what.substr( 0, colon ), arg = colon == what.npos ? std::string_view() : what.substr( colon + 1 );
		note_.clear();
		soundSystem->playDigitalSample( LOG_SELECT );
		if ( verb == "go" && arg != "loadout" ) go( arg );   // our 'Mech lab opens only for a picked 'Mech, by refit
		else if ( verb == "next" && name_ == "result" ) status = NEXT;
		else if ( verb == "mainmenu" ) status = MAINMENU;
		else if ( verb == "set" ) { if ( const auto eq = arg.find( '=' ); eq != arg.npos ) vars_[std::string( arg.substr( 0, eq ) )] = arg.substr( eq + 1 ); }
		else if ( verb == "up" ) --scroll_[std::string( arg )];
		else if ( verb == "down" ) ++scroll_[std::string( arg )];
		else if ( verb == "launch" )
		{
			note_ = launchRefusal();
			if ( note_.empty() ) { g_jump = { 4, 1 }; status = JUMP; }
		}
		else if ( verb == "mission" && selected_.value.contains( "file" ) )
		{
			if ( ld->setCurrentMission( selected_.value["file"].c_str() ) ) readMission();
		}
		else if ( verb == "refit" && selected_.mech && !ld->isVehicleUnit( selected_.mech ) )
		{
			if ( ld->setMechToModify( selected_.mech ) ) go( "loadout" );
		}
		else if ( verb == "buy" && selected_.variant && !selected_.mech )
		{
			if ( !ld->purchaseMech( selected_.variant ) ) note_ = "You cannot pay for this unit.";
		}
		else if ( verb == "sell" && selected_.mech && !selected_.mech->getForceGroup() )
		{
			if ( ld->sellMech( selected_.mech ) ) { selected_ = {}; lastMech_ = nullptr; }   // another copy of the variant may be the one that went
		}
		else if ( verb == "deploy" && selected_.mech && !selected_.mech->getForceGroup() )
		{
			LogisticsMech* m = selected_.mech;
			const int slot = static_cast<int>( ld->getForceGroup().size() ) + 1;
			if ( slot > kLanceSlots || !ld->canAddMechToForceGroup( m ) ) { note_ = static_cast<int>( ld->getForceGroup().size() ) >= ld->getPlaces() ? "No place is free in this mission." : "The drop weight limit does not allow this unit."; return; }
			(void)ld->addMechToForceGroup( m, slot );
			if ( !m->getPilot() && ld->isVehicleUnit( m ) ) m->setPilot( ld->getVehiclePilot() );
			else if ( !m->getPilot() )
				for ( const Row& r : rows( "pilots" ) )
					if ( r.pilot && !r.value.contains( "mech" ) ) { m->setPilot( r.pilot ); break; }   // the first one without a 'Mech
			addPilot( selected_, m->getPilot() );
		}
		else if ( verb == "remove" && selected_.mech && selected_.mech->getForceGroup() )
		{
			(void)ld->removeMechFromForceGroup( selected_.mech, true );
			closeLance();
		}
		else if ( verb == "assign" && selected_.pilot && lastMech_ && !ld->isVehicleUnit( lastMech_ ) )
		{
			for ( LogisticsMech* m : ld->getInventory() )
				if ( m->getPilot() == selected_.pilot ) m->setPilot( nullptr );
			lastMech_->setPilot( selected_.pilot );
		}
	}

	bool same( const Row& a ) const
	{
		if ( a.mech || selected_.mech ) return a.mech == selected_.mech;
		if ( a.variant || selected_.variant ) return a.variant == selected_.variant;
		if ( a.pilot || selected_.pilot ) return a.pilot == selected_.pilot;
		return !a.value.empty() && !selected_.value.empty() && a.value.contains( "file" ) && a.value.at( "file" ) == value( "sel.file", nullptr );
	}

	bool clickList( const Item& list )
	{
		const auto all = rows( list.source );
		for ( std::size_t i = 0; i < all.size(); ++i )
		{
			long x = 0, y = 0;
			if ( !cell( list, i, all.size(), x, y ) || !over( list.rowW, list.rowH, x, y ) || !over( list, 0, 0 ) ) continue;
			const bool again = same( all[i] );
			selected_ = all[i];
			if ( selected_.mech ) lastMech_ = selected_.mech;
			for ( const Item& it : page_.items )
				if ( it.row == list.name && !it.action.empty() && over( it, x, y ) && shown( it.show, look( &all[i] ) ) ) { act( it.action ); return true; }
			// "again:deploy": the first click shows the entry, the second acts.
			std::string_view what = list.action;
			if ( what.starts_with( "again:" ) ) what = again ? what.substr( 6 ) : std::string_view();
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
		fit_ = fitPage( page_.width, page_.height, w, h );
		mouseX_ = userInput->normMouseX() * w;
		mouseY_ = userInput->normMouseY() * h;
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
		const long line = static_cast<long>( i ) / list.cols - top;
		x = list.x + static_cast<long>( i ) % list.cols * list.rowW;
		y = list.y + line * list.rowH;
		return line >= 0 && line < seen;
	}

	void image( const std::string& art, const Rect& r, float part = 1 )
	{
		if ( art.empty() || !inFolder( art ) ) return;
		auto [it, isNew] = textures_.try_emplace( art );
		if ( isNew )
		{
			const std::string path = std::string( kDir ) + art;
			if ( const DWORD node = fileExists( path.c_str() ) ? mc2::textures::load( path.c_str(), gos_Texture_Alpha, 0, 0, 0x2 ) : 0 ) it->second.reset( node );
		}
		if ( !it->second ) return;
		if ( const auto id = mc2::textures::uiId( it->second.get() ) ) GuiRuntime::DrawUiImage( id, r.x, r.y, r.w, r.h, 0, 0, part, 1, 0xffffffff );
	}

	std::string textOf( const Item& it, const Row* row )
	{
		if ( it.file.empty() ) return expand( it.text, look( row ) );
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
		return found->second;
	}

	void text( const Item& it, const Rect& r, const std::string& words )
	{
		if ( words.empty() ) return;
		const int px = std::max( 6, static_cast<int>( std::lround( static_cast<float>( it.size ) * fit_.scale ) ) );
		const float line = static_cast<float>( px ) * 1.15f;
		struct Line { std::string text; std::uint32_t color; int align; };
		std::vector<Line> lines;
		for ( std::size_t at = 0; at <= words.size(); )
		{
			const std::size_t end = std::min( words.find( '\n', at ), words.size() );
			std::vector<std::string> wrapped;
			const Paragraph p = paragraph( std::string_view( words ).substr( at, end - at ), it.color, static_cast<int>( it.align ) );
			if ( !GuiRuntime::CalcUiTextWrapLines( std::string( p.text ).c_str(), r.w, px, page_.font.c_str(), wrapped ) ) return;
			for ( auto& w : wrapped ) lines.push_back( { std::move( w ), p.color, p.align } );
			at = end + 1;
		}
		const long seen = std::max( 1L, static_cast<long>( ( r.h + 1 ) / line ) );
		long top = 0;
		if ( !it.name.empty() )
		{
			long& s = scroll_[it.name];
			top = s = std::clamp( s, 0L, std::max( 0L, static_cast<long>( lines.size() ) - seen ) );
		}
		// The words of a button stand in its middle.
		const float down = it.kind == Kind::Button ? std::max( 0.f, ( r.h - line * static_cast<float>( std::min<long>( seen, static_cast<long>( lines.size() ) ) ) ) / 2 ) : 0.f;
		const bool clip = GuiRuntime::PushUiClipRect( r.x, r.y, r.w, r.h );
		for ( long i = 0; i < seen && top + i < static_cast<long>( lines.size() ); ++i )
			GuiRuntime::DrawUiText( r.x, r.y + down + static_cast<float>( i ) * line, r.w, line * 1.2f, lines[top + i].text.c_str(), lines[top + i].color, px, lines[top + i].align, page_.font.c_str() );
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
		if ( !selected_.variant ) return;
		float sx = 1, sy = 1, ox = 0, oy = 0;
		aObject::getCanvasTransform( sx, sy, ox, oy );
		camera_.init( ( r.x - ox ) / sx, ( r.y - oy ) / sy, ( r.x + r.w - ox ) / sx, ( r.y + r.h - oy ) / sy );
		if ( const std::string file = selected_.value["mechfile"]; file != shownModel_ )
		{
			shownModel_ = file;
			if ( selected_.variant->getChassis()->isVehicle() ) camera_.setVehicle( file.c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor );
			else camera_.setMech( file.c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor );
			camera_.setScale( selected_.variant->getChassis()->getScale() );
		}
		if ( !camera_.hasObject() ) return;
		camera_.setPreviewOffscreen( true );
		camera_.fitPreviewToPanel();
		camera_.render();
		camera_.drawPreviewToPanel( r.x, r.y, r.w, r.h );
	}

	void draw( const Item& it, long dx, long dy, const Row* row )
	{
		const Rect r = at( it.x + dx, it.y + dy, it.w, it.h );
		const std::string art = expand( !it.artOver.empty() && r.has( mouseX_, mouseY_ ) ? it.artOver : it.art, look( row ) );
		switch ( it.kind )
		{
		case Kind::Image: image( art, r ); break;
		case Kind::Button: image( art, r ); text( it, r, textOf( it, row ) ); break;
		case Kind::Text: text( it, r, textOf( it, row ) ); break;
		case Kind::Rect: GuiRuntime::DrawUiRect( r.x, r.y, r.w, r.h, it.color, true ); break;
		case Kind::Bar:
		{
			// "40" of Max, or "40/85".
			const std::string v = textOf( it, row );
			const auto slash = v.find( '/' );
			const double full = slash == v.npos ? static_cast<double>( it.max ) : std::atof( v.c_str() + slash + 1 );
			const float part = full > 0 ? static_cast<float>( std::clamp( std::atof( v.c_str() ) / full, 0., 1. ) ) : 0.f;
			if ( art.empty() ) GuiRuntime::DrawUiRect( r.x, r.y, r.w * part, r.h, it.color, true );
			else image( art, { r.x, r.y, r.w * part, r.h }, part );
			break;
		}
		case Kind::Map: map( it, r ); break;
		case Kind::Model: model( r ); break;
		case Kind::List:
		{
			auto all = rows( it.source );
			for ( std::size_t i = 0; i < all.size(); ++i )
			{
				long x = 0, y = 0;
				if ( !cell( it, i, all.size(), x, y ) ) continue;
				all[i].value["selected"] = same( all[i] ) ? "1" : "";
				for ( const Item& part : page_.items )
					if ( part.row == it.name && !it.name.empty() && shown( part.show, look( &all[i] ) ) ) draw( part, x, y, &all[i] );
			}
			break;
		}
		case Kind::Bad: break;
		}
	}

	struct Marker { float x, y; std::size_t number; };
	std::string name_;
	Page page_;
	Fit fit_;
	float mouseX_ = 0, mouseY_ = 0;
	Row selected_;
	LogisticsMech* lastMech_ = nullptr;
	std::map<std::string, long, std::less<>> scroll_;
	std::map<std::string, std::string, std::less<>> vars_, files_;
	std::map<std::string, mc2::TextureRef, std::less<>> textures_;
	std::vector<Row> objectives_, salvage_;
	std::map<std::string, long, std::less<>> lost_units_;
	std::vector<Marker> markers_;
	bool won_ = true, lost_ = false;
	long reward_ = 0;
	mc2::TextureRef map_;
	std::string mapMission_, note_, shownModel_;
	SimpleCamera camera_;
};

}  // namespace

std::string_view nameOfCell( int x, int y )
{
	for ( const auto& c : kCells )
		if ( c.cell.x == x && c.cell.y == y && c.name != "loadout" ) return c.name;   // the 'Mech lab is always ours
	return {};
}

Cell takeJump() { return std::exchange( g_jump, Cell{} ); }

std::unique_ptr<LogisticsScreen> open( std::string_view name, bool lost )
{
	auto* ld = LogisticsData::instance;
	if ( name.empty() || MPlayer || !ld || !ld->hasCampaignRules() || ld->isSingleMission() || ld->career.active() ) return nullptr;
	const std::string path = std::string( kDir ) + std::string( name ) + ".fit";
	if ( !fileExists( path.c_str() ) ) return nullptr;
	Page page, part;
	std::string why = "cannot be opened";
	const auto read = [&why]( const std::string& file, Page& out ) { FitReader r; return fileExists( file.c_str() ) && NO_ERR == r.fit.open( file.c_str() ) && readPage( r, out, why ); };
	if ( !read( path, page ) || ( !page.include.empty() && ( !inFolder( page.include ) || !read( std::string( kDir ) + page.include, part ) ) ) )
	{
		mc2::fmt::print_err( "[CAMPAIGN_SHELL] {} is not used: {}\n", path, why );
		return nullptr;
	}
	include( page, std::move( part ) );
	if ( !hasWayOut( page, name == "result" ) )
	{
		mc2::fmt::print_err( "[CAMPAIGN_SHELL] {} is not used: no button leaves the page\n", path );
		return nullptr;
	}
	mc2::fmt::print_out( "[CAMPAIGN_SHELL] screen={} items={}\n", name, page.items.size() );
	return std::make_unique<Screen>( std::string( name ), std::move( page ), lost );
}

bool settles( const LogisticsScreen* page ) { return page && static_cast<const Screen*>( page )->settles(); }

void grantStart()
{
	auto* ld = LogisticsData::instance;
	const std::string path = std::string( kDir ) + "start.fit";
	FitReader f;
	if ( MPlayer || !ld || !fileExists( path.c_str() ) || NO_ERR != f.fit.open( path.c_str() ) || !f.seekBlock( ld->getCurrentMission() ) ) return;
	int units = 0;
	for ( int i = 0; i < kLanceSlots; ++i )
	{
		LogisticsPilot* pilot = nullptr;
		if ( const std::string who = f.str( "Pilot" + std::to_string( i ) ); !who.empty() )
		{
			LogisticsPilot* all[256];
			long count = 256;
			if ( 0 != ld->getPilots( all, count ) ) count = 0;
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
		if ( ld->canAddMechToForceGroup( m ) ) (void)ld->addMechToForceGroup( m, ++units );
	}
	// Without its units the campaign needs the money its own file gives.
	if ( units > 0 ) ld->addCBills( static_cast<int>( f.num( "CBills", ld->getCBills() ) ) - ld->getCBills() );
	mc2::fmt::print_out( "[CAMPAIGN_SHELL] start units={} cbills={}\n", units, ld->getCBills() );
}

}  // namespace mc2::shell
