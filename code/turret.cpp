//***************************************************************************
//
//	turret.cpp -- File contains the Turret Object code
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "turret_internal.h"

//long cLoadString (HINSTANCE hInstance,  UINT uID, LPTSTR lpBuffer, int nBufferMax );

bool Turret::turretsEnabled[MAX_TEAMS] = {true, true, true, true, true, true, true, true};


inline float agsqrt( float _a, float _b )
{
	return sqrt(_a*_a + _b*_b);
}


//---------------------------------------------------------------------------
// class Turret
//---------------------------------------------------------------------------

void Turret::init (bool create) {

	setFlag(OBJECT_FLAG_JUSTCREATED, true);
	setFlag(OBJECT_FLAG_CAN_FIRE, true);
	setFlag(OBJECT_FLAG_ONFIRE, false);
	setFlag(OBJECT_FLAG_CHECKED_ONSCREEN, false);

	adoptAppearance(nullptr);
			
	vertexNumber = 0;
	blockNumber = 0;
		
	idleWait = RandomNumber(10);

	didReveal = 0;
	
	turretRotation = 0.0;
			
	targetWID = 0;

	pointLight = nullptr;

	maxRange = 0.0f;
	
	netRosterIndex = -1;
	numWeaponFireChunks[0] = 0;
	numWeaponFireChunks[1] = 0;

	parentId = 0xffffffff;
	parent = 0;

	minRange = 0.0;
	maxRange = 0.0;
	numFunctionalWeapons = 0;
}

//---------------------------------------------------------------------------

long Turret::setTeamId (long _teamId, bool setup) {
	if (teamId != _teamId) markTerrainPresentationDirty();

	if (MPlayer)
	{
		teamId = _teamId;
	}
	else
	{
		if (_teamId == 2)		//Allies
			teamId = 0;			//Same as PlayerTeam.
		else if (_teamId > 2)
			teamId = 1;			//Not ally.  ENEMY!!
		else
			teamId = _teamId;	//Otherwise we were set to either -1, 0 or 1.
	}
	targetWID = 0;

	static unsigned long highLight[8] = {0x00007f00, 0x007f0000,
										  0x0000007f, 0x0000007f,
										  0x0000007f, 0x0000007f,
										  0x0000007f, 0x0000007f};

	if ((turn > 10) && (teamId > -1) && (teamId < 8))
		appearance->flashBuilding(5.0,0.5,highLight[teamId]);
	
	return(NO_ERR);
}

//---------------------------------------------------------------------------

TeamPtr Turret::getTeam (void) {

	if (teamId == -1)
		return(nullptr);
	return(Team::teams[teamId]);
}

//---------------------------------------------------------------------------

bool Turret::isFriendly (TeamPtr team) {

	if (teamId > -1)
		return(Team::relations[teamId][team->getId()] == RELATION_FRIENDLY);
	return(false);
}

//---------------------------------------------------------------------------

bool Turret::isEnemy (TeamPtr team) {

	if (teamId > -1)
		return(Team::relations[teamId][team->getId()] == RELATION_ENEMY);
	return(false);
}

//---------------------------------------------------------------------------

bool Turret::isNeutral (TeamPtr team) {

	if (teamId > -1)
		return(Team::relations[teamId][team->getId()] == RELATION_NEUTRAL);
	return(true);
}

//---------------------------------------------------------------------------
void Turret::renderShadows (void)
{
	if (appearance->hasAnimationData(0))
		return;			//No shadows on Popup Turrets.  Period.
		
	if (appearance->canBeSeen())
	{
		appearance->renderShadows();
	}
	
	setSelected(false);		//ALWAYS reset the selected flags.  GUI needs this to work!
	setTargeted( false );	//ALWAYS do it here, too!  Otherwise things may draw FUNNY!

}	

//---------------------------------------------------------------------------

// G7b K3: the old render() split at the render extract (sim reads and writes here; the draw only touches the appearance).
void Turret::extractRenderView (mc2::render_view::RenderView& view)
{
	GameObject::extractRenderView(view);
	if (appearance->canBeSeen())
	{
		view.flags |= mc2::render_view::Visible;
		if (TacticalOverview::maskWorldBars(drawFlags) & DRAW_BARS )
		{
			TurretTypePtr type = static_cast<TurretTypePtr>(getObjectType());
			float barStatus = 1.0;
			float totalDmgLvl = type->getDamageLevel();
			if (totalDmgLvl > 0.0)
				barStatus -= getDamage() / totalDmgLvl;
			
			barStatus = std::max<double>(barStatus, 0.0);
			
			DWORD color = 0xff7f7f7f;
			if ((teamId > -1) && (teamId < 8)) {
				if (getTeam()->isFriendly(Team::home))
					color = SB_GREEN;
				else if (getTeam()->isEnemy(Team::home))
					color = SB_RED;
				else
					color = SB_BLUE;
			}
				
			view.flags |= mc2::render_view::Bars;
			view.barColor = color;
			view.barStatus = barStatus;
		}

		view.nameId = mc2::names::objectNameSlot((static_cast<TurretTypePtr>(getObjectType()))->turretTypeName, getObjectType()->getAppearanceTypeName() ? getObjectType()->getAppearanceTypeName() : "", "Turret");

		windowsVisible = turn;
	}

	if (!(view.flags & mc2::render_view::Visible) && appearance->shadowInView && appearance->castsLiveShadow())
		view.flags |= mc2::render_view::ShadowOnly;

	setSelected(false);		//ALWAYS reset the selected flags.  GUI needs this to work!
	setTargeted( false );	//ALWAYS do it here, too!  Otherwise things may draw FUNNY!

}

void Turret::renderView (const mc2::render_view::RenderView& view)
{
	if (!view.has(mc2::render_view::Visible))
	{
		if (view.has(mc2::render_view::ShadowOnly)) appearance->renderShadowOnly();
		return;
	}
	if (view.has(mc2::render_view::Bars))
	{
		appearance->setBarColor(view.barColor);
		appearance->setBarStatus(view.barStatus);
	}
	appearance->setObjectNameId(view.nameId);
	appearance->setVisibility(true,true);
	appearance->render();
	if (!view.has(mc2::render_view::Bars))
		if (const auto recipe = appearance->residentRenderRecipe()) ObjectManager->noteRenderResident(this, *recipe);
}

//---------------------------------------------------------------------------

void Turret::destroy (void) 
{
	mc2::tick::releaseLight(pointLight, eye, lightId);
	if (appearance)
	{
		releaseAppearance();
	}
}

//---------------------------------------------------------------------------

void Turret::init (bool create, ObjectTypePtr _type) {

	//-------------------------------------------
	// Initialize the Building Appearance here.
	GameObject::init(true, _type);

	setFlag(OBJECT_FLAG_JUSTCREATED, true);

	//-------------------------------------------------------------
	// The appearance is initialized here using data from the type
	// Need an MLR appearance class
	char *appearName = _type->getAppearanceTypeName();

	//--------------------------------------------------------------
	// New code!!!
	// We need to append the sprite type to the appearance num now.
	// The MechEdit tool does not assume a sprite type, nor should it.
	// MechCmdr2 features much simpler objects which only use 1 type of sprite!
	long appearanceType = (BLDG_TYPE << 24);

	AppearanceTypePtr buildingAppearanceType = nullptr;
	if (!appearName)
	{
		//------------------------------------------------------
		// LOAD a dummy appearance until real ones are available
		// for this building!
		appearanceType = (BLDG_TYPE << 24);
		buildingAppearanceType = appearanceTypeList->getAppearance(appearanceType,"TESTBLDG");
	}
	else
	{
		buildingAppearanceType = appearanceTypeList->getAppearance(appearanceType,appearName);
		if (!buildingAppearanceType)
		{
			char msg[1024];
			(*std::format_to_n(msg,sizeof(msg) - 1,"No Building Appearance Named {}",mc2::fmt::safe(appearName)).out = '\0');
			Fatal(0,msg);
		}
	}
	  
	adoptAppearance(std::make_unique_for_overwrite<BldgAppearance>());
	gosASSERT(appearance != nullptr);

	//--------------------------------------------------------------
	// The only appearance type for buildings is MLR_APPEARANCE.
	gosASSERT(buildingAppearanceType->getAppearanceClass() == BLDG_TYPE);
	
	appearance->init(static_cast<BldgAppearanceType*>(buildingAppearanceType), static_cast<GameObjectPtr>(this));
								
	objectClass = TURRET;
	setFlag(OBJECT_FLAG_NEVER_REVEALED, true);
	teamId = -1;
	readyTime[0] = readyTime[1] = readyTime[2] = readyTime[3] = 0.0;
	
	TurretTypePtr type = static_cast<TurretTypePtr>(getObjectType());
	if (type->engageRadius != 0.0)
		type->setExtentRadius(type->engageRadius);

	if (type->getExtentRadius() > 0.0)
		setFlag(OBJECT_FLAG_TANGIBLE, true);

	tonnage = type->baseTonnage;
	explDamage = type->explDmg;
	explRadius = type->explRad;

	setFlag(OBJECT_FLAG_CAPTURABLE, false);
	
	setFlag(OBJECT_FLAG_POP_NEUTRALS, false);
}	

//---------------------------------------------------------------------------

long Turret::calcFireRanges (void) {

	//---------------------------
	// Calc min and max ranges...
	maxRange = 0;
	minRange = 1000000.0;
	numFunctionalWeapons = 0;
	for (long weaponMasterId : (static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId) {
		if (weaponMasterId != -1) {
			float minWeaponRange = 0.0f, maxWeaponRange = 0.0f;
			weaponRangeWindow(weaponMasterId, minWeaponRange, maxWeaponRange);   // the band's window, or the Advanced rules' per-class reach
			maxRange = std::max(maxRange, maxWeaponRange);
			minRange = std::min(minRange, minWeaponRange);
			numFunctionalWeapons++;
		}
	}

	return(0);
}

//---------------------------------------------------------------------------
GameObjectPtr Turret::getParent (void)
{
	return (ObjectManager->getByWatchID(parent));
}

//---------------------------------------------------------------------------
void Turret::setParentId (DWORD pId)
{
	parentId = pId;
}

//---------------------------------------------------------------------------

void Turret::updateDebugWindow (GameDebugWindow* debugWindow) {

	debugWindow->clear();
	char s[128];
	//-------------------------------------------------------
	// For now, show the floating help text if we have one...
	if ((static_cast<ObjectAppearance*>(appearance))->objectNameId != -1) {
		char myName[255];
		cLoadString((static_cast<ObjectAppearance*>(appearance))->objectNameId, myName, 254);
		debugWindow->print(myName);
		}
	else
		debugWindow->print("<no name>");
	(*std::format_to_n(s, sizeof(s) - 1, "team: {:d}, partID: {:d}, objT: {:d}", mc2::fmt::as_i32(getTeamId()), mc2::fmt::as_i32(getPartId()), mc2::fmt::as_i32(getObjectType()->whatAmI())).out = '\0');
	debugWindow->print(s);
	GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
	(*std::format_to_n(s, sizeof(s) - 1, "target: {:d}", mc2::fmt::as_i32(target ? target->getPartId() : 0)).out = '\0');
	debugWindow->print(s);
	(*std::format_to_n(s, sizeof(s) - 1, "damage: {:.2f}/{:.2f}", getDamage(), getDamageLevel()).out = '\0');
	debugWindow->print(s);
}

//***************************************************************************

void Turret::updatePresentationLighting()
{
	const float ourExtentRadius = getExtentRadius();
	const bool active = getAwake();
	//-------------------------------------
	// Are we a spotlight?
	if ((static_cast<TurretTypePtr>(getObjectType()))->weaponMasterId[0] == -1)
	{
		//---------------------------------
		// Yes we are.  Check if night.
		// If night and no spotlight yet, create one.
		// Move it with turret's rotation below.
		//
		// For E3, have the spotlights create the light immediately or we run out of light sources!
		if (active && eye->getIsNight() && (pointLight == nullptr) && (getStatus() != OBJECT_STATUS_DESTROYED))
		{
			pointLight = static_cast<TG_LightPtr>(malloc(sizeof(TG_Light)));
			pointLight->init(TG_LIGHT_SPOT);
			lightId = eye->addWorldLight(pointLight);

			pointLight->SetaRGB(0xffffffee);
			pointLight->SetIntensity(0.25f);
			pointLight->SetFalloffDistances(50.0f, 450.0f);
		}

		if ((!active || !eye->getIsNight()) && pointLight)
		{
			eye->removeWorldLight(lightId,pointLight);
			free(pointLight);
			pointLight = nullptr;
		}
	}

	if (pointLight) {
		glm::vec3 ourPosition = oldPosition;
		glm::vec3 xlatPos;
		mc2ToRender(xlatPos, ourPosition);

		pointLight->direction = xlatPos;

		mc2ToRender(pointLight->spotDir, position);

		pointLight->maxSpotLength = ourExtentRadius * 1.5f;

		glm::mat4 lightToWorldMatrix;
		mc2::math::buildTranslation(lightToWorldMatrix, xlatPos);
		mc2::math::buildRotation(lightToWorldMatrix, mc2::math::Euler(0.0f,0.0f,0.0f));
		pointLight->SetLightToWorld(&lightToWorldMatrix);
		pointLight->SetPosition(&ourPosition);
	}

}
