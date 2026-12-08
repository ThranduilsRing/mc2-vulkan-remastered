#!/usr/bin/env python3
"""Extract files from the game's stock content pack (paks/stock.mc2pak).

    py -3 extract_stock.py <game folder> <output folder> <member> [<member> ...]
    py -3 extract_stock.py <game folder> --list <text>

The pack is a ZIP file compressed with Zstandard. Python 3.14 or newer opens it
with the standard zipfile module, so no extra package is needed. Members are
the game's own paths, for example data/objects/compbas.csv.
"""
import pathlib
import sys
import zipfile


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    pack = pathlib.Path(sys.argv[1]) / "paks" / "stock.mc2pak"
    z = zipfile.ZipFile(pack)
    if sys.argv[2] == "--list":
        needle = sys.argv[3].lower()
        for name in z.namelist():
            if needle in name.lower():
                print(name)
        return 0
    out = pathlib.Path(sys.argv[2])
    for member in sys.argv[3:]:
        z.extract(member, out)
        print("extracted", member)
    return 0


if __name__ == "__main__":
    sys.exit(main())
