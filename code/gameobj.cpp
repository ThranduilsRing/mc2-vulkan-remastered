//***************************************************************************
//
//	gameobj.cpp -- File contains the Game Object class code
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "gameobj_internal.h"

char ChunkDebugMsg[5120];

unsigned long GameObject::spanMask = 0;
float GameObject::blockCaptureRange = 0.0;
bool GameObject::initialize = false;


static const bool s_destroyTrace = mc2::gate::get<"MC2_DESTROY_TRACE">();

// Out-of-line because canBeSeen() needs the full Appearance type.
bool GameObject::canBeSeen_instr (void) const {
	return appearance ? appearance->canBeSeen() : false;
}

const char* getObjectClassName (ObjectClass kind) {
	switch (kind) {
		case INVALID:       return "INVALID";
		case BASEOBJECT:    return "BaseObject";
		case TERRN:         return "Terrn";
		case BATTLEMECH:    return "BattleMech";
		case GROUNDVEHICLE: return "GroundVehicle";
		case ELEMENTAL:     return "Elemental";
		case EXPLOSION:     return "Explosion";
		case FIRE:          return "Fire";
		case ARTILLERY:     return "Artillery";
		case MOVER:         return "Mover";
		case GAMEOBJECT:    return "GameObject";
		case BIGGAMEOBJECT: return "BigGameObject";
		case COMPONENT:     return "Component";
		case WEAPON:        return "Weapon";
		case PROJECTILE:    return "Projectile";
		case LASERWEAPON:   return "LaserWeapon";
		case PPC:           return "PPC";
		case BUILDING:      return "Building";
		case SMOKE:         return "Smoke";
		case BULLET:        return "Bullet";
		case DEBRIS:        return "Debris";
		case MAP_ICON:      return "MapIcon";
		case TREE:          return "Tree";
		case TERRAINOBJECT: return "TerrainObject";
		case MINE:          return "Mine";
		case BRIDGE:        return "Bridge";
		case JET:           return "Jet";
		case PROJLASER:     return "ProjLaser";
		case TREEBUILDING:  return "TreeBuilding";
		case CAMERADRONE:   return "CameraDrone";
		case TRAINCAR:      return "TrainCar";
		case TURRET:        return "Turret";
		case GATE:          return "Gate";
		case KLIEG_LIGHT:   return "KliegLight";
		case WEAPONBOLT:    return "WeaponBolt";
		default:            return "UNKNOWN";
	}
}

void GameObject::destroy_instr (mc2::czstring reason, mc2::czstring file, int line) {
	// 1. Snapshot all log fields FIRST, before any other logic runs (spec §3.2).
	const int         snap_exists_was      = getExists() ? 1 : 0;
	const ObjectClass snap_kind            = objectClass;
	const int         snap_in_view         = inView_instr()      ? 1 : 0;
	const int         snap_can_be_seen     = canBeSeen_instr()   ? 1 : 0;
	const int         snap_block_active    = blockActive_instr() ? 1 : 0;
	const int         snap_frames_inactive = static_cast<int>(framesSinceActive);
	const int32_t     snap_last_update_ret = lastUpdateRet;

	// 2. Double-destroy: log-and-return without re-calling setExists.
	if (snap_exists_was == 0) {
		if (s_destroyTrace) {
			char _cbbuf[512];
			mc2::fmt::to_buf(_cbbuf,
				"[DESTROY v1] frame={} obj={:016X} kind={} reason={} file={} line={} exists_was=0 in_view={} can_be_seen={} block_active={} frames_since_active={} last_update_ret={}",
				mc2::fmt::as_u32(g_mc2FrameCounter.load(std::memory_order_relaxed)), mc2::fmt::as_ptr(static_cast<void*>(this)), mc2::fmt::safe(getObjectClassName(snap_kind)), mc2::fmt::safe(reason),
				mc2::fmt::safe(file), mc2::fmt::as_i32(line), snap_in_view, snap_can_be_seen, snap_block_active,
				snap_frames_inactive, static_cast<int>(snap_last_update_ret));
			puts(_cbbuf);
			crashbundle_append(_cbbuf);
			fflush(stdout);
		}
		return;
	}

	// 3. Real destruction — unchanged existing behavior.
	setExists(false);

	// 4. Env-gated log line.
	if (s_destroyTrace) {
		char _cbbuf[512];
		mc2::fmt::to_buf(_cbbuf,
			"[DESTROY v1] frame={} obj={:016X} kind={} reason={} file={} line={} exists_was=1 in_view={} can_be_seen={} block_active={} frames_since_active={} last_update_ret={}",
			mc2::fmt::as_u32(g_mc2FrameCounter.load(std::memory_order_relaxed)), mc2::fmt::as_ptr(static_cast<void*>(this)), mc2::fmt::safe(getObjectClassName(snap_kind)), mc2::fmt::safe(reason),
			mc2::fmt::safe(file), mc2::fmt::as_i32(line), snap_in_view, snap_can_be_seen, snap_block_active,
			snap_frames_inactive, static_cast<int>(snap_last_update_ret));
		puts(_cbbuf);
		crashbundle_append(_cbbuf);
		fflush(stdout);
	}
}

//---------------------------------------------------------------------------



//---------------------------------------------------------------------------


	

//---------------------------------------------------------------------------

// Both chunk reports append to the shared buffer: drop the text of the previous report first.
void beginChunkReport (void) {

	*ChunkDebugMsg = '\0';
}

//---------------------------------------------------------------------------

// COMBAT-TRACE-1: emit a death event when an object transitions to DISABLED/DESTROYED.
// Called from GameObject::setStatus (gameobj.h) only on the alive->dead transition, so the
// per-call cost is paid once per kill; tagEnabled() short-circuits when COMBAT is off.
// No attacker context here (setStatus is on the dying object) — wid/team/class + the JSONL
// ts_ms timestamp are enough to count + time kills. {ev:disabled|destroyed, wid, team, class}.
void GameObject::emitCombatDeathTrace (long newStatus)
{
	if (!mc2_diag::tagEnabled("COMBAT"))
		return;
	char _cbf[160];
	(*std::format_to_n(_cbf, (sizeof(_cbf)) - 1,
		"{{\"ev\":\"{}\",\"wid\":{:d},\"team\":{:d},\"class\":{:d}}}",
		mc2::fmt::safe((newStatus == OBJECT_STATUS_DESTROYED) ? "destroyed" : "disabled"),
		mc2::fmt::as_u32(getWatchID(false)), mc2::fmt::as_i32(getTeamId()), mc2::fmt::as_i32(static_cast<int>(getObjectClass()))).out = '\0');
	mc2_diag::writeEvent("COMBAT", 1, 0, _cbf);
}

//---------------------------------------------------------------------------
// class GameObject	
//---------------------------------------------------------------------------

void* GameObject::operator new (size_t ourSize) {

	// B7o.9: the CRT heap (objectCache is gone), zero-filled (G4, kept): object_zero_new.h.
	return objectZeroNew(ourSize);
}

//---------------------------------------------------------------------------

void GameObject::operator delete (void* us) {

	::operator delete(us);
}

//---------------------------------------------------------------------------

void GameObject::init (bool create) {
	if (ObjectManager) ObjectManager->invalidateEntity(handle, this);
	// The draw compares this against its extract stamp (atomic_ref: the sim worker re-inits pooled slots mid-draw).
	std::atomic_ref<uint32_t>(generation).fetch_add(1, std::memory_order_release);

	objectClass = GAMEOBJECT;
	if (initialize) {
		handle = 0;
		adoptAppearance(nullptr);
		threatRating = 0;
	}
	partId = 0;
	watchID = 0;
	typeHandle = 0;
	position = glm::vec3(0.0f);
	cellPositionRow = 0;
	cellPositionCol = 0;
	flags = OBJECT_FLAG_USEME | OBJECT_FLAG_AWAKE;
	debugFlags = 0;
	status = OBJECT_STATUS_NORMAL;
	tonnage = 0.0;
	d_vertexNum = -1;
	//team = 255;
	collisionFreeFromWID = 0;
	collisionFreeTime = 0.0;
	screenPos.x = 0.0f;
	screenPos.y = 0.0f;
	screenPos.z = 0.0f;
	screenPos.w = 0.0f;
	windowsVisible = 0;
	explDamage = 0.0;
	explRadius = 0.0;
	maxCV = 0;
	curCV = 0;
	lastFrameTime = 0.0;
	blipFrame = 0;
	numAttackers = 0;
	rotation = 0.0;
	drawFlags = 0;
}

//---------------------------------------------------------------------------

// B7o.2/B7o.3: the ONLY writers of GameObject::appearance (the census exempts just these two bodies).
// B7o.3: appearanceOwner owns the appearance; `appearance` is a view synced here. Adopting over a live appearance frees the previous
// one (the init replacement paths used to overwrite it). The owner's destructor is a backstop for an actor that is destroyed
// without releasing (destroy() still releases at the same position as before, see G2).
void GameObject::adoptAppearance (std::unique_ptr<Appearance> newAppearance) {

    if (mc2::tick::collecting()) releaseAppearance();
	mc2::adoptOwnedView(appearanceOwner, appearance, newAppearance.release());
	const auto kind = getObjectClass();
	if (appearance && (kind == TREE || kind == TERRAINOBJECT || kind == BRIDGE || kind == BUILDING || kind == TURRET || kind == GATE)) {
		appearance->terrainPresentationHandle = getHandle();
		appearance->markTerrainPresentationDirty();
	}
}

void GameObject::releaseAppearance (void) {

	verifyAppearanceView("releaseAppearance");
    if (mc2::tick::collecting()) {
        auto* retired = appearanceOwner.release();
        mc2::releaseOwnedView(appearanceOwner, appearance);
        mc2::tick::retireObject(retired);
    } else {
        mc2::releaseOwnedView(appearanceOwner, appearance);
    }
}

void GameObject::verifyAppearanceView (std::string_view where) {

	if (mc2::ownedViewDiverged(appearanceOwner, appearance))
		MC2_LOG(Sim, Warn, "{}: GameObject appearance view {} diverged from its owner {}", where, static_cast<const void*>(appearance), static_cast<const void*>(appearanceOwner.get()));
}

//---------------------------------------------------------------------------

void GameObject::init (bool create, ObjectTypePtr _type) {

	typeHandle = _type->whatAmI();
#ifdef _DEBUG
//	id = _type->getName();
#endif
	objectClass = GAMEOBJECT;

	// UNIT-PROFILE-SEAM-1: type now bound; let subclasses seed runtime state.
	onTypeBound();
}

//---------------------------------------------------------------------------

unsigned long GameObject::getWatchID (bool assign) {

	if ((watchID == 0) && assign)
		ObjectManager->setWatchID(this);
	return(watchID);
}

//---------------------------------------------------------------------------

long GameObject::kill (void) 
{
	//------------------------------------------------------------
	//Once new MC II ObjMgr is up and running, put this back in...
	// DO NOT DO THIS ANYMORE. EACH OBJECT MUST HAVE ITS OWN DESTRUCTION NOW>
	// GOSFX Change 12/15/99 -fs  Code Deleted

	return(OBJECT_DEAD);
}

//---------------------------------------------------------------------------

void GameObject::destroy (void) {
	if (ObjectManager) ObjectManager->invalidateEntity(handle, this);

	//Never need to call this.  Heap destruct will get this!!
//	ObjectManager->removeObjectType(typeHandle);

}

//---------------------------------------------------------------------------

bool GameObject::onScreen (void) {

	//----------------------------------------------------------------------
	// This function is the meat and potatoes of the object cull system.
	// Its job is to determine if the object is on screen or not.
	// It does this by transforming the position for each active camera to
	// its screen coords and saving them.  It then checks each set of coords
	// to see if they are in the viewport of each camera.  Returned value
	// is number of windows that object can be seen in.
	long isVisible = 0;
	if (eye) {
		glm::vec3 objPosition = position;
		// [PROJECTZ:BoolAdmission id=gameobj_visibility_admit]
		PROJECTZ_SITE("gameobj_visibility_admit", "BoolAdmission");
		// [LOW-CAMERA-OBJECT-CULL-1 / FIX-3] sphere-aware admit pads the near
		// plane by the object's bounding radius (gate MC2_LOWCAM_OBJ_NEARPAD;
		// OFF = byte-identical to projectForObjectAdmission). getExtentRadius()
		// is the object-type bounding radius (world units; <=0 falls back).
		isVisible = eye->projectForObjectAdmissionSphere(objPosition, screenPos, getExtentRadius());
	}

	if (isVisible) {
		windowsVisible = turn;
		return(true);
	}
		
	return(false);
}

//---------------------------------------------------------------------------

float GameObject::getExtentRadius (void) {

	//---------------------------------------------------------------------
	// Can be overridden by explosions to return an instance based value.
	ObjectTypePtr objType = ObjectManager->getObjectType(typeHandle);
	if (objType)
		return(objType->getExtentRadius());
	return(-1.0);
}

//---------------------------------------------------------------------------

void GameObject::setExtentRadius (float newRadius) {

	//---------------------------------------------------------------------
	// Can be overridden by explosions to set an instance based value.
	ObjectTypePtr objType = ObjectManager->getObjectType(typeHandle);
	if (objType)
		objType->setExtentRadius(newRadius);
}

//---------------------------------------------------------------------------

MechClass GameObject::getMechClass(void) {

	if (getObjectClass() != BATTLEMECH)
		return(MECH_CLASS_NONE);
	if (tonnage < MechClassWeights[std::to_underlying(MECH_CLASS_LIGHT)])
		return(MECH_CLASS_LIGHT);
	if (tonnage < MechClassWeights[std::to_underlying(MECH_CLASS_MEDIUM)])
		return(MECH_CLASS_MEDIUM);
	if (tonnage < MechClassWeights[std::to_underlying(MECH_CLASS_HEAVY)])
		return(MECH_CLASS_HEAVY);
	return(MECH_CLASS_ASSAULT);
}

//---------------------------------------------------------------------------

// Is this unit able to stop a capture of the target: armed, no marine, awake, not disabled and inside the blocking range?
static bool canBlockCapture (GameObjectPtr target, MoverPtr unit) {

	return(!unit->isMarine() && (unit->numWeapons > 0) &&
		(target->distanceFrom(unit->getPosition()) < GameObject::blockCaptureRange) && !unit->isDisabled() &&
		(unit->getExistsAndAwake() || (unit->getAwake() && !objective_script_bridge::missionIsScriptHeld())));
}

//---------------------------------------------------------------------------

long GameObject::getCaptureBlocker (GameObjectPtr capturingMover, GameObjectPtr* blockerList) {

	TeamPtr capturingTeam = capturingMover->getTeam();
	if (!capturingTeam)
		STOP(("GameObject.getCaptureBlocker: NULL capturingTeam"));

	// Within 30 meters the capturing unit notices every blocker itself; from farther away its team must have the blocker as a contact.
	const bool capturerIsNear = distanceFrom(capturingMover->getPosition()) <= 30.0;
	constexpr long contactCriteria = CONTACT_CRITERIA_VISUAL_OR_SENSOR + CONTACT_CRITERIA_ENEMY + CONTACT_CRITERIA_NOT_DISABLED;

	long numBlockers = 0;
	for (long i = 0; i < ObjectManager->getNumMovers(); i++) {
		MoverPtr mover = ObjectManager->getMover(i);
		const bool eligibleTeam = capturerIsNear ? capturingTeam->isEnemy(mover->getTeam()) :
			(!mover->getTeam() || capturingTeam->isEnemy(mover->getTeam()));
		if (!eligibleTeam || !canBlockCapture(this, mover))
			continue;
		if (!capturerIsNear && !capturingMover->getTeam()->isContact(capturingMover, mover, contactCriteria))
			continue;
		if (!blockerList)
			return(1);
		blockerList[numBlockers++] = mover;
	}
	return(numBlockers);
}

//---------------------------------------------------------------------------

bool GameObject::isFriendly (GameObjectPtr obj) {

	TeamPtr myTeam = getTeam();
	TeamPtr objTeam = obj->getTeam();
	if (myTeam && objTeam)
		return(myTeam->isFriendly(objTeam));
	return(false);
}

//---------------------------------------------------------------------------

bool GameObject::isEnemy (GameObjectPtr obj) {
			
	TeamPtr myTeam = getTeam();
	TeamPtr objTeam = obj->getTeam();
	if (myTeam && objTeam)
		return(myTeam->isEnemy(objTeam));
	return(false);
}

//---------------------------------------------------------------------------

bool GameObject::isNeutral (GameObjectPtr obj) {
			
	TeamPtr myTeam = getTeam();
	TeamPtr objTeam = obj->getTeam();
	if (myTeam && objTeam)
		return(myTeam->isNeutral(objTeam));
	return(false);
}
