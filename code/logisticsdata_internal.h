// Shared surface of the logisticsdata.cpp translation units (logisticsdata.cpp, logisticsdata_{init,inventory,save,load,mission_end,availability,modify}.cpp).
//
// logisticsdata.cpp keeps the constructor / destructor, the campaign and multiplayer start and the small accessors; the rest of
// LogisticsData is split by responsibility (see DOC in each piece).
#ifndef LOGISTICSDATA_INTERNAL_H
#define LOGISTICSDATA_INTERNAL_H

#include"logisticsdata.h"
#include"mc2str.h"
#include"file.h"
#include"logisticserrors.h"
#include"cmponent.h"
#include"paths.h"
#include"warrior.h"
#include"../res/strings.res.h"
#include <cstdlib>
#include"team.h"
#include"mech.h"
#include"logisticsmissioninfo.h"
#include"packet.h"
#include"gamesound.h"
#include"prefs.h"
#include"comndr.h"
#include"missionresults.h"
#include"unitprofile.h"   // EQUIP-ENABLE-WIRE-1: applyEquipmentEnableWireIfEnabled
#include"equipment_registry.h"   // EQUIP-ADD-FILL-1: EquipmentAddFillRow (second consumer)
#include<zlib.h>
#include<vector>
#include<string>
#include"../GameOS/gameos/diagnostic_trace.h"   // LOGISTICS front-end state capture
#include "Gates/gate.h"
#ifndef VIEWER
#include"multplyr.h"
#include"chatwindow.h"
#endif

#include"campaign_state_line.h"
#include"../GameOS/gameos/utils/mc2log.h"
#include <algorithm>
#include <format>
#include <map>

// Globals defined in logisticsdata.cpp (or elsewhere in the engine) that the split pieces share.
extern CPrefs prefs;
extern long SaveGameVersionNumber;

namespace {

// Everything a save keeps of the roster, read from the loaded state: hidden inventory and every pilot's stored fields. The parts are the
// installed component ids (what the mechs carry), not the shop's availability catalog.
template <class Data, class Inventory, class Pilots>
void printCampaignState( std::string_view when, Data& data, const Inventory& inventory, Pilots& pilots )
{
	mc2::campaignstate::State state;
	state.campaign = data.getCampaignName();
	state.mission = data.getCurrentMission();
	state.missionNum = data.getCurrentMissionNum();
	state.cbills = data.getCBills();
	state.resourcePoints = data.getResourcePoints();
	std::map<long, int> installed;
	for ( const auto& mech : inventory )
	{
		const auto& d = mech->damage;
		const int full = d.armorFull + d.structureFull;
		const int lost = d.armorLost() + d.structureLost();
		const int pct = !d.any() ? 0 : full > 0 ? std::min( 100, lost * 100 / full ) : 100;
		const std::string damage = mc2::campaignstate::damageText( { d.armor.begin(), d.armor.end() }, { d.structure.begin(), d.structure.end() },
			d.engine, d.wreck, d.armorFull, d.structureFull );
		const LogisticsPilot* holder = mech->getPilot();
		std::string loadout;
		long ids[128];
		long count = 0;
		if ( mech->getComponentCount() <= static_cast<long>( std::size( ids ) ) )
		{
			mech->getComponents( count, ids );
			std::ranges::sort( ids, ids + count );
			for ( long i = 0; i < count; ++i ) { ++installed[ids[i]]; loadout += std::format( "{},", ids[i] ); }
		}
		state.units.push_back( { mech->getFileName(), mech->getName(), pct, holder ? holder->getFileName() : mech->getKeptPilotKey(), damage, loadout,
			mech->getForceGroup() } );
	}
	for ( const auto& [id, n] : installed ) state.parts.emplace_back( std::to_string( id ), n );
	// Only what the save file holds and the load restores: the rank is derived from the skills at load, and "used" and "just died" are
	// mission-scoped flags the file does not carry.
	for ( auto& pilot : pilots )
	{
		std::string row = std::format( "{}:{:.6f}:{:.6f}:{}:{}:{}:{}:{}:{}:", pilot.getFileName(), pilot.getGunnery(), pilot.getPiloting(), pilot.getMechKills(),
			pilot.getVehicleKills(), pilot.getInfantryKills(), pilot.getNumberMissions(), mc2::campaignstate::storedWounds( pilot.isDead(), pilot.wounds ), pilot.isDead() ? 1 : 0 );
		for ( int i = 0; i < MAX_MISSIONS; ++i ) row += pilot.getMissionPlayed( i ) ? '1' : '0';
		row += ':';
		for ( int i = 0; i < MAX_MEDAL; ++i ) row += pilot.getMedalArray()[i] ? '1' : '0';
		row += ':';
		for ( int i = 0; i < NUM_SPECIALTY_SKILLS; ++i ) row += pilot.getSpecialtySkills()[i] ? '1' : '0';
		state.pilots.push_back( std::move( row ) );
	}
	MC2_LOG( Io, Info, "{}", mc2::campaignstate::line( when, state ) );
}

}

// Free functions defined in the split pieces.
bool decryptFile (mc2::czstring inputFile, mc2::czstring outputFile);

#endif // LOGISTICSDATA_INTERNAL_H
