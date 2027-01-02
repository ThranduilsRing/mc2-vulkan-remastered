#pragma once
// The rule for a co-op match whose other player is gone: the host's game may go on alone. Pure; nothing calls it yet.
#include "runtime.h"
#include "../unit_owner.h"

// A reason added to StopReason without a decision here must not build (MSVC C4062, Clang and GCC -Wswitch), so the switch has no default.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic error "-Wswitch"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(error: 4062)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic error "-Wswitch"
#endif

namespace mc2::net::playon {
enum class After { Menu, PlayOn };

// committed: the first step has been committed and no terminal decision (result, agreed end) has been made. Being loaded is not enough:
// before the first committed step the two games have not yet shared a state to go on from.
// Desync stays Menu: the host's state may be the wrong one, and going on needs a restore to the last verified state that does not exist yet.
constexpr After afterStop(StopReason why, bool coopSeats, bool host, bool committed) {
    if (!coopSeats || !host || !committed) {
        switch (why) {
        case StopReason::Lost: case StopReason::Left: case StopReason::Desync: case StopReason::Version: case StopReason::Fault:
        case StopReason::Self: case StopReason::LoadStall: case StopReason::PeerStall: case StopReason::Unconfirmed:
            return After::Menu;
        }
        return After::Menu;
    }
    switch (why) {
    case StopReason::Left: case StopReason::Lost: case StopReason::PeerStall:
        return After::PlayOn;
    case StopReason::Desync: case StopReason::Version: case StopReason::Fault: case StopReason::Self:
    case StopReason::LoadStall: case StopReason::Unconfirmed:
        return After::Menu;
    }
    return After::Menu;
}

// Once the guest is gone their units belong to the host's commander; every other id, including the none of an unset seat, stays.
constexpr int commanderAfter(int commander, const owner::Seats& seats) {
    const int guest = seats.commander[1];
    if (guest == owner::none || commander != guest) return commander;
    return seats.commander[0];
}
}

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
