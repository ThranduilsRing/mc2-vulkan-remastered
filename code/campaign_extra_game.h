#pragma once
#include "campaign_extra.h"

class BattleMech;

namespace mc2::extra {
Damage damageOf( BattleMech& mech );            // what the mission left
void apply( const Damage& damage, long mover ); // the mover starts the mission with it
}
