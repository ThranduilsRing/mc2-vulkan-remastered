"""Owning team for MC1 terrain objects that fight (lane 165).

MC1 .obj records carry no team, and MC2 applies the pak record's teamId to a turret at load
(objmgr.cpp TURRET case: setTeamId(objData->teamId)). Emitting -1 left mis0101's five laser turrets
neutral and silent although the briefing warns of "automated turret defenses". Turrets (MC1 class 21:
canturt/mslturt/lasturt/pop*/xturret_sl) go to the mission's enemy team: the team of most non-player parts.
Gates (class 22) keep -1 until their owner is known (a team-owned gate opens only for its team).
"""

from __future__ import annotations

from collections import Counter

TURRET_CLASS = 21
NEUTRAL = -1


def enemy_team(mission) -> int:
    player = {p.team_id for p in mission.parts if p.player_part}
    teams = Counter(p.team_id for p in mission.parts if not p.player_part and p.team_id not in player)
    return teams.most_common(1)[0][0] if teams else NEUTRAL


def object_team(mc1_id: int, stand_ins: dict, enemy: int, overrides: dict | None = None) -> int:
    name = stand_ins.get("object_names", {}).get(str(mc1_id))
    if not name or int(name[1]) != TURRET_CLASS:
        return NEUTRAL
    return int((overrides or {}).get("turret_team", enemy))
