// MechBayScreen: the weight meter, the per-frame update and the message handler.
// Declared in the class headers; shared names in mechbayscreen_internal.h.
#include "mechbayscreen_internal.h"
#include "mc2fmt.h"
#include "campaign_shell.h"
#include "../gui/PlayerChrome.h"
#include <algorithm>
#include <filesystem>
#include <format>
#include <system_error>
#include "dropweight_rules.h"
#include "rules_switch.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "campaign_mods.h"
#include "paths.h"
#include "Platform/FileSystem.hpp"
#include "logistics_battle_value.h"
#include "Gates/gate.h"


void MechBayScreen::drawWeightMeter(long xOffset, long yOffset)
{
	const float current = LogisticsData::instance->getCurrentDropWeight();
	const float limit = LogisticsData::instance->getMaxDropWeight();
	const auto bars = [limit](float weight) {
		return limit > 0.f ? static_cast<int>(20.f * std::clamp(weight / limit, 0.f, 1.f) + .5f) : 20;
	};
	const int numberOfBars = bars(current);
	int firstNewBar = numberOfBars;
	int previousBars = numberOfBars;
	long addColor = 0;
	long removeColor = 0;
	if ( addWeightAnim.isAnimating() && !addWeightAnim.isDone() )
	{
		addColor = addWeightAnim.getColor();
		firstNewBar = bars(current - addWeightAmount);
	}
	if ( removeWeightAnim.isAnimating() && !removeWeightAnim.isDone() )
	{
		removeColor = removeWeightAnim.getColor();
		previousBars = bars(current + removeWeightAmount);
	}

	gos_VERTEX v[3];
	for (auto & i : v)
	{
		i.u = 0.f;
		i.v = 0.f;
		i.rhw = .5;
		i.z = 0.f;
		i.argb = 0;
		i.frgb = 0;
		i.x = weightCenterX + xOffset;
		i.y = weightCenterY + yOffset;
	}

	// DEFS-METER-BRIDGE-1: raw gos_DrawTriangles is buried under the ImGui defs
	// page; when the caller has the GUI bridge active, draw the radial gauge
	// wedges on the ImGui layer at display scale instead.
	float bSx = 1.f, bSy = 1.f, bOx = 0.f, bOy = 0.f;
	const bool bBridged = aObject::getGuiBridgeTransform( bSx, bSy, bOx, bOy );
	 
	float curArc = 180.f;
	float curX = weightRadiusX * cos( DEGREES_TO_RADS * curArc );
	float curY = weightRadiusY * sin( DEGREES_TO_RADS * curArc );
	for (int i= 0; i < previousBars; i++ )
	{

		v[1].x = curX + weightCenterX + xOffset;
		v[1].y = curY + weightCenterY + yOffset;

		curArc += 9.f;
		curX = weightRadiusX * cos( DEGREES_TO_RADS * curArc );
		curY = weightRadiusY * sin( DEGREES_TO_RADS * curArc );

		v[2].x = curX + weightCenterX + xOffset;
		v[2].y = curY + weightCenterY + yOffset;

		if ( i >= numberOfBars )
			v[0].argb = v[1].argb = v[2].argb = removeColor;
		else if ( i >= firstNewBar )
			v[0].argb = v[1].argb = v[2].argb = addColor;
		else
			v[0].argb = v[1].argb = v[2].argb = interpolateColor( weightStartColor, weightEndColor, i * .05 );

		if ( bBridged )
			GuiRuntime::DrawUiTriangleVerts(
				v[0].x * bSx + bOx, v[0].y * bSy + bOy,
				v[1].x * bSx + bOx, v[1].y * bSy + bOy,
				v[2].x * bSx + bOx, v[2].y * bSy + bOy,
				v[0].argb );
		else
			gos_DrawTriangles( v, 3 );


	}


	dropWeightMeter.render(xOffset, yOffset);
	if ( !difficultyText.text.empty() )
		difficultyText.render( xOffset, yOffset );
}

// WHAT: the lance-vs-mission line in the bay. WHY: the player sees what a lance of this strength faces before launching; stock campaign missions only.
void MechBayScreen::updateDifficulty()
{
	// Tier names are developer-only (owner 12-18): empty text hides the line and its hover help.
	const std::string text = mc2::gate::get<"MC2_DEV_SHELL">() ? mc2bv::lanceDifficultyLine() : std::string();
	if ( text != difficultyText.text ) difficultyText.setText( text );
}

void MechBayScreen::update()
{
	if ( noticeOpen )
	{
		LogisticsOneButtonDialog::instance()->update();
		if ( LogisticsOneButtonDialog::instance()->isDone() )
			noticeOpen = false;
		return;
	}
	if ( styleReloadPending )
		reloadStyle();
	const int keyHalf = layoutKeyActivation( !rulesOpen && !pDragMech );
	const bool clickedSwitch = !rulesOpen && !pDragMech && userInput->isLeftClick() &&
		mc2::chrome::layout.contains( static_cast<float>( userInput->getMouseX() ), static_cast<float>( userInput->getMouseY() ) );
	if ( clickedSwitch || keyHalf >= 0 )
	{
		const bool wantRedesigned = keyHalf >= 0 ? keyHalf == 0 : static_cast<float>( userInput->getMouseX() ) < mc2::chrome::half( 1 ).x;
		if ( wantRedesigned == classicStyle )
		{
			const auto previous = prefs.render;
			prefs.render.mechBayExperimental = wantRedesigned;
			if ( !prefs.save() )
				prefs.render = previous;
			auto options = mc2::options::current();
			options.mechBayExperimental = wantRedesigned;
			mc2::options::publish( options );
			styleReloadPending = true;
			return;
		}
	}
	updateDifficulty();
	if ( rulesOpen )
	{
		GameRulesDialog* dlg = GameRulesDialog::instance();
		dlg->update();
		if ( dlg->isDone() )
		{
			rulesOpen = false;
			if ( dlg->getStatus() == LogisticsScreen::YES )
			{
				const mc2::rules::GameRules before = LogisticsData::instance->rules();
				LogisticsData::instance->setRules( dlg->rules() );	// saved with the campaign; published at the next mission start
				// A changed MODS row changes the mounted weapon and gamesys data: the campaign goes through a scratch save and the main
				// menu reloads it under the new layers, removing what no longer fits (rules_switch.h). The AI and the other built-in rows need none;
				// Purchase All decides what the catalog and the shop hold, and the reload is what republishes it.
				if ( mc2::mods::layerSelectionDiffers( before.mods, dlg->rules().mods )
					|| mc2::mods::selected( before.mods, "@purchase-all" ) != mc2::mods::selected( dlg->rules().mods, "@purchase-all" ) )
				{
					FullPathFileName path;
					// Never a name a player save could hold: the main menu deletes this path after the reload.
					bool freeName = false;
					for ( int n = 0; n < 1000 && !freeName; ++n )
					{
						path.init( savePath, std::format( "rules-switch-{}", n ).c_str(), ".fit", true );
						std::error_code existsError;
						freeName = !std::filesystem::exists( static_cast<const char*>( path ), existsError ) && !existsError;
					}
					FitIniFile file;
					bool written = freeName && NO_ERR == file.createWithCase( path ) && LogisticsData::instance->save( file ) == 0;
					if ( written )
					{
						file.close();
						written = !file.writeFailed();   // the footer is written at close (menu_save.h): a failed close is a failed save
					}
					if ( written )
					{
						LogisticsData::instance->setRules( before );
						mc2::rules_switch::state().pendingSave = static_cast<const char*>( path );
						status = MAINMENU;
					}
					else
					{
						LogisticsData::instance->setRules( before );   // nothing was switched: keep the campaign as it was
						file.close();   // a half-written scratch save must not stay in the Load list
						if ( freeName )
							mc2::platform::RemovePath( static_cast<const char*>( path ) );
						MC2_LOG( Io, Error, "rules switch: could not write the scratch save {}; the rules are unchanged", mc2::fmt::safe( static_cast<const char*>( path ) ) );
						LogisticsOneButtonDialog::instance()->setText( "The rules could not be changed: the game could not write to the save folder." );
						LogisticsOneButtonDialog::instance()->begin();
						noticeOpen = true;
					}
				}
			}
		}
		return;
	}
	if (std::getenv("MECH_PREVIEW_CAPTURE") && !pCurMech) {
		auto group = LogisticsData::instance->getForceGroup();
		if (!group.empty()) setMech(group.front(), false);
	}
	// MC2_BOOT_TO_MECHLAB harness: once a mech is selected in the bay (e.g. via
	// MC2_SOAK_AUTO_PURCHASE), auto-click "Modify Mech" to enter the mech lab so
	// its component palette loads/renders for capture + file-resolve tracing.
	{
		static const bool s_bootMechLab = mc2::gate::get<"MC2_BOOT_TO_MECHLAB">();
		static const bool s_autoPurchase = mc2::gate::get<"MC2_SOAK_AUTO_PURCHASE">();
		static int s_mechLabDelay = 0;
		static bool s_mechLabFired = false;
		LogisticsMech* captureMech = s_autoPurchase
			? LogisticsData::instance->getMechToModify() : pCurMech;
		if ( s_bootMechLab && !s_mechLabFired && captureMech && status == RUNNING )
		{
			if ( ++s_mechLabDelay > 30 )
			{
				s_mechLabFired = true;
				status = DOWN;
				// Auto-purchase already opened an editable copy of the bought variant.
				if ( LogisticsData::instance->getMechToModify() != captureMech )
					LogisticsData::instance->setMechToModify( captureMech );
				return;
			}
		}
	}

	mechListBox.disableItemsThatCanNotGoInFG();

	if ( !pIcons[0].getMech() )
		getButton( MB_MSG_REMOVE )->disable( true );

	// update current text
	char str[64];

	// RP
	{
		const std::string money = mc2::shell::grouped( std::to_string( LogisticsData::instance->getCBills() ) ) + " ";
		mc2::fmt::to_buf(str, "{}", money.c_str());
	}
	textObjects[1].setText( str );
	setDefsElementText( "game.mcl_mb_layout.text.cbills_text", str );

	long mouseX = userInput->getMouseX();
	long mouseY = userInput->getMouseY();
	if ( userInput->isLeftClick() && dropWeightMeter.pointInside( mouseX, mouseY ) )
	{
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
	}
	
	// current drop weight
	char tmpStr[128];
	cLoadString( IDS_MB_WEIGHT, tmpStr, 63 );
	long currentDropWeight = LogisticsData::instance->getCurrentDropWeight();
	long maxDropWeight = LogisticsData::instance->getMaxDropWeight();

	sprintf( str, tmpStr, currentDropWeight, maxDropWeight );
	textObjects[6].setText( str );
	setDefsElementText( "game.mcl_mb_layout.text.team_weight_readout", str );

	// Over the drop limit: the lance is never auto-trimmed. Red readout + reason, and NEXT is blocked until the player pares it down.
	const bool overLimit = LogisticsData::instance->isOverDropLimit();
	setDefsElementTextColor( "game.mcl_mb_layout.text.team_weight_readout", overLimit ? 0xffff3030u : 0xffc8e100u );
	setDefsElementText( "game.mcl_mb_layout.text.weight_warning", overLimit
		? std::format( "Team is {} tons too heavy. Remove a 'Mech or buy tonnage with +{} T.",
			currentDropWeight - maxDropWeight, LogisticsData::instance->rules().dropWeightStep )
		: std::string() );
	const bool emptyTeam = LogisticsData::instance->getForceGroup().empty();
	const char* const emptyHint = emptyTeam ? mechBayEmptyTeamHint( LogisticsData::instance ) : nullptr;
	// An empty team only makes NEXT look off and gives its reason; the button's real rule stays the drop limit.
	getButton( MB_MSG_NEXT )->disable( overLimit );
	setDefsElementDisabled( "game.mcl_mb_layout.button.next_button", overLimit );
	setDefsElementLookDisabled( "game.mcl_mb_layout.button.next_button", emptyTeam );
	setDefsElementHelpReason( "game.mcl_mb_layout.button.next_button", emptyTeam ? std::string( emptyHint ) : std::string() );

	// +5 T and -5 T either side of the gauge (MCO's + and -). +5 T is greyed when
	// unaffordable; -5 T gives the last step back, greyed with nothing bought or while the lance would exceed the limit
	// without it. All hidden in multiplayer.
	mc2::fmt::to_buf( str, "+{:d} T", mc2::fmt::as_i32( LogisticsData::instance->rules().dropWeightStep ) );
	setDefsElementText( "game.mcl_mb_layout.button.buy_drop_weight_button", str );
	const long price = LogisticsData::instance->getDropWeightPrice();
	setDefsElementDisabled( "game.mcl_mb_layout.button.buy_drop_weight_button", LogisticsData::instance->getCBills() < price );
	setDefsElementHelpReason( "game.mcl_mb_layout.button.buy_drop_weight_button", std::format( "+{} T of team weight limit costs {} C-Bills. -{} T gives the last step back.",
		LogisticsData::instance->rules().dropWeightStep, mc2::shell::grouped( std::to_string( price ) ), LogisticsData::instance->rules().dropWeightStep ) );
	setDefsElementVisible( "game.mcl_mb_layout.button.buy_drop_weight_button", dropweight::purchaseAvailable( MPlayer != nullptr ) );
	mc2::fmt::to_buf( str, "-{:d} T", mc2::fmt::as_i32( LogisticsData::instance->rules().dropWeightStep ) );
	setDefsElementText( "game.mcl_mb_layout.button.refund_drop_weight_button", str );
	// Stays clickable while a step is bought but in use: the click explains why nothing sells (owner 12-18).
	setDefsElementDisabled( "game.mcl_mb_layout.button.refund_drop_weight_button", LogisticsData::instance->getDropWeightPurchases() <= 0 );
	setDefsElementHelpReason( "game.mcl_mb_layout.button.refund_drop_weight_button", LogisticsData::instance->getDropWeightPurchases() <= 0
		? std::string( "Nothing bought yet: no weight step to give back." ) : std::string( "Gives the last bought weight step back and returns its C-Bills." ) );
	setDefsElementVisible( "game.mcl_mb_layout.button.refund_drop_weight_button", dropweight::purchaseAvailable( MPlayer != nullptr ) );


	// update drag and drop
	// must be done before Icon's are updated, or we can get out of sync
	if ( pDragMech )
	{
		dragIcon.moveTo( userInput->getMouseX() - dragIcon.width() / 2, 
			userInput->getMouseY() - dragIcon.height() / 2 );

		bool bLeft = 0;
		bool bRight = 0;
		
		GUI_RECT testRect;
		testRect.left = mechListBox.globalX();
		testRect.right = mechListBox.globalX() + mechListBox.width();
		testRect.top = mechListBox.globalY();
		testRect.bottom = mechListBox.globalY() + mechListBox.height();


		if ( dragIcon.rectIntersect( testRect ) )
		{
			// set the focus
		}	bRight = true;

		testRect.left = pIcons[0].globalX();
		testRect.right = pIcons[ICON_COUNT - 1].globalX() + pIcons[0].width();
		testRect.top = pIcons[0].globalY();
		testRect.bottom = pIcons[ICON_COUNT-1].globalY() + pIcons[0].height();

		if ( dragIcon.rectIntersect( testRect ) )
		{
			bLeft = true;
		}
		else 
			bLeft = 0;

		if ( userInput->leftMouseReleased() || userInput->isLeftDoubleClick() )
		{
			if ( dragLeft )
			{
				if ( bLeft )
				{
					LogisticsData::instance->removeMechFromForceGroup( pDragMech, false );
					LogisticsData::instance->addMechToForceGroup( pDragMech, forceGroupCount+1 );
					forceGroupCount++;

					reinitMechs();
				}
				else
				{
					if ( 0 == LogisticsData::instance->getVariantsInInventory( pDragMech->getVariant(), 0 ) )
					{ 
						MechListBoxItem* item = new MechListBoxItem( pDragMech, 0, false );
						int index = mechListBox.AddItem( item );
						mechListBox.SelectItem( index );
					}
					LogisticsData::instance->removeMechFromForceGroup( pDragMech, true );
					forceGroupCount--;
					reinitMechs();

					removeWeightAmount = pDragMech->getMaxWeight();
					removeWeightAnim.begin();
					addWeightAnim.end();
				}
			}
			else
			{
				if ( bLeft )
				{
					reinitMechs();
					addWeightAmount = pDragMech->getMaxWeight();
					addWeightAnim.begin();
					removeWeightAnim.end();
		
				}
				else
				{
					if ( 0 == LogisticsData::instance->getVariantsInInventory( pDragMech->getVariant(), 0 ) )
					{
						MechListBoxItem* item = new MechListBoxItem( pDragMech, 0, false );
						int index = mechListBox.AddItem( item );
						mechListBox.SelectItem( index );
					}
					LogisticsData::instance->removeMechFromForceGroup( pDragMech, true );
					reinitMechs();

				}
			}
		
			pDragMech = nullptr;
		}

	}


	// update icon selection
	int newSel = -1;
	int oldSel = -1;
	int removeMech = -1;
	for ( int i = 0; i < ICON_COUNT; i++ )
	{
		pIcons[i].update();
		if ( pIcons[i].justSelected() )
			newSel = i;
		else if ( pIcons[i].isSelected() )
			oldSel = i;

		bool bInside = pIcons[i].pointInside( userInput->getMouseX(), userInput->getMouseY() );

		if ( bInside && userInput->isLeftDoubleClick() && pIcons[i].getMech() )
		{
			 removeMech = i;
		}
		else if ( userInput->isLeftDrag() 
			&& pIcons[i].pointInside( userInput->getMouseDragX(), userInput->getMouseDragY() ) )
		{
			beginDrag( pIcons[i].getMech() );
		}
	}

	if ( newSel != -1 )
	{
		if ( oldSel != -1 )
			pIcons[oldSel].select( 0 );
		mechListBox.SelectItem( -1 );
		
	}
	if ( removeMech != -1 )
	{
		 removeSelectedMech();
	}


	if ( !MPlayer || !ChatWindow::instance()->pointInside(userInput->getMouseX(), userInput->getMouseY()) )
		LogisticsScreen::update();
	
	if ( newSel == -1 && oldSel == -1 )
	{
		// disable the remove button
		getButton( MB_MSG_REMOVE )->disable(1);
	}
	else
		getButton( MB_MSG_REMOVE )->disable(0);

	
	// update list box, 
	oldSel = mechListBox.GetSelectedItem();
	mechListBox.update();
	newSel = mechListBox.GetSelectedItem( );

	// did anything change?
	if ( oldSel != newSel && newSel != -1)
	{
		unselectDeploymentTeam();
	}

	// component list box
	loadoutListBox.update();	

	addWeightAnim.update();
	removeWeightAnim.update();

	LogisticsMech* pTmp = mechListBox.getCurrentMech();
	if ( pTmp && pTmp->getForceGroup() )
		pTmp = LogisticsData::instance->getMechWithoutForceGroup( pTmp ).transform( []( auto ref ) { return &ref.get(); } ).value_or( nullptr );
	else if ( !pTmp )
	{
		pTmp = getFGSelMech();
	}

	if ( pTmp )
		setMech( pTmp, 0);

	// update buttons!
	if ( newSel == -1 || !LogisticsData::instance->canAddMechToForceGroup( mechListBox.getCurrentMech() ) )
	{
		// disable the add button
		getButton( MB_MSG_ADD )->disable(1);
	}
	else
		getButton( MB_MSG_ADD )->disable(0);
	std::string addReason;
	if ( newSel != -1 && mechListBox.getCurrentMech()
		&& !LogisticsData::instance->canAddMechToForceGroup( mechListBox.getCurrentMech() )
		&& forceGroupCount >= LogisticsData::instance->getPlaces() )
		addReason = cLoadString( IDS_DISABLED_NO_FREE_PLACE, 1024 );
	if ( addReason.empty() )
	{
		if ( newSel == -1 || !mechListBox.getCurrentMech() ) addReason = "Choose a 'Mech in the storage list first.";
		else if ( !LogisticsData::instance->canAddMechToForceGroup( mechListBox.getCurrentMech() ) ) addReason = "This 'Mech cannot join the team now.";
	}
	setDefsElementHelpReason( "game.mcl_mb_layout.button.add_mech_button", addReason );

		

	if ( MPlayer && ( !MPlayer->missionSettings.variants || !pCurMech ) )
	{
		getButton( MB_MSG_CHANGE_LOADOUT )->disable( true );
	}
	else if ( LogisticsData::instance->skipPurchasing() )
	{
		getButton( MB_MSG_CHANGE_LOADOUT )->disable( true );
		getButton( MB_MSG_BUY )->disable( true );
	}
	else 
	{
		getButton( MB_MSG_CHANGE_LOADOUT )->disable( false );
		getButton( MB_MSG_BUY )->disable( false );

		if ( !pCurMech )
			getButton( MB_MSG_CHANGE_LOADOUT )->disable( true );
		else
		{
			const auto* chassis = pCurMech->getVariant()->getChassis();
			getButton( MB_MSG_CHANGE_LOADOUT )->disable(chassis->isVehicle() && !chassis->getPackage());
		}
	}
	if (pCurMech)
		mechCamera->update();





	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->update();

	if ( !difficultyText.text.empty() && difficultyText.pointInside( mouseX, mouseY ) &&
		( !MPlayer || !ChatWindow::instance()->pointInside( mouseX, mouseY ) ) )
	{
		const char* help = "Estimated from BattleValue 2.0 calculations of your lance against enemy strength.";
		textObjects[helpTextArrayID].setText( help );
		setDefsElementText( defsHelpTextKey, help );
	}


}

int	MechBayScreen::handleMessage( unsigned long message, unsigned long who )
{
	if ( status != RUNNING )
		return 0;

	switch( who )
	{
	case MB_MSG_NEXT:
		if ( !LogisticsData::instance->isOverDropLimit() )
			status = NEXT;
		break;

	case MB_MSG_BUY_WEIGHT:
		if ( !MPlayer && LogisticsData::instance->buyDropWeight() )
			soundSystem->playDigitalSample( LOG_SELECT );
		else
			soundSystem->playDigitalSample( LOG_WRONGBUTTON );
		break;

	case MB_MSG_REFUND_WEIGHT:
		if ( !MPlayer && LogisticsData::instance->refundDropWeight() > 0 )
			soundSystem->playDigitalSample( LOG_SELECT );
		else
		{
			soundSystem->playDigitalSample( LOG_WRONGBUTTON );
			if ( !MPlayer && LogisticsData::instance->getDropWeightPurchases() > 0 )
			{
				LogisticsOneButtonDialog::instance()->setText( "Cannot sell tonnage while it is in use. Remove a 'Mech first." );
				LogisticsOneButtonDialog::instance()->begin();
				noticeOpen = true;
			}
		}
		break;

	case MB_MSG_PREV:
		status = PREVIOUS;
		break;

	case MB_MSG_ADD:
		
		addSelectedMech();
		soundSystem->playDigitalSample( LOG_SELECT );		
		break;

	case MB_MSG_REMOVE:
		removeSelectedMech();
		break;

	case MB_MSG_BUY:
		status = UP;
		break;

	case MB_MSG_CHANGE_LOADOUT:
		status = DOWN;
		if ( pCurMech )
		{
			LogisticsData::instance->setMechToModify( pCurMech );
		}
		break;

	case MB_MSG_BUY_SELL:
		break;

	case MB_MSG_MAINMENU:
		status = MAINMENU;
		break;

	case MB_MSG_RULES:
		// Closed while a career's contract is played on a pack's map: the company's rules apply, and a rules switch reloads a scratch save.
		if ( !MPlayer && !mc2::net::active() && !LogisticsData::instance->careerTrip && GameRulesDialog::init() )
		{
			rulesOpen = true;
			GameRulesDialog::instance()->begin( LogisticsData::instance->rules(), false, true );
		}
		break;
	}


	return 0;
}
