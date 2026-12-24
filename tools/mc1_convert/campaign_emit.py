"""Whole-campaign convert (queue lane 347): every mission of a campaign in play order plus an MC2 campaign file.

The campaign file goes to <install>/data/campaign/<key>.fit (the folder the New Campaign dialog lists and
LogisticsData::startNewCampaign reads); the player starts it from Main Menu > New Campaign > pick "MC1 ...".
Every mission is its own group, in the MC1 index order (mis0302 before mis0301). Logistics screens use the default operation layout (mcl_cm_opplayer).
mis0506 is off the chain: it is converted as a standalone extra and left out of the campaign file.
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

from . import content, naming, settings
from .campaign import CAMPAIGNS, read_campaign
from .emit import _read_text, convert_mission
from .errors import ConvertError
from .fit import parse_fit
from .fst import Mc1Fst
from .mission_src import read_mission

__all__ = ["Entry", "campaign_entries", "campaign_file_text", "convert_campaign", "make_mod_missions", "precheck"]

# Missions played with the units they bring: 0401 allows 15 t and the lightest MC2 mech has 30 t, so LAUNCH would never light up.
NO_MECH_BAY = frozenset({"mc1_0401"})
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
    """The MC2 campaign FIT: one group per mission (a save stores the group number, so the
    layout must never change), briefing and objectives
    text kept on each mission block (Briefing/Objectives keys; the mission .fit carries the same text for the game)."""
    chain = [e for e in entries if e.in_campaign]
    groups = [[e] for e in chain]
    lines = ["FITini", "", "[Campaign]", "", f"l GroupCount = {len(groups)}", f"l CBills = {STARTING_CBILLS}",
             f'st CampaignName = "{DISPLAY[key]}"', 'st FinalVideo = ""', ""]
    for g, grp in enumerate(groups):
        lines += [f"[Group{g}]", "", f"l NumberToComplete = {len(grp)}", f"l MissionCount = {len(grp)}",
                  'st Video = ""', "l Tune = 22", f"// MC1 operation {grp[0].operation}", ""]
        for m, e in enumerate(grp):
            brief, objs = texts.get(e.stem, ("", ""))
            lines += [f"[Group{g}Mission{m}]", f'st FileName = "{e.stem}"', "b Mandatory = TRUE",
                      'st PurchaseFile = "purchase"', f"b PlayLogistics = {int(e.stem not in NO_MECH_BAY)}", "b PlaySalvage = 1",
                      "b PlayPilotPromotion = 1", f"b PlayPurchasing = {int(e.stem not in NO_MECH_BAY)}",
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


# Player part ids for the mech bay's lance, best first: MC1's three lances of four, then the spare slots of lance 2 and 3.
_LANCE_IDS = ([512 + g * 12 + k for g in range(3) for k in range(4)] + [540 + g * 12 + k for g in range(1, 3) for k in range(4)])


def _campaign_fit(text: str) -> tuple[str, list[tuple[int, int]]]:
    """The mission FIT for a launch from the mech bay, and [(part, id its scripts use)] of the units the mission hands to the player.
    A campaign launch drops every part of commander 0 (code/mission_init_load.cpp initSpawnActors), so inactive ones and vehicles move to
    commander 3, team 0. Object numbers over 1188 become hex: the menu reads a decimal one as "needs the MC2X pack"."""
    text = re.sub(r"(?im)^(\s*ul\s+ObjectNumber\s*=\s*)(\d+)",
                  lambda m: m[0] if int(m[2]) <= 1188 else f"{m[1]}0x{int(m[2]):X}", text)
    parts = {int(m[1]): (m.start(2), m.end(2), dict(re.findall(r"(?m)^\w+\s+(\w+)\s*=\s*(\S+)", m[2])))
             for m in re.finditer(r"(?ms)^\[Part(\d+)\]\n(.*?)(?=^\[)", text)}
    given = [(p, 512 + int(m[1]) * 12 + k) for m in re.finditer(r"(?m)^\[Commander0Group:(\d+)\]\s*^l\[12\] Mates = (\S+)", text)
             for k, p in enumerate(map(int, m[2].split(","))) if p and (parts[p][2]["Active"] == "0" or parts[p][2]["ControlDataType"] == "2")]
    if not given:
        return text, given
    if "[Commander3Group" in text or any(d["CommanderID"] == "3" for _, _, d in parts.values()):
        raise ConvertError("commander 3 is already used")
    for p, _ in sorted(given, reverse=True):
        a, b, _fields = parts[p]
        text = text[:a] + re.sub(r"(?m)^c CommanderID = 0$", "c CommanderID = 3", text[a:b]) + text[b:]
    mates = ",".join(map(str, [p for p, _ in given] + [0] * (12 - len(given))))
    at = text.index("[Commander1Group:0]")
    return text[:at] + f"[Commander3Group:0]\nl[12] Mates = {mates}\n\n" + text[at:], given


def _campaign_abl(text: str, given: list[tuple[int, int]]) -> str:
    """Give the mech bay's lance (ids from 2050 on) and the handed-over units the ids the MC1 scripts look for, first thing in init."""
    body = ["function mc1CampaignForce;", "", "\tcode", "",
            "\t\t// The mech bay's lance gets ids from 2050 on; the MC1 scripts look for it at the player's own ids.",
            "\t\t// Units the mission itself hands to the player stand under commander 3, team 0, and are handed over here."]
    for j, (_, i) in enumerate(given):   # 1088 = commander 3, group 0, slot 0 (code/objmgr_misc.cpp calcPartId)
        body += [f"\t\tremovemoverfromplayer({1088 + j}, 0, 0);", f"\t\taddmovertoplayer({1088 + j}, 0, 0);", f"\t\tsetpartid({1088 + j}, {i});"]
    used = {i for _, i in given}
    for j, i in enumerate([x for x in _LANCE_IDS if x not in used][:12]):
        body += [f"\t\tif (objectcommander({2050 + j}) == 0) then", f"\t\t\tsetpartid({2050 + j}, {i});", "\t\tendif;"]
    body += ["", "endfunction;", "", ""]
    heads = [m.start() for m in re.finditer(r"(?im)^function init;", text)]
    if len(heads) != 1:
        raise ConvertError(f"{len(heads)} init functions")
    k = heads[0]
    q = k + re.search(r"(?im)^\s*code\s*$", text[k:]).end()
    text = text[:q] + "\n\n            mc1CampaignForce;\n" + text[q:]
    return text[:k] + "\n".join(body) + text[k:]


def make_mod_missions(missions: Path) -> int:
    """Make every converted mission in the folder playable with a lance from the mech bay; returns how many. Run once per conversion."""
    n = 0
    for fit in sorted(missions.glob("mc1*_*.fit")):
        abl = fit.with_suffix(".abl")
        out = []
        for path in (fit, abl):
            raw = path.read_bytes().decode("latin-1")
            out.append((path, "\r\n" if "\r\n" in raw else "\n", raw.replace("\r\n", "\n")))
        if "mc1CampaignForce" in out[1][2]:
            continue
        text, given = _campaign_fit(out[0][2])
        for (path, eol, _), new in zip(out, (text, _campaign_abl(out[1][2], given))):
            path.write_bytes(new.replace("\n", eol).encode("latin-1"))
        n += 1
    return n


def ship_vehicle_csvs(data: Path, stand_ins: dict, stock, roots: list[Path]) -> list[str]:
    """Put the vehicle files the missions name into the mod: those stock lacks, and those that drive at MC1's own speed
    (stand_ins.json "vehicle_speeds"; both games count MaxRunSpeed alike). stock = tools.mission_codec.Install."""
    named = set()
    for fit in (data / "missions").glob("mc1*_*.fit"):
        named |= {n.lower() for n in re.findall(r'(?m)^st CSVFile = "([^"]+)"', fit.read_bytes().decode("latin-1"))}
    speeds, done = stand_ins.get("vehicle_speeds", {}), []
    for n in sorted(named):
        rel = f"objects/{n}.csv"
        if (data / rel).is_file() or (stock.has("data/" + rel) and n not in speeds):
            continue
        raw = stock.read("data/" + rel)[0] if stock.has("data/" + rel) else next(
            ((r / "data" / rel).read_bytes() for r in roots if (r / "data" / rel).is_file()), None)
        if raw is None:
            print(f"no vehicle file {n}.csv in stock or the given folders")
            continue
        if n in speeds:
            raw, k = re.subn(rb"(MaxRunSpeed,)[^,]*", b"\\g<1>%d" % speeds[n], raw)
            if k != 1:
                raise ConvertError(f"{n}.csv: {k} MaxRunSpeed cells")
        (data / rel).parent.mkdir(parents=True, exist_ok=True)
        (data / rel).write_bytes(raw)
        done.append(n)
    return done
