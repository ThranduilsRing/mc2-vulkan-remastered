from __future__ import annotations

import inspect
import os
from pathlib import Path

import pytest

from tools.mc1_convert.fit import parse_fit

from tools.mc1_convert.errors import ConvertError

from tools.mc1_convert.mission_src import Mc1Group, read_mission


def _sample_path() -> Path:
    root = Path(os.environ.get("MC1_SAMPLES", "G:/mc2-tmp/mc1-convert/samples"))
    path = root / "missions" / "MIS0101.FIT"
    if not path.is_file():
        pytest.skip(f"MC1 sample missing: {path}")
    return path


def _load_sample_doc():
    path = _sample_path()
    text = path.read_text(encoding="latin-1")

    try:
        parameters = list(inspect.signature(parse_fit).parameters.values())
    except (TypeError, ValueError):
        parameters = []

    parameter_names = {parameter.name.lower() for parameter in parameters}
    text_hints = {
        "text",
        "content",
        "contents",
        "data",
        "string",
        "s",
        "raw_text",
        "fit_text",
    }
    path_hints = {
        "path",
        "filepath",
        "file_path",
        "filename",
        "file_name",
        "fname",
        "p",
    }

    if parameter_names & text_hints and not parameter_names & path_hints:
        attempts = [lambda: parse_fit(text)]
    elif parameter_names & path_hints:
        attempts = [
            lambda: parse_fit(path),
            lambda: parse_fit(str(path)),
            lambda: parse_fit(text),
        ]
    else:
        attempts = [
            lambda: parse_fit(path),
            lambda: parse_fit(str(path)),
            lambda: parse_fit(text),
        ]

    last_error: Exception | None = None
    for attempt in attempts:
        try:
            doc = attempt()
        except Exception as exc:
            last_error = exc
            continue

        if doc is None:
            continue

        try:
            read_mission(doc)
        except Exception as exc:
            last_error = exc
            continue

        return doc

    if last_error is not None:
        raise last_error

    pytest.fail("parse_fit did not return a readable mission document")


@pytest.fixture(scope="module")
def mission():
    return read_mission(_load_sample_doc())


def test_campaign_fields(mission):
    assert mission.script == "MIS0101"
    assert mission.map_file == "M0101"
    assert mission.briefing_file.lower() == "brf0101.txt"
    assert mission.max_tonnage == 85
    assert mission.allied_team is False


def test_objectives(mission):
    assert len(mission.objectives) == 3
    assert [objective.points for objective in mission.objectives] == [
        3000,
        3000,
        4000,
    ]
    assert (
        mission.objectives[0].name
        == "Destroy Camp Alpha HQ and Natural Gas Tower"
    )
    assert all(objective.type == 0 for objective in mission.objectives)
    assert all(
        objective.time_left == -1.0 for objective in mission.objectives
    )


def test_warriors(mission):
    assert len(mission.warriors) == 20
    assert mission.warriors[0].profile == "PMW00031"
    assert mission.warriors[0].brain == "m0101uller"
    assert mission.warriors[17].brain.lower() == "pbrain"  # warriors are 1-based in the FIT: pbrain is Warrior18-20


def test_parts(mission):
    assert len(mission.parts) == 20
    assert mission.parts[0].profile == "PM200400"
    assert mission.parts[0].x == 2834.0
    assert mission.parts[0].y == 2790.0

    part18 = mission.parts[17]
    assert part18.object_number == 44
    assert part18.player_part is True
    assert part18.team_id == 0
    assert part18.control_type == 2
    assert part18.x == -3450.0
    assert part18.y == 2900.0


def test_groups(mission):
    assert (
        Mc1Group(0, 0, (18, 19, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0))
        in mission.groups
    )

    groups_by_key = {
        (group.commander, group.group): group for group in mission.groups
    }
    assert groups_by_key[(1, 0)].mates[0] == 1


def test_drop_zones(mission):
    assert len(mission.drop_zones) == 1


class FakeDoc:
    """Minimal case-insensitive FIT document used for focused tests."""

    def __init__(self, blocks):
        self.blocks = {
            str(block).lower(): {
                str(key).lower(): value for key, value in values.items()
            }
            for block, values in blocks.items()
        }

    def get(self, block, key, default=None):
        return self.blocks.get(str(block).lower(), {}).get(
            str(key).lower(), default
        )

    def has_block(self, block):
        return str(block).lower() in self.blocks

    def get_block(self, block):
        return dict(self.blocks[str(block).lower()])


def test_missing_required_block_names_block():
    with pytest.raises(ConvertError) as excinfo:
        read_mission(FakeDoc({}))

    assert "Script" in str(excinfo.value)


def test_documented_defaults():
    doc = FakeDoc(
        {
            "Script": {"ScenarioScript": "TEST"},
            "Campaign": {
                "BriefingFile": "brief.txt",
                "MapFile": "MTEST",
            },
            "TerrainSystem": {"TerrainFileName": "terrain.dat"},
            "Objectives": {"NumObjectives": "0"},
            "Warriors": {"NumWarriors": "0"},
            "Parts": {"NumParts": "0"},
        }
    )

    mission = read_mission(doc)

    assert mission.max_tonnage == 0
    assert mission.allied_team is False
    assert mission.objectives == []
    assert mission.warriors == []
    assert mission.parts == []
    assert mission.groups == []
    assert mission.drop_zones == []
