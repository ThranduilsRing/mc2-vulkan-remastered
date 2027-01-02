// "Is this unit mine": input, HUD and sound only. The answer differs per PC, so a simulation step file must never include this
// header; it asks mc2::owner::isPlayer (unit_owner.h) instead.
#pragma once
#include "unit_owner.h"

namespace mc2::owner {
constexpr bool mine(const Seats& seats, int localSeat, int commanderId) {
    return localSeat >= 0 && localSeat < seatCount && commanderId >= 0 && seats.commander[localSeat] == commanderId;
}
// Whose units this PC's unit bar holds: with co-op seats the local seat's commander, otherwise the home commander.
constexpr bool onLocalBar(const Seats& seats, bool coopSeats, int localSeat, int homeCommander, int commanderId) {
    return coopSeats ? mine(seats, localSeat, commanderId) : commanderId == homeCommander;
}
}
