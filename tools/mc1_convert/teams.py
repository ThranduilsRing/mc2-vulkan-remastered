"""Team, force, alignment, and object-status constants for MC1 -> MC2 conversion."""

from __future__ import annotations

from .errors import ConvertError

__all__ = [
    "OBJECT_STATUS",
    "ALIVE_FOR_DEAD_OR_FLED",
    "ALIVE_FOR_DEAD",
    "FORCE_IDS",
    "GROUP_BASES",
    "MC1_ALIGNMENT",
    "MC2_ALIGNMENT",
    "PLAYER_FORCE",
    "CLAN_FORCE",
    "ALLIED_FORCE",
    "PLAYER_LANCE0",
    "CLAN_STAR0",
    "ConvertError",
    "mc1_team_to_mc2",
    "remap_alignment_literal",
]

OBJECT_STATUS: dict[str, int] = {
    # misconst.abi OBJECT_STATUS_* (identical in MC1 and MC2; S3 verified 12-14)
    "NORMAL": 0,
    "DISABLED": 1,
    "DESTROYED": 2,
    "STARTING_UP": 3,
    "SHUTTING_DOWN": 4,
    "SHUTDOWN": 5,
    "WITHDRAWN": 6,
    "INACTIVE": 7,
    "NONEXIST": 8,
}

# The stock library isdeadorfled counts these statuses as alive.
ALIVE_FOR_DEAD_OR_FLED: frozenset[str] = frozenset(
    {
        "NORMAL",
        "STARTING_UP",
        "SHUTTING_DOWN",
        "SHUTDOWN",
        "NONEXIST",
        "INACTIVE",
    }
)

# The stock library isdead counts those statuses plus WITHDRAWN as alive.
ALIVE_FOR_DEAD: frozenset[str] = frozenset(
    {
        "NORMAL",
        "STARTING_UP",
        "SHUTTING_DOWN",
        "SHUTDOWN",
        "NONEXIST",
        "INACTIVE",
        "WITHDRAWN",
    }
)

FORCE_IDS: dict[str, int] = {
    "PLAYER_FORCE": 500,
    "CLAN_FORCE": 501,
    "ALLIED_FORCE": 502,
}

GROUP_BASES: dict[str, int] = {
    "PLAYER_LANCE0": 1,
    "CLAN_STAR0": 165,
}

PLAYER_FORCE: int = FORCE_IDS["PLAYER_FORCE"]
CLAN_FORCE: int = FORCE_IDS["CLAN_FORCE"]
ALLIED_FORCE: int = FORCE_IDS["ALLIED_FORCE"]

PLAYER_LANCE0: int = GROUP_BASES["PLAYER_LANCE0"]
CLAN_STAR0: int = GROUP_BASES["CLAN_STAR0"]

MC1_ALIGNMENT: dict[str, int] = {
    "CLAN": -1,
    "NEUTRAL": 0,
    "INNER_SPHERE": 1,
}

MC2_ALIGNMENT: dict[str, int] = {
    "CLAN": 1,
    "NEUTRAL": -1,
    "INNER_SPHERE": 0,
}

# MC1 FIT TeamID: 0 = IS (player), 1 = CLAN, 2 = ALLIED.
# The MC2 engine folds team 2 into 0 for single player.
_MC1_TEAM_TO_MC2: dict[int, int] = {
    0: 0,
    1: 1,
    2: 0,
}

_MC1_ALIGNMENT_BY_VALUE: dict[int, str] = {
    value: name for name, value in MC1_ALIGNMENT.items()
}


def mc1_team_to_mc2(team_id: int) -> int:
    """Map an MC1 FIT TeamID to its MC2 team id.

    Raises ConvertError for any value other than 0, 1, or 2.
    """
    try:
        return _MC1_TEAM_TO_MC2[team_id]
    except (KeyError, TypeError):
        raise ConvertError(f"unknown MC1 FIT TeamID: {team_id!r}") from None


def remap_alignment_literal(mc1_value: int) -> int:
    """Map an MC1 numeric alignment value to MC2, via the alignment name.

    Raises ConvertError if the MC1 value is unknown.
    """
    try:
        name = _MC1_ALIGNMENT_BY_VALUE[mc1_value]
    except (KeyError, TypeError):
        raise ConvertError(f"unknown MC1 alignment value: {mc1_value!r}") from None
    return MC2_ALIGNMENT[name]
