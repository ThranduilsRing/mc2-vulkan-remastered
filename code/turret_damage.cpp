// Turret: damage, destruction and collision handling -- setDamage, handleWeaponHit, lightOnFire and the type's collision and destruction hooks.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "turret_internal.h"

	
//---------------------------------------------------------------------------

bool TurretType::handleCollision (GameObjectPtr collidee, GameObjectPtr collider) {

	if (MPlayer && !MPlayer->isServer())
		return(true);

	//-------------------------------------------------------
	// The handleCollision routine checks the current target
	// against the thing collided with and compares distance.
	// The closest of the two becomes the new target.
	TurretPtr turret = static_cast<TurretPtr>(collidee);
	GameObjectPtr target = ObjectManager->getByWatchID(turret->targetWID);
	float targetRange = 10000000.0;
	if (target) {
		glm::vec3 targetRangeV3;
		targetRangeV3 = turret->getPosition() - target->getPosition();
		targetRange = targetRangeV3.x * targetRangeV3.x + targetRangeV3.y * targetRangeV3.y;								//().magnitude();
	}

	//-------------------------------------
	// IMPORTANT MULTIPLAYER NOTE!!!!!!!!!!
	//-------------------------------------
	// Turrets may only target movers and
	// camera drones. NOTHING ELSE!
	// Anything else would cause BIG
	// BADNESS!
	//-------------------------------------

	// Turrets can check for neutral.  Turrets must also check for allied team member in GAME
	// THIS IS NOT DONE YET!
	if ((turret->getFlag(OBJECT_FLAG_POP_NEUTRALS) && collidee->isNeutral(collider)) || collidee->isEnemy(collider))
	{
		//----------------------------------------------
		// Not on my side.  Shoot her!!!
		switch (collider->getObjectClass())
		{
			case BATTLEMECH:
			case GROUNDVEHICLE:
			case ELEMENTAL:
			{
				if (collider->isDisabled() || collider->isDestroyed())
				{
					//--------------------------------------
					// Don't shoot, its dead!!!
				}
				else
				{
					glm::vec3 colliderRangeV3;
					colliderRangeV3 = turret->getPosition() - collider->getPosition();
					float colliderRange = colliderRangeV3.x * colliderRangeV3.x + colliderRangeV3.y * colliderRangeV3.y;		//().magnitude();
					if (colliderRange < targetRange)
						turret->targetWID = collider->getWatchID();
				}
			}
			break;
			
			case CAMERADRONE:
			{
				if (collider->isDestroyed())
				{
					//--------------------------------------
					// Don't shoot, its dead!!!
				}
				else
				{
					glm::vec3 colliderRangeV3;
					colliderRangeV3 = turret->getPosition() - collider->getPosition();
					float colliderRange = colliderRangeV3.x * colliderRangeV3.x + colliderRangeV3.y * colliderRangeV3.y;		//().magnitude();
					if (colliderRange < targetRange)
						turret->targetWID = collider->getWatchID();
				}
			}
			break;
		}
	}

	return(true);
}

//---------------------------------------------------------------------------

bool TurretType::handleDestruction (GameObjectPtr collidee, GameObjectPtr collider) {

	return(false);
}

//---------------------------------------------------------------------------
void Turret::setDamage (float newDamage) 
{
	damage = newDamage;

	TurretTypePtr type = static_cast<TurretTypePtr>(getObjectType());
	if (damage >= type->getDamageLevel())
	{
		setStatus(OBJECT_STATUS_DESTROYED);
		appearance->setObjStatus(OBJECT_STATUS_DESTROYED);
	}
}

//---------------------------------------------------------------------------

void Turret::lightOnFire (float timeToBurn) {

}

//---------------------------------------------------------------------------

long Turret::handleWeaponHit (WeaponShotInfoPtr shotInfo, bool addMultiplayChunk) {

	if (!shotInfo)
		return(NO_ERR);
	IncomingHitAssist assist(this, shotInfo);	// ACCESS-12 DamageTaken, once per delivered hit

	if (addMultiplayChunk)
		MPlayer->addWeaponHitChunk(this, shotInfo);

	printHandleWeaponHitDebugInfo(shotInfo);

	damage = getDamage() + shotInfo->damage;
			
	TurretTypePtr type = static_cast<TurretTypePtr>(getObjectType());
	if (!isDestroyed() && (damage >= type->getDamageLevel()))
	{
		setFlag(OBJECT_FLAG_DESTROYED, true);
				
		//------------------------------------------------------
		// Turret is dead.  You may no longer collide with it.
		setFlag(OBJECT_FLAG_TANGIBLE, false);
		setStatus(OBJECT_STATUS_DESTROYED);
		appearance->setObjStatus(OBJECT_STATUS_DESTROYED); 

		//-----------------------------------------------------
		// Now, blow the building up using its type->explosion
		// (this won't do anything if a building type doesn't have an explosion)
		ObjectManager->createExplosion(TURRET_EXPLOSION_ID,nullptr,position,explDamage,explRadius,getExtentRadius());
		if (CombatLog) {
			char s[1024];
			(*std::format_to_n(s, sizeof(s) - 1, "[{:.2f}] turret.destroyed: ({:05d}){}", scenarioTime, mc2::fmt::as_i32(getPartId()), mc2::fmt::safe(getName())).out = '\0');
			CombatLog->write(s);
			CombatLog->write(" ");
		}
	}
		
	return(NO_ERR);
}
