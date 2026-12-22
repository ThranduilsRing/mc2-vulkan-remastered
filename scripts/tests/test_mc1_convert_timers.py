"""Tests for tools.mc1_convert.timers (lane 345): mission TimeLimit and per-objective limits."""

import os
from pathlib import Path

import pytest

from tools.mc1_convert import objectives, timers
from tools.mc1_convert.fit import parse_fit, write_fit
from tools.mc1_convert.fst import Mc1Fst
from tools.mc1_convert.mission_src import Mc1Objective, read_mission

MC1 = Path(os.environ.get("MC1_ROOT", "A:/Games/MechCommander"))
needs_mc1 = pytest.mark.skipif(not (MC1 / "MISSION.FST").exists(), reason="MC1 install not present")


class M:
    def __init__(self, time_left, objs):
        self.time_left = time_left
        self.objectives = [Mc1Objective(i, f"O{i}", 0, t, 0, 0) for i, t in enumerate(objs)]


def _blocks(m):
    return timers.add_objective_limits(objectives.objective_blocks(m.objectives, {}), m)


def test_mission_limit_field():
    assert timers.settings_fields(M(1200.0, [])) == [("TimeLimit", "1200.000000")]
    assert timers.settings_fields(M(-1.0, [])) == []


def test_objective_only_limit_becomes_the_mission_countdown():
    assert timers.settings_fields(M(-1.0, [900.0, -1.0, -1.0])) == [("TimeLimit", "900.000000")]
    assert timers.settings_fields(M(-1.0, [360.0, 900.0])) == [("TimeLimit", "900.000000")]


def test_objective_limit_becomes_failure_condition():
    doc = parse_fit(write_fit(_blocks(M(-1.0, [360.0, -1.0]))))
    assert doc.get("Team0Objective0", "NumFailureConditions") == 1
    assert doc.get("Team0Objective1", "NumFailureConditions") == 0
    assert doc.get("Team0Objective0FailureCondition0", "FailureConditionSpeciesString") == "ElapsedMissionTime"
    assert doc.get("Team0Objective0FailureCondition0", "FailureConditionSpecies") == 23
    assert doc.get("Team0Objective0FailureCondition0", "Time") == 360.0


def test_limit_equal_to_mission_limit_is_not_duplicated():
    assert timers.objective_limits(M(900.0, [900.0, 400.0])) == {1: 400.0}


@needs_mc1
def test_real_missions():
    fst = Mc1Fst.open(MC1 / "MISSION.FST")
    def read(s):
        return read_mission(parse_fit(fst.read(f"data/missions/{s}.fit").decode("latin-1")))
    assert timers.settings_fields(read("mis0505")) == [("TimeLimit", "1200.000000")]
    assert timers.settings_fields(read("mis0101")) == []
    assert timers.objective_limits(read("mis0206")) == {0: 360.0}
    assert timers.objective_limits(read("mis0304")) == {0: 900.0}
