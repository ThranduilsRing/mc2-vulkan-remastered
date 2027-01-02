// Shared surface of the GameObject translation units (gameobj*.cpp).
//
// gameobj.cpp keeps the object base class lifecycle, the destroy instrumentation, the chunk report buffer and the class name table; the rest of the GameObject
// implementation is split by responsibility.
#ifndef GAMEOBJ_INTERNAL_H
#define GAMEOBJ_INTERNAL_H

#include "math/sim_math.h"
#include "tick_commit.h"

#include <algorithm>
#ifndef MCLIB_H
#include <atomic>
#include "terrain_part_chunk.h"
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include"mclib.h"
#include "gos_crashbundle.h"
#include"terrain_runtime.h"
#endif
#include "warrior.h"

#ifndef GAMEOBJ_H
#include"gameobj.h"
#endif

#include"appearance_owner.h"
#include"object_zero_new.h"
static_assert(sizeof(std::unique_ptr<Appearance>) == sizeof(Appearance*), "appearanceOwner must use the default deleter");
#include "../GameOS/gameos/utils/mc2log.h"

#ifndef CARNAGE_H
#include"carnage.h"
#endif

#ifndef TEAM_H
#include"team.h"
#endif
#include "objective_script_bridge.h"

#ifndef OBJTYPE_H
#include"objtype.h"
#endif

#ifndef OBJMGR_H
#include"objmgr.h"
#endif

#ifndef DOBJNUM_H
#include"dobjnum.h"
#endif

#ifndef MOVE_H
#include"move.h"
#endif

#ifndef CMPONENT_H
#include"cmponent.h"
#endif

#ifndef CONTACT_H
#include"contact.h"
#endif

#ifndef UNITDESG_H
#include"unitdesg.h"
#endif

#ifndef MULTPLYR_H
#include"multplyr.h"
#endif

#ifndef MOVER_H
#include"mover.h"
#endif

#ifndef TURRET_H
#include"turret.h"
#endif

#ifndef GAMELOG_H
#include"gamelog.h"
#include"gos_profiler.h"
#endif

#ifndef COMNDR_H
#include"comndr.h"
#endif

#include <stdlib.h>
#include <stdio.h>   // printf, fflush
#include <stdint.h>
#include "../GameOS/gameos/diagnostic_trace.h"   // COMBAT-TRACE-1: weapon-fire JSONL events
#include "Gates/gate.h"
#include "mc2fmt.h"
#include "game_rules.h"   // ACCESS-12 DamageTaken assist

//---------------------------------------------------------------------------
extern GameLog* CombatLog;

extern MissionMapPtr GameMap;
extern float metersPerWorldUnit;
extern float worldUnitsPerMeter;

extern TeamPtr homeTeam;
extern float MechClassWeights[std::to_underlying(NUM_MECH_CLASSES)];

extern char* ExceptionGameMsg;
extern char ChunkDebugMsg[5120];

//---------------------------------------------------------------------------
// Tier-1 instrumentation (stability spec §3.1-3.4)
//---------------------------------------------------------------------------
// Defined at file scope in mclib/tgl.cpp:3718.
extern std::atomic<uint32_t> g_mc2FrameCounter;

extern float maxVisualRange;
extern long	visualRangeTable[];

float applyDifficultyWeapon (float dmg, bool isPlayer);

//***************************************************************************
// WEAPONFIRECHUNK class
//***************************************************************************

constexpr int WEAPONFIRECHUNK_HIT_BITS = 1;
constexpr int WEAPONFIRECHUNK_WEAPON_BITS = 5;
constexpr int WEAPONFIRECHUNK_TARGETTYPE_BITS = 2;
constexpr int WEAPONFIRECHUNK_ENTRYQUAD_BITS = 2;
constexpr int WEAPONFIRECHUNK_HITLOCATION_BITS = 4;
constexpr int WEAPONFIRECHUNK_MOVERINDEX_BITS = 7;
constexpr int WEAPONFIRECHUNK_CELLPOS_BITS = 10;
constexpr int WEAPONFIRECHUNK_MISSILES_BITS = 4;
constexpr int WEAPONFIRECHUNK_TARGETID_BITS = 20;
constexpr int WEAPONFIRECHUNK_SPECIALTYPE_BITS = 2;
constexpr int WEAPONFIRECHUNK_SPECIALID_BITS = 8;

constexpr int WEAPONFIRECHUNK_HIT_MASK = 0x00000001;
constexpr int WEAPONFIRECHUNK_WEAPON_MASK = 0x0000001F;
constexpr int WEAPONFIRECHUNK_TARGETTYPE_MASK = 0x00000003;
constexpr int WEAPONFIRECHUNK_ENTRYQUAD_MASK = 0x00000003;
constexpr int WEAPONFIRECHUNK_HITLOCATION_MASK = 0x0000000F;
constexpr int WEAPONFIRECHUNK_MOVERINDEX_MASK = 0x0000007F;
constexpr int WEAPONFIRECHUNK_TERRAINBLOCK_MASK = 0x000000FF;
constexpr int WEAPONFIRECHUNK_TERRAINVERTEX_MASK = 0x000001FF;
constexpr int WEAPONFIRECHUNK_TERRAINITEM_MASK = 0x00000007;
constexpr int WEAPONFIRECHUNK_TRAIN_MASK = 0x000000FF;
constexpr int WEAPONFIRECHUNK_TRAINCAR_MASK = 0x000000FF;
constexpr int WEAPONFIRECHUNK_CELLPOS_MASK = 0x000003FF;
constexpr int WEAPONFIRECHUNK_MISSILES_MASK = 0x0000000F;
constexpr int WEAPONFIRECHUNK_TARGETID_MASK = 0x000FFFFF;
constexpr int WEAPONFIRECHUNK_SPECIALTYPE_MASK = 0x00000003;
constexpr int WEAPONFIRECHUNK_SPECIALID_MASK = 0x000000FF;

constexpr int WEAPONFIRECHUNK_TARGET_MOVER = 0;
constexpr int WEAPONFIRECHUNK_TARGET_TERRAIN = 1;
constexpr int WEAPONFIRECHUNK_TARGET_SPECIAL = 2;
constexpr int WEAPONFIRECHUNK_TARGET_LOCATION = 3;

constexpr int WEAPONFIRECHUNK_SPECIAL_CAMERADRONE = 0;

// One buffer for both chunk reports; beginChunkReport empties it.
void beginChunkReport (void);

#endif
