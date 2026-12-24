#ifndef TACMAP_H
#define TACMAP_H
/*************************************************************************************************\
TacMap.h			: Interface for the TacMap component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

//*************************************************************************************************
#include"mclib.h"


inline constexpr unsigned int BUILDING_COLOR = 0xffff9f00;
/**************************************************************************************************
CLASS DESCRIPTION
TacMap:
**************************************************************************************************/
class TacMap
{
	public:

	TacMap();
	// Reset from the mission FIT on every load; absent in stock missions.
	static inline bool rotate45 = false;
	// A place on the map picture (0..1 across and down) of a mission whose picture stands on its corner.
	static void turn45( float& x, float& y ) { const float c = x, r = y; x = 0.5f + c - r; y = c + r - 0.5f; }

	static void worldToTacMap( glm::vec3& world, int xOffset, int yOffset, int xSize, int ySize, gos_VERTEX& tac );
	static void tacMapToWorld( const Stuff::Vector2DOf<long>& screen, int xSize, int ySize,  glm::vec3& world );

};


//*************************************************************************************************
#endif  // end of file ( TacMap.h )
