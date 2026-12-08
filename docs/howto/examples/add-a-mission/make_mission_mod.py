#!/usr/bin/env python3
"""Build the add-a-mission / add-a-campaign example from the stock mission mc2_01.

    py -3 make_mission_mod.py <extracted stock folder> <mods folder>/howto-campaign

<extracted stock folder> holds what extract_stock.py pulled out (see the page).
The new mission is a renamed copy of mc2_01 with four edits: a new name, a
15 minute time limit, the first player mech swapped for the new Werewolf variant,
and its own ABL script. The campaign file lists that one mission.
"""
import json
import pathlib
import shutil
import sys

STEM = "howto_01"


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src = pathlib.Path(sys.argv[1]) / "data"
    out = pathlib.Path(sys.argv[2])
    mis = out / "data" / "missions"
    tex = out / "data" / "textures"
    cam = out / "data" / "campaign"
    for d in (mis, tex, cam):
        d.mkdir(parents=True, exist_ok=True)

    fit = (src / "missions" / "mc2_01.fit").read_bytes().decode("latin-1")
    def sub(old: str, new: str, count: int = 1) -> None:
        nonlocal fit
        if fit.count(old) < 1:
            raise SystemExit(f"not found in mc2_01.fit: {old!r}")
        fit = fit.replace(old, new, count)

    sub('st MissionName = "mc2_01"\r\nb MissionNameUseResourceString = TRUE',
        'st MissionName = "Howto Ridge"\r\nb MissionNameUseResourceString = FALSE')
    sub("f TimeLimit = -1.000000", "f TimeLimit = 900.000000")
    sub('st ScenarioScript = "mc2_01"', f'st ScenarioScript = "{STEM}"')
    # First player mech (Part1) is a Werewolf: ask for variant number 1, the new one.
    sub('st CSVFile = "Werewolf"\r\nul VariantNumber = 0', 'st CSVFile = "Werewolf"\r\nul VariantNumber = 1')
    (mis / f"{STEM}.fit").write_bytes(fit.encode("latin-1"))

    abl = (src / "missions" / "mc2_01.abl").read_bytes().decode("latin-1")
    abl = abl.replace("module mc2_01 :", f"module {STEM} :", 1)
    (mis / f"{STEM}.abl").write_bytes(abl.encode("latin-1"))

    # Terrain and object placement are keyed by the mission name: same pak, new name.
    shutil.copyfile(src / "missions" / "mc2_01.pak", mis / f"{STEM}.pak")
    for suffix in (".lst", ".burnin.tga.ktx2"):
        s = src / "textures" / f"mc2_01{suffix}"
        if s.exists():
            shutil.copyfile(s, tex / f"{STEM}{suffix}")

    # Purchase list: stock purchase01.fit plus the three new components, so they can be bought.
    pur = (src / "missions" / "purchase01.fit").read_bytes().decode("latin-1")
    pur = pur.replace("l Component12 = 120\t\t//LRM5 Rack",
                      "l Component12 = 120\t\t//LRM5 Rack\r\nl Component13 = 66\t\t//Burst Laser\r\nl Component14 = 67\t\t//LRM10 Rack\r\nl Component15 = 68\t\t//LRM10 Rack Ammo", 1)
    (mis / "howto_purchase.fit").write_bytes(pur.encode("latin-1"))

    (cam / "howto.fit").write_text(
        "FITini\n\n[Campaign]\n\nl GroupCount = 1\nl CBills = 60000\nl NameID = 60021\nst FinalVideo = \"\"\n\n"
        "[Group0]\n\nl NumberToComplete = 1\nl MissionCount = 1\nst OperationFile = \"MCL_CM_op1_1\"\n"
        "st Video = \"\"\nl Tune = 22\n\n[Group0Mission0]\n\nst FileName = \"" + STEM + "\"\n"
        "b Mandatory = TRUE\nst PurchaseFile = \"howto_purchase\"\nb PlayLogistics = 0\nb PlaySalvage = 0\n"
        "b PlayPilotPromotion = 0\nb PlayPurchasing = 0\nb PlaySelection = 0\n\nFitEnd\n",
        encoding="ascii")
    (out / "mod.json").write_text(
        json.dumps({"id": out.name, "name": "How-to example: Howto Ridge", "type": "campaign", "version": "1.0.0",
                    "description": "One mission with a new Werewolf variant.", "dependencies": ["howto-weapons", "howto-werewolf"]},
                   indent=2) + "\n", encoding="ascii")
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
