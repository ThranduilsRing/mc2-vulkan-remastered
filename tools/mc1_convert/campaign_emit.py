"""Whole-campaign convert (queue lane 347): every mission of a campaign in play order plus an MC2 campaign file.

The campaign file goes to <install>/data/campaign/<key>.fit (the folder the New Campaign dialog lists and
LogisticsData::startNewCampaign reads); the player starts it from Main Menu > New Campaign > pick "MC1 ...".
Every mission is its own group, in the MC1 index order (mis0302 before mis0301). Logistics screens use the default operation layout (mcl_cm_opplayer).
mis0506 is off the chain: it is converted as a standalone extra and left out of the campaign file.
"""

from __future__ import annotations

import contextlib
import os
import re
import shutil
import sys
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass
from pathlib import Path

from . import content, naming, settings
from .campaign import CAMPAIGNS, read_campaign
from .emit import _read_text, convert_mission
from .errors import ConvertError
from .fit import parse_fit
from .fst import Mc1Fst
from .mission_src import read_mission

__all__ = ["Entry", "campaign_entries", "campaign_file_text", "build_mod", "convert_campaign", "make_mod_missions", "precheck"]

# Missions whose own active vehicles are only MC1's sample of a force: the player brings others (0401: up to 15 t of vehicles from the shop).
SAMPLE_VEHICLES = frozenset({"mc1_0401"})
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
                      'st PurchaseFile = "purchase"', "b PlayLogistics = 1", "b PlaySalvage = 1",
                      "b PlayPilotPromotion = 1", "b PlayPurchasing = 1",
                      f'st Briefing = "{brief}"', f'st Objectives = "{objs}"', ""]
    return "\r\n".join(lines) + "FITend\r\n"


def _quiet() -> None:
    """A helper process: its lines would land between those of the others."""
    sys.stdout = sys.stderr = open(os.devnull, "w")


def convert_campaign(mc1_root: Path, keys: list[str], template_root: Path, out_missions: Path,
                     install_root: Path | None, stand_ins: dict | None = None, stock_root: Path | None = None,
                     workers: int = 1, say=lambda text: None, **look) -> list[dict]:
    """Convert every mission of the keys and write data/campaign/<key>.fit next to out_missions.
    Refuses before converting anything when any mission lacks content in the install. With `workers` over 1 that many missions are
    converted at a time, each into a folder of its own; `say` gets a line for each one that is done."""
    import json
    from .emit import load_stand_ins
    stand_ins = stand_ins or load_stand_ins(mc1_root)
    plan = {k: campaign_entries(mc1_root, k) for k in keys}
    problems = []
    for k, entries in plan.items():
        problems += [f"[{k}] {p}" for p in precheck(mc1_root, entries, stand_ins, install_root, stock_root)]
    if problems:
        raise ConvertError(f"{len(problems)} mission(s) lack content in the target install:\n  " + "\n  ".join(problems))
    mfst = Mc1Fst.open(Path(mc1_root) / "MISSION.FST")
    todo = [e for entries in plan.values() for e in entries]
    apart = out_missions.parent.parent / "one_by_one"
    outs = [apart / e.stem / "missions" if workers > 1 else out_missions for e in todo]
    jobs = [((mc1_root, e.scenario, template_root, out),
             dict(look, stand_ins=stand_ins, stem=e.stem, install_root=install_root, stock_root=stock_root)) for e, out in zip(todo, outs)]
    results = []
    with ProcessPoolExecutor(workers, initializer=_quiet) if workers > 1 else contextlib.nullcontext() as pool:
        futures = [pool.submit(convert_mission, *a, **kw) for a, kw in jobs] if pool else []
        try:
            for i, (e, out) in enumerate(zip(todo, outs)):
                results.append(futures[i].result() if pool else convert_mission(*jobs[i][0], **jobs[i][1]))
                if pool:   # in the campaign's order, so a file that several missions write is the same as with one worker
                    shutil.copytree(out.parent, out_missions.parent, dirs_exist_ok=True)
                    shutil.rmtree(out.parent)
                say(f"mission {i + 1} of {len(todo)}")
        except BaseException:
            if pool:
                pool.shutdown(cancel_futures=True)
            raise
    for k, entries in plan.items():
        texts = {e.stem: _mission_texts(mfst, e.scenario) for e in entries}
        camp_dir = out_missions.parent / "campaign"
        camp_dir.mkdir(parents=True, exist_ok=True)
        (camp_dir / f"{KEYS[k]}.fit").write_bytes(campaign_file_text(k, entries, texts).encode("latin-1", "replace"))
    return results


# Player part ids for the mech bay's lance, best first: MC1's three lances of four, then the spare slots of lance 2 and 3.
_LANCE_IDS = ([512 + g * 12 + k for g in range(3) for k in range(4)] + [540 + g * 12 + k for g in range(1, 3) for k in range(4)])


def _campaign_fit(text: str, sample: bool = False) -> tuple[str, list[tuple[int, bool]]]:
    """The mission FIT for a launch from the mech bay, and [(id its scripts use, already active)] of the units the mission gives the player.
    A campaign launch drops every part of commander 0 but the link-up units, which the FIT calls "destroyed" (code/mission_init_load.cpp
    initSpawnActors). Those stand shut down, off the unit bar and the minimap, and join when a script wakes them: MC1's inactive units,
    and its active vehicles too, which mc1CampaignForce wakes at once.
    Object numbers over 1188 become hex: the menu reads a decimal one as "needs the MC2X pack"."""
    text = re.sub(r"(?im)^(\s*ul\s+ObjectNumber\s*=\s*)(\d+)",
                  lambda m: m[0] if int(m[2]) <= 1188 else f"{m[1]}0x{int(m[2]):X}", text)
    parts = {int(m[1]): (m.start(2), m.end(2), dict(re.findall(r"(?m)^\w+\s+(\w+)\s*=\s*(\S+)", m[2])))
             for m in re.finditer(r"(?ms)^\[Part(\d+)\]\n(.*?)(?=^\[)", text)}
    given = [(p, 512 + int(m[1]) * 12 + k) for m in re.finditer(r"(?m)^\[Commander0Group:(\d+)\]\s*^l\[12\] Mates = (\S+)", text)
             for k, p in enumerate(map(int, m[2].split(","))) if p and (parts[p][2]["Active"] == "0" or parts[p][2]["ControlDataType"] == "2" and not sample)]
    for p, _ in sorted(given, reverse=True):
        a, b, _fields = parts[p]
        body, n = re.subn(r"(?m)^(l Active = )\d+$|^(f Damage = )\S+$", lambda m: m[1] + "0" if m[1] else m[2] + "1.000000", text[a:b])
        if n != 2:
            raise ConvertError(f"part {p}: {n} Active and Damage lines")
        text = text[:a] + body + text[b:]
    return text, [(i, parts[p][2]["Active"] != "0") for p, i in given]


def _campaign_abl(text: str, given: list[tuple[int, bool]]) -> str:
    """Give the mech bay's lance (ids from 2050 on) the ids the MC1 scripts look for and wake the mission's own units, first thing in init."""
    body = ["function mc1CampaignForce;", "", "\tcode", "",
            "\t\t// The mech bay's lance gets ids from 2050 on; the MC1 scripts look for it at the player's own ids.",
            "\t\t// Units the mission itself gives the player join when they are woken: these from the start."]
    body += [f"\t\tsetobjectactive({i}, TRUE);" for i, active in given if active]
    used = {i for i, _ in given}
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


# The first mech of 0203 would drop on a blocked cliff-edge cell: 45 units south is open ground. stem -> x, old y, new y
_START_MOVE = {"mc1_0203": ("-7200", "-1200", "-1245")}


def _move_start(stem: str, text: str) -> str:
    if stem in _START_MOVE:
        x, y, new = _START_MOVE[stem]
        text, n = re.subn(rf"(?m)^(f PositionX = {x}\.0+\nf PositionY = ){y}(\.0+)$", rf"\g<1>{new}\g<2>", text)
        if n != 2:   # the drop camera and the first mech
            raise ConvertError(f"{stem}: {n} start positions")
    return text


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
        text, given = _campaign_fit(_move_start(fit.stem, out[0][2]), fit.stem in SAMPLE_VEHICLES)
        for (path, eol, _), new in zip(out, (text, _campaign_abl(out[1][2], given))):
            path.write_bytes(new.replace("\n", eol).encode("latin-1"))
        n += 1
    return n


def ship_vehicle_csvs(data: Path, stock, roots: list[Path]) -> list[str]:
    """Put the vehicle files the missions name and stock lacks into the mod. stock = tools.mission_codec.Install."""
    named = set()
    for fit in (data / "missions").glob("mc1*_*.fit"):
        named |= {n.lower() for n in re.findall(r'(?m)^st CSVFile = "([^"]+)"', fit.read_bytes().decode("latin-1"))}
    done = []
    for n in sorted(named):
        rel = f"objects/{n}.csv"
        src = next((r / "data" / rel for r in roots if (r / "data" / rel).is_file()), None)
        if src and not (data / rel).is_file() and not stock.has("data/" + rel):
            (data / rel).parent.mkdir(parents=True, exist_ok=True)
            (data / rel).write_bytes(src.read_bytes())
            done.append(n)
    return done


def build_mod(mc1_root: Path, converted: list[Path], pool: Path, stock_root: Path, csv_roots: list[Path], out: Path, mods: Path | None = None,
              models: list[Path] = ()) -> dict:
    """The whole campaign mod in `out`. converted = folders that convert_mission wrote (each with data/); pool = the port install
    install_pool filled; stock_root = an install with misc.fst and mission.fst; csv_roots = mod folders with vehicle files;
    models = folders whose data/tgl goes before stock's (compat-core, plain files)."""
    import json

    from tools.mission_codec import Install

    from . import between, install_pool, ranges, sizes, speeds
    from .content import load_pool_map
    from .emit import load_stand_ins
    if out.exists():
        raise ConvertError(f"{out} exists")
    files = {rel: pool / rel for rel in json.loads((pool / install_pool.POOL_FILES).read_text(encoding="utf-8"))["files"]
             if not rel.endswith("mc1_pool_map.json")}
    for folder in converted:
        for f in folder.rglob("*"):
            rel = f.relative_to(folder).as_posix()
            if f.is_file() and rel in files and files[rel].read_bytes() != f.read_bytes():
                raise ConvertError(f"{rel} differs between {files[rel]} and {f}")
            if f.is_file():
                files[rel] = f
    for rel, f in files.items():
        (out / rel).parent.mkdir(parents=True, exist_ok=True)
        (out / rel).write_bytes(f.read_bytes())
    stand_ins = load_stand_ins(mc1_root)
    mfst = Mc1Fst.open(Path(mc1_root) / "MISSION.FST")
    used = {p.profile.upper() for s in install_pool.all_scenarios(mc1_root)
            for p in read_mission(parse_fit(_read_text(mfst, f"data/missions/{s}.fit"))).parts if p.profile.upper().startswith("PV")}
    profiles = {p: _read_text(mfst, f"data/missions/profiles/{p.lower()}.fit") for p in used}
    install_pool.set_strike_values(out / "data/objects/object2.pak", Path(mc1_root) / "DATA/OBJECTS/OBJECT2.PAK")
    install_pool.set_rounds(out / "data/objects", mc1_root, stock_root)
    ranges.write(mc1_root, out / "data", stock_root)
    speeds.write(out / "data", stock_root, models)
    sizes.write(out / "data", stock_root, models)
    report = {"values": install_pool.set_object_values(out / "data/objects/object2.pak", stand_ins, load_pool_map(pool)),
              "loadouts": install_pool.set_vehicle_loadouts(out / "data/objects/object2.pak", profiles, stand_ins, load_pool_map(pool)),
              "missions": make_mod_missions(out / "data/missions"),
              "vehicles": ship_vehicle_csvs(out / "data", Install(stock_root), csv_roots),
              "between": between.write(mc1_root, out / "data", list(KEYS), stock_root, mods)}
    from . import texcheck
    roots = [Path(stock_root), Path(stock_root) / "paks/stock.mc2pak", Path(stock_root) / "paks/loose.mc2pak", *([Path(mods).parent / "paks" / n for n in ("stock.mc2pak", "loose.mc2pak", "extras.mc2pak")] if mods else [])]   # the game itself: models is only read for speeds and sizes, never part of the mod
    gone = texcheck.missing(out / "data/tgl", roots)
    if gone and mods:   # a texture only the compatibility packs hold (MCO's Mad Cat skin) goes into this mod
        report["textures_shipped"] = texcheck.ship(gone, [Path(mods) / m / "mod.mc2pak" for m in ("mco-compat", "mc2x-compat", "compat-core")], out / "data/tgl")
        gone = texcheck.missing(out / "data/tgl", roots)
    report["textures_missing"] = gone
    if report["textures_missing"]:
        print(f"WARNING: models name textures that neither the mod nor the game has (they draw white): {report['textures_missing']}", flush=True)
    (out / "mod.json").write_text(json.dumps({
        "schema": "mc2-mod/1", "id": "mc1_campaign", "name": "MechCommander 1", "version": "1.0.0", "type": "campaign",
        "author": "FASA Interactive / Microsoft", "campaign_group": "MechCommander 1", "dependencies": [],
        "description": "Converted on this PC from the player's own MechCommander 1 files. Do not share."}, indent=2),
        encoding="utf-8", newline="\n")
    return report
