#include <algorithm>
#include <cstring>
#include "call_in_rp.h"
#include "hover_name.h"
#include "render_view.h"
// ControlGui: the vehicle tab: update, render, click handling and the vehicle command state.
// Declared in the class headers; shared names in controlgui_internal.h.
#include "controlgui_internal.h"
#include "net/runtime.h"
#include "command_replay.h"
#include "mc2fmt.h"
#include "controlgui_vehicle_cache.h"
#include "pilot_pick.h"
#include "gameos_resource.hpp"
#include "Gates/gate.h"
#include "tick_commit.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include <string>
#include <utility>


void ControlGui::setScriptSupport( VehicleCommands command, bool enabled )
{
	scriptSupport[command - LARGE_AIRSTRIKE] = enabled;
}

void ControlGui::toggleScriptSalvage()
{
	auto& enabled = scriptSupport[RECOVERY_TEAM - LARGE_AIRSTRIKE];
	enabled = !enabled.value_or( LogisticsData::instance && LogisticsData::instance->canHaveSalavageCraft() );
}

void ControlGui::setScriptCallIn( const char* pilot, bool enabled )
{
	for ( auto& entry : supportPage2 )
		if ( !strcmp( entry.pilot, pilot ) )
			entry.enabled = enabled;
}

std::string ControlGui::scriptSupportText( bool callIns ) const
{
	if ( !callIns )
		return mc2::switchText( scriptSupport );
	std::vector<std::optional<bool>> off;
	for ( const auto& entry : supportPage2 )
		off.push_back( entry.enabled ? std::nullopt : std::optional( false ) );
	return mc2::switchText( off );
}

void ControlGui::restoreScriptSupport( std::string_view support, std::string_view callIns )
{
	for ( size_t i = 0; i < std::size( scriptSupport ); ++i )
		scriptSupport[i] = mc2::switchAt( support, i );
	for ( size_t i = 0; i < supportPage2.size(); ++i )
		supportPage2[i].enabled = mc2::switchAt( callIns, i ).value_or( true );
}

void ControlGui::updateVehicleTab(int mouseX, int mouseY, bool bLOS )
{
	// slice C site 6: "is the vehicle tab active" comes from the registry
	// under the gate; the legacy PRESSED-bit poll otherwise. Hoisted — button
	// state cannot change inside this loop.
	const bool vehicleTabActive = CampaignHud::active() || ( hudTabsGateOn() && hudTabRegistry.activeTab()
		? ( hudTabRegistry.activeTab()->buttonCommand == VEHICLE_TAB )
		: ( ( getButton( VEHICLE_TAB )->state & ControlButton::PRESSED ) != 0 ) );

	if ( !CampaignHud::active() ) updateSupportPage2( mouseX, mouseY );   // its tab and rows sit at stock places the campaign display does not draw
	const bool page1Showing = vehicleTabActive && supportPage2.empty();

	if ( vehicleTabActive && !CampaignHud::active() && !MPlayer && userInput->isLeftClick() && LogisticsData::instance->economyProfile().rpExchange )
	{
		for ( int slot = 0; slot < 2; ++slot )
		{
			const GUI_RECT r = rpExchangeRect( slot );
			if ( mouseX >= r.left && mouseX < r.right && mouseY >= r.top && mouseY < r.bottom )
			{
				if ( slot == 0 ) LogisticsData::instance->sellResourcePoints();
				else LogisticsData::instance->buyResourcePoints();
				soundSystem->playDigitalSample( LOG_VIDEOBUTTONS );
			}
		}
	}

	// One lookup per frame, reused for the hover text and the greyout below.
	const bool noPilots = LogisticsData::instance && !LogisticsData::instance->gotPilotsLeft();
	const mc2::StrikeCounts& strikes = LogisticsData::instance->strikes;
	vehicleButtons[1].data = &vehicleData[strikes.on ? 0 : 1];   // the small strike wears the strike picture

	for ( int i = LAST_VEHICLE - 1; i > -1 ; i-- )
	{
		if ( page1Showing && strikes.shows( i ) )
		{
			if ( vehicleButtons[i].state & ControlButton::PRESSED )
			{
				const int help = strikes.on && i == 1 ? 0 : i;   // the small strike is placed like the large one
				setRolloverHelpText( IDS_AIRSTRIKE_HELP_NO_LOS + 2 * help );
				if ( help == 0 && bLOS )
				{
					setRolloverHelpText( IDS_AIRSTRIKE_HELP );
				}
			}

			if ( vehicleButtons[i].location[0].x <= mouseX && mouseX <= vehicleButtons[i].location[2].x
					&& mouseY >= vehicleButtons[i].location[0].y && mouseY <= vehicleButtons[i].location[1].y  )
			{
				helpTextHeaderID = vehicleButtons[i].data->helpTextHeader;
				helpTextID = vehicleButtons[i].data->helpTextID;
				if ( vehicleButtons[i].ID == RECOVERY_TEAM && noPilots )
				{
					helpTextHeaderID = 0;
					helpTextID = recoveryHelpTextId( noPilots, helpTextID, IDS_NO_PILOT_AVAILABLE );
				}
				
				if ( vehicleButtons[i].ID == STOP_VEHICLE )
				{
					mouseInVehicleStopButton = true;
				}

				if ( userInput->leftMouseReleased() && !userInput->isLeftDrag()
					&& !userInput->wasLeftDrag() 
					&& !(vehicleButtons[i].state & ControlButton::PRESSED) )
				{
					handleVehicleClick( vehicleButtons[i].ID );
				}
		
				long lastX = mouseX - userInput->getMouseXDelta();
				long lastY = mouseY - userInput->getMouseYDelta();
				if (  vehicleButtons[i].location[0].x >= lastX || lastX >= vehicleButtons[i].location[2].x
					|| lastY <= vehicleButtons[i].location[0].y || lastY >= vehicleButtons[i].location[1].y  )
					soundSystem->playDigitalSample( LOG_HIGHLIGHTBUTTONS );
			}
		}

		if ( vehicleButtons[i].ID != STOP_VEHICLE )
		{
			if ( !strikes.affords( i, vehicleCosts[i], LogisticsData::instance->getResourcePoints() )
				&& (!addingVehicle && !( vehicleButtons[i].state & ControlButton::PRESSED ) ) )
			{
				vehicleButtons[i].disable( true );
			}
			else if ( ( addingArtillery || addingVehicle || addingSalvage || paintingMyVtol ) && !( vehicleButtons[i].state & ControlButton::PRESSED ) )
				vehicleButtons[i].disable( true );
			else
				vehicleButtons[i].disable( false );
		}
		else
			vehicleButtons[i].disable( false );
	}

	long maxUnits = MAX_ICONS;
	if ( MPlayer )
	{
		long playerCount;
		MPlayer->getPlayers( playerCount );
		if (playerCount)
			maxUnits = (MAX_MULTIPLAYER_MECHS_IN_LOGISTICS/playerCount) + 4;
		else
			maxUnits = 0;

		maxUnits = (std::min)( maxUnits, static_cast<long>(MAX_ICONS) );

	}
	
	if ( forceGroupBar.getIconCount() >= maxUnits )
	{
		getButton( REPAIR_VEHICLE )->disable( true );
		getButton( PEGASUS_SCOUT )->disable( true );
		getButton( RECOVERY_TEAM )->disable( true );
		getButton( MINELAYER )->disable( true );
		if ( !strikes.on )   // with counts it is the small strike, which adds no unit
			getButton( GUARD_TOWER )->disable( true );
	}

	if ( noPilots )
		getButton( RECOVERY_TEAM )->disable( true );


	if ( LogisticsData::instance ) // turn off things that aren't allowed in mplayer
	{
		bool disableAll = (MPlayer && MPlayer->allUnitsDestroyed[MPlayer->commanderID]);
		if (disableAll) {
			getButton( 	LARGE_AIRSTRIKE )->disable( true );
			getButton( 	GUARD_TOWER )->disable( true );
			getButton( 	SENSOR_PROBE )->disable( true );
			getButton( 	REPAIR_VEHICLE )->disable( true );
			getButton( 	PEGASUS_SCOUT )->disable( true );
			getButton( 	MINELAYER )->disable( true );
			getButton( 	RECOVERY_TEAM )->disable( true );  
			}
		else if ( !strikes.on ) {
			// A script can change campaign availability, never cost, pilot or unit limits.
			const auto available = [this]( VehicleCommands command, bool normal ) {
				return scriptSupport[command - LARGE_AIRSTRIKE].value_or( normal );
			};
			if ( !available( LARGE_AIRSTRIKE, LogisticsData::instance->canHaveAirStrike() ) )
				getButton( 	LARGE_AIRSTRIKE )->disable( true );
			if ( !available( GUARD_TOWER, LogisticsData::instance->canHaveArtilleryPiece() ) )
				getButton( 	GUARD_TOWER )->disable( true );
			if ( !available( SENSOR_PROBE, LogisticsData::instance->canHaveSensorStrike() ) )
				getButton( 	SENSOR_PROBE )->disable( true );
			if ( !LogisticsData::instance->canHaveRepairTruck() )
				getButton( 	REPAIR_VEHICLE )->disable( true );
			if ( !available( PEGASUS_SCOUT, LogisticsData::instance->canHaveScoutCopter() ) )
				getButton( 	PEGASUS_SCOUT )->disable( true );
			if ( !LogisticsData::instance->canHaveMineLayer() )
				getButton( 	MINELAYER )->disable( true );
			if ( !available( RECOVERY_TEAM, LogisticsData::instance->canHaveSalavageCraft() ) )
				getButton( 	RECOVERY_TEAM )->disable( true );  
		}
	}
}
void ControlGui::renderVehicleTab()
{
	long cost = -1;
	char buffer[256];

	LogisticsData::instance->rpJustAdded = 0;

	const bool page2Showing = !supportPage2.empty();   // the cells are drawn by renderSupportPage2
	const mc2::StrikeCounts& strikes = LogisticsData::instance->strikes;
	static long s_labelHeader[LAST_VEHICLE] = {};
	static long s_labelScreen = -1;
	static char s_label[LAST_VEHICLE][32] = {};
	static long s_labelWidth[LAST_VEHICLE] = {};
	if ( s_labelScreen != Environment.screenWidth )
	{
		s_labelScreen = Environment.screenWidth;
		for ( auto& id : s_labelHeader ) id = 0;
	}
	auto labelFor = [&]( int i ) -> const char*
	{
		// Short names come from the text table so a translation can change them; the small strike wears the airstrike name.
		const long id = i <= IDS_SUPPORT_NAME_SALVAGE - IDS_SUPPORT_NAME_AIRSTRIKE ? IDS_SUPPORT_NAME_AIRSTRIKE + ( strikes.on && i == 1 ? 0 : i ) : 0;
		if ( id != s_labelHeader[i] )
		{
			s_label[i][0] = 0;
			if ( id ) cLoadString( id, s_label[i], sizeof( s_label[i] ) );
			s_labelWidth[i] =static_cast<long>( vehicleFont.width( s_label[i] ) );
			s_labelHeader[i] = id;
		}
		return s_label[i];
	};
	const long fontH = static_cast<long>( vehicleFont.height() );
	for ( int i = 0; i < LAST_VEHICLE && !page2Showing; i++ )
	{
		if ( !strikes.shows( i ) )
			continue;
		vehicleButtons[i].render();

		// MC2_HUD_READABILITY_V1 (default OFF): the stock disabled-label gray
		// (0xff7f7f7f) is near-invisible against the dark vehicle-tab panel at
		// 4K. Gate-on brightens ONLY the disabled color; enabled/pressed stay
		// stock. Gate-off is byte-identical (same literal as before).
		static int s_hudReadability = -1;
		if ( s_hudReadability < 0 )
		{
			s_hudReadability = mc2::gate::get<"MC2_HUD_READABILITY_V1">();
		}
		const long disabledColor = s_hudReadability ? 0xffb8c2cc : 0xff7f7f7f;
		long color = vehicleButtons[i].isEnabled() ?  0xff005392 : disabledColor;

		if ( vehicleButtons[i].state & ControlButton::PRESSED )
		{
			ControlButton::makeUVs( vehicleButtons[i].location, ControlButton::ENABLED, *vehicleButtons[i].data );	
			cost = vehicleCosts[i];
			GUI_RECT rect = { static_cast<long>(vehicleButtons[i].location[0].x), static_cast<long>(vehicleButtons[i].location[0].y),
				static_cast<long>(vehicleButtons[i].location[2].x), static_cast<long>(vehicleButtons[i].location[2].y) };
			vehicleButtons[i].render();
			drawEmptyRect( rect, 0xffffffff, 0xffffffff );
			color = 0xffffffff;
		}

		if ( vehicleCosts[i] )
		{
			// need to draw cost under the button
			long left = float2long(vehicleButtons[i].location[0].x);
			long top = float2long(vehicleButtons[i].location[2].y + textSkip());
			long right = float2long(vehicleButtons[i].location[2].x);
			long bottom = float2long(vehicleButtons[i].location[2].y + 30 + textSkip());
			const char* label = labelFor( i );
			const long nameW = ( right - left ) * 3 / 2;	// the picture columns are about 1.5 pictures apart
			if ( label[0] && mc2gui::supportNameReadable( static_cast<int>( nameW ), static_cast<int>( s_labelWidth[i] ), static_cast<int>( fontH ) ) )
			{
				// The name hugs the picture and the price follows it, so the price stays clear of the next row's pictures.
				const long skip = float2long( textSkip() );
				vehicleFont.render( label, left - ( nameW - ( right - left ) ) / 2, top - skip, nameW, fontH + 2, color, 0, 2 );
				top += fontH - skip;
				bottom += fontH - skip;
			}

			// PERF-03.4: format the cost label only when the number changes (draw below is per frame).
			static mc2gui::CostTextCache<64> s_costText;
			char* costText = s_costText.get( static_cast<size_t>(i), vehicleCosts[i], buffer, [&]( char* dst ) {
				mc2::fmt::to_buf_n(dst, mc2gui::CostTextCache<64>::kTextCap, "{:d}", mc2::fmt::as_i32(vehicleCosts[i]));
			} );
			if ( strikes.on )
				std::snprintf( costText = buffer, sizeof(buffer), "%s %ld", strikes.label( i ), strikes.left[i] );
			// The price gets the same wider box as the name: a five-digit price in the picture's own width was shrunk to fit.
			const long boxW = std::max( right - left, nameW );
			vehicleFont.render( costText, left - ( boxW - ( right - left ) ) / 2, top, boxW, bottom - top, color, 0, 2 );
		}
	}

	if ( strikes.on )
		return;   // the counts under the buttons replace the RP readout

	long left = RPLEFT;
	long top = RPTOP;

	// draw in RP
	char originalStr[256];

	cLoadString( IDS_RP, originalStr, 256 );
	const long points = mc2::render_view::hud().resourcePoints;
	const auto drawRp = [&] {
		// The tactical map and support tab share the same panel interior.
		const auto& panel = rectInfos[0].rect;
		const long right = panel.right - 8;	// clear of the frame, six digits included
		// Measuring a text resets the text colour to invisible, so the colour is set in the paint step, after the last measurement.
		mc2gui::drawPointsLine( originalStr, points, left, panel.left + 2, right,
			[&]( const char* text ) { return static_cast<long>( vehicleFont.width( text ) ); },
			[&]( const char* text, long x0 ) {
				gos_TextSetAttributes( vehicleFont.getTempHandle(), 0xff5c96c2,
					vehicleFont.getSize(), false, true, false, false );
				gos_TextSetPosition( x0, top );
				gos_TextSetRegion( x0, top, right, panel.bottom );
				gos_TextDrawSingleLine( text );
			} );
	};

	//We are there.  Start flashing.
	/// TUTORIAL!!!
	if (rpNumFlashes)
	{
		rpFlashTime += mc2::render_view::clock().dt;
		if ( rpFlashTime > .5f )
		{
			rpFlashTime = 0.0f;
			rpNumFlashes--;
		}
		else if ( rpFlashTime > .25f )
		{
			drawRp();
		}
	}
	else
	{
		drawRp();
	}

	// RP <-> C-Bills exchange (MC2X / MCO campaigns only): two small buttons under the RP readout.
	if ( LogisticsData::instance->economyProfile().rpExchange && !MPlayer )
	{
		struct { const char* label; int slot; } btns[2] = { { "TO CBILLS", 0 }, { "BUY RP", 1 } };
		for ( const auto& b : btns )
		{
			const GUI_RECT r = rpExchangeRect( b.slot );
			drawRect( r, 0xff001a2e );
			drawEmptyRect( r, 0xff005392, 0xff005392 );
			vehicleFont.render( b.label, r.left, r.top + 2, r.right - r.left, r.bottom - r.top, 0xff5c96c2, 0, 1 );
		}
		mc2::fmt::to_buf( buffer, "{:d} CB", mc2::fmt::as_i32( LogisticsData::instance->rpLedger.effective( LogisticsData::instance->getCBills() ) ) );   // the sale/buy shows now, it lands on a win
		vehicleFont.render( buffer, left, top + 36, 0, 0, 0xff5c96c2, 0, 0 );
	}
}

GUI_RECT ControlGui::rpExchangeRect( int slot )
{
	const long w = 64, h = 16;
	const long left = RPLEFT + slot * ( w + 4 ), top = RPTOP + 16;
	return GUI_RECT{ left, top, left + w, top + h };
}

void ControlGui::handleVehicleClick( int ID )
{
	if (mc2::net::active()) return;
	if ( getButton( ID )->state & ControlButton::HIDDEN )
		return;

	if ( getButton( ID )->state & ControlButton::DISABLED ) // ignore disabled button
	{	
		// need to play sound here
		soundSystem->playDigitalSample(INVALID_GUI);
		return;
	}

	if ( ID != STOP_VEHICLE && ( getButton( ID )->state & ControlButton::PRESSED ) )
		return;   // a purchase already waits on this button: a second click would charge twice and the record holds one price

	if ((ID == STOP_VEHICLE) && paintingMyVtol)
	{
		//You cannot stop it once the VTOL is in flight, no matter what the button looks like.
		soundSystem->playDigitalSample(INVALID_GUI);
		return;
	}
	
	int oldID = -1;
	for ( int i = 0; i < LAST_VEHICLE; i++ )
	{
		if ( vehicleButtons[i].ID != ID )
			vehicleButtons[i].disable( 1 );
		else 
		{
			vehicleButtons[i].press( 1 );
			if ( ID != STOP_VEHICLE )
			{
				auto& strikes = LogisticsData::instance->strikes;
				int cost = strikes.on ? 0 : vehicleCosts[i];
				mc2::replay::unrecorded("vehicle");
				if ( strikes.on )
					--strikes.left[i];
				LogisticsData::instance->decrementResourcePoints( cost );
				mc2::charge( paid, cost, strikes.on ? i : -1 );
				if (MPlayer) {
					glm::vec3 pos;
					MPlayer->sendReinforcement(-cost, 0, "noname", MPlayer->commanderID, pos, 6);
				}

			}
		}


	}

	soundSystem->playDigitalSample( LOG_SELECT );


	switch ( ID )
	{
		case LARGE_AIRSTRIKE:
		case SENSOR_PROBE:
			addingArtillery = true;
			getButton( INFO_COMMAND )->press( 0 );
			break;

		case REPAIR_VEHICLE:
		case PEGASUS_SCOUT:
		case MINELAYER:
		case GUARD_TOWER:
			( ID == GUARD_TOWER && LogisticsData::instance->strikes.on ? addingArtillery : addingVehicle ) = true;
			getButton( INFO_COMMAND )->press( 0 );
			break;
		case RECOVERY_TEAM:
			addingSalvage = true;
			getButton( INFO_COMMAND )->press( 0 );
			break;
		case STOP_VEHICLE:
		{
			addingArtillery = addingVehicle = addingSalvage = false;
			if ( paid.strikeButton >= 0 )
				oldID = vehicleButtons[paid.strikeButton].ID;
			for ( int i = 0; i <= LAST_VEHICLE - 2; i++ )
			{
				if ( LogisticsData::instance->strikes.affords( i, vehicleCosts[i], LogisticsData::instance->getResourcePoints() )
					|| ( LogisticsData::instance->strikes.on && vehicleButtons[i].ID == oldID ) )
				{
					vehicleButtons[i].disable( 0 );
					vehicleButtons[i].press( 0 );
				}
			}

			
			// The refund is what the record says was paid, never what the buttons look like.
			const mc2::PendingSupport refund = mc2::takeRefund( paid );
			if ( refund.strikeButton >= 0 || refund.points > 0 )
			{
				const int cost = static_cast<int>( refund.points );
				if ( refund.strikeButton >= 0 )
					++LogisticsData::instance->strikes.left[refund.strikeButton];
				mc2::replay::unrecorded("vehicle");
				LogisticsData::instance->addResourcePoints( cost );

				if ( MPlayer )
				{
					MPlayer->playerInfo[MPlayer->commanderID].resourcePoints += cost;
					MPlayer->playerInfo[MPlayer->commanderID].resourcePointsGained += cost;

					if (!MPlayer->isHost())
					{
						MPlayer->sendPlayerUpdate( nullptr, 5, MPlayer->commanderID );
					}

				}
			}
			
			mc2::callin::placed( page2Selected );

			idToUnPress = ID;

			break;
		}
		default:
		//	gosASSERT( 0 );
			break;
	}
}

void ControlGui::unPressAllVehicleButtons()
{
	if (mc2::tick::defer(mc2::tick::Queue::MoverUi, [this] { unPressAllVehicleButtons(); }))
		return;
	for ( int i = LARGE_AIRSTRIKE; i < MAX_VEHICLE; i++ )
	{
		getButton( i )->press( 0 );
	}

	addingArtillery = 0;
	addingVehicle = 0;
	addingSalvage = 0;
	mc2::callin::placed( page2Selected );   // placed (its cost stays spent)
	mc2::dispatched( paid );
}

mc2::PendingSupport ControlGui::pendingSupport( bool craftInFlight )
{
	if ( !LogisticsData::instance )
		return {};
	// The adding flags stay set while the craft flies (the departure clears them): a flying craft is bought and placed, nothing to give back.
	return mc2::pendingSupport( paid, addingArtillery || addingVehicle || addingSalvage, craftInFlight );
}

void ControlGui::disableAllVehicleButtons()
{
	for ( int i = LARGE_AIRSTRIKE; i < MAX_VEHICLE - 1; i++ )
	{
		getButton( i )->disable( 1 );
	}

//	addingArtillery = 0;
//	addingVehicle = 0;

}

const char* ControlGui::getVehicleName( int32_t& ID)
{
	if ( page2Selected >= 0 && page2Selected < static_cast<int>( supportPage2.size() ) )
	{
		ID = supportPage2[page2Selected].objectNumber;
		return supportPage2[page2Selected].pilot;
	}
	for ( int i = GUARD_TOWER; i <= RECOVERY_TEAM; i++ )
	{
		if ( getButton( i )->state & ControlButton::PRESSED )
		{
			if ( i == GUARD_TOWER)
			{
				ID = vehicleIDs[4];
				return vehiclePilots[4];
			}
			ID = vehicleIDs[i - REPAIR_VEHICLE];
			return vehiclePilots[i - REPAIR_VEHICLE];
		}
	}

//	char s[1024];
//	sprintf(s, "getvehiclename: ID = %d", ID);
//	PAUSE((s));
	return nullptr;
}

const char* ControlGui::getVehicleNameFromID (long ID) {

	for (long i = 0; i < 5; i++)
		if (vehicleIDs[i] == ID)
			return(vehiclePilots[i]);
	if ( const auto* e = page2Entry( ID ) )
		return e->pilot;
	return(nullptr);
}

bool ControlGui::getMines()
{
	if ( getButton( LAYMINES )->state & ControlButton::PRESSED )
		return 1;

	return 0;
}
		
bool ControlGui::getSalvage()
{
	if ( getButton( SALVAGE )->state & ControlButton::PRESSED )
		return 1;

	return 0;
}
bool ControlGui::getRepair()
{
	if ( getButton( REPAIR )->state & ControlButton::PRESSED )
		return 1;

	return 0;
}

bool ControlGui::getGuardTower()
{
	if ( getButton( GUARDTOWER )->state & ControlButton::PRESSED )
		return 1;

	return 0;
}


void ControlGui::renderHelpText()
{
	if ( helpTextID && !mc2::render_view::hud().ended )   // at mission end the cursor help ("click terrain to move") goes away
	{
		char buffer[1024];
		// EQUIP-ADD-UI-NAME-1 (S3): ADD-filled component help ids have no
		// string-table entry; resolve from the def. Miss -> stock path.
		const char* addHelpText = equipmentAddUiTextForStringId( helpTextID );
		if ( addHelpText )
		{
			strncpy( buffer, addHelpText, 1023 );
			buffer[1023] = 0;
		}
		else if ( helpTextID == IDS_NO_PILOT_AVAILABLE && !gos_ResourceStringLength( gosResourceHandle, helpTextID ) )
		{
			// Mod string tables may lack the new id: fall back to the English literal.
			strncpy( buffer, "No pilot available", 1023 );
			buffer[1023] = 0;
		}
		else
			cLoadString( helpTextID, buffer, 1024 );

        // Use the bounded overload: the unbounded helper resets the text region and disables wrapping.
        long right = static_cast<long>(Environment.screenWidth) - 8;
        for (int i = 0; i < LAST_COMMAND; ++i)
            if (buttons[i].location[0].x > HELPAREA_LEFT)
                right = (std::min)(right, static_cast<long>(buttons[i].location[0].x) - 8);
        const long width = (std::max)(1L, right - HELPAREA_LEFT);
        const long height = helpFont.height(buffer, width);
        const long top = (std::max)(0L, HELPAREA_BOTTOM - height);
        drawShadowText(0xffffffff, 0xff000000, helpFont.getTempHandle(),
            HELPAREA_LEFT, top, right, HELPAREA_BOTTOM, true, buffer, false, helpFont.getSize(), -1, 1);
        if (helpTextHeaderID) {
            cLoadString(helpTextHeaderID, buffer, 1024);
            const long headerHeight = helpFont.height(buffer, width);
            drawShadowText(0xffffffff, 0xff000000, helpFont.getTempHandle(),
                HELPAREA_LEFT, (std::max)(0L, top - headerHeight), right, top, true, buffer, true, helpFont.getSize(), -1, 1);
        }
	}
}

// Stock-style hover name box next to the cursor for the object the click would hit.
void ControlGui::renderHoverTip()
{
	// The text follows the player's UiScale step like the bottom HUD (1.0 at the shipped step).
	const float hudBase = gos_GetHudScale();
	const float k = hudBase > 0.0f ? gos_GetHudScaleEffective() / hudBase : 1.0f;
	if ( !g_hoverTipNameID )
		return;
	// The string and its measure change only with the hovered object, the screen size or the UiScale step, not every frame.
	static char buffer[256];
	static DWORD width = 0, height = 0;
	static long cachedID = 0, cachedScreenW = 0;
	static float cachedK = 0.0f;
	if ( cachedID != g_hoverTipNameID || cachedScreenW != Environment.screenWidth || cachedK != k )
	{
		cLoadString( g_hoverTipNameID, buffer, sizeof(buffer) );
		// Measure the text as it is drawn (size * k): glyph sizes do not follow k linearly.
		gos_TextSetAttributes( helpFont.getTempHandle(), 0, helpFont.getSize() * k, false, true, false, false );
		gos_TextStringLength( &width, &height, buffer );
		cachedID = g_hoverTipNameID;
		cachedScreenW = Environment.screenWidth;
		cachedK = k;
	}
	if ( !buffer[0] )
		return;
	const long pad = static_cast<long>( 3.0f * k + 0.5f );
	const long boxW = static_cast<long>( width ), boxH = static_cast<long>( height );
	const auto box = mc2::hoverNameBox(g_hoverTipX, g_hoverTipY, boxW + 2 * pad, boxH + 2 * pad,
	                                  Environment.screenWidth, Environment.screenHeight);
	// Cursor coordinates are drawable pixels. Transforming each HUD draw by
	// its own centroid can split the frame across the HUD scale boundary.
	const bool previousScaleExempt = gos_GetHudScaleExempt();
	const int previousCanvasMode = gos_GetHudCanvasExemptMode();
	gos_SetHudScaleExempt( true );
	gos_SetHudCanvasExemptMode( 1 );
	drawRect( {box.left, box.top, box.right, box.bottom}, 0xc0000000 );
	for ( const auto& edge : mc2::hoverNameFrame(box) )
		drawRect( {edge.left, edge.top, edge.right, edge.bottom}, 0xffa0a0a0 );
	gos_TextSetRegion( box.left, box.top, box.right, box.bottom );
	drawShadowText( 0xffffffff, 0xff000000, helpFont.getTempHandle(),
		box.left + pad, box.top + pad, true, buffer, false, helpFont.getSize() * k );
	gos_SetHudCanvasExemptMode( previousCanvasMode );
	gos_SetHudScaleExempt( previousScaleExempt );
}

void ControlGui::renderInfoTab()
{
	if ( getButton( INFO_TAB )->state & ControlButton::PRESSED )
	{
		infoWnd->render();


	}
}

bool ControlGui::isSelectingInfoObject()
{
	if ( getButton( INFO_COMMAND )->state & ControlButton::PRESSED )
		return true;

	return false;
}

void ControlGui::setInfoWndMover( Mover* pMover )
{
	infoWnd->setUnit( pMover );
	if ( isSelectingInfoObject() )
	{
		handleClick( INFO_TAB ); // fake click
		// unpress the info button
		gosEnum_KeyIndex key;
		bool bC, bA, bS;
		MissionInterfaceManager::instance()->getHotKey( std::to_underlying(INFO_COMMAND_INDEX), key, bS, bC, bA );
		if ( gos_GetKeyStatus( key )!= KEY_HELD )
			getButton( INFO_COMMAND )->press( 0 );
	}
}


void ControlGui::setVehicleCommand( bool bSet )
{
	if (mc2::net::active()) return;
	if ( (getButton( REPAIR )->isEnabled()) )
		getButton( REPAIR )->press( bSet );
	else if ( (getButton( SALVAGE )->isEnabled()) )
		getButton( SALVAGE )->press( bSet );
	else if ( (getButton( LAYMINES )->isEnabled()) )
		getButton( LAYMINES )->press( bSet );
	else 
	{
		Team* pTeam = Team::home;
		if ( pTeam )
		{
			for ( int i = 0; i < pTeam->getRosterSize(); ++i )
			{
				Mover* pMover = static_cast<Mover*>(pTeam->getMover( i ));
				if ( pMover && pMover->isSelected() && pMover->isGuardTower() && commanderIsHome(pMover->getCommander()) )
				{
					if ( pMover->suppressionFire != bSet )
						mc2::replay::unrecorded("vehicle");
					pMover->suppressionFire = bSet;

					if (!bSet && MPlayer && !MPlayer->isServer())
					{
						//We send a TAC_ORDER_WAIT which will clear the suppression fire message.
						// Otherwise, this is handled when we doGuardTower if pressed.
						TacticalOrder tacOrder;
						tacOrder.init(ORDER_ORIGIN_PLAYER, TACTICAL_ORDER_WAIT);

						MPlayer->sendPlayerOrder(&tacOrder, false, 1, &pMover);
					}
				}
			}
		}
	}
}
bool ControlGui::getVehicleCommand( )
{
	if (	(getButton( REPAIR )->state & ControlButton::PRESSED)
		||	(getButton( SALVAGE )->state & ControlButton::PRESSED)
		||	(getButton( LAYMINES )->state & ControlButton::PRESSED)
		||  (getButton( GUARDTOWER )->state & ControlButton::PRESSED))
			return true;

	return false;
}


// ---- Second support page: the MC2X call-in units (mech / tank / APC / VTOL) -----------------------------------------
// data\art\supportpage2.fit ([SupportPage2] Count, [Entry<N>] Label / Pilot / Cost / ObjectNumber / HelpCaption /
// HelpDesc) ships with the MC2X compat base. No file, no extra tab: stock and MCO campaigns keep the single page.
void ControlGui::loadSupportPage2()
{
	supportPage2.clear();
	page2Active = false;
	page2Selected = -1;
	if ( !mc2::gate::isNonEmpty<"MC2_ACTIVE_MOD">() || MPlayer || mc2::net::active() || !PlayerFrontEnd::isMc2xCampaign() )
		return;
	char path[256];
	strcpy( path, artPath );
	strcat( path, "supportpage2.fit" );
	if ( !fileExists( path ) )
		return;
	FitIniFile file;
	long count = 0;
	if ( NO_ERR != file.open( path ) || NO_ERR != file.seekBlock( "SupportPage2" ) || NO_ERR != file.readIdLong( "Count", count ) )
		return;
	for ( long i = 0; i < count && i < 16; ++i )
	{
		char block[32];
		mc2::fmt::to_buf( block, "Entry{:d}", mc2::fmt::as_i32( i ) );
		SupportPage2Entry e{};
		if ( NO_ERR != file.seekBlock( block ) || NO_ERR != file.readIdString( "Label", e.label, sizeof( e.label ) - 1 )
			|| NO_ERR != file.readIdString( "Pilot", e.pilot, sizeof( e.pilot ) - 1 ) || NO_ERR != file.readIdLong( "Cost", e.cost )
			|| NO_ERR != file.readIdLong( "ObjectNumber", e.objectNumber ) )
			continue;
		file.readIdLong( "HelpCaption", e.helpCaption );
		file.readIdLong( "HelpDesc", e.helpDesc );
		supportPage2.push_back( e );
	}
	if ( supportPage2.empty() )
		return;
	ControlButton* const tabs[] = { getButton( TACMAP_TAB ), getButton( VEHICLE_TAB ), getButton( INFO_TAB ) };
	for ( auto* tab : tabs )
		if ( !tab )
			return;		// a layout without the tabs has nothing to narrow
	const float origin = tabs[0]->location[0].x;
	for ( auto* tab : tabs )
		for ( auto& vertex : tab->location )
			vertex.x = origin + (vertex.x - origin) * 0.75f;
}

bool ControlGui::showSupportPage( int page )
{
	if ( page == 2 && supportPage2.empty() )
		return false;
	if ( !getButton( VEHICLE_TAB ) )
		return false;		// a layout without the support tab has no page to show
	if ( hudTabsGateOn() && hudTabRegistry.indexOfButton( VEHICLE_TAB ) >= 0 )
		setActiveHudTab( hudTabRegistry.indexOfButton( VEHICLE_TAB ), "support-page" );
	else
	{
		for ( int i = TACMAP_TAB; i < TACMAP_TAB + 3; ++i )
			if ( ControlButton* tab = getButton( i ) )
				tab->press( false );
		getButton( VEHICLE_TAB )->press( true );
	}
	page2Active = page == 2;
	LogisticsData::instance->rpJustAdded = 0;
	return true;
}

const ControlGui::SupportPage2Entry* ControlGui::page2Entry( long objectNumber ) const
{
	for ( const auto& e : supportPage2 )
		if ( e.objectNumber == objectNumber )
			return &e;
	return nullptr;
}

// The extra tab sits right after the info tab in the tab strip, one stock tab step along.
GUI_RECT ControlGui::page2TabRect()
{
	const ControlButton* info = getButton( INFO_TAB );
	const ControlButton* support = getButton( VEHICLE_TAB );
	const float step = info->location[0].x - support->location[0].x;
	const long left = float2long( info->location[0].x + step );
	return GUI_RECT{ left, float2long( info->location[0].y ), left + float2long( info->location[2].x - info->location[0].x ), float2long( info->location[2].y ) };
}

// Use the full grid width so each label and price fit on the same line.
GUI_RECT ControlGui::page2CellRect( int i )
{
	const ControlButton& first = vehicleButtons[0];
	const float s = ( first.location[2].x - first.location[0].x ) / 40.f;
	const long w = float2long( 190.f * s ), h = float2long( 18.f * s ), gap = float2long( 1.f * s );
	const long left = float2long( first.location[0].x );
	const long top = float2long( first.location[0].y ) + i * ( h + gap );
	return GUI_RECT{ left, top, left + w, top + h };
}

void ControlGui::updateSupportPage2( int mouseX, int mouseY )
{
	if ( supportPage2.empty() || !userInput )
		return;
	auto inside = []( const GUI_RECT& r, int x, int y ) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
	const bool released = userInput->leftMouseReleased() && !userInput->isLeftDrag() && !userInput->wasLeftDrag();

	// The tab: show the support tab's panel with page 2 on it.
	if ( inside( page2TabRect(), mouseX, mouseY ) )
	{
		helpTextHeaderID = 0;
		helpTextID = 0;
		if ( released && !page2Active )
		{
			showSupportPage( 2 );
			soundSystem->playDigitalSample( LOG_SELECT );
		}
		return;
	}

	const bool tabOn = hudTabsGateOn() && hudTabRegistry.activeTab()
		? hudTabRegistry.activeTab()->buttonCommand == VEHICLE_TAB : ( getButton( VEHICLE_TAB )->state & ControlButton::PRESSED ) != 0;
	if ( !tabOn )
		page2Active = false;   // another tab took over
	if ( !tabOn || MPlayer || mc2::net::active() )
		return;

	long maxUnits = MAX_ICONS;
	const bool busy = addingArtillery || addingVehicle || addingSalvage || paintingMyVtol;
	const int count = static_cast<int>( supportPage2.size() );
	const int split = mc2::callin::firstPageEnd( count );
	const int first = page2Active ? split : 0;
	const int cancel = page2Active ? count : split;
	for ( int i = first; i <= cancel; ++i )
	{
		if ( !inside( page2CellRect( i - first ), mouseX, mouseY ) )
			continue;
		const bool isCancel = i == cancel;
		const bool ok = isCancel ? page2Selected >= 0
			: supportPage2[i].enabled && !busy && supportPage2[i].cost <= LogisticsData::instance->getResourcePoints() && forceGroupBar.getIconCount() < maxUnits;
		if ( !isCancel )
		{
			helpTextHeaderID = supportPage2[i].helpCaption;
			helpTextID = supportPage2[i].helpDesc;
		}
		if ( !released )
			break;
		if ( !ok )
			soundSystem->playDigitalSample( INVALID_GUI );
		else if ( isCancel )
			handleVehicleClick( STOP_VEHICLE );
		else
		{
			mc2::replay::unrecorded("vehicle");
			LogisticsData::instance->decrementResourcePoints( supportPage2[i].cost );
			mc2::callin::select( page2Selected, i );
				mc2::charge( paid, static_cast<long>( supportPage2[i].cost ), -1 );
			addingVehicle = true;   // the same placement flow as the stock vehicle supports
			getButton( INFO_COMMAND )->press( 0 );
			soundSystem->playDigitalSample( LOG_SELECT );
		}
		break;
	}
}

void ControlGui::renderSupportPage2()
{
	if ( supportPage2.empty() )
		return;
	char buffer[64];
	auto cell = [&]( const GUI_RECT& r, std::string_view title, std::string_view sub, unsigned long ink, unsigned long border )
	{
		drawRect( r, 0xff001a2e );
		drawEmptyRect( r, border, border );
		// One centred line: the panel is too narrow for a name and a full price; the exact price is in the hover text.
		const long y = r.top + ( r.bottom - r.top - 16 ) / 2;
		char line[64];
		if ( !sub.empty() )
			mc2::fmt::to_buf( line, "{} {}", title, sub );
		else
			mc2::fmt::to_buf( line, "{}", title );
		vehicleFont.render( line, r.left, y, r.right - r.left, 16, ink, 0, 1 );
	};
	const bool showing = (getButton( VEHICLE_TAB )->state & ControlButton::PRESSED) != 0;
	ControlButton secondTab = *getButton( VEHICLE_TAB );
	secondTab.move( static_cast<float>(page2TabRect().left) - secondTab.location[0].x, 0.f );
	secondTab.press( showing && page2Active );
	secondTab.render();
	if ( !showing )
		return;
	if ( page2Active )
	{
		ControlButton firstTab = *getButton( VEHICLE_TAB );
		firstTab.press( false );
		firstTab.render();
	}
	const long rp = LogisticsData::instance->getResourcePoints();
	const int count = static_cast<int>( supportPage2.size() );
	const int split = mc2::callin::firstPageEnd( count );
	const int first = page2Active ? split : 0;
	const int cancel = page2Active ? count : split;
	const bool busy = addingArtillery || addingVehicle || addingSalvage || paintingMyVtol;
	for ( int i = first; i < cancel; ++i )
	{
		const auto& e = supportPage2[i];
		if ( e.cost >= 1000 && e.cost % 1000 == 0 )
			mc2::fmt::to_buf( buffer, "{:d}K", mc2::fmt::as_i32( e.cost / 1000 ) );
		else
			mc2::fmt::to_buf( buffer, "{:d}", mc2::fmt::as_i32( e.cost ) );
		const bool picked = page2Selected == i;
		const bool on = picked || ( e.enabled && !busy && e.cost <= rp && forceGroupBar.getIconCount() < MAX_ICONS );
		cell( page2CellRect( i - first ), e.label, buffer, picked ? 0xffffffff : on ? 0xff5c96c2 : 0xff7f7f7f, picked ? 0xffffffff : 0xff005392 );
	}
	cell( page2CellRect( cancel - first ), "CANCEL", {}, page2Selected >= 0 ? 0xff5c96c2 : 0xff7f7f7f, 0xff005392 );
}
