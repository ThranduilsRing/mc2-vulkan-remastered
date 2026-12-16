"""MC2 Version-3 objective blocks for MC1 objectives owned by the mission script (T19).

Every objective carries one BooleanFlagIsSet condition on the hold flag. Nothing sets the flag,
so the engine leaves the objective UNDETERMINED until the ABL setObjectiveStatus resolves it
(code/objective_script_bridge.cpp).
"""

from __future__ import annotations

import re
from dataclasses import dataclass

from . import abl_text
from .fit import FitBlock
from .mission_src import Mc1Objective
from .manifest import CompatibilityIssue

HOLD_FLAG = "mc1_script_hold"
BOOLEAN_FLAG_IS_SET = 22
_INT = re.compile(r"^\s*(\d+)\s*$")


def static_markers(include_srcs: list[str], anchors: dict) -> dict[int, tuple[float, float]]:
    """Objective index -> (x, y): the last setObjectivePos after a literal getTerrainObjectPartID wins."""
    markers: dict[int, tuple[float, float]] = {}
    for src in include_srcs:
        last = None
        for call in abl_text.find_calls(src):
            low = call.name.lower()
            if low == "getterrainobjectpartid" and len(call.args) == 2:
                m = [_INT.match(a) for a in call.args]
                if all(m):
                    last = anchors.get((int(m[0].group(1)), int(m[1].group(1))))
            elif low == "setobjectivepos" and call.args and last is not None:
                idx = _INT.match(call.args[0])
                if idx:
                    markers[int(idx.group(1))] = (last.x, last.y)
    return markers


def objective_blocks(objectives: list[Mc1Objective], markers: dict[int, tuple[float, float]]) -> list[FitBlock]:
    blocks: list[FitBlock] = [
        ("Objectives Version", [("ul", "Version", 3)]),
        ("Team0Objectives", [("ul", "NumObjectives", len(objectives))]),
        ("Team0BooleanFlags", []),
    ]
    for i, o in enumerate(objectives):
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
            ("b", "HiddenTrigger", False),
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


# TODO(MC1-11): Represent authored objective semantics before translating them.
@dataclass(frozen=True)
class ObjectivePolicy:
    """Source objective type, initial status and timer with explicit support gaps."""

    source_index: int
    source_type: int
    initial_status: int
    time_left: float
    hidden: bool | None
    issues: tuple[CompatibilityIssue, ...]


def classify_objective(objective: Mc1Objective) -> ObjectivePolicy:
    """Reserve lossless objective classification without changing emitted blocks."""
    # TODO(MC1-11): Inventory timers, hidden types and unsupported initial states.
    raise NotImplementedError("MC1-11")
