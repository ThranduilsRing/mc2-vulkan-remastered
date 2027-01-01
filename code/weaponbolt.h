//---------------------------------------------------------------------------
//
// weaponBolt.h -- File contains the NEW and IMPROVED Weapon class for MC2
//					ALL weapons go through this class now.
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef WEAPONBOLT_H
#define WEAPONBOLT_H
//---------------------------------------------------------------------------
// Include Files

#include "pilot_shot.h"
#include "combat_trace.h"
#include "combat_retirement.h"
#ifndef DWEAPONBOLT_H
#include"dweaponbolt.h"
#endif

#ifndef GAMEOBJ_H
#include"gameobj.h"
#endif

#ifndef OBJTYPE_H
#include"objtype.h"
#endif

#ifndef OBJMGR_H
#include"objmgr.h"
#endif

#include<stuff/stuff.hpp>
#include<gosfx/gosfxheaders.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include "particles/gpu_trail.h"
//---------------------------------------------------------------------------
// Macro Definitions
inline constexpr int ALL_COLORS = 4;

//---------------------------------------------------------------------------
class WeaponBoltType : public ObjectType
{
	//Data Members
	//-------------
	public:
	
		long			fireSoundFX;
		long			hitEffectObjNum;
		long			missEffectObjNum;
		long			lightEffectObjNum;
		long			fireEffect;
		long			trailEffect;
		
		DWORD           frontRGB;
		DWORD           backRGB;
		DWORD           middleRGB;
		DWORD           midEdgeRGB;
		
		float			projLength;
		float			bulgeLength;
		float			bulgeWidth;
		float			velocity;
		
		unsigned char	boltAlpha;
		unsigned char	edgeAlpha;

		bool			lightSource;
		float			maxRadius;
		float			outRadius;
		DWORD			lightRGB;
		float			intensity;
		
		bool			isBeam;
		float			beamDuration;
		float			beamWiggle;
		std::unique_ptr<char[]>	textureName;	// B7o.8a: owned text, released in destroy()
		float			uvAnimRate;
		float			uvRepeat;
		float			unitLength;
		bool			mipTexture;
		bool			arcEffect;
		float			arcHeight;
		float			afterHitTime;
		mc2::combat::RetirePolicy retirePolicy;
		float			areaEffectDmg;
		float			areaEffectRad;
		
	//Member Functions
	//-----------------
	public:

		void init (void)
		{
			ObjectType::init();
		
			objectTypeClass = WEAPONBOLT_TYPE;
			objectClass = WEAPONBOLT;

			fireSoundFX = hitEffectObjNum = missEffectObjNum = lightEffectObjNum = fireEffect = trailEffect = 0;
				
			frontRGB = middleRGB = backRGB = midEdgeRGB = 0;
			
			projLength = bulgeLength = bulgeWidth = velocity = 0.0;	

			boltAlpha = edgeAlpha = 0xff;

			lightSource = false;
			maxRadius = outRadius = 0.0f;
			lightRGB = 0x00000000;
			intensity = 1.0;
			
			isBeam = false;
			beamDuration = 0.0f;
			beamWiggle = 0.0f;
			mipTexture = false;
			
			textureName.reset();
			
			arcEffect = false;
			arcHeight = -1.0f;
			
			afterHitTime = 0.0f;
			retirePolicy = {};
			
			areaEffectDmg = areaEffectRad = 0.0f;
		}
		
		WeaponBoltType (void)
		{
			init();
		}
		
		virtual long init (FilePtr objFile, unsigned long fileSize);
		void initRetirePolicy(long afterHitReadResult);
		long init (FitIniFilePtr objFile);
		
		~WeaponBoltType (void)
		{
			destroy();
		}
		
		virtual void destroy (void);
		
		virtual GameObjectPtr createInstance (void);

		//--------------------------------------------------
		// This functions creates lights for the below bolts
		TG_LightPtr getLight (void);
		
		virtual bool handleCollision (GameObjectPtr collidee, GameObjectPtr collider);
		virtual bool handleDestruction (GameObjectPtr collidee, GameObjectPtr collider);
};

//---------------------------------------------------------------------------
struct _WeaponBoltData : public GameObjectData
{
	GameObjectWatchID	ownerWID;
	std::int32_t		hotSpotNumber;		// weapon node on the shooter

	GameObjectWatchID	targetWID;
	std::int32_t		targetHotSpot;		// node on the target; -1, 0 and 1 mean something else for some targets
	glm::vec3		targetPosition;
	float				distanceToTarget;
	float				halfDistanceToTarget;

	WeaponShotInfo		weaponShot;

	glm::vec3		laserPosition;
	glm::vec3		laserVertices[4];
	glm::vec3		laserSide[4];

	std::int32_t		effectId;
	bool 				hitTarget;

	float				timeLeft;
	glm::vec3		hsPos;

	float				hitLeft;
	DWORD				mcTextureHandle;
	DWORD				gosTextureHandle;
	float				startUV;
	float				goalHeight;
	std::uint64_t retireDeadlineTick;
	mc2::combat::SavedDeadlineState retireDeadlineState;
};
using WeaponBoltData = _WeaponBoltData;

// A bolt record accepts any int32 masterId on read; bound it before indexing MasterComponent::masterList.
inline bool weaponBoltMasterIdInRange(long masterId, long numComponents)
{
	return masterId >= 0 && masterId < numComponents;
}

class WeaponBolt : public GameObject
{
	//Data Members
	//-------------
		protected:

			// The next four as in _WeaponBoltData; the state hash reads their width.
			GameObjectWatchID	ownerWID;
			std::int32_t		hotSpotNumber;
			GameObjectWatchID	targetWID;
			std::int32_t		targetHotSpot;

			// Only fireWeapon sets this for successful gated area-effect aimed shots,
			// preserving the target lost by connect()'s position-bolt conversion.
			// Persisted in tagged BOLT v2; legacy saves default to stock splash.
			GameObjectWatchID	aimedTargetWID;
			std::unique_ptr<glm::vec3>		targetPosition;
			float				distanceToTarget;
			float				halfDistanceToTarget;
			
			WeaponShotInfo		weaponShot;
			
			glm::vec3		laserPosition;
			glm::vec3		laserVertices[4];
			glm::vec3		laserSide[4];

			TG_LightPtr			pointLight;
			DWORD				lightId;
			
			std::int32_t		effectId;
			bool 				hitTarget;
			
			//NEW  GOS FX
			gosFX::EffectPtr		gosEffect;
			gosFX::EffectPtr		muzzleEffect;
			gosFX::EffectPtr		hitEffect;
			gosFX::EffectPtr		missEffect;
			gosFX::EffectPtr		waterMissEffect;
			
			float				timeLeft;
			glm::vec3		hsPos;
			
			float				hitLeft;
			DWORD				mcTextureHandle;
			DWORD				gosTextureHandle;
			float				startUV;
			float				goalHeight;

			// Reserved for velocity-based shader fades; unused by trails.
			glm::vec3		prev_position;

			mc2::particles::GpuTrailKind gpu_trail_kind = mc2::particles::GpuTrailKind::None;

			// History survives Batcher::Flush(), which clears staging each frame.
			static constexpr int kTrailHistoryMax = 6;    // User-tuned ~0.1s trail.
			glm::vec3 trail_history[kTrailHistoryMax];
			uint8_t trail_head     = 0;   // index of next slot to write
			uint8_t trail_count    = 0;   // how many slots are populated (clamped to kTrailHistoryMax)

	//Member Functions
	//-----------------
		public:

		virtual void init (bool create)
		{
		}

	   	WeaponBolt (void) : GameObject()
		{
			init(true);
			hotSpotNumber = 0;
			targetHotSpot = 0;
			targetPosition = nullptr;
			
			distanceToTarget = 0.0;

			ownerWID = targetWID = 0;
			aimedTargetWID = 0;

			pointLight = nullptr;
			lightId = 0xffffffff;
			
			gosEffect = nullptr;
			muzzleEffect = nullptr;
			hitEffect = nullptr;
			missEffect = nullptr;
			waterMissEffect = nullptr;
			
			effectId = -1;
			
			hitTarget = false;
			
			timeLeft = 0.0;
			hsPos = glm::vec3(0.0f);
			
			hitLeft = 0.0f;

			startUV = 0.0f;
			mcTextureHandle = 0;
			gosTextureHandle = 0xffffffff;

			weaponShot.damage = 0.0f;

			goalHeight = 0.0f;

			prev_position = glm::vec3(0.0f);
			gpu_trail_kind = mc2::particles::GpuTrailKind::None;
			for (auto & trail_historyElem : trail_history) (trail_historyElem = glm::vec3(0.0f));
			trail_head = 0;
			trail_count = 0;
		}

		~WeaponBolt (void)
		{
			destroy();
		}

		virtual void destroy (void);
		
		virtual long update (void);
		void updatePresentation();
		void createPresentationResources();
		std::uint64_t simulationHash();
		bool hasPresentation() const { return targetPosition != nullptr; }
		// Extract (main, sim quiescent) appends a self-contained FxPacket; drawPacket reads only the packet.
		void extractFxPacket (mc2::render_view::RenderList& list);
		static void drawPacket (const mc2::render_view::FxPacket& view, const mc2::render_view::RenderList& list);
		static void buildBeamVertices(glm::vec3* edge, glm::vec3* side, const glm::vec3& start,
			const glm::vec3& end, const glm::vec3& direction, float width);
		static void buildProjectileVertices(glm::vec3* edge, const glm::vec3& head,
			const glm::vec3& direction, float width, float bulgeLength, float length);
		static glm::vec3 beamWiggleOffset(float width);
		static glm::vec3 flightStep(glm::vec3 velocity, float distance, float dt, bool arcing, bool firstFrame);
		
		virtual void init (bool create, ObjectTypePtr _type);
		
		virtual void init (long fxId)
		{
			effectId = fxId;
		}

		virtual void setExists (bool set)
		{
			if (!set) traceCombatRetire("set_exists_false");
			GameObject::setExists(set);

			// The retired slot retains its cosmetic tail until presentation ends
			// or the deterministic pool reuses it. It cannot deal more damage.
		}

		bool isVisible (void);
		
		void setOwner (GameObjectPtr who);
		void setTarget (GameObjectPtr who);
		void setTargetPosition (glm::vec3 pos);
		glm::vec3 impactPoint(GameObjectPtr target) const;

		void connect (GameObjectPtr source, GameObjectPtr dest, WeaponShotInfo* shotInfo = nullptr, long sourceHS = 0, long targetHS = 0, bool expandSalvo = true, const glm::vec3* sightPoint = nullptr)
		{
			salvoId = 0; salvoPlace = salvoSize = 0;
			ownerWID = source->getWatchID();
			targetWID = dest->getWatchID();
			aimedTargetWID = 0;		// Pool reuse must not retain an aimed target.
			
			hotSpotNumber = sourceHS;
			targetHotSpot = targetHS;
			
			if (dest->isMech())
			{
				targetHotSpot = 0;
				if (RollDice(50))
					targetHotSpot = 1;
			}
			else	//Vehicles need to know to use the hitnode for this hotspot and NOT the weaponNode!
			{
				targetHotSpot = -1;
			}

			if (shotInfo)
				weaponShot = *shotInfo;

			//If this is an AreaEffect weapon, NO target WID, hit the target's CURRENT LOCATION!!!
			if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->hitEffectObjNum &&
				((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectDmg > 0.0f) &&
				((static_cast<WeaponBoltTypePtr>(getObjectType()))->areaEffectRad > 0.0f))
			{
				glm::vec3 targetLoc;
				targetLoc = ObjectManager->getByWatchID(targetWID)->getPosition();
				setTargetPosition(targetLoc);
				if (!isMissileMaster())
					targetWID = 0;
			}

			// Preserve the damage recipient and the normal hotspot RNG draw. The ray
			// supplies the endpoint, including for every successful round of a salvo.
			if (sightPoint) {
				targetHotSpot = mc2::pilot::kSightPoint;
				setTargetPosition(*sightPoint);
				if (static_cast<WeaponBoltTypePtr>(getObjectType())->areaEffectDmg > 0.0f)
					setAimedTarget(dest->getWatchID());
			}
			if (expandSalvo) splitSalvo(source, dest, sourceHS, targetHS);

			//Reset Node recycle time to either BASE or beam duration.
			GameObjectPtr myOwner = ObjectManager->getByWatchID(ownerWID);
			if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
				myOwner->appearance->setWeaponNodeRecycle(sourceHS,(static_cast<WeaponBoltTypePtr>(getObjectType()))->beamDuration);
			else
				myOwner->appearance->setWeaponNodeRecycle(sourceHS,BASE_NODE_RECYCLE_TIME);
		}
		
		void connect (GameObjectPtr source, glm::vec3 targetLoc, WeaponShotInfo* shotInfo = nullptr, long sourceHS = 0, bool expandSalvo = true, bool sightPoint = false)
		{
			salvoId = 0; salvoPlace = salvoSize = 0;
			ownerWID = source->getWatchID();
			targetWID = 0;
			if (sightPoint) targetHotSpot = mc2::pilot::kSightPoint;
			else if (targetHotSpot == mc2::pilot::kSightPoint) targetHotSpot = 0;
			aimedTargetWID = 0;		// Pool reuse must not retain an aimed target.
			hotSpotNumber = sourceHS;
			
			setTargetPosition(targetLoc);
			
			if (shotInfo)
				weaponShot = *shotInfo;
			if (expandSalvo) splitSalvo(source, nullptr, sourceHS, 0);
				
			//Reset Node recycle time to either BASE or beam duration.
			GameObjectPtr myOwner = ObjectManager->getByWatchID(ownerWID);
			if ((static_cast<WeaponBoltTypePtr>(getObjectType()))->isBeam)
				myOwner->appearance->setWeaponNodeRecycle(sourceHS,(static_cast<WeaponBoltTypePtr>(getObjectType()))->beamDuration);
			else
				myOwner->appearance->setWeaponNodeRecycle(sourceHS,BASE_NODE_RECYCLE_TIME);
		}

		void splitSalvo(GameObjectPtr source, GameObjectPtr dest, long sourceHS, long targetHS);

		// Per-missile hit roll (OWNER-FB-1218): how many missiles of the rack hit, drawing rack-1 extra rolls from the sim stream after
		// the shot's own roll. nullopt = this shot keeps the stock single roll (not a missile rack, Streak, defensive, rack of one, or
		// multiplayer, whose fire chunk cannot carry a partial salvo).
		struct SalvoOutcome { long hits = 0; long rack = 0; };
		static std::optional<SalvoOutcome> rollMissileSalvo (long masterId, long hitRoll, long attackChance);
		// Transient, never saved: the hits of the salvo whose head bolt connects next (consumed by that bolt's splitSalvo).
		static void setSalvoPlan (std::optional<long> hits) { pendingSalvoHits = hits; }
		static inline std::optional<long> pendingSalvoHits{};

		// fireWeapon calls after connect() resets the flag, only for gated successful aimed hits.
		void setAimedTarget (GameObjectWatchID tgtWID)
		{
			aimedTargetWID = tgtWID;
		}

		// Delivers weaponShot to the aimed target on arrival (single-player only).
		// True requires a cosmetic (zero-damage) explosion to avoid duplicate damage.
			bool deliverAimedAreaHit (CarnagePtr explosion);

		virtual void Save (PacketFilePtr file, long packetNum);

		void Load (WeaponBoltData *data, GameObjectWatchID savedAimedTarget = 0);

		void CopyTo (WeaponBoltData *data);

		void finishNow (void);

		bool isMissileMaster (void) const
		{
			return weaponBoltMasterIdInRange(weaponShot.masterId, MasterComponent::numComponents) &&
				MasterComponent::masterList[weaponShot.masterId].getForm() == COMPONENT_FORM_WEAPON_MISSILE;
		}

        // Slot generations distinguish pool reuse without changing combat or save records.
        mc2::CombatTrace combatTrace;
        mc2::combat::RetireDeadline retireDeadline;
        // Transient presentation stamp; excluded from WeaponBoltData and simulationHash.
        uint32_t salvoId = 0;
        int salvoPlace = 0;
        int salvoSize = 0;
		bool presentationStarted = false;
		double muzzleStartTime = 0.0;              // scenarioTime at the first presentation frame (render only; not saved)
		bool presentationImpactStarted = false;
		glm::vec3 visualPosition = glm::vec3(0.0f);
		glm::vec3 launchPoint = glm::vec3(0.0f);   // the drawn hardpoint at the frame the rocket first drew (render only; not saved)
		bool launchDrawn = false;                  // it has left the rack: launchPoint stays
		glm::vec3 visualOrigin = glm::vec3(0.0f);       // the owner's live hardpoint this presentation frame (render only; not saved)
		glm::vec3 launchDrawOffset = glm::vec3(0.0f);   // live hardpoint minus the simulated launch point when drawing began (render only; not saved)
		glm::vec3 drawVertices[4] = {};                 // laserVertices built from the drawn hardpoint (render only; the saved laserVertices keep the simulated origin)
		glm::vec3 drawSide[4] = {};
		bool hasVisualOrigin = false;
        void armRetireDeadline();
        void traceRetireDeadline(std::string_view reason, std::string_view metadata);
        void traceCombat(std::string_view event, std::string_view reason = "",
                         GameObjectPtr target = nullptr, const WeaponShotInfo* shot = nullptr);
        void traceCombatRetire(std::string_view reason);
        void submitDamage(GameObjectPtr target);
        void applySoftSplash(const glm::vec3& at, GameObjectWatchID directWID);

};

//---------------------------------------------------------------------------
#endif





























