//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef TRIGGER_H
#include"trigger.h"
#include <utility>
#endif

#ifndef MOVER_H
#include"mover.h"
#endif

#include "../GameOS/gameos/utils/mc2log.h"

//***************************************************************************



//---------------------------------------------------------------------------



//---------------------------------------------------------------------------

void DEBUGWINS_print (char* s, long window);

void TriggerAreaManager::setHit (MoverPtr mover) {

	if (!mover)
		return;
	for (long i = 0; i < MAX_TRIGGER_AREAS; i++) {
		if (triggerAreas[i].type == static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
			continue;
		const bool wasHit = triggerAreas[i].hit;
		if (mover->cellPositionRow >= triggerAreas[i].dim[0])
			if (mover->cellPositionRow < triggerAreas[i].dim[2])
				if (mover->cellPositionCol >= triggerAreas[i].dim[1])
					if (mover->cellPositionCol < triggerAreas[i].dim[3])
						switch (static_cast<TriggerAreaType>(triggerAreas[i].type)) {
							case TRIGGER_AREA_MOVER:
								if (triggerAreas[i].param > 0) {
									if (mover->getWatchID() == triggerAreas[i].param)
										markHit(i);
									}
								else
									markHit(i);
								break;
							case TRIGGER_AREA_TEAM:
								if (mover->getTeamId() == triggerAreas[i].param) {
									markHit(i);
								//sprintf(s, "AREA HIT: %d", i);
								//DEBUGWINS_print(s, 0);
								}
								break;
							case TRIGGER_AREA_GROUP:
								if (mover->getGroupId() == triggerAreas[i].param)
									markHit(i);
								break;
							case TRIGGER_AREA_COMMANDER:
								if (mover->getCommanderId() == triggerAreas[i].param)
									markHit(i);
								break;
						}
		if (!wasHit && triggerAreas[i].hit)
			MC2_LOG(Sim, Info, "trigger area {} hit: type {} param {} by watch {} at cell {},{}", i, static_cast<int>(triggerAreas[i].type),
				triggerAreas[i].param, mover->getWatchID(false), mover->cellPositionRow, mover->cellPositionCol);
	}
}

//***************************************************************************
