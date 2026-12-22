"""MC2 Warrior, Part and commander-group blocks from an MC1 mission (T20)."""

from __future__ import annotations

from . import actor_ids
from .errors import ConvertError
from .fit import FitBlock
from .mission_src import Mc1Mission
from .naming import brain_name


def _profile(stand_ins: dict, profile: str) -> dict:
    table = {k.upper(): v for k, v in stand_ins["profiles"].items()}
    hit = table.get(profile.upper())
    if hit is not None:
        return hit
    fallback = stand_ins.get("profile_fallback")
    if not fallback:
        raise ConvertError(f"no stand-in for MC1 object profile {profile!r}")
    return fallback.get(profile.upper()[:2], fallback["*"])


# ARGB as the signed longs the part block stores: yours blue, everyone else red (MC1 ignores the template's green)
PLAYER_COLORS = (-16776961, -16777088, -16777088)   # 0xFF0000FF, 0xFF000080, 0xFF000080
ENEMY_COLORS = (-65536, -8388608, -8388608)         # 0xFFFF0000, 0xFF800000, 0xFF800000


def team_colors(m: Mc1Mission, p) -> tuple[int, int, int]:
    mine = {q.team_id for q in m.parts if q.player_part}
    return PLAYER_COLORS if p.player_part or p.team_id in mine else ENEMY_COLORS


def warrior_part_blocks(m: Mc1Mission, stand_ins: dict, converted: dict[str, str] | None = None) -> list[FitBlock]:
    """converted: MC1 profile (upper case) -> converted MC2 pilot FIT stem (pilots.py); others use stand_ins pilots."""
    pilots = stand_ins["pilots"]
    converted = converted or {}
    blocks: list[FitBlock] = [("Warriors", [("ul", "NumWarriors", len(m.warriors))])]
    for w in m.warriors:
        blocks.append((f"Warrior{w.index}", [
            ("st", "Profile", converted.get(w.profile.upper()) or pilots.get(w.profile, pilots["*"])),
            ("st", "Brain", brain_name(w.brain)),
            ("l", "NumCells", 0), ("l", "NumStaticVars", 0),
        ]))
    blocks.append(("Parts", [("ul", "NumParts", len(m.parts))]))
    for p in m.parts:
        si = _profile(stand_ins, p.profile)
        base, hi1, hi2 = team_colors(m, p)
        blocks.append((f"Part{p.index}", [
            ("ul", "ObjectNumber", si["object_number"]),
            ("ul", "ControlType", p.control_type),
            ("b", "PlayerPart", p.player_part),
            ("c", "MyIcon", 0),
            ("c", "TeamID", p.team_id),
            ("c", "CommanderID", p.commander_id),
            ("ul", "Pilot", p.pilot),
            ("f", "PositionX", p.x), ("f", "PositionY", p.y), ("f", "Rotation", p.rotation),
            ("l", "Active", p.active), ("l", "Exists", p.exists),
            ("ul", "ControlDataType", 1 if si["profile"].upper().startswith("PM") else 2),
            ("st", "ObjectProfile", si["profile"]),
            ("st", "CSVFile", si["csv"]),
            ("ul", "VariantNumber", si.get("variant", 0)),
            ("b", "Captureable", False),
            # keys the loader reads unconditionally (mission_init_parts.cpp:91-100, 296-319)
            ("f", "Damage", 0.0),
            ("ul", "BaseColor", base), ("ul", "HighlightColor1", hi1), ("ul", "HighlightColor2", hi2),
            ("ul", "SelfRepairBehavior", 1),
            ("ul", "SquadNum", p.index), ("ul", "NumAlternatives", 0), ("ul", "AlternativeStartIndex", 0),
            ("l", "IndicesOfAlternatives", [-1] * 15),
        ]))
    return blocks


def group_blocks(m: Mc1Mission, plan: actor_ids.IdPlan | None = None) -> list[FitBlock]:
    """Passed through unchanged: empty groups would make isdead(ClanStar(n)) true at once (M4). Groups past the
    engine's 16 per commander (MIS0505 has 22 CLAN groups) are folded by actor_ids.build_plan, so no part loses its group."""
    plan = plan or actor_ids.build_plan(m)
    return [(f"Commander{g.commander}Group:{g.group}", [("l", "Mates", list(g.mates))]) for g in plan.groups]
