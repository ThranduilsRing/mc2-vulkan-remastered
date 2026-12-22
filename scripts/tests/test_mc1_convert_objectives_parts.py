"""Tests for tools.mc1_convert objectives and parts (T19, T20)."""

import json
import os
from pathlib import Path

import pytest

from tools.mc1_convert import objectives, parts
from tools.mc1_convert.errors import ConvertError
from tools.mc1_convert.fit import parse_fit, write_fit
from tools.mc1_convert.mission_src import Mc1Objective, read_mission
from tools.mc1_convert.placement import Anchor

SAMPLES = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
STAND_INS = json.loads((Path(__file__).parents[2] / "tools/mc1_convert/stand_ins.json").read_text())


def test_objective_blocks_synthetic():
    objs = [Mc1Objective(0, "A", 0, 0.0, 0, 100), Mc1Objective(1, "B", 1, 0.0, 0, 50)]
    doc = parse_fit(write_fit(objectives.objective_blocks(objs, {0: (1.0, 2.0)})))
    assert doc.get("Objectives Version", "Version") == 3
    assert doc.get("Team0Objective0", "Priority") == 1
    assert doc.get("Team0Objective1", "Priority") == 2
    assert doc.get("Team0Objective0", "DisplayMarker") is True
    assert doc.get("Team0Objective1", "DisplayMarker") is False
    c = doc.get("Team0Objective1Condition0", "FlagID")
    assert c == objectives.HOLD_FLAG
    assert doc.get("Team0Objective1Condition0", "ConditionSpecies") == 22


def test_static_markers_last_wins():
    src = ("x = getterrainobjectpartid(1,2); setObjectivePos(0,a,b,c);"
           "x = getterrainobjectpartid(3,4); setObjectivePos(0,a,b,c); setObjectivePos(1,a,b,c);")
    anchors = {(1, 2): Anchor(1, 2, (0, 0), 0, 0, 10.0, 20.0), (3, 4): Anchor(3, 4, (0, 0), 0, 0, 30.0, 40.0)}
    assert objectives.static_markers([src], anchors) == {0: (30.0, 40.0), 1: (30.0, 40.0)}


@pytest.fixture(scope="module")
def mission():
    p = SAMPLES / "missions" / "MIS0101.FIT"
    if not p.exists():
        pytest.skip(f"missing {p}")
    return read_mission(parse_fit(p.read_text(encoding="latin-1")))


def test_m0101_objectives(mission):
    blocks = objectives.objective_blocks(mission.objectives, {0: (448.0, 1344.0)})
    doc = parse_fit(write_fit(blocks))
    assert doc.get("Team0Objectives", "NumObjectives") == 3
    assert [o.points for o in mission.objectives] == [3000, 3000, 4000]
    assert doc.get("Team0Objective0", "Title").startswith("Destroy Camp Alpha HQ")
    assert doc.get("Team0Objective0", "MarkerX") == 448.0


def test_m0101_parts(mission):
    doc = parse_fit(write_fit(parts.warrior_part_blocks(mission, STAND_INS) + parts.group_blocks(mission)))
    assert doc.get("Warriors", "NumWarriors") == 20 and doc.get("Parts", "NumParts") == 20
    assert doc.get("Warrior1", "Brain") == "mc1_m0101uller"
    assert doc.get("Warrior18", "Brain") == "pbrain"
    assert doc.get("Warrior1", "Profile") == "pmwregular"
    p = doc.block("Part18")
    assert p["playerpart"].value is True and p["teamid"].value == 0
    assert (p["positionx"].value, p["positiony"].value) == (-3450.0, 2900.0)
    assert p["objectprofile"].value == "PM207300" and p["controldatatype"].value == 1
    assert p["squadnum"].value == 18 and list(p["indicesofalternatives"].value) == [-1] * 15
    assert list(doc.get("Commander0Group:0", "Mates")) == [18, 19, 20] + [0] * 9
    assert doc.get("Commander1Group:0", "Mates")[0] == 1


def test_unknown_profile_is_error(mission):
    with pytest.raises(ConvertError):
        parts.warrior_part_blocks(mission, {"profiles": {}, "pilots": {"*": "x"}})


def test_unlisted_profiles_fall_back_by_prefix():
    import json
    from pathlib import Path
    from tools.mc1_convert.parts import _profile
    si = json.loads((Path(__file__).parents[2] / "tools/mc1_convert/stand_ins.json").read_text())
    assert _profile(si, "PM999900")["csv"] == "Werewolf"
    for name in ("PV99900", "PE000003", "trainone", "engine"):
        assert _profile(si, name)["profile"].lower() == "pv20500"


def test_groups_past_the_engine_limit_are_folded_not_dropped():
    from types import SimpleNamespace
    from tools.mc1_convert.mission_src import Mc1Group
    m = SimpleNamespace(groups=[Mc1Group(1, g, (g + 1,) + (0,) * 11) for g in range(22)], parts=[])
    blocks = parts.group_blocks(m)
    assert [b[0] for b in blocks][-1] == "Commander1Group:15" and len(blocks) == 16
    assert sorted(x for _, kv in blocks for _t, _k, v in kv for x in v if x) == list(range(1, 23))   # every member kept


def test_static_markers_literal_and_unit_forms():
    # mission 2_1: literal coordinates win over the earlier anchor; getObjectPosition(unit id) moves with the unit
    src = ("x = getterrainobjectpartid(1,2); setObjectivePos(0,4650.0,-2400.0,0.0);"
           "setObjectivePos(1,a,b,c); getObjectPosition(512000,apoint); setObjectivePos(2,apoint[0],apoint[1],apoint[2]);")
    anchors = {(1, 2): Anchor(1, 2, (0, 0), 0, 0, 10.0, 20.0)}
    assert objectives.static_markers([src], anchors) == {0: (4650.0, -2400.0), 1: (10.0, 20.0)}


def test_team_colours_yours_blue_enemies_red():
    from types import SimpleNamespace as NS
    from tools.mc1_convert.parts import ENEMY_COLORS, PLAYER_COLORS, team_colors
    mine, ally, foe = NS(player_part=True, team_id=1), NS(player_part=False, team_id=1), NS(player_part=False, team_id=2)
    m = NS(parts=[mine, ally, foe])
    assert team_colors(m, mine) == PLAYER_COLORS and team_colors(m, ally) == PLAYER_COLORS
    assert team_colors(m, foe) == ENEMY_COLORS
