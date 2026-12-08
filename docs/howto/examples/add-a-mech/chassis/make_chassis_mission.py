#!/usr/bin/env python3
"""Build a one-mission mod that fields the new Box Walker chassis (the add-a-mech example).

    py -3 make_chassis_mission.py <extracted stock folder> <mods folder>/howto-chassis-mission

<extracted stock folder> holds what extract_stock.py pulled out of the game (data/missions/mc2_01.fit,
.abl, .pak and data/textures/mc2_01.lst + .burnin.tga.ktx2). The mission "howto_chassis_01" is a renamed
copy of mc2_01 whose first player Werewolf is replaced by the Box Walker: `st CSVFile = "howto_boxwalker"`.
"""
import json
import pathlib
import shutil
import sys

STEM = "howto_chassis_01"
# A package chassis has no fixed object number: the engine hands out numbers after the last
# Object2.pak packet, in chassis-id order (1188 on the released game with this one chassis).
# A mission part fields it by that number; the log line "[PACKAGE_CHASSIS] registered ... objType=N"
# prints it. Pass a different number as the optional third argument if your game differs.
OBJECT_NUMBER = "1188"


def main() -> int:
    if len(sys.argv) not in (3, 4):
        print(__doc__)
        return 2
    src = pathlib.Path(sys.argv[1]) / "data"
    out = pathlib.Path(sys.argv[2])
    number = sys.argv[3] if len(sys.argv) == 4 else OBJECT_NUMBER
    mis, tex = out / "data" / "missions", out / "data" / "textures"
    for d in (mis, tex):
        d.mkdir(parents=True, exist_ok=True)
    fit = (src / "missions" / "mc2_01.fit").read_bytes().decode("latin-1")
    for old, new in (
        ('st MissionName = "mc2_01"\r\nb MissionNameUseResourceString = TRUE',
         'st MissionName = "Box Walker Ridge"\r\nb MissionNameUseResourceString = FALSE'),
        ('st ScenarioScript = "mc2_01"', f'st ScenarioScript = "{STEM}"'),
        ('[Part1]\r\nul ObjectNumber = 45\r\n', f'[Part1]\r\nul ObjectNumber = {number}\r\n'),
        ('st CSVFile = "Werewolf"\r\nul VariantNumber = 0', 'st CSVFile = "howto_boxwalker"\r\nul VariantNumber = 0'),
    ):
        if old not in fit:
            raise SystemExit(f"not found in mc2_01.fit: {old!r}")
        fit = fit.replace(old, new, 1)
    (mis / f"{STEM}.fit").write_bytes(fit.encode("latin-1"))
    abl = (src / "missions" / "mc2_01.abl").read_bytes().decode("latin-1").replace("module mc2_01 :", f"module {STEM} :", 1)
    (mis / f"{STEM}.abl").write_bytes(abl.encode("latin-1"))
    shutil.copyfile(src / "missions" / "mc2_01.pak", mis / f"{STEM}.pak")
    for suffix in (".lst", ".burnin.tga.ktx2"):
        if (src / "textures" / f"mc2_01{suffix}").exists():
            shutil.copyfile(src / "textures" / f"mc2_01{suffix}", tex / f"{STEM}{suffix}")
    (out / "mod.json").write_text(json.dumps({
        "id": out.name, "name": "How-to example: Box Walker Ridge", "type": "campaign", "version": "1.0.0",
        "description": "One mission whose first player mech is the Box Walker chassis.",
        "dependencies": ["howto-chassis"]}, indent=2) + "\n", encoding="ascii")
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
