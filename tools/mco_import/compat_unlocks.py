#!/usr/bin/env python3
"""compat_unlocks.py -- the stock-campaign unlock table for the MCO/MC2X (compat-core), BT2018 and MC2X campaign chassis.

Owner 11-29: each chassis unlocks at the stock mission where the first stock chassis of the same weight class
unlocks (light < 40 t, medium < 60, heavy < 80, assault >= 80: the purchase screen's own bands); variants follow
their chassis (one chassis stem, one row). The stock progression is read from the stock purchaseNN.fit files.

Writes data/defs/purchase/unlocks.fit (keeps the hand-written rows above the marker, regenerates everything under it):
  [Unlocks]    Unit<n>/Mission<n>  chassis stem -> first mission it is sold
  [Vehicles]   Unit<n>/Icon<n>     chassis stems that are vehicles (object class 3 or helicopter) + the campaign's IconIndex
  [NotForSale] Unit<n>             dropships, warships, turrets and scripted objects: never in the purchase list
and the owner-facing table (--md): mission -> chassis added.

  py -3 tools/mco_import/compat_unlocks.py --stock-src <mc2srcdata> --mods <install>/mods --md <unlocks.md>
"""
import argparse, csv, re, sys, zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_object2 import read_pak  # noqa: E402

MARKER = "// ---- compat rows (tools/mco_import/compat_unlocks.py; regenerate, do not edit) ----"
PACKS = ["compat-core", "bt2018_mechs", "MC2X-DEE", "MC2X-DWE", "MC2X-HPE", "MC2X-MCE", "MC2X-TCE"]
PAK_PACKS = ["compat-core", "mc2x-compat", "mco-compat"]
BANDS = [("light", 0, 40), ("medium", 40, 60), ("heavy", 60, 80), ("assault", 80, 1e9)]
# Dropships, warships, landers, turrets and scripted objects: not units the player buys (owner 11-29).
NOT_FOR_SALE = {"fortress", "warship", "lion", "union", "union2", "unionc", "overlord", "overlordc", "cargodropship", "cargodropship2",
                "lander", "leopard", "jfbroadsword", "omega", "twincannon", "hgt", "darkfield", "furor", "fixedartillery", "suicider",
                "mobilesensorcontrol", "mobileturretcontrol", "call4strike", "drone", "jamfly", "mercenary", "specialist", "prisoner", "salamanderarmor", "mobilehq2"}


def band(tons):
    return next(n for n, lo, hi in BANDS if lo <= tons < hi)


def tonnage(path):
    for line in Path(path).read_text(encoding="latin1").splitlines()[:8]:
        c = line.split(",")
        if len(c) > 4 and c[3] == "Tonnage":
            try: return float(c[4])
            except ValueError: return None
    return None


def stock_progression(src):
    """band -> first stock mission, plus the stock chassis stems (never re-listed)."""
    first, stems = {}, set()
    for n in range(1, 25):
        text = (Path(src) / f"missions/purchase{n:02d}.fit").read_text(encoding="latin1")
        for m in re.findall(r'st\s+Mech\d+\s*=\s*"([^"]+)"', text):
            m = m.lower(); stems.add(m)
            p = Path(src) / f"objects/{m}.csv"
            t = tonnage(p) if p.exists() else None
            if t is not None: first.setdefault(band(t), n)
    return first, stems


def packet_class(mods):
    """stem -> (object class, IconIndex, special type) from the pak packets the compat packs ship."""
    out = {}
    for pack in PAK_PACKS:
        root = Path(mods) / pack
        pak, bcsv = root / "data/objects/object2.pak", root / "data/art/buildings.csv"
        if not (pak.exists() and bcsv.exists()): continue
        n, slots = read_pak(pak)
        for r in csv.DictReader(open(bcsv, encoding="latin1")):
            stem, fid = r["File Name"].lower(), int(r["FitID"])
            if stem in out or r["Type"] != "MECH" or fid >= n or slots[fid][0] == 7: continue
            t, b = slots[fid]
            if t == 4:
                try: b = zlib.decompress(b)
                except zlib.error: pass
            text = b.decode("latin1")
            cls = re.search(r"ObjectTypeNum\s*=\s*(\d+)", text)
            icon = re.search(r"IconIndex\s*=\s*(\d+)", text)
            out[stem] = (int(cls.group(1)) if cls else 2, int(icon.group(1)) if icon else 0, r["SPECIAL TYPE"])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stock-src", required=True)
    ap.add_argument("--mods", required=True)
    ap.add_argument("--table", default=str(Path(__file__).resolve().parents[2] / "data/defs/purchase/unlocks.fit"))
    ap.add_argument("--md")
    a = ap.parse_args()
    first, stock = stock_progression(a.stock_src)
    print("stock first mission per band:", first)
    table = Path(a.table)
    head = table.read_text(encoding="utf-8").split(MARKER)[0].rstrip() + "\n"
    listed = set(m.lower() for m in re.findall(r'st\s+Unit\d+\s*=\s*"([^"]+)"', head))
    top = max(int(i) for i in re.findall(r"Unit(\d+)\s*=", head)) + 1
    classes = packet_class(a.mods)
    chassis = {}
    for pack in PACKS:
        for p in sorted((Path(a.mods) / pack / "data/objects").glob("*.csv")):
            chassis.setdefault(p.stem.lower(), p)
    rows, vehicles, nfs = [], [], []
    for stem, p in sorted(chassis.items()):
        if stem in stock: continue
        tons = tonnage(p)
        cls, icon, special = classes.get(stem, (2, 0, ""))
        if stem in NOT_FOR_SALE or (stem not in listed and tons is not None and (tons <= 1 or tons >= 150)):
            nfs.append(stem); continue
        if tons is None: continue
        b = band(tons)
        is_vehicle = cls == 3 or special == "HELICOPTER"
        if stem not in listed: rows.append((first[b], stem, tons, b, is_vehicle))   # the hand-written rows keep their missions
        if is_vehicle: vehicles.append((stem, icon))
    out = [head, MARKER]
    for i, (m, stem, *_rest) in enumerate(sorted(rows), top):
        out += [f'st Unit{i} = "{stem}"', f"l Mission{i} = {m}"]
    out += ["", "// Chassis that are vehicles (the CSV carries no vehicle component) and the campaign's own icon cell (0 = none: a vehicle silhouette).", "[Vehicles]"]
    for i, (stem, icon) in enumerate(sorted(vehicles)):
        out += [f'st Unit{i} = "{stem}"', f"l Icon{i} = {icon}"]
    out += ["", "// Dropships, warships, turrets and scripted objects: never offered for purchase.", "[NotForSale]"]
    for i, stem in enumerate(sorted(nfs)):
        out += [f'st Unit{i} = "{stem}"']
    out += ["", "// end (the FIT reader drops a block's last line)"]
    with open(table, "w", encoding="utf-8", newline="\n") as f:   # the repo stores LF
        f.write("\n".join(out) + "\n")
    print(f"{len(rows)} unlock rows, {len(vehicles)} vehicles, {len(nfs)} not for sale")
    if a.md:
        md = ["# MCO/MC2X/BT2018 mechs: stock campaign unlock table", "",
              "Rule: a chassis is sold from the stock mission where the first stock chassis of its weight class unlocks "
              f"(light < 40 t, medium < 60 t, heavy < 80 t, assault >= 80 t). Stock first missions: {first}. Variants follow their chassis. Prices unchanged.", ""]
        for m in sorted({r[0] for r in rows}):
            added = sorted((r for r in rows if r[0] == m), key=lambda r: (r[2], r[1]))
            md.append(f"## Mission {m}: {len(added)} chassis added")
            for bn, *_ in BANDS:
                names = [f"{r[1]} ({r[2]:g} t{', vehicle' if r[4] else ''})" for r in added if r[3] == bn]
                if names: md.append(f"- {bn}: " + ", ".join(names))
            md.append("")
        md += [f"## Never offered ({len(nfs)})", ", ".join(sorted(nfs)), ""]
        Path(a.md).write_text("\n".join(md), encoding="utf-8")


if __name__ == "__main__":
    main()
