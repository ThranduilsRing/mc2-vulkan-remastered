"""MC2 Warrior, Part and commander-group blocks from an MC1 mission (T20)."""

from __future__ import annotations

from .errors import ConvertError
from .fit import FitBlock
from .mission_src import Mc1Mission
from .naming import brain_name
from .identity import IdentityMap
from .manifest import CompatibilityIssue


def _profile(stand_ins: dict, profile: str) -> dict:
    table = {k.upper(): v for k, v in stand_ins["profiles"].items()}
    hit = table.get(profile.upper())
    if hit is not None:
        return hit
    fallback = stand_ins.get("profile_fallback")
    if not fallback:
        raise ConvertError(f"no stand-in for MC1 object profile {profile!r}")
    return fallback.get(profile.upper()[:2], fallback["*"])


def warrior_part_blocks(m: Mc1Mission, stand_ins: dict) -> list[FitBlock]:
    pilots = stand_ins["pilots"]
    blocks: list[FitBlock] = [("Warriors", [("ul", "NumWarriors", len(m.warriors))])]
    for w in m.warriors:
        blocks.append((f"Warrior{w.index}", [
            ("st", "Profile", pilots.get(w.profile, pilots["*"])),
            ("st", "Brain", brain_name(w.brain)),
            ("l", "NumCells", 0), ("l", "NumStaticVars", 0),
        ]))
    blocks.append(("Parts", [("ul", "NumParts", len(m.parts))]))
    for p in m.parts:
        si = _profile(stand_ins, p.profile)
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
            ("ul", "BaseColor", -16711936), ("ul", "HighlightColor1", -16760832), ("ul", "HighlightColor2", -16760832),
            ("ul", "SelfRepairBehavior", 1),
            ("ul", "SquadNum", p.index), ("ul", "NumAlternatives", 0), ("ul", "AlternativeStartIndex", 0),
            ("l", "IndicesOfAlternatives", [-1] * 15),
        ]))
    return blocks


# code/unitdesg.h MAX_MOVERGROUPS: Commander::getGroup(n) is null past it and Mission::initCommanders
# dereferences it (MIS0505 has 22 CLAN groups and crashed there).
MAX_MOVER_GROUPS = 16


def group_blocks(m: Mc1Mission) -> list[FitBlock]:
    """Passed through unchanged: empty groups would make isdead(ClanStar(n)) true at once (M4).
    Groups past the engine's 16 per commander are dropped (their units stay in the mission)."""
    return [(f"Commander{g.commander}Group:{g.group}", [("l", "Mates", list(g.mates))])
            for g in m.groups if g.group < MAX_MOVER_GROUPS]


def validate_groups(mission: Mc1Mission, identity: IdentityMap) -> list[CompatibilityIssue]:
    """Reserve source group/reference validation before any future emission."""
    # TODO(MC1-05): Report MIS0505 groups 16-21 instead of silently losing them.
    raise NotImplementedError("MC1-05")
