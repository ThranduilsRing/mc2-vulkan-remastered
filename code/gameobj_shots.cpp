// GameObject: WeaponShotInfo init and setters and the DamageTaken assist applied to an incoming hit.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "gameobj_internal.h"
#include "unit_owner.h"
#include "net/runtime.h"


//---------------------------------------------------------------------------

void WeaponShotInfo::init (GameObjectWatchID _attackerWID, long _masterId, float _damage, long _hitLocation, float _entryAngle) {

	attackerWID = _attackerWID;
	masterId = _masterId;
	damage = _damage;
	hitLocation = _hitLocation;
	entryAngle = _entryAngle;
	if (!MPlayer && _attackerWID)		//No Multiplayer skill levels
	{
		//---------------------------------------------------
		// SKill Levels -- Need Attacker Alignment and Class
		GameObjectPtr _attacker = ObjectManager->getByWatchID(_attackerWID);
		if (_attacker)
		{
			ObjectClass objClass = _attacker->getObjectClass();
			long commanderId = _attacker->getCommanderId();
			bool isPlayer = mc2::owner::humanSide(static_cast<int>(commanderId), static_cast<int>(Commander::home->getId()), mc2::net::coopSeats());

			if (!isPlayer)		//Only enemy Mechs, vehicles, elementals and turrets get modified
			{
				if ((objClass == BATTLEMECH) ||
					(objClass == GROUNDVEHICLE) ||
					(objClass == TURRET))
				{
					damage = applyDifficultyWeapon(_damage,isPlayer);
				}
			}
			else
			{
				damage = applyDifficultyWeapon(_damage,isPlayer);
			}
		}
	}

	Assert((damage >= 0.0) && (damage <= kMaxShotDamage), static_cast<long>(damage), " WeaponShotInfo.init: damage out of range ");
	if (MPlayer && MPlayer->isServer()) {
		damage = static_cast<float>((static_cast<unsigned long>((damage * 4.0)))) * 0.25;
		if ((entryAngle >= -45.0) && (entryAngle <= 45.0))
			entryAngle = 0.0; //MECH_HIT_ARC_FRONT;
		else if ((entryAngle  > -135.0) && (entryAngle < -45.0))
			entryAngle = -90.0; //MECH_HIT_ARC_LEFT;
		else if ((entryAngle > 45.0) && (_entryAngle < 135))
			entryAngle = 90.0; //MECH_HIT_ARC_RIGHT;
		else
			entryAngle = 180.0; //MECH_HIT_ARC_REAR;
	}
}

//---------------------------------------------------------------------------
// ACCESS-12 DamageTaken assist at delivery (gameobj.h). Single player only, like the difficulty scaling in init; stock (100) runs none of it.

namespace {
GameObjectPtr assistedRecipient = nullptr;	// the recipient whose hit is being delivered scaled (sim thread)

// A hit by a unit hostile to the player on the player's or an ally's unit (enemy-on-enemy, neutral and own fire keep stock damage).
bool takesDamageAssist (GameObjectWatchID attackerWID, GameObjectPtr recipient, long& pct)
{
	pct = mc2::rules::current().damageTaken;
	if (pct == 100 || MPlayer || !attackerWID || !recipient || !Team::home || !ObjectManager)
		return false;
	const GameObjectPtr attacker = ObjectManager->getByWatchID(attackerWID);
	const TeamPtr from = attacker ? attacker->getTeam() : nullptr;
	const TeamPtr to = recipient->getTeam();
	return from && from->isEnemy(Team::home) && to && (to == Team::home || Team::home->isFriendly(to));
}
}

float assistedHitDamage (GameObjectWatchID attackerWID, GameObjectPtr recipient, float damage)
{
	long pct = 100;
	return takesDamageAssist(attackerWID, recipient, pct) ? mc2::rules::assistDamageTaken(damage, pct) : damage;
}

IncomingHitAssist::IncomingHitAssist (GameObjectPtr recipient, WeaponShotInfoPtr& shot)
{
	long pct = 100;
	if (!shot || recipient == assistedRecipient || !takesDamageAssist(shot->attackerWID, recipient, pct))
		return;
	// Field copy: WeaponShotInfo's operator= re-runs init (and the difficulty scaling).
	scaled.attackerWID = shot->attackerWID;
	scaled.masterId = shot->masterId;
	scaled.damage = mc2::rules::assistDamageTaken(shot->damage, pct);
	scaled.hitLocation = shot->hitLocation;
	scaled.entryAngle = shot->entryAngle;
	shot = &scaled;
	outer = assistedRecipient;
	assistedRecipient = recipient;
	active = true;
}

IncomingHitAssist::~IncomingHitAssist (void)
{
	if (active)
		assistedRecipient = outer;
}

//---------------------------------------------------------------------------

void WeaponShotInfo::setDamage (float _damage) {

	damage = _damage;
	if (MPlayer && MPlayer->isServer())
		damage = static_cast<float>((static_cast<unsigned long>((damage * 4.0)))) * 0.25;
}

//---------------------------------------------------------------------------

void WeaponShotInfo::setEntryAngle (float _entryAngle) {

	entryAngle = _entryAngle;
	if (MPlayer && MPlayer->isServer()) {
		if ((entryAngle >= -45.0) && (entryAngle <= 45.0))
			entryAngle = 0.0; //MECH_HIT_ARC_FRONT;
		else if ((entryAngle  > -135.0) && (entryAngle < -45.0))
			entryAngle = -90.0; //MECH_HIT_ARC_LEFT;
		else if ((entryAngle > 45.0) && (_entryAngle < 135))
			entryAngle = 90.0; //MECH_HIT_ARC_RIGHT;
		else
			entryAngle = 180.0; //MECH_HIT_ARC_REAR;
	}
}
