#!/usr/bin/env python3
"""Build the add-a-weapon example mod from your own copy of the stock compbas.csv.

    py -3 make_weapon_mod.py <stock compbas.csv> <mods folder>/howto-weapons

It fills three free rows (ordinals 66, 67 and 68, file lines 68-70) of the
component table and writes the display-name strings. Nothing else in
compbas.csv changes. The stock file is not shipped with this example: you
extract it from your own install (see the page).
"""
import json
import pathlib
import sys

NEW_ROWS = {
    # ordinal: row text. Column order is the header of compbas.csv.
    66: "66,EnergyWeapon,Burst Laser,1,1.80,3.50,2.00,2.00,80.00,1700,short,No,Yes,Yes,Yes,Yes,Yes,No,No,0,0,17,0,MCL_MC_Laser.tga,MCL_MC_Laser,32066,34066,1,1",
    67: "67,MissileWeapon,LRM10 Rack,3,9.50,4.00,6.00,3.00,300.00,3000,long,No,Yes,Yes,Yes,Yes,Yes,No,No,LRM,0,9,68,MCL_MC_LRMRack.tga,MCL_MC_LRMRack,32067,34067,1,1",
    68: "68,Ammo,LRM10 Rack Ammo,1,12.00,NA,0.00,1.00,NA,NA,0,Yes,Yes,Yes,Yes,Yes,Yes,Yes,Yes,na,0,0,0,0,0,32068,34068,0,0",
}

STRINGS = """\
String {
    key = "mod.howto-weapons.component.66.name"
    text = "Burst Laser"
    legacyId = 32066
    source = "mod:howto-weapons"
}
String {
    key = "mod.howto-weapons.component.66.abbrev"
    text = "BurstL"
    legacyId = 33066
    source = "mod:howto-weapons"
}
String {
    key = "mod.howto-weapons.component.67.name"
    text = "LRM10 Rack"
    legacyId = 32067
    source = "mod:howto-weapons"
}
String {
    key = "mod.howto-weapons.component.67.abbrev"
    text = "LRM10"
    legacyId = 33067
    source = "mod:howto-weapons"
}
String {
    key = "mod.howto-weapons.component.68.name"
    text = "LRM10 Rack Ammo"
    legacyId = 32068
    source = "mod:howto-weapons"
}
String {
    key = "mod.howto-weapons.component.68.abbrev"
    text = "LRM10 Ammo"
    legacyId = 33068
    source = "mod:howto-weapons"
}
"""


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src = pathlib.Path(sys.argv[1])
    out = pathlib.Path(sys.argv[2])
    raw = src.read_bytes()
    lines = raw.split(b"\r\n")
    for ordinal, text in NEW_ROWS.items():
        line_no = ordinal + 2  # 1-based file line: header is line 1, ordinal 0 is line 2
        old = lines[line_no - 1].decode("latin-1")
        if not old.startswith(f"{ordinal},undefined,"):
            print(f"ordinal {ordinal} is not free in {src}: {old[:40]}")
            return 1
        lines[line_no - 1] = text.encode("latin-1")
    obj = out / "data" / "objects"
    obj.mkdir(parents=True, exist_ok=True)
    (obj / "compbas.csv").write_bytes(b"\r\n".join(lines))
    txt = out / "data" / "defs" / "text" / "en_us"
    txt.mkdir(parents=True, exist_ok=True)
    (txt / "howto_weapons_strings.fit").write_text(STRINGS, encoding="ascii")
    (out / "mod.json").write_text(
        json.dumps(
            {
                "id": "howto-weapons",
                "name": "How-to example: two new weapons",
                "type": "assets",
                "version": "1.0.0",
                "description": "Adds the Burst Laser and the LRM10 Rack with its ammo.",
                "dependencies": [],
            },
            indent=2,
        )
        + "\n",
        encoding="ascii",
    )
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
