from dataclasses import dataclass
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from .fit import FitDoc


@dataclass(frozen=True)
class Mc1Objective:
    index: int
    name: str
    type: int
    time_left: float
    status: int
    points: int


@dataclass(frozen=True)
class Mc1Warrior:
    index: int
    profile: str
    brain: str
    raw: dict


@dataclass(frozen=True)
class Mc1Part:
    index: int
    object_number: int
    control_type: int
    player_part: bool
    control_data_type: int
    team_id: int
    commander_id: int
    profile: str
    pilot: int
    x: float
    y: float
    rotation: float
    active: int
    exists: int
    raw: dict


@dataclass(frozen=True)
class Mc1Group:
    commander: int
    group: int
    mates: tuple[int, ...]


@dataclass
class Mc1Mission:
    script: str
    map_file: str
    briefing_file: str
    terrain_file: str
    max_tonnage: int
    allied_team: bool
    objectives: list[Mc1Objective]
    warriors: list[Mc1Warrior]
    parts: list[Mc1Part]
    groups: list[Mc1Group]
    drop_zones: list[dict]


def read_mission(doc: "FitDoc") -> Mc1Mission:
    raise NotImplementedError
