#!/usr/bin/env python3
"""make_credit_mod.py -- build a tiny mod that credits the model of an existing mech.

    py -3 make_credit_mod.py <game folder> <mods folder>/howto-credit --mech atlas --credit "Jane Doe|example.org"

The mech lab shows "Model by: <author> (<source>)" at the top of the preview when the mech's
appearance .ini carries a [ModelCredit] block with both Author and Source (code/model_credit.h).
This mod copies the stock data/tgl/<mech>.ini (and <mech>enc.ini, the encyclopedia model the lab
prefers when it exists) out of paks/stock.mc2pak, adds the block, and ships the copies as loose
overrides. The stock pack itself is only read. Remove the mod to remove the credit.

A model you made yourself carries the block in its own .ini (make_chassis_mod.py --credit).
"""
import argparse
import json
import pathlib
import sys
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
try:  # the credit writer lives next door in chassis/ (kept in one place)
    sys.path.insert(0, str(HERE.parent / "chassis"))
    from make_chassis_mod import add_model_credit  # noqa: E402
except ImportError as e:
    raise SystemExit(f"make_credit_mod.py needs ../chassis/make_chassis_mod.py next to it: {e}")


def credited_inis(pak, mech, author, source):
    """{member: bytes} for the mech's appearance .ini files in the pack, each with the credit block."""
    out = {}
    with zipfile.ZipFile(pak) as z:
        names = {n.lower(): n for n in z.namelist()}
        for stem in (mech, mech + "enc"):
            member = names.get(f"data/tgl/{stem}.ini".lower())
            if member:
                text = z.read(member).decode("latin-1")
                out[f"data/tgl/{stem}.ini"] = add_model_credit(text, author, source).encode("latin-1")
    if f"data/tgl/{mech}.ini" not in out:
        raise SystemExit(f"data/tgl/{mech}.ini is not in {pak}")
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("game")
    ap.add_argument("out")
    ap.add_argument("--mech", required=True, help="appearance stem of a stock mech, e.g. atlas")
    ap.add_argument("--credit", required=True, metavar="AUTHOR|SOURCE")
    a = ap.parse_args()
    author, _, source = a.credit.partition("|")
    out = pathlib.Path(a.out)
    files = credited_inis(pathlib.Path(a.game) / "paks" / "stock.mc2pak", a.mech.lower(), author, source)
    for member, data in files.items():
        path = out / member
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        print("wrote", member)
    (out / "mod.json").write_text(json.dumps({
        "id": out.name, "name": f"How-to example: model credit for {a.mech}", "type": "assets", "version": "1.0.0",
        "description": "Adds a [ModelCredit] block to one stock mech so the mech lab shows its provenance label.",
        "dependencies": [], "capabilities": []}, indent=2) + "\n", encoding="ascii")
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
