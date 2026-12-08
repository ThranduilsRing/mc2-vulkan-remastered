#!/usr/bin/env python3
"""Append one new variant block to a stock chassis CSV (the 23 + 97n layout).

    py -3 make_variant.py <stock werewolf.csv> <mods folder>/howto-werewolf \
        --base 0 --name "Werewolf Burst" --swap 30=66:"Burst Laser"

--base N     copy variant block N of the stock file (0 = the first block).
--name       the new variant's name (shown in the mech bay and mech lab).
--swap I=C:T replace loadout item I with component C (a compbas ordinal),
             shown as text T. May be repeated.

Rules this script keeps for you (the engine does not forgive a slip):
  * blocks are 97 rows; the variant name of block n sits on row 23 + 97 * n;
  * the new block is appended, never inserted (missions refer to variants by
    number);
  * the new variant is made visible (the stock Hidden flag is removed).
"""
import argparse
import csv
import io
import json
import pathlib
import sys

BLOCK = 97
FIRST_NAME_ROW = 23  # 1-based row of the first VariantName


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("stock")
    ap.add_argument("out")
    ap.add_argument("--base", type=int, default=0)
    ap.add_argument("--name", required=True)
    ap.add_argument("--swap", action="append", default=[])
    a = ap.parse_args()

    stock = pathlib.Path(a.stock)
    text = stock.read_bytes().decode("latin-1")
    rows = list(csv.reader(io.StringIO(text)))
    while rows and not any(rows[-1]):
        rows.pop()  # drop trailing blank rows, we pad exactly below

    # How many blocks does the stock file carry? The name must sit on 23 + 97n.
    n = 0
    while len(rows) >= FIRST_NAME_ROW + BLOCK * n and rows[FIRST_NAME_ROW + BLOCK * n - 1][0] == "VariantName":
        n += 1
    print(f"stock file has {n} variant block(s); the new one is number {n}")
    name_row = FIRST_NAME_ROW + BLOCK * n
    start = name_row - 4  # 0-based index of the row "VariantInfo"
    while len(rows) < start:
        rows.append([""] * 15)  # pad a short file up to the block start

    base_start = FIRST_NAME_ROW + BLOCK * a.base - 4
    block = [list(r) for r in rows[base_start : base_start + BLOCK]]
    # Row layout inside a block: 0 VariantInfo, 1 Identification, 2 VariantID, 3 VariantName
    block[1] = ["Identification"] + [""] * (len(block[1]) - 1)  # drops the Hidden flag
    block[2][1] = f"{n:04d}"
    block[3][1] = a.name
    for swap in a.swap:
        item, rest = swap.split("=", 1)
        comp, label = rest.split(":", 1)
        row = block[6 + int(item)]  # block row 6 is Item0MasterId
        if not row[0].startswith(f"Item{item}MasterId"):
            print("unexpected row for item", item, row[:2])
            return 1
        row[4] = comp
        row[5] = label
    rows = rows[:start] + block

    out = pathlib.Path(a.out)
    (out / "data" / "objects").mkdir(parents=True, exist_ok=True)
    buf = io.StringIO()
    csv.writer(buf, lineterminator="\r\n").writerows(rows)
    (out / "data" / "objects" / stock.name).write_bytes(buf.getvalue().encode("latin-1"))
    (out / "mod.json").write_text(
        json.dumps(
            {
                "id": out.name,
                "name": "How-to example: " + a.name,
                "type": "assets",
                "version": "1.0.0",
                "description": "One new variant of an existing chassis.",
                "dependencies": [],
            },
            indent=2,
        )
        + "\n",
        encoding="ascii",
    )
    print("wrote", out / "data" / "objects" / stock.name, f"({len(rows)} rows; name on row {name_row})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
