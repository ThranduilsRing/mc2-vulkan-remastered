// LogisticsData: the end of a mission -- script money, settling a finished mission (payout, pilots, mechs, vehicles) and the skip after a loss.
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include "../mclib/campaign_mod_catalogue.h"
#include "campaign_extra_game.h"
#include "../GameOS/gameos/gos_render.h"
#include "pilot_pick.h"
#include "rules_switch.h"
#include "career_archive.h"
#include "career_contracts.h"
#include "logistics_save_version.h"
#include "mechlab_loc_layout.h"
#include "package_chassis.h"
#include "equipment_registry.h"
#include "logisticsdata_internal.h"
#include "content_error.h"
#include "mc2fmt.h"
#include "save_exactness.h"
#include "mc2str.h"
#include "objective_text.h"
#include "purchase_catalog.h"
#include "inventory_restore.h"
#include "economy_rules.h"
#include "menu_save.h"
#include "campaign_state_line.h"
#include "net/match_end.h"
#include "net/runtime.h"
#include "objective_script_bridge.h"
#include "gvehicl.h"
#include "objmgr.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <optional>
#include <algorithm>
#include <climits>
#include <filesystem>
#include <format>
#include <map>

bool LogisticsData::addScriptMoney( long amount )
{
	if ( MPlayer || mc2::net::active() || !missionInfo || !missionInfo->linear().saveExtra || !objective_script_bridge::missionIsScriptHeld() )
		return false;
	scriptMoney.add( amount );
	return true;
}

void	LogisticsData::setMissionCompleted( )
{
#ifndef VIEWER
	if ( !mc2::net::completionPays( missionInfo->campaignOver() ) )
		return;	// the last mission was paid and the campaign is over: a second call for it pays nothing
	const auto observation = objectiveObservation();
	const int beforeMission = observation ? getCBills() : 0;
	extra.lastBonus = dropBonus();	// before the next mission's limit counts
	const bool keepDamage = missionInfo->linear().damage, keepWounds = missionInfo->linear().wounds;
	missionInfo->setMissionComplete();
	if (observation) {
		observation->Emit("resolve", 0, std::format("{{\"scope\":\"cbills\",\"stage\":\"mission\",\"old\":{},\"new\":{}}}", beforeMission, getCBills()));
	}

	objectivePayment = 0;
	rpJustAdded = 0;
	if ( extra.lastBonus ) addCBills( static_cast<int>( extra.lastBonus ) );
	if ( const long found = scriptMoney.take(); found > 0 ) addCBills( static_cast<int>( found ) );

	for ( auto iter = pilots.begin(); iter != pilots.end(); ++iter )
		{
			(*iter).setUsed( 0 );
		}

	for ( CObjective* pObjective : Team::home->objectives )
	{
		if (pObjective->IsHiddenTrigger() && pObjective->Title() == "MW4 event" && missionInfo->linear().saveExtra &&
			PlayerFrontEnd::activeModId() == "mw4_campaign") {
			const auto& name = pObjective->Description();
			if (pObjective->Status(Team::home->objectives) == OS_SUCCESSFUL)
				extra.mw4Events.insert(name);
			else
				extra.mw4Events.erase(name);
		}
		if ( pObjective->Status(Team::home->objectives) == OS_SUCCESSFUL )
		{
			const int beforeObjective = observation ? getCBills() : 0;
			// A named MW4 grant has no battlefield mover. Each executed site is a
			// separate saved trigger, even when two sites award the same variant.
			if ( pObjective->IsHiddenTrigger() && pObjective->Title() == "MW4 grant" &&
				 PlayerFrontEnd::activeModId() == "mw4_campaign" && missionInfo->linear().saveExtra )
			{
				if ( auto grant = getVariant( pObjective->Description().c_str() ) )
					addMechToInventory( &grant->get(), 0, static_cast<LogisticsPilot*>(nullptr) );
			}
			const int payoutBase = pObjective->ResourcePoints();
			const long payoutPct = mc2::rules::current().cbillMultiplier;
			const int payoutCredited = mc2::rules::payoutScaled(payoutBase, payoutPct);
			if (mc2_diag::tagRequested("GAME_RULES")) MC2_LOG(Core, Info, "[GAME_RULES] payout base={} pct={} credited={}", payoutBase, payoutPct, payoutCredited);
			addCBills( payoutCredited );
			objectivePayment += payoutCredited;
			if (observation) {
				pObjective->ObserveCBills(beforeObjective, getCBills());
			}
		}
	}

	// Campaign economy (MCO / MC2X; empty profile = stock: no change): unspent RP become C-Bills, then salaries and maintenance are paid.
	if ( const auto profile = economyProfile(); profile.any() )
	{
		const int cbillsBefore = getCBills();
		const std::int64_t exchanged = rpLedger.commit();   // a win: the in-mission RP exchange lands in the balance now
		if ( exchanged > 0 ) addCBills( static_cast<int>( std::min<std::int64_t>( exchanged, INT_MAX ) ) );
		else if ( exchanged < 0 ) decrementCBills( static_cast<int>( std::min<std::int64_t>( -exchanged, INT_MAX ) ) );
		const auto s = mc2::economy::settleMission( profile, getCBills(), getResourcePoints(), pendingSalaries, pendingMaintenance );
		const int delta = static_cast<int>( std::clamp<std::int64_t>( s.balance, 0, INT_MAX ) ) - getCBills();
		if ( delta > 0 ) addCBills( delta ); else if ( delta < 0 ) decrementCBills( -delta );
		if ( mc2_diag::tagRequested( "CAMPAIGN_ECONOMY" ) ) MC2_LOG(Core, Info, "[CAMPAIGN_ECONOMY] mission end: C-Bills {} -> {}, RP {} -> {} C-Bills, salaries {}, maintenance {}, unpaid {}",
			cbillsBefore, getCBills(), s.rpConverted, s.rpCbills, s.salaries, s.maintenance, s.unpaid);
		setResourcePoints( 0 );
		pendingSalaries = pendingMaintenance = 0;
	}

	if (observation) {
		observation->settled = true;
		if (missionInfo->campaignOver()) { observation->Finish(); }
	}
	missionInfo->weaponSupply.bought.clear(); // a completed mission replenishes the purchase allowance
	// Salvage settles on the salvage screen: a ticked row only (SalvageMechScreen::updateSalvage); settlement stocks no wreck.
	// Recover surviving pilots and their vehicles for the next mission.
	Team* pTeam = Team::home;

	int ForceGroupCount = 1;

	if ( pTeam )
	{
		const int roster = pTeam->getRosterSize();
		for ( int left = roster; left > 0; left-- )
		{
			const int i = missionInfo->linear().saveExtra ? roster - left : left - 1;   // MC2 turns the lance round after each mission
			Mover* pMover = static_cast<Mover*>(pTeam->getMover( i ));
			if ( pMover->prizeWreck && pMover->getObjectType()->getObjectTypeClass() == BATTLEMECH_TYPE )
			{
				// MW4 prize: a whole, undamaged, pilotless mech of its variant, however wrecked; no keepDamage entry.
				const char* vname = (static_cast<BattleMech*>(pMover))->variantName;
				LogisticsVariant* pVar = getVariant( vname ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
				if ( pVar )
					addMechToInventory( pVar, 0, static_cast<LogisticsPilot*>(nullptr) );
				continue;
			}
			if (pMover->isOnGUI() && pMover->getObjectType()->getObjectTypeClass() == VEHICLE_TYPE &&
				pMover->getCommanderId() == Commander::home->getId() && pMover->getMoveType() != MOVETYPE_AIR)
				recoverDeployedVehicle(pMover->getTypeHandle(), !missionInfo->linear().vehiclesOnce && !pMover->isDestroyed() && !pMover->isDisabled(), ForceGroupCount);

			// Carry-over diagnostics distinguish filtering from inventory recovery failure.
			{
				static const bool s_logiFlowTrace = false;
				if ( s_logiFlowTrace && pMover && mc2_diag::tagEnabled("LOGISTICS") )
				{
					int  _lg_otc  = pMover->getObjectType() ? static_cast<int>(pMover->getObjectType()->getObjectTypeClass()) : -1;
					bool _lg_gui  = pMover->isOnGUI();
					int  _lg_mt   = static_cast<int>(pMover->getMoveType());
					bool _lg_cmd  = (pMover->getCommanderId() == Commander::home->getId());
					bool _lg_pass = _lg_gui && (_lg_otc == BATTLEMECH_TYPE) && _lg_cmd && (_lg_mt != MOVETYPE_AIR);
					char _lg_nm[64]; const char* _lg_src = pMover->getName() ? pMover->getName() : "";
					size_t _lg_k;
					for (_lg_k=0; _lg_k<sizeof(_lg_nm)-1 && _lg_src[_lg_k]; ++_lg_k)
						_lg_nm[_lg_k] = (_lg_src[_lg_k]=='\\' || _lg_src[_lg_k]=='"') ? '_' : _lg_src[_lg_k];
					_lg_nm[_lg_k] = '\0';
					char _lg_buf[320];
					mc2::fmt::to_buf(_lg_buf, "{{\"site\":\"cull\",\"name\":\"{}\",\"on_gui\":{:d},\"type_class\":{:d},\"move_type\":{:d},\"cmd_match\":{:d},\"is_air\":{:d},\"dead\":{:d},\"carry_over\":{:d}}}", mc2::fmt::safe(_lg_nm), mc2::fmt::as_i32(_lg_gui?1:0), mc2::fmt::as_i32(_lg_otc), mc2::fmt::as_i32(_lg_mt), mc2::fmt::as_i32(_lg_cmd?1:0), mc2::fmt::as_i32((_lg_mt==MOVETYPE_AIR)?1:0), mc2::fmt::as_i32((pMover->isDestroyed()||pMover->isDisabled())?1:0), mc2::fmt::as_i32(_lg_pass?1:0));
					mc2_diag::writeEvent("LOGISTICS", 1, 0, _lg_buf);
				}
			}

			if ( pMover->isOnGUI() &&
				 (pMover->getObjectType()->getObjectTypeClass() == BATTLEMECH_TYPE) &&
				 (pMover->getCommanderId() == Commander::home->getId()) &&
				 (pMover->getMoveType() != MOVETYPE_AIR))
			{
				LogisticsMech* pMech = getMech( pMover->getName(), pMover->getPilot()->getName() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

				DWORD base, highlight1, highlight2;
				(static_cast<Mech3DAppearance*>(pMover->getAppearance()))->getPaintScheme( base, highlight1, highlight2 );
				LogisticsPilot* pPilot = getPilotByFileName( pMover->getPilot()->getPortraitKey() );
				if ( !pPilot ) // Older mission saves may only have the display name.
					pPilot = getPilot( pMover->getPilot()->getName() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

				{
					static const bool s_lfResolve = false;
					if ( s_lfResolve && mc2_diag::tagEnabled("LOGISTICS") )
					{
						const char* _r_pn = (pMover->getPilot() && pMover->getPilot()->getName()) ? pMover->getPilot()->getName() : "";
						const char* _r_vn = (static_cast<BattleMech*>(pMover))->variantName ? (static_cast<BattleMech*>(pMover))->variantName : "";
						char _r_nm[64], _r_pnm[64], _r_vnm[64];
						const char* _r_srcs[3] = { pMover->getName() ? pMover->getName() : "", _r_pn, _r_vn };
						char* _r_dsts[3] = { _r_nm, _r_pnm, _r_vnm };
						for (int _r_s=0; _r_s<3; ++_r_s) { size_t _r_k; for(_r_k=0;_r_k<63 && _r_srcs[_r_s][_r_k];++_r_k) _r_dsts[_r_s][_r_k]=(_r_srcs[_r_s][_r_k]=='\\'||_r_srcs[_r_s][_r_k]=='"')?'_':_r_srcs[_r_s][_r_k]; _r_dsts[_r_s][_r_k]='\0'; }
						char _r_buf[400];
						mc2::fmt::to_buf(_r_buf, "{{\"site\":\"resolve\",\"name\":\"{}\",\"pilot\":\"{}\",\"variant\":\"{}\",\"mech_found\":{:d},\"pilot_found\":{:d},\"dead\":{:d}}}", mc2::fmt::safe(_r_nm), mc2::fmt::safe(_r_pnm), mc2::fmt::safe(_r_vnm), mc2::fmt::as_i32(pMech?1:0), mc2::fmt::as_i32(pPilot?1:0), mc2::fmt::as_i32((pMover->isDestroyed()||pMover->isDisabled())?1:0));
						mc2_diag::writeEvent("LOGISTICS", 1, 0, _r_buf);
					}
				}
				if ( pMech )
				{
					if ( pMover->isDestroyed() || pMover->isDisabled() )
					{
						removeMechFromInventory( pMech->getName().c_str(), pMover->getPilot()->getName() );
					}
					else
					{
						removeMechFromInventory( pMech->getName().c_str(), pMover->getPilot()->getName() );
						LogisticsVariant* pVar = getVariant( (static_cast<BattleMech*>(pMover))->variantName ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
						addMechToInventory( pVar, ForceGroupCount++, pPilot, base, highlight1, highlight2 );
						if ( keepDamage && pVar ) inventory.back()->damage = mc2::extra::damageOf( *static_cast<BattleMech*>( pMover ) );
						if ( pPilot && !footHidden( pVar ) )   // a hidden foot unit takes no pilot
							pPilot->setUsed( true );

					}
				}
				else // mech was recovered during the mission (or was a deployed mech removed by removeMechsInForceGroup)
				{
					if ( !pMover->isDestroyed() && !pMover->isDisabled() )
					{
						const char* vname = (static_cast<BattleMech*>(pMover))->variantName;
						// The deployed snapshot holds the exact variant the mech went out with (a runtime or modified variant
						// can share its name with another): the snapshot of the same name AND pilot first, so a destroyed mech's
						// snapshot or a captured mech of the same name is never taken; the name lookup is the fallback.
						LogisticsVariant* pVariant = nullptr;
						const char* pilotKey = pMover->getPilot() ? pMover->getPilot()->getPortraitKey() : nullptr;
						for ( DeployedMechSnapshot& snap : deployedMechSnapshot )
						{
							if ( !snap.recovered && snap.pVariant && pilotKey && mc2::str::iequals( snap.pilotFile, mc2::str::from_c( pilotKey ) ) &&
							     mc2::str::iequals( snap.variantName, mc2::str::from_c( vname ) ) )
							{
								snap.recovered = true;   // two mechs of one variant take one snapshot each
								pVariant = snap.pVariant;
								break;
							}
						}
						if ( !pVariant )
							pVariant = getVariant( vname ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
						if ( !pVariant )
						{
							for ( const DeployedMechSnapshot& snap : deployedMechSnapshot )   // a runtime variant absent from the base CSVs
								if ( snap.pVariant && mc2::str::iequals( snap.variantName, mc2::str::from_c( vname ) ) ) { pVariant = snap.pVariant; break; }
						}
						if ( !pVariant )
						{
							// A missing variant cannot be restored to inventory.
							mc2::fmt::print_out( "[LOGISTICS] setMissionCompleted: no variant for surviving mech '{}' -- mech lost\n",
							        mc2::fmt::safe(vname) );
							fflush( stdout );
						}
						if ( pVariant )
						{
							addMechToInventory( pVariant, ForceGroupCount++, pPilot, base, highlight1, highlight2 );
							if ( keepDamage ) inventory.back()->damage = mc2::extra::damageOf( *static_cast<BattleMech*>( pMover ) );
							if ( pPilot && !footHidden( pVariant ) )   // a hidden foot unit takes no pilot
								pPilot->setUsed( true );

						}
					}
				}

  				if ( pPilot )
				{
					pPilot->update( pMover->getPilot() );
					if ( keepWounds ) pPilot->wounds = std::clamp( static_cast<int>( pMover->getPilot()->getWounds() ), 0, mc2::extra::maxWounds );

				}
			}
		}
	}
	if ( keepWounds )
		for ( LogisticsPilot& p : pilots )
			p.wounds = std::max( 0, p.wounds - static_cast<int>( p.isUsed() ? missionInfo->linear().healUsed : missionInfo->linear().healRested ) );

	// A converted campaign (MC1: its [Linear] keys) shows the shop of the mission it goes on to when the result page is left, not the one of
	// the mission just won: the purchase list follows the next mission's file now. Stock MC2 refreshes at the mission pick and keeps its
	// "new mechs" mark, so it is left alone.
	if ( !MPlayer && ( missionInfo->linear().vehiclesOnce || missionInfo->linear().saveExtra || missionInfo->linear().stock ) && mechBayDataReady() && !missionInfo->campaignOver() )
		updateAvailability();
#endif
}

// 1196: offered after a lost mission of a mod's campaign; the stock campaigns, solo missions, careers and matches never see it.
bool LogisticsData::maySkipLostMission() const
{
	return !career.active() && !careerTrip && !PlayerFrontEnd::activeModId().empty() && missionInfo && missionInfo->canSkipMission();
}

void LogisticsData::markPurchaseFilesAtMissionStart()
{
	if ( missionInfo )
		missionInfo->markPurchaseFilesAtMissionStart();
}

// Go on after a loss: the mission counts as done and is paid nothing. Never setMissionCompleted() here: it pays the objectives and settles
// the pilots and mechs. The lance, the pilots and the money stay as they are for a retry; Logistics writes the autosave after this.
bool LogisticsData::skipLostMission()
{
	if ( !maySkipLostMission() || !missionInfo->skipMission() )
		return false;
	if ( PlayerFrontEnd::activeModId() == "mw4_campaign" )
		extra.set( "taken", "" );  // Go On bypasses the result page exit action. Retry keeps the accepted contract.
	rpLedger.discard();							// as after any loss
	scriptMoney.held = 0;
	rpJustAdded = 0;
	pendingSalaries = pendingMaintenance = 0;	// no settlement without a win
	missionInfo->weaponSupply.bought.clear();	// the shop refills for the next mission, as after a win
	// The purchase list follows the next mission's file here too, not the lost mission's (as after a win above).
	if ( ( missionInfo->linear().vehiclesOnce || missionInfo->linear().saveExtra || missionInfo->linear().stock ) && mechBayDataReady() && !missionInfo->campaignOver() )
		updateAvailability();
	return true;
}
