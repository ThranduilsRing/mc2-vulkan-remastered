#!/usr/bin/env python3
"""Finish the add-an-effect example mod: point the Burst Laser at the new weapon-effect row.

    py -3 make_effect_mod.py <stock effects.csv> <mods folder>

Needs the mod folder to hold howto-weapons (from add-a-weapon) and writes
<mods folder>/howto-plasma. The mod's own files (new effect, new effects row) are
copied from the howto-plasma folder next to this script; the only generated file is
compbas.csv, a copy of howto-weapons' table with the Burst Laser's "Special FX ID"
changed from 17 to the new row's id (the number of stock rows in effects.csv).
"""
import csv
import pathlib
import shutil
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    stock_effects = pathlib.Path(sys.argv[1])
    mods = pathlib.Path(sys.argv[2])
    here = pathlib.Path(__file__).resolve().parent / "howto-plasma"
    out = mods / "howto-plasma"

    stock_rows = len(stock_effects.read_bytes().split(b"\r\n")) - 1  # header line
    while stock_effects.read_bytes().split(b"\r\n")[stock_rows] == b"":
        stock_rows -= 1  # trailing blank lines
    new_id = stock_rows  # ids are 0-based: the new row comes right after the last stock row
    add_row = (here / "data/objects/effects_add.csv").read_bytes().split(b"\r\n")[1]
    if not add_row.startswith(f"{new_id},".encode()):
        print(f"effects_add.csv row should start with id {new_id} (the stock file has {stock_rows} rows): {add_row[:30]!r}")
        return 1

    src = (mods / "howto-weapons/data/objects/compbas.csv").read_bytes().split(b"\r\n")
    header = next(csv.reader([src[0].decode("latin-1")]))  # some header names contain commas
    fx_col = header.index("Special FX ID")
    row = src[67].decode("latin-1").split(",")  # ordinal 66 is file line 68
    if row[2] != "Burst Laser" or row[fx_col] != "17":
        print(f"line 68 is not the howto Burst Laser with FX 17: {row[:3]} {row[fx_col]}")
        return 1
    row[fx_col] = str(new_id)
    src[67] = ",".join(row).encode("latin-1")

    shutil.copytree(here, out, dirs_exist_ok=True)
    (out / "data/objects/compbas.csv").write_bytes(b"\r\n".join(src))
    print(f"wrote {out}: Burst Laser now uses weapon-effect row {new_id}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
