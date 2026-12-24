"""MC2 Version-3 objective blocks for MC1 objectives owned by the mission script (T19).

Every objective carries one BooleanFlagIsSet condition on the hold flag. Nothing sets the flag,
so the engine leaves the objective UNDETERMINED until the ABL setObjectiveStatus resolves it
(code/objective_script_bridge.cpp).
"""

from __future__ import annotations

import re

from . import abl_text
from .fit import FitBlock
from .mission_src import Mc1Objective

HOLD_FLAG = "mc1_script_hold"
BOOLEAN_FLAG_IS_SET = 22
_INT = re.compile(r"^\s*(\d+)\s*$")
_NUM = re.compile(r"^\s*(-?\d+(?:\.\d*)?)\s*$")


def static_markers(include_srcs: list[str], anchors: dict) -> dict[int, tuple[float, float]]:
    """Objective index -> (x, y): the last static setObjectivePos wins (callers pass the mission module before its includes).

    Two static forms: literal coordinates (setObjectivePos(0,4650.0,-2400.0,0.0), mission 2_1) and the
    position of the last literal getTerrainObjectPartID. getObjectPosition of a literal unit id moves
    with the unit, so it clears the anchor. Without a marker the objective shows nowhere on the map.
    """
    markers: dict[int, tuple[float, float]] = {}
    for src in include_srcs:
        last = None
        for call in abl_text.find_calls(src):
            low = call.name.lower()
            if low == "getterrainobjectpartid" and len(call.args) == 2:
                m = [_INT.match(a) for a in call.args]
                if all(m):
                    last = anchors.get((int(m[0].group(1)), int(m[1].group(1))))
            elif low == "getobjectposition" and call.args and _INT.match(call.args[0]):
                last = None
            elif low == "setobjectivepos" and call.args:
                idx = _INT.match(call.args[0])
                if not idx:
                    continue
                xy = [_NUM.match(a) for a in call.args[1:3]]
                if len(xy) == 2 and all(xy):
                    markers[int(idx.group(1))] = (float(xy[0].group(1)), float(xy[1].group(1)))
                elif last is not None:
                    markers[int(idx.group(1))] = (last.x, last.y)
    return markers


def objective_blocks(objectives: list[Mc1Objective], markers: dict[int, tuple[float, float]]) -> list[FitBlock]:
    blocks: list[FitBlock] = [
        ("Objectives Version", [("ul", "Version", 3)]),
        ("Team0Objectives", [("ul", "NumObjectives", len(objectives) + 1)]),
        ("Team0BooleanFlags", []),
    ]
    for i, o in enumerate([*objectives, None]):   # the last goal is hidden: see mission_end
        end = o is None
        o = o or Mc1Objective(len(objectives), "Mission end", 0, 0.0, 0, 0)
        marker = markers.get(i)
        fields = [
            ("st", "Title", o.name), ("b", "TitleUseResourceString", False),
            ("st", "Description", o.name), ("b", "DescriptionUseResourceString", False),
            ("ul", "Priority", 1 if o.type == 0 else 2),
            ("ul", "ResourcePoints", o.points),
            ("b", "PreviousPrimaryObjectiveMustBeComplete", False),
            ("b", "AllPreviousPrimaryObjectivesMustBeComplete", False),
            ("b", "DisplayMarker", marker is not None),
            ("f", "MarkerX", marker[0] if marker else 0.0),
            ("f", "MarkerY", marker[1] if marker else 0.0),
            ("b", "HiddenTrigger", end),
            ("b", "ActivateOnFlag", False), ("st", "ActivateFlagID", "0"),
            ("b", "ResetStatusOnFlag", False), ("st", "ResetStatusFlagID", ""),
            ("ul", "NumConditions", 1), ("ul", "NumActions", 0),
            ("ul", "NumFailureConditions", 0), ("ul", "NumFailureActions", 0),
            ("st", "ObjectiveModel", ""), ("l", "ModelType", 0),
            ("l", "BaseColor", -1), ("l", "HighlightColor", -1), ("l", "HighlightColor2", -1),
            ("ul", "ModelID Version", 2), ("l", "ModelID", 0), ("f", "ModelScale", 1.0),
        ]
        blocks.append((f"Team0Objective{i}", fields))
        blocks.append((f"Team0Objective{i}Condition0", [
            ("ul", "ConditionSpecies", BOOLEAN_FLAG_IS_SET),
            ("st", "ConditionSpeciesString", "BooleanFlagIsSet"),
            ("st", "FlagID", HOLD_FLAG), ("b", "Value", True),
        ]))
    return blocks


def mission_end(src: str, goal: int) -> str:
    """The script resolves the hidden goal with the mission's result. The engine shows the results page and fades to black once every
    primary goal is resolved; without this one it did so while the script still waited for a secondary goal, and never came back."""
    for result, status in (("PLAYER_WIN_BIG", "SUCCESS"), ("PLAYER_LOST_BIG", "FAILED")):
        src, n = re.subn(rf"(?i)^([ \t]*)(ScenarioResult\s*=\s*{result}\s*;)", rf"\1SetObjectiveStatus({goal},{status});\n\1\2", src, flags=re.M)
        if n != 1:
            raise ValueError(f"the mission script sets {result} {n} times, expected once")
    return src
