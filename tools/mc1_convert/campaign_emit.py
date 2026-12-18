"""Whole-campaign convert (queue lane 347): every mission of a campaign in play order plus an MC2 campaign file.

The campaign file goes to <install>/data/campaign/<key>.fit (the folder the New Campaign dialog lists and
LogisticsData::startNewCampaign reads); the player starts it from Main Menu > New Campaign > pick "MC1 ...".
Groups follow MC1's operations; every mission is mandatory so a group completes when its missions do, in the
MC1 index order (mis0302 before mis0301). Logistics screens use the default operation layout (mcl_cm_opplayer).
mis0506 is off the chain: it is converted as a standalone extra and left out of the campaign file.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from . import content, naming, settings
from .campaign import CAMPAIGNS, read_campaign
from .emit import _read_text, convert_mission
from .errors import ConvertError
from .fit import parse_fit
from .fst import Mc1Fst
from .mission_src import read_mission

__all__ = ["Entry", "campaign_entries", "campaign_file_text", "convert_campaign", "precheck"]

EXTRAS = {"base": ["mis0506"]}
DISPLAY = {"base": "MechCommander 1", "dm": "MechCommander 1: Desperate Measures"}
KEYS = {"base": "mc1_base", "dm": "mc1_dm"}
STARTING_CBILLS = 80000   # same as the stock MC2 campaign.fit


@dataclass(frozen=True)
class Entry:
    stem: str
    scenario: str
    operation: int | None
    in_campaign: bool = True


def _stem(key: str, i: int, scenario: str) -> str:
    return naming.mission_stem(scenario) if key == "base" else f"{CAMPAIGNS[key][1]}{i + 1:02d}"


def campaign_entries(mc1_root, key: str) -> list[Entry]:
    """Missions of one campaign key in play order, then its off-chain extras."""
    fit_name = "data/missions/mechcmdr1.fit" if key == "base" else CAMPAIGNS[key][0]
    camp = read_campaign(Mc1Fst.open(Path(mc1_root) / "MISSION.FST").read(fit_name).decode("latin-1"))
    ops = {s.name.lower(): s.operation for s in camp.scenarios}
    out = [Entry(_stem(key, i, n), n.lower(), ops.get(n.lower())) for i, n in enumerate(camp.play_order())]
    out += [Entry(naming.mission_stem(x), x, None, False) for x in EXTRAS.get(key, [])]
    return out


def precheck(mc1_root, entries: list[Entry], stand_ins: dict, install_root: Path | None,
             stock_root: Path | None = None) -> list[str]:
    """One line per mission whose stand-ins are missing from the target install (empty = all convertible)."""
    if install_root is None:
        return []
    mfst = Mc1Fst.open(Path(mc1_root) / "MISSION.FST")
    bad = []
    for e in entries:
        mission = read_mission(parse_fit(_read_text(mfst, f"data/missions/{e.scenario}.fit")))
        try:
            content.gate(mission, stand_ins, install_root, stock_root)
        except ConvertError as exc:
            bad.append(f"{e.stem} ({e.scenario}): " + str(exc).split("\n", 1)[-1].strip().replace("\n  ", "; "))
    return bad


def _mission_texts(mfst: Mc1Fst, scenario: str) -> tuple[str, str]:
    mission = read_mission(parse_fit(_read_text(mfst, f"data/missions/{scenario}.fit")))
    key = f"data/missions/{mission.briefing_file.lower()}"
    brief = settings.blurb(mfst.read(key)) if mission.briefing_file and mfst.has(key) else ""
    return brief, " | ".join(o.name for o in mission.objectives).replace('"', "'")


def campaign_file_text(key: str, entries: list[Entry], texts: dict[str, tuple[str, str]]) -> str:
    """The MC2 campaign FIT: one group per MC1 operation, one mandatory mission per entry, briefing and objectives
    text kept on each mission block (Briefing/Objectives keys; the mission .fit carries the same text for the game)."""
    chain = [e for e in entries if e.in_campaign]
    groups: list[list[Entry]] = []
    for e in chain:
        if groups and groups[-1][0].operation == e.operation:
            groups[-1].append(e)
        else:
            groups.append([e])
    lines = ["FITini", "", "[Campaign]", "", f"l GroupCount = {len(groups)}", f"l CBills = {STARTING_CBILLS}",
             f'st CampaignName = "{DISPLAY[key]}"', 'st FinalVideo = ""', ""]
    for g, grp in enumerate(groups):
        lines += [f"[Group{g}]", "", f"l NumberToComplete = {len(grp)}", f"l MissionCount = {len(grp)}",
                  'st Video = ""', "l Tune = 22", f"// MC1 operation {grp[0].operation}", ""]
        for m, e in enumerate(grp):
            brief, objs = texts.get(e.stem, ("", ""))
            lines += [f"[Group{g}Mission{m}]", f'st FileName = "{e.stem}"', "b Mandatory = TRUE",
                      'st PurchaseFile = "purchase"', "b PlayLogistics = 1", "b PlaySalvage = 1",
                      "b PlayPilotPromotion = 1", "b PlayPurchasing = 1",
                      f'st Briefing = "{brief}"', f'st Objectives = "{objs}"', ""]
    return "\r\n".join(lines) + "FITend\r\n"


def convert_campaign(mc1_root: Path, keys: list[str], template_root: Path, out_missions: Path,
                     install_root: Path | None, stand_ins: dict | None = None, stock_root: Path | None = None,
                     **look) -> list[dict]:
    """Convert every mission of the keys and write data/campaign/<key>.fit next to out_missions.
    Refuses before converting anything when any mission lacks content in the install."""
    import json
    from .emit import STAND_INS_PATH
    stand_ins = stand_ins or json.loads(STAND_INS_PATH.read_text(encoding="utf-8"))
    plan = {k: campaign_entries(mc1_root, k) for k in keys}
    problems = []
    for k, entries in plan.items():
        problems += [f"[{k}] {p}" for p in precheck(mc1_root, entries, stand_ins, install_root, stock_root)]
    if problems:
        raise ConvertError(f"{len(problems)} mission(s) lack content in the target install:\n  " + "\n  ".join(problems))
    mfst = Mc1Fst.open(Path(mc1_root) / "MISSION.FST")
    results = []
    for k, entries in plan.items():
        texts = {}
        for e in entries:
            results.append(convert_mission(mc1_root, e.scenario, template_root, out_missions, stand_ins=stand_ins,
                                           stem=e.stem, install_root=install_root, stock_root=stock_root, **look))
            texts[e.stem] = _mission_texts(mfst, e.scenario)
        camp_dir = out_missions.parent / "campaign"
        camp_dir.mkdir(parents=True, exist_ok=True)
        (camp_dir / f"{KEYS[k]}.fit").write_bytes(campaign_file_text(k, entries, texts).encode("latin-1", "replace"))
    return results
