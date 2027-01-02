#pragma once

// The field rows of ONE chosen step: what the five replay hashes folded, value by value.
// Read-only and gate-free; sim_identity.cpp decides the step (MC2_SIM_IDENTITY_DETAIL_TICK) and calls emit().

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#include "../mclib/sim_identity.h"

namespace mc2::simid_detail {

// Where one mover's animation bytes sit in the animation archive: whole state, root+heading, nodes, shape nodes, hits, cockpit.
struct AnimMarks {
    std::int32_t index = 0;
    std::int32_t id = 0;
    std::size_t at[7] = {};
};

struct Inputs {
    std::uint64_t turn = 0;
    // Sorted exactly as the digests sorted them.
    std::span<const mc2_sim_identity::MoverRecord> movers;
    std::span<const mc2_sim_identity::ObjectRecord> objects;
    std::span<const mc2_sim_identity::AblRecord> abl;
    std::uint64_t sceneryHash = 0, combatHash = 0, vtolHash = 0, objectHash = 0;
    std::span<const AnimMarks> anim;
    std::span<const std::uint8_t> animBytes;
    std::uint64_t animHash = 0;
    std::uint32_t animRngState = 0;
    std::uint64_t animRngDraws = 0, simRandomDraws = 0;
    std::uint32_t simRngState = 0;
    std::uint64_t rngHash = 0;
};

// One `[SIMID part] ...` row per folded field, parts in the order the replay writes them.
void emit(const Inputs& in, std::FILE* out);

}
