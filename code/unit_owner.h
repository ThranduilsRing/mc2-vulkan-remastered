// Who commands a unit when two people play one side (co-op). Header-only, no engine headers: tests/unit/test_unit_owner.cpp runs the
// code the game runs. The simulation step asks only isPlayer(): its answer is the same on every PC. "Is it mine" differs per PC and
// lives in unit_owner_local.h, which no step file includes.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace mc2::owner {
inline constexpr int commanderCount = 8;   // MAX_COMMANDERS (unitdesg.h); combat_sim_hash.cpp asserts they agree
inline constexpr int seatCount = 2;        // seat 0 = host, seat 1 = guest
inline constexpr int none = -1;

// Scripts name commander 0 as the player lances, 1 as the Clan stars and 2 as the allied lances (ablmc2_objects.cpp, unitdesg.h),
// whether or not the mission has parts for them. A second human commander never takes one of these.
constexpr bool scriptIdentity(int commander) { return commander >= 0 && commander <= 2; }

// The guest's commander: the lowest id above the script identities that no part of the mission names (bit n of the mask = a part
// names commander n). none = this mission cannot take a second commander; the match is refused before loading.
constexpr int guestCommander(std::uint32_t partCommanderMask) {
    for (int id = 0; id < commanderCount; ++id)
        if (!scriptIdentity(id) && !(partCommanderMask & (1u << id))) return id;
    return none;
}

struct Seats {
    std::array<std::int32_t, seatCount> commander{0, none};   // solo, and a match where both still share commander 0: {0, none}
    constexpr bool valid() const {
        return commander[0] == 0 &&
            (commander[1] == none || (commander[1] > 0 && commander[1] < commanderCount && !scriptIdentity(commander[1])));
    }
    // A human commands this commander.
    constexpr bool isPlayer(int commanderId) const {
        return commanderId >= 0 && (commanderId == commander[0] || commanderId == commander[1]);
    }
    // The seat that commands it; none for an enemy, an ally or a neutral.
    constexpr int seatOf(int commanderId) const {
        for (int seat = 0; seat < seatCount; ++seat)
            if (commanderId >= 0 && commander[seat] == commanderId) return seat;
        return none;
    }
    constexpr bool operator==(const Seats&) const = default;
};

// Both seats of a mission whose parts name the commanders in the mask; false (seats untouched) when it has no free commander.
constexpr bool pairSeats(std::uint32_t partCommanderMask, Seats& seats) {
    const int guest = guestCommander(partCommanderMask);
    if (guest == none) return false;
    seats.commander = {0, guest};
    return true;
}

// The commander table of a co-op mission reaches the authored last id, or the guest's when that is higher.
constexpr int lastCommander(int authoredLast, const Seats& seats) {
    return seats.commander[1] > authoredLast ? seats.commander[1] : authoredLast;
}
// A commander the load creates for the guest: the guest's own id, and the ids above the authored last that lie below it.
constexpr bool addedForCoop(int commander, int authoredLast, const Seats& seats) {
    const int guest = seats.commander[1];
    if (guest == none) return false;
    return commander == guest || (commander > authoredLast && commander <= guest);
}

// The seats of the running mission. Written only between missions, from the deployment both PCs agreed on.
inline Seats& matchSeats() { static Seats seats; return seats; }
inline bool isPlayer(int commanderId) { return matchSeats().isPlayer(commanderId); }

// What the state hash holds about owners: the seat table once per step, and for every mover who commands it, its team and group,
// and the two flags that decide whether it counts as a player unit (objectives, mission end).
template<class Archive> void seatFields(Archive& state, Seats seats) {
    state(seats.commander[0], seats.commander[1]);
}
template<class Archive> void ownerFields(Archive& state, std::int32_t commander, std::int32_t team, std::int32_t group, bool onGui, bool awake) {
    state(commander, team, group, onGui, awake);
}
// Who is in a group and who leads it: part ids (a watch id is handed out on first use, and the hash must not cause that).
template<class Archive> void groupFields(Archive& state, std::int32_t commander, std::int32_t group, std::int32_t point, const std::vector<std::int32_t>& members) {
    std::int32_t count = static_cast<std::int32_t>(members.size());
    state(commander, group, point, count);
    for (std::int32_t member : members) state(member);
}
}
