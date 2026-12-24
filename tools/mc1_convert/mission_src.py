from __future__ import annotations

import re
from collections.abc import Mapping
from dataclasses import dataclass

from .fit import FitDoc, FitField, parse_fit

from .errors import ConvertError


__all__ = [
    "ConvertError",
    "FitDoc",
    "Mc1Group",
    "Mc1Mission",
    "Mc1Objective",
    "Mc1Part",
    "Mc1Warrior",
    "parse_fit",
    "read_mission",
]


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
    support: tuple[int, int, int, int] = (0, 0, 0, 0)   # [Artillery]: large, small, sensor and camera strikes
    time_left: float = -1.0    # [Objectives] TimeLeft: the mission limit in seconds, -1 = none


_MISSING = object()

_MAPPING_ATTRS = (
    "blocks",
    "sections",
    "block_map",
    "section_map",
    "data",
    "block",
    "section",
    "mapping",
    "_blocks",
    "_sections",
    "_block_map",
    "_section_map",
    "_data",
)

_BLOCK_METHODS = (
    "get_block",
    "get_section",
    "block",
    "section",
    "fetch_block",
    "fetch_section",
    "get_block_dict",
    "block_dict",
)

_HAS_METHODS = (
    "has_block",
    "has_section",
    "has",
    "contains_block",
    "contains_section",
)


def _getattr_safe(obj: object, name: str):
    try:
        return getattr(obj, name)
    except Exception:
        return None


def _normalise_block(block: Mapping) -> dict:
    result: dict = {}
    for key, value in block.items():
        if isinstance(value, bytes):
            value = value.decode("latin-1")
        result[str(key).strip().lower()] = value
    return result


def _pairs_to_block(pairs: object) -> dict | None:
    if isinstance(pairs, Mapping):
        return _normalise_block(pairs)
    if isinstance(pairs, (str, bytes)):
        return None
    try:
        iterator = iter(pairs)  # type: ignore[arg-type]
    except TypeError:
        return None

    result: dict = {}
    found = False
    for item in iterator:
        if isinstance(item, (list, tuple)) and len(item) == 2:
            key, value = item
            if isinstance(value, bytes):
                value = value.decode("latin-1")
            result[str(key).strip().lower()] = value
            found = True
    return result if found else None


def _mapping_from_value(value: object) -> dict | None:
    if value is None:
        return None
    if isinstance(value, Mapping):
        return _normalise_block(value)
    if isinstance(value, (list, tuple)):
        return _pairs_to_block(value)
    if isinstance(value, (str, bytes)):
        return None

    for attr in (
        "items",
        "data",
        "values",
        "entries",
        "fields",
        "mapping",
        "pairs",
        "attributes",
    ):
        attr_value = _getattr_safe(value, attr)
        if attr_value is None:
            continue
        if isinstance(attr_value, Mapping):
            return _normalise_block(attr_value)
        if isinstance(attr_value, (list, tuple)):
            block = _pairs_to_block(attr_value)
            if block is not None:
                return block
            continue
        if callable(attr_value):
            try:
                called = attr_value()
            except Exception:
                continue
            block = _pairs_to_block(called)
            if block is not None:
                return block

    attrs = _getattr_safe(value, "__dict__")
    if isinstance(attrs, Mapping):
        filtered: dict = {}
        excluded = {
            "name",
            "block",
            "section",
            "title",
            "block_name",
            "section_name",
        }
        for key, item_value in attrs.items():
            lowered = str(key).strip().lower()
            if lowered in excluded:
                continue
            if isinstance(item_value, bytes):
                item_value = item_value.decode("latin-1")
            if isinstance(item_value, (str, int, float, bool)):
                filtered[lowered] = item_value
        if filtered:
            return filtered

    return None


def _raw_from_container(container: object, name: str) -> dict | None:
    if container is None or isinstance(container, (str, bytes)):
        return None

    target = name.lower()

    if isinstance(container, Mapping):
        for key, value in container.items():
            if isinstance(key, str) and key.lower() == target:
                raw = _mapping_from_value(value)
                if raw is not None:
                    return raw
        return None

    if callable(container):
        try:
            return _raw_from_container(container(), name)
        except Exception:
            return None

    try:
        iterator = iter(container)  # type: ignore[arg-type]
    except TypeError:
        return None

    for item in iterator:
        if (
            isinstance(item, (list, tuple))
            and len(item) == 2
            and isinstance(item[0], str)
        ):
            if item[0].lower() == target:
                raw = _mapping_from_value(item[1])
                if raw is not None:
                    return raw
            continue

        if isinstance(item, Mapping):
            item_name = None
            for name_key in (
                "name",
                "block",
                "section",
                "title",
                "block_name",
                "section_name",
            ):
                candidate = item.get(name_key)
                if isinstance(candidate, str):
                    item_name = candidate
                    break

            if item_name is not None and item_name.lower() == target:
                for attr in (
                    "items",
                    "data",
                    "values",
                    "entries",
                    "fields",
                    "mapping",
                    "pairs",
                ):
                    if attr not in item:
                        continue
                    candidate_value = item[attr]
                    if isinstance(candidate_value, Mapping):
                        return _normalise_block(candidate_value)
                    raw = _pairs_to_block(candidate_value)
                    if raw is not None:
                        return raw
                    raw = _mapping_from_value(candidate_value)
                    if raw is not None:
                        return raw
            continue

        object_name = None
        for attr in (
            "name",
            "block_name",
            "section_name",
            "title",
            "section",
            "block",
        ):
            candidate = _getattr_safe(item, attr)
            if isinstance(candidate, str):
                object_name = candidate
                break

        if object_name is not None and object_name.lower() == target:
            raw = _mapping_from_value(item)
            if raw is not None:
                return raw

    return None


def _raw_block(doc: object, name: str) -> dict | None:
    """Return a block as a dict with lower-cased keys, if it is present."""

    containers: list[object] = []
    if isinstance(doc, Mapping):
        containers.append(doc)

    for attr in _MAPPING_ATTRS:
        value = _getattr_safe(doc, attr)
        if value is not None and value is not doc:
            containers.append(value)

    for container in containers:
        raw = _raw_from_container(container, name)
        if raw is not None:
            return raw

    for method_name in _BLOCK_METHODS:
        method = _getattr_safe(doc, method_name)
        if not callable(method):
            continue
        for candidate in (name, name.lower()):
            try:
                result = method(candidate)
            except Exception:
                continue
            raw = _mapping_from_value(result)
            if raw is not None:
                return raw

    for candidate in (name, name.lower()):
        try:
            result = doc[candidate]  # type: ignore[index]
        except Exception:
            continue
        raw = _mapping_from_value(result)
        if raw is not None:
            return raw

    for candidate in (name, name.lower()):
        try:
            result = doc.get(candidate)  # type: ignore[attr-defined]
        except Exception:
            continue
        raw = _mapping_from_value(result)
        if raw is not None:
            return raw

    return None


def _has_block(doc: object, name: str) -> bool:
    if _raw_block(doc, name) is not None:
        return True

    for method_name in _HAS_METHODS:
        method = _getattr_safe(doc, method_name)
        if not callable(method):
            continue
        for candidate in (name, name.lower()):
            try:
                if method(candidate):
                    return True
            except Exception:
                continue

    if isinstance(doc, Mapping):
        lowered = name.lower()
        for key in doc.keys():
            if isinstance(key, str) and key.lower() == lowered:
                return True

    try:
        if name in doc or name.lower() in doc:  # type: ignore[operator]
            return True
    except Exception:
        pass

    return False


def _value(doc: object, block: str, key: str, default=None, raw: dict | None = None):
    value = _value_raw(doc, block, key, default=default, raw=raw)
    return value.value if isinstance(value, FitField) else value


def _value_raw(doc: object, block: str, key: str, default=None, raw: dict | None = None):
    if raw is None:
        raw = _raw_block(doc, block)

    if raw is not None:
        lowered = key.lower()
        if lowered in raw:
            return raw[lowered]

    attempts: list[tuple] = []
    for blk, ky in ((block, key), (block.lower(), key.lower())):
        attempts.append((blk, ky, default))
        attempts.append((blk, ky))

    seen: set[tuple] = set()
    unique_attempts: list[tuple] = []
    for args in attempts:
        if args not in seen:
            seen.add(args)
            unique_attempts.append(args)

    for args in unique_attempts:
        try:
            result = doc.get(*args)  # type: ignore[attr-defined]
        except Exception:
            continue

        if isinstance(result, Mapping):
            normalised = _normalise_block(result)
            if key.lower() in normalised:
                return normalised[key.lower()]
            continue

        # A plain dict.get(block, key) returns ``key`` itself when the
        # block is missing; that is not a value from the FIT document.
        if len(args) == 2 and isinstance(result, str) and result == args[1]:
            continue

        if result is _MISSING or result is None:
            continue

        return result

    return default


def _raw_if_present(
    doc: object, name: str, probe_key: str | None = None
) -> dict | None:
    raw = _raw_block(doc, name)
    if raw is not None:
        return raw

    if _has_block(doc, name):
        return {}

    if probe_key is not None:
        probe = _value(doc, name, probe_key, default=_MISSING)
        if probe is not _MISSING:
            return {}

    return None


def _require_block(
    doc: object, name: str, probe_key: str | None = None
) -> dict:
    raw = _raw_if_present(doc, name, probe_key=probe_key)
    if raw is None:
        raise ConvertError(f"Missing required block [{name}]")
    return raw


def _present_value(doc: object, block: str, key: str, raw: dict | None = None):
    value = _value(doc, block, key, default=_MISSING, raw=raw)
    if value is _MISSING or value is None:
        raise ConvertError(f"Missing required key [{block}] {key}")
    return value


def _to_int(value: object, context: str) -> int:
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, int):
        return value
    if isinstance(value, float):
        return int(value)

    text = str(value).strip()
    try:
        return int(text)
    except ValueError:
        try:
            return int(float(text))
        except ValueError as exc:
            raise ConvertError(
                f"Invalid integer for {context}: {value!r}"
            ) from exc


def _to_float(value: object, context: str) -> float:
    if isinstance(value, bool):
        return float(value)
    if isinstance(value, (int, float)):
        return float(value)  # type: ignore[arg-type]

    text = str(value).strip()
    try:
        return float(text)
    except ValueError as exc:
        raise ConvertError(
            f"Invalid number for {context}: {value!r}"
        ) from exc


def _to_bool(value: object, default: bool, context: str) -> bool:
    if isinstance(value, bool):
        return value
    if isinstance(value, (int, float)):
        return bool(value)

    text = str(value).strip().lower()
    if not text:
        return default
    if text in {"1", "true", "t", "yes", "y", "on"}:
        return True
    if text in {"0", "false", "f", "no", "n", "off"}:
        return False

    try:
        return bool(float(text))
    except ValueError as exc:
        raise ConvertError(f"Invalid boolean for {context}: {value!r}") from exc


def _req_str(doc: object, block: str, key: str, raw: dict | None = None) -> str:
    value = _present_value(doc, block, key, raw=raw)
    if isinstance(value, bytes):
        return value.decode("latin-1").strip()
    return str(value).strip()


def _req_int(doc: object, block: str, key: str, raw: dict | None = None) -> int:
    value = _present_value(doc, block, key, raw=raw)
    return _to_int(value, f"[{block}] {key}")


def _req_float(doc: object, block: str, key: str, raw: dict | None = None) -> float:
    value = _present_value(doc, block, key, raw=raw)
    return _to_float(value, f"[{block}] {key}")


def _opt_int(
    doc: object,
    block: str,
    key: str,
    default: int,
    raw: dict | None = None,
) -> int:
    value = _value(doc, block, key, default=_MISSING, raw=raw)
    if (
        value is _MISSING
        or value is None
        or (isinstance(value, str) and not value.strip())
    ):
        return default
    return _to_int(value, f"[{block}] {key}")


def _opt_float(
    doc: object,
    block: str,
    key: str,
    default: float,
    raw: dict | None = None,
) -> float:
    value = _value(doc, block, key, default=_MISSING, raw=raw)
    if (
        value is _MISSING
        or value is None
        or (isinstance(value, str) and not value.strip())
    ):
        return default
    return _to_float(value, f"[{block}] {key}")


def _opt_bool(
    doc: object,
    block: str,
    key: str,
    default: bool,
    raw: dict | None = None,
) -> bool:
    value = _value(doc, block, key, default=_MISSING, raw=raw)
    if (
        value is _MISSING
        or value is None
        or (isinstance(value, str) and not value.strip())
    ):
        return default
    return _to_bool(value, default, f"[{block}] {key}")


def _parse_mates(value: object) -> tuple[int, ...]:
    if value is _MISSING or value is None:
        return ()

    if isinstance(value, (list, tuple)):
        return tuple(_to_int(item, "Mates") for item in value)

    if isinstance(value, (set, frozenset)):
        values = list(value)
        try:
            values.sort(key=lambda item: _to_int(item, "Mates"))
        except Exception:
            pass
        return tuple(_to_int(item, "Mates") for item in values)

    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return (_to_int(value, "Mates"),)

    text = str(value).strip()
    if not text:
        return ()
    return tuple(
        _to_int(token, "Mates")
        for token in re.split(r"[,\s]+", text)
        if token
    )


def read_mission(doc: FitDoc) -> Mc1Mission:
    script_block = _require_block(doc, "Script", probe_key="ScenarioScript")
    script = _req_str(doc, "Script", "ScenarioScript", raw=script_block)

    campaign_block = _require_block(doc, "Campaign", probe_key="MapFile")
    briefing_file = _req_str(
        doc, "Campaign", "BriefingFile", raw=campaign_block
    )
    map_file = _req_str(doc, "Campaign", "MapFile", raw=campaign_block)
    max_tonnage = _opt_int(
        doc, "Campaign", "MaxTonnage", 0, raw=campaign_block
    )
    counts = [str(_value(doc, "Artillery", f"Num{k}Strikes", default=0)).strip() for k in ("Large", "Small", "Sensor", "Camera")]
    large, small, sensor, camera = (int(c) if c.isdigit() else 0 for c in counts)   # 0106 and two others write Null
    num_drop_zones = _opt_int(
        doc, "Campaign", "NumDropZones", 0, raw=campaign_block
    )

    terrain_block = _require_block(
        doc, "TerrainSystem", probe_key="TerrainFileName"
    )
    terrain_file = _req_str(
        doc, "TerrainSystem", "TerrainFileName", raw=terrain_block
    )

    objectives_block = _require_block(
        doc, "Objectives", probe_key="NumObjectives"
    )
    num_objectives = _req_int(
        doc, "Objectives", "NumObjectives", raw=objectives_block
    )

    objectives: list[Mc1Objective] = []
    if num_objectives > 0:
        objective_start = 0
        if (
            _raw_if_present(doc, "Objective0") is None
            and _raw_if_present(doc, "Objective1") is not None
        ):
            objective_start = 1

        for offset in range(num_objectives):
            block_number = objective_start + offset
            block_name = f"Objective{block_number}"
            raw = _require_block(doc, block_name)
            objectives.append(
                Mc1Objective(
                    index=block_number,
                    name=_req_str(doc, block_name, "Name", raw=raw),
                    type=_req_int(doc, block_name, "Type", raw=raw),
                    time_left=_req_float(
                        doc, block_name, "TimeLeft", raw=raw
                    ),
                    status=_req_int(doc, block_name, "Status", raw=raw),
                    points=_req_int(doc, block_name, "Points", raw=raw),
                )
            )

    warriors_block = _require_block(doc, "Warriors", probe_key="NumWarriors")
    num_warriors = _req_int(doc, "Warriors", "NumWarriors", raw=warriors_block)

    warriors: list[Mc1Warrior] = []
    for block_number in range(1, num_warriors + 1):
        block_name = f"Warrior{block_number}"
        raw = _require_block(doc, block_name)
        warriors.append(
            Mc1Warrior(
                index=block_number,
                profile=_req_str(doc, block_name, "Profile", raw=raw),
                brain=_req_str(doc, block_name, "Brain", raw=raw),
                raw=dict(raw),
            )
        )

    parts_block = _require_block(doc, "Parts", probe_key="NumParts")
    num_parts = _req_int(doc, "Parts", "NumParts", raw=parts_block)

    parts: list[Mc1Part] = []
    for block_number in range(1, num_parts + 1):
        block_name = f"Part{block_number}"
        raw = _require_block(doc, block_name)
        parts.append(
            Mc1Part(
                index=block_number,
                object_number=_req_int(
                    doc, block_name, "ObjectNumber", raw=raw
                ),
                control_type=_req_int(
                    doc, block_name, "ControlType", raw=raw
                ),
                player_part=_opt_bool(
                    doc, block_name, "PlayerPart", False, raw=raw
                ),
                control_data_type=_req_int(
                    doc, block_name, "ControlDataType", raw=raw
                ),
                team_id=_req_int(doc, block_name, "TeamID", raw=raw),
                commander_id=_req_int(
                    doc, block_name, "CommanderID", raw=raw
                ),
                profile=_req_str(
                    doc, block_name, "ObjectProfile", raw=raw
                ),
                pilot=_req_int(doc, block_name, "Pilot", raw=raw),
                x=_req_float(doc, block_name, "PositionX", raw=raw),
                y=_req_float(doc, block_name, "PositionY", raw=raw),
                rotation=_opt_float(
                    doc, block_name, "Rotation", 0.0, raw=raw
                ),
                active=_opt_int(doc, block_name, "Active", 1, raw=raw),
                exists=_opt_int(doc, block_name, "Exists", 1, raw=raw),
                raw=dict(raw),
            )
        )

    teams_block = _raw_if_present(doc, "Teams", probe_key="AlliedTeam")
    if teams_block is None:
        allied_team = False
    else:
        allied_team = _opt_bool(
            doc, "Teams", "AlliedTeam", False, raw=teams_block
        )

    groups: list[Mc1Group] = []
    for commander in range(8):
        group_number = 0
        while True:
            block_name = f"Commander{commander}Group:{group_number}"
            raw = _raw_if_present(doc, block_name, probe_key="Mates")
            if raw is None:
                break

            mates_value = _value(
                doc, block_name, "Mates", default=_MISSING, raw=raw
            )
            groups.append(
                Mc1Group(
                    commander=commander,
                    group=group_number,
                    mates=_parse_mates(mates_value),
                )
            )
            group_number += 1

    drop_zones: list[dict] = []
    if num_drop_zones > 0:
        drop_zone_start = 0
        if (
            _raw_if_present(doc, "DropZone0") is None
            and _raw_if_present(doc, "DropZone1") is not None
        ):
            drop_zone_start = 1

        for offset in range(num_drop_zones):
            block_name = f"DropZone{drop_zone_start + offset}"
            raw = _require_block(doc, block_name)
            drop_zones.append(dict(raw))

    return Mc1Mission(
        script=script,
        map_file=map_file,
        briefing_file=briefing_file,
        terrain_file=terrain_file,
        max_tonnage=max_tonnage,
        support=(large, small, sensor, camera),
        allied_team=allied_team,
        objectives=objectives,
        warriors=warriors,
        parts=parts,
        groups=groups,
        drop_zones=drop_zones,
        time_left=_opt_float(doc, "Objectives", "TimeLeft", -1.0, raw=objectives_block),
    )
