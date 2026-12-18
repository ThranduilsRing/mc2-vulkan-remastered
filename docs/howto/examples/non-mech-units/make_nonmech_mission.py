#!/usr/bin/env python3
"""Build a one-mission mod that places a VTOL and a dropship as mission parts and patrols them.

    py -3 make_nonmech_mission.py <extracted stock folder> <mods folder>/howto-nonmech

<extracted stock folder> holds what extract_stock.py pulled out of the game (data/missions/mc2_01.fit,
.abl, .pak, data/textures/mc2_01.lst + .burnin.tga.ktx2) and the stock patrol brain
data/missions/warriors/mc2_01_pat1_1.abl. The mission "howto_nonmech_01" is a renamed copy of mc2_01 whose
second and third player Bushwackers are replaced by VTOL2 and Leopard (object numbers from the compat-core
pack's Buildings.csv, FitID column), set to computer control with a patrol brain of their own.
"""
import json
import pathlib
import re
import shutil
import sys

STEM = "howto_nonmech_01"
BRAIN = "howto_nonmech_patrol"
# (part number, unused, FitID in Buildings.csv, CSVFile = the File Name column, patrol x, patrol y0..y1)
UNITS = (
    (2, 3, 1292, "vtol2", 2368.0, -1941.0, -1541.0),
    (3, 4, 1259, "leopard", 2538.0, -2069.0, -1669.0),
)


def edit_part(fit: str, part: int, number: int, csv_name: str) -> str:
    """Rewrite [PartN] (new object, computer control) and the [WarriorN] block before it (patrol brain)."""
    pm = re.search(rf"\r\n\r\n\[Part{part}\]\r\n.*?(?=\r\n\r\n\[Warrior{part + 1}\])", fit, re.S)
    wm = re.search(rf"\[Warrior{part}\]\r\n.*?(?=\r\n\[Part{part}\])", fit, re.S)
    if not pm or not wm:
        raise SystemExit(f"[Warrior{part}]/[Part{part}] not found in mc2_01.fit")
    pblock, wblock = pm.group(0), wm.group(0)
    for old, new in (("ul ObjectNumber = 874", f"ul ObjectNumber = {number}"),
                     ("b PlayerPart = TRUE", "b PlayerPart = FALSE"),
                     ('st CSVFile = "Bushwacker"', f'st CSVFile = "{csv_name}"')):
        if old not in pblock:
            raise SystemExit(f"[Part{part}] is not the expected Bushwacker: {old!r}")
        pblock = pblock.replace(old, new, 1)
    # The brain's three cells are the stock patrol's: sight range 150, two flags.
    wblock = re.sub(r'st Profile = "[^"]*"', 'st Profile = "PMWRegular"', wblock, count=1)
    wblock = wblock.replace('st Brain = "PBrain"\r\nl NumCells = 0', f'st Brain = "{BRAIN}"\r\nl NumCells = 3', 1)
    if BRAIN not in wblock:
        raise SystemExit(f"[Warrior{part}] has no PBrain line")
    wblock = wblock.rstrip("\r\n") + "".join(
        f"\r\n\r\n[Warrior{part}Cell{i}]\r\nl Cell = {c}\r\nl MemType = {t}\r\nf Value = {v}"
        for i, (c, t, v) in enumerate(((2, 1, "150.000000"), (9, 0, "0.000000"), (28, 0, "0.000000"))))
    # wm precedes pm in the file; replace the later span first so the earlier offsets hold.
    return fit[:wm.start()] + wblock + fit[wm.end():pm.start()] + pblock + fit[pm.end():]


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src = pathlib.Path(sys.argv[1]) / "data"
    out = pathlib.Path(sys.argv[2])
    mis, tex, war = out / "data" / "missions", out / "data" / "textures", out / "data" / "missions" / "warriors"
    for d in (mis, tex, war):
        d.mkdir(parents=True, exist_ok=True)

    fit = (src / "missions" / "mc2_01.fit").read_bytes().decode("latin-1")
    for old, new in (
        ('st MissionName = "mc2_01"\r\nb MissionNameUseResourceString = TRUE',
         'st MissionName = "Rotor Ridge"\r\nb MissionNameUseResourceString = FALSE'),
        ('st ScenarioScript = "mc2_01"', f'st ScenarioScript = "{STEM}"'),
    ):
        if old not in fit:
            raise SystemExit(f"not found in mc2_01.fit: {old!r}")
        fit = fit.replace(old, new, 1)
    for part, _warrior, number, name, _x, _y0, _y1 in UNITS:
        fit = edit_part(fit, part, number, name)
    # The warrior blocks sit after their part: the brain and its three cells are set by edit_part's NumCells.
    (mis / f"{STEM}.fit").write_bytes(fit.encode("latin-1"))

    abl = (src / "missions" / "mc2_01.abl").read_bytes().decode("latin-1").replace("module mc2_01 :", f"module {STEM} :", 1)
    (mis / f"{STEM}.abl").write_bytes(abl.encode("latin-1"))
    shutil.copyfile(src / "missions" / "mc2_01.pak", mis / f"{STEM}.pak")
    for suffix in (".lst", ".burnin.tga.ktx2"):
        if (src / "textures" / f"mc2_01{suffix}").exists():
            shutil.copyfile(src / "textures" / f"mc2_01{suffix}", tex / f"{STEM}{suffix}")

    # The patrol brain: the stock Centipede patrol with its two points moved to a 400 m leg beside the units and no trigger.
    brain = (src / "missions" / "warriors" / "mc2_01_pat1_1.abl").read_bytes().decode("latin-1")
    brain = brain.replace("fsm mc2_01_Pat1_1;", f"fsm {BRAIN};", 1)
    # The stock brain waits for the mission script's patrol1_triggered flag; ours starts patrolling at once.
    if "if (patrol1_triggered) then" not in brain:
        raise SystemExit("patrol trigger not found in mc2_01_pat1_1.abl")
    brain = brain.replace("if (patrol1_triggered) then", "if (true) then", 1)
    _, _, _, _, x, y0, y1 = UNITS[0]
    for old, new in (("startBase1PatrolPath[0, 0] = 2368.000;", f"startBase1PatrolPath[0, 0] = {x:.3f};"),
                     ("startBase1PatrolPath[0, 1] = 2752.000;", f"startBase1PatrolPath[0, 1] = {y0:.3f};"),
                     ("startBase1PatrolPath[1, 0] = 1728.000;", f"startBase1PatrolPath[1, 0] = {x:.3f};"),
                     ("startBase1PatrolPath[1, 1] = 2240.000;", f"startBase1PatrolPath[1, 1] = {y1:.3f};")):
        if old not in brain:
            raise SystemExit(f"not found in mc2_01_pat1_1.abl: {old!r}")
        brain = brain.replace(old, new, 1)
    (war / f"{BRAIN}.abl").write_bytes(brain.encode("latin-1"))

    (out / "mod.json").write_text(json.dumps({
        "id": out.name, "name": "How-to example: Rotor Ridge", "type": "campaign", "version": "1.0.0",
        "description": "One mission with a VTOL and a dropship placed as mission parts, patrolling.",
        "dependencies": ["compat-core"]}, indent=2) + "\n", encoding="ascii")
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
