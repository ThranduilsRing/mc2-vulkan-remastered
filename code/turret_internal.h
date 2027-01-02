// Shared surface of the Turret translation units (turret*.cpp).
//
// turret.cpp keeps the file-level turret state, construction, team queries, the render view, the lifecycle and the presentation lighting; the rest of the Turret
// implementation is split by responsibility.
#ifndef TURRET_INTERNAL_H
#define TURRET_INTERNAL_H

#include "tick_commit.h"
#include "unit_name_slot.h"

#ifndef MCLIB_H
#include <algorithm>
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include"mclib.h"
#endif
#include "warrior.h"
#include "component_rules.h"
#include "pilot_targeting.h"
#ifndef TURRET_H
#include"turret.h"
#endif
#ifndef GAMESOUND_H
#include"gamesound.h"
#endif
#ifndef SOUNDS_H
#include"sounds.h"
#endif
#ifndef MOVE_H
#include"move.h"
#endif
#ifndef COLLSN_H
#include"collsn.h"
#endif
#ifndef MECH_H
#include"mech.h"
#endif
#ifndef GVEHICL_H
#include"gvehicl.h"
#endif

#ifndef CARNAGE_H
#include"carnage.h"
#endif

#ifndef TEAM_H
#include"team.h"
#include"tacticaloverview.h"  // maskWorldBars: hide health bars in overview
#endif

#ifndef WEAPONFX_H
#include"weaponfx.h"
#endif

#ifndef WEAPONBOLT_H
#include"weaponbolt.h"
#endif

#ifndef MULTPLYR_H
#include"multplyr.h"
#endif

#ifndef MISSION_H
#include"mission.h"
#endif

#ifndef GAMELOG_H
#include"gamelog.h"
#endif

#include "../res/strings.res.h"
#include "../RenderCore/axis_convert.h"
#include "mc2fmt.h"
#include "called_shot_floor.h"
#include "game_rules.h"
//***************************************************************************

//extern float worldUnitsPerMeter;
//extern bool useSound;
//extern BOOL useOldProject;
//extern BOOL drawExtents;

extern float WeaponRange[NUM_FIRERANGES];
extern float WeaponFireModifiers[NUM_WEAPONFIRE_MODIFIERS];
extern float MaxVisualRadius;

//extern long ClusterSizeSRM;
//extern long ClusterSizeLRM;
//extern float				MaxVisualRadius;
//extern float				MetersPerCell;

extern GameLog* CombatLog;

extern void DebugWeaponFireChunk (WeaponFireChunkPtr chunk1, WeaponFireChunkPtr chunk2, GameObjectPtr attacker);
extern void LogWeaponFireChunk (WeaponFireChunkPtr chunk, GameObjectPtr attacker, GameObjectPtr target);

#endif
