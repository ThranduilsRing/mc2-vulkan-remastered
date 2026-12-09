#ifndef OBJECTAPPEARANCE_H
#define OBJECTAPPEARANCE_H
/*************************************************************************************************\
ObjectAppearance.h	: Interface for the ObjectAppearance component, building and tree appearance
							keep their common elements here
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef APPEARANCE_H
#include"appear.h"
#endif

#ifndef DSTD_H
#include"dstd.h"
#endif

#ifndef OBJSTATUS_H
#include"objstatus.h"
#endif

#include "mc2_czstring.h"
#include "sim_overlap.h"
#include<memory>
#include<string>

//*************************************************************************************************

// WEAPON TYPES
inline constexpr int MECH3D_WEAPONTYPE_NONE = -1;
inline constexpr int MECH3D_WEAPONTYPE_ANY = 0;
inline constexpr int MECH3D_WEAPONTYPE_MISSILE = 1;
inline constexpr int MECH3D_WEAPONTYPE_BALLISTIC = 2;
inline constexpr int MECH3D_WEAPONTYPE_NONENERGY = 3;
inline constexpr int MECH3D_WEAPONTYPE_ENERGY = 4;
inline constexpr int MECH3D_WEAPONTYPE_DIRECT = 5;
// NOTES:
// Each mech MUST have a place for each kind of weapon to fire.
// I.e. There must be at least one zero OR at least a 3 and 4 OR at least a 1, 2 and 4 or its an ERROR!!!!!!!!

struct _NodeData
{
	char 			*nodeId = nullptr;		//Used to determine where jumpjets, smoke and weapon fire come from.  A view of nodeName.
	long			weaponType = 0;			//What kind of weapon can use this node
	bool			isRArmNode = false;		//Used to stop firing from node when RArm is gone.
	bool			isLArmNode = false;		//Used to stop firing from node when LArm is gone.
	std::string		nodeName;				//Owns the node id text.

	// nodeId points into nodeName, so a node is neither copied nor moved: the owner builds the array once and fills each id with setNodeId.
	_NodeData (void) = default;
	_NodeData (const _NodeData&) = delete;
	_NodeData& operator= (const _NodeData&) = delete;

	void setNodeId (mc2::czstring name)
	{
		nodeName = name ? name : "";
		nodeId = nodeName.data();
	}
}; using NodeData = _NodeData;

/**************************************************************************************************
CLASS DESCRIPTION
ObjectAppearance:
**************************************************************************************************/
class ObjectAppearance: public Appearance
{
	public:

		float										lightIntensity;
		
		Stuff::Vector2DOf<long>						shapeMin;
		Stuff::Vector2DOf<long>						shapeMax;

		glm::vec3								position;
		float										rotation;
		long										selected; // actually a bit field...
		long										teamId = -1;   // no team until setObjectParameters / the extract commit: the draw indexes its colour tables by these
		long										homeTeamRelationship = 0;
		float										actualRotation;
		long										objectNameId;
		long										damage;
		long										pilotNameID;
		char										pilotName[32];


		long										paintScheme;
		MemoryPtr									fadeTable;

		void setDamage( int Damage ) // editor uses this... nobody else should
		{
			damage = Damage;
			barStatus = Damage ? 0 : 1;
			if (Damage)
				setObjStatus(OBJECT_STATUS_DESTROYED);		//Change the shape!!
			else
				setObjStatus(OBJECT_STATUS_NORMAL);		//Change the shape!!
		}

		virtual void setHighlightColor( long argb )
		{
			highlightColor = argb;
		}
	
		virtual long getObjectNameId ()
		{
			return objectNameId;
		}

		virtual ~ObjectAppearance(){}

		// The draw-only half of setObjectParameters for appearances the tick drives directly (buildings, trees): on the sim
		// worker the values wait in the pending copy and reach selected/teamId/homeTeamRelationship at the render extract,
		// so an overlapped draw never reads them mid-write. Everywhere else they land at once.
		void setDrawParameters (long sel, long team, long homeRelations)
		{
			if (mc2::overlap::onSimWorker())
			{
				pendingSelected_ = sel; pendingTeamId_ = team; pendingHomeRelation_ = homeRelations; pendingDraw_ = true;
				return;
			}
			selected = sel; teamId = team; homeTeamRelationship = homeRelations;
			pendingDraw_ = false;
		}
		void commitSimDrawState() override
		{
			if (!pendingDraw_) return;
			selected = pendingSelected_; teamId = pendingTeamId_; homeTeamRelationship = pendingHomeRelation_;
			pendingDraw_ = false;
		}

	protected:
		long	pendingSelected_ = 0, pendingTeamId_ = -1, pendingHomeRelation_ = 0;
		bool	pendingDraw_ = false;
		
		long	highlightColor;
		ObjectAppearance(){	highlightColor = 0; damage = 0; lightIntensity = rotation = 0.0; selected = 0; pilotName[0] = 0;}


		/*
	private:

		ObjectAppearance( const ObjectAppearance& bjectAppearance );
		ObjectAppearance& operator=( const ObjectAppearance& bjectAppearance );
		*/


};


//*************************************************************************************************
#endif  // end of file ( ObjectAppearance.h )
