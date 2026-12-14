OBJECT_STATUS = {"NORMAL": 0, "STARTING_UP": 1, "SHUTTING_DOWN": 2, "SHUTDOWN": 3,
                 "DESTROYED": 4, "NONEXIST": 5, "INACTIVE": 6, "WITHDRAWN": 7, "DISABLED": 8}  # VERIFY vs misconst in S3
ALIVE_FOR_DEAD_OR_FLED: frozenset[str] = frozenset()
ALIVE_FOR_DEAD: frozenset[str] = frozenset()
FORCE_IDS = {"PLAYER_FORCE": 500, "CLAN_FORCE": 501, "ALLIED_FORCE": 502}
GROUP_BASES = {"PLAYER_LANCE0": 1, "CLAN_STAR0": 165}
MC1_ALIGNMENT = {"CLAN": -1, "NEUTRAL": 0, "INNER_SPHERE": 1}
MC2_ALIGNMENT = {"CLAN": 1, "NEUTRAL": -1, "INNER_SPHERE": 0}


def mc1_team_to_mc2(team_id: int) -> int:
    raise NotImplementedError
