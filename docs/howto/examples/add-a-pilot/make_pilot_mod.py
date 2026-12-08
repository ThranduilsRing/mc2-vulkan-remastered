#!/usr/bin/env python3
"""Build the add-a-pilot example mod: one new pilot, "Ridge", on the hiring roster.

    py -3 make_pilot_mod.py <stock folder> <mods folder>/howto-pilot

<stock folder> holds what extract_stock.py pulled out of the game:
    data/missions/warriors/pmwflash.fit   (a stock pilot, used as the template)
    data/objects/pilots.csv               (the roster, one pilot file name per line)
The new pilot file is pmwhowto.fit; the roster gets one more line, pmwhowto.
"""
import json
import pathlib
import re
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src = pathlib.Path(sys.argv[1]) / "data"
    out = pathlib.Path(sys.argv[2])
    fit = (src / "missions" / "warriors" / "pmwflash.fit").read_bytes().decode("latin-1")
    for pattern, repl in (
        (r'(st Name =\s+)"Flash"', r'\1"Ridge"'),
        (r'(st Callsign =\s+)"FLASH"', r'\1"RIDGE"'),
        (r"(ul ID =\s+)80", r"\g<1>200"),
        (r"(l DescIndex =\s+)42005", r"\g<1>0"),   # 0 = use the Name above, not a string-table entry
        (r"(c Piloting =\s+)54", r"\g<1>70"),
        (r"(c Gunnery =\s+)45", r"\g<1>75"),
    ):
        fit, n = re.subn(pattern, repl, fit, count=1)
        if n != 1:
            raise SystemExit(f"template changed, pattern not found: {pattern}")
    warriors = out / "data" / "missions" / "warriors"
    warriors.mkdir(parents=True, exist_ok=True)
    (warriors / "pmwhowto.fit").write_bytes(fit.encode("latin-1"))

    roster = (src / "objects" / "pilots.csv").read_bytes()
    if not roster.endswith(b"\r\n"):
        roster += b"\r\n"
    objects = out / "data" / "objects"
    objects.mkdir(parents=True, exist_ok=True)
    (objects / "pilots.csv").write_bytes(roster + b"pmwhowto\r\n")

    (out / "mod.json").write_text(json.dumps({
        "id": out.name, "name": "How-to example: one new pilot", "type": "assets", "version": "1.0.0",
        "description": "Adds the pilot Ridge to the hiring roster.", "dependencies": []}, indent=2) + "\n",
        encoding="ascii")
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
