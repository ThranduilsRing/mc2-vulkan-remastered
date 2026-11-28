#pragma once

// Values are persisted in MoverData; never renumber existing causes.
// Kept an unscoped enum: moved out of code/mover.h with its cxx17 LG14 baseline allowance (users store it as int).
enum DeathCause
{
    DEBUGGER_DEATH = 0,
    ENGINE_DEATH = 1,
    PILOT_DEATH = 2,
    EJECTION_DEATH = 3,
    UNDETERMINED_DEATH = 4,
    POWER_USED_UP = 5,
    CORE_EXPLOSION_DEATH = 6,
    SELF_DESTRUCT_DEATH = 7
};

namespace mc2wreck {
constexpr bool salvageable(bool disabled, bool destroyed, int cause, bool salvageAll = false)
{
    return cause != CORE_EXPLOSION_DEATH && cause != SELF_DESTRUCT_DEATH &&
        disabled && (!destroyed || salvageAll);
}

// Why a salvage-craft recovery of a mech is refused (None = allowed). One predicate backs the
// hover cursor, the click and the recovery mover's SALVAGE order so they cannot disagree.
enum class RecoverRefusal { None, NotMech, NotDisabled, Destroyed, Reactor, SelfDestruct };

constexpr RecoverRefusal recoverRefusal(bool isMech, bool disabled, bool destroyed, int cause)
{
    if (!isMech) return RecoverRefusal::NotMech;
    if (destroyed) return RecoverRefusal::Destroyed;
    if (!disabled) return RecoverRefusal::NotDisabled;
    if (cause == CORE_EXPLOSION_DEATH) return RecoverRefusal::Reactor;
    if (cause == SELF_DESTRUCT_DEATH) return RecoverRefusal::SelfDestruct;
    return RecoverRefusal::None;
}

constexpr bool recoverable(bool isMech, bool disabled, bool destroyed, int cause)
{
    return recoverRefusal(isMech, disabled, destroyed, cause) == RecoverRefusal::None;
}

constexpr const char* recoverRefusalText(RecoverRefusal r)
{
    switch (r) {
        case RecoverRefusal::NotMech: return "Salvage craft can only recover BattleMechs";
        case RecoverRefusal::NotDisabled: return "Mech is not disabled - nothing to recover";
        case RecoverRefusal::Destroyed: return "Wreck destroyed - cannot be recovered";
        case RecoverRefusal::Reactor: return "Reactor breach - wreck cannot be recovered";
        case RecoverRefusal::SelfDestruct: return "Self-destructed - wreck cannot be recovered";
        default: return "";
    }
}

// Bounded replacement for `while (recover() == false);`. True when `step` reported done within
// maxSteps; false on overrun (caller refunds and skips).
template <class Step>
bool recoverBounded(Step step, int maxSteps = 256)
{
    for (int i = 0; i < maxSteps; ++i)
        if (step()) return true;
    return false;
}

// gamesys.fit recover tuning: non-finite or non-positive values would stall recovery forever.
constexpr bool recoverTuningValid(float amount, float cost)
{
    return amount > 0.0f && cost > 0.0f && amount < 1e9f && cost < 1e9f;
}

// A replacement hulk is already posed. Without one, keep evaluating the
// original fall/death animation (including imported per-actor skin palettes).
constexpr bool animate(bool destroyed, bool replacementHulk)
{
    return !destroyed || !replacementHulk;
}
}
