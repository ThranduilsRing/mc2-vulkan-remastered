#!/usr/bin/env python3
"""Campaign content check: the engine's two load-time content warnings, found without launching the game.

  py -3 tools/campaign_content_check.py <mods dir> --base <stock data/objects dir> [--mod <id> ...]

Reports, for every campaign mod, each mission-referenced mech variant the effective chassis table lacks ("missing
variant") and each referenced variant whose ammo has no weapon in the effective component table ("orphan ammo").
Layers resolve like the engine: the campaign, then its dependencies in reverse declared order, then the stock base.
"""
import argparse
import csv
import io
import json
import re
import sys
import zipfile
from pathlib import Path

VARIANT_ROW0 = 22      # first variant's name row; each further variant adds VARIANT_ROWS
VARIANT_ROWS = 97
ITEM_ROW0 = 24         # first item row of a variant (the item header row precedes it)
ITEM_COMPBAS = 4       # CompBas# column of an item row
AMMO_ID = 22           # "Ammo Master ID" column of a component row (the header quotes commas, so it cannot be looked up)
REF_SUB = r'(CSVFile\s*=\s*"([^"]+)"\s*[\r\n]+\s*ul\s+VariantNumber\s*=\s*)(\d{1,3})\b'
REF = re.compile(r'CSVFile\s*=\s*"([^"]+)"\s*[\r\n]+\s*ul\s+VariantNumber\s*=\s*(\d{1,3})\b', re.I)


def read_rows(raw):
    rows = list(csv.reader(io.StringIO(raw.decode("latin-1"), newline="")))
    if rows and len(rows[0]) == 1 and "," in rows[0][0]:
        rows = [r[0].split(",") if r else r for r in rows]   # an Omnitech table written as one quoted cell per line
    return rows


def has_variant(rows, number):
    row = VARIANT_ROW0 + VARIANT_ROWS * number
    return row < len(rows) and len(rows[row]) > 1 and rows[row][1].strip() != ""


def mission_refs(text):
    """{(chassis csv stem, variant)} a mission FIT instantiates."""
    return {(m[1].lower(), int(m[2])) for m in REF.finditer(text)}


def component_table(raw):
    return {int(r[0]): r for r in read_rows(raw)[1:] if r and r[0].strip().isdigit()}


def orphan_ammo(rows, number, components):
    """Ammo compbas ids of one variant that none of its weapons feeds."""
    base = ITEM_ROW0 + VARIANT_ROWS * number
    ids = [int(r[ITEM_COMPBAS]) for r in rows[base + 1:base + VARIANT_ROWS - 1]
           if len(r) > ITEM_COMPBAS and r[0].endswith("MasterId") and r[ITEM_COMPBAS].strip().isdigit()]
    fed = {int(components[i][AMMO_ID]) for i in ids if i in components and len(components[i]) > AMMO_ID
           and components[i][1].strip().endswith("Weapon") and components[i][AMMO_ID].strip().isdigit()}
    return sorted({i for i in ids if i in components and components[i][1].strip().lower() == "ammo" and i not in fed})


EMPTY_ITEM = ["94", "-1", "-1", "255", "EMPTY!", "NA", "NA"]   # the table's own empty slot, cells 1..7 of an item row


def repair_campaign(out, find, omni=None):
    """Make a campaign's mission references load without content warnings, writing only inside the campaign.

    find(name) -> bytes | None resolves a data/objects file through the campaign's layers and the stock base. A referenced
    variant the chassis lacks is taken from the Omnitech base (omni, a data/objects dir) when that has it; otherwise the
    reference becomes variant zero, which is what the engine falls back to. Ammo no weapon of the variant feeds (its
    weapon is retired in the component table the campaign runs on) becomes an empty slot.
    Returns {"pulled": [...], "clamped": [...], "ammo": [...]}.
    """
    out = Path(out)
    fits = sorted((out / "data/missions").glob("*.fit"))
    refs = set()
    for fit in fits:
        refs |= mission_refs(fit.read_bytes().decode("latin-1"))
    raw_components = find("compbas.csv")
    components = component_table(raw_components) if raw_components else {}
    report = {"pulled": [], "clamped": [], "ammo": []}
    objects = out / "data/objects"
    loaded = {}
    for stem in sorted({s for s, _ in refs}):
        raw = find(stem + ".csv")
        if not raw or len(read_rows(raw)) < 100:
            continue    # a vehicle or building, not a chassis table
        wanted = [n for s, n in refs if s == stem]
        theirs = (Path(omni) / (stem + ".csv")) if omni else None
        if theirs and theirs.is_file() and not all(has_variant(read_rows(raw), n) for n in wanted):
            if sum(has_variant(read_rows(theirs.read_bytes()), n) for n in wanted) > sum(has_variant(read_rows(raw), n) for n in wanted):
                raw = theirs.read_bytes()
                report["pulled"].append(stem)
        loaded[stem] = raw
    for stem, number in sorted(refs):
        if stem not in loaded:
            continue
        raw = loaded[stem]
        rows = read_rows(raw)
        if not has_variant(rows, number):
            report["clamped"].append((stem, number))
            number = 0
        bad = orphan_ammo(rows, number, components)
        if bad:
            lines = raw.decode("latin-1").splitlines(keepends=True)
            base = ITEM_ROW0 + VARIANT_ROWS * number
            for k in range(base + 1, min(base + VARIANT_ROWS - 1, len(lines))):
                cells = next(csv.reader([lines[k]]), [])
                if len(cells) > ITEM_COMPBAS and cells[ITEM_COMPBAS].strip().isdigit() and int(cells[ITEM_COMPBAS]) in bad:
                    cells[1:8] = EMPTY_ITEM
                    buf = io.StringIO()
                    ending = lines[k][len(lines[k].rstrip("\r\n")):]
                    csv.writer(buf, lineterminator=ending).writerow(cells)
                    lines[k] = buf.getvalue()
            raw = "".join(lines).encode("latin-1")
            loaded[stem] = raw
            report["ammo"] += [(stem, number, i) for i in bad]
    for stem in report["pulled"] + [a[0] for a in report["ammo"]]:
        objects.mkdir(parents=True, exist_ok=True)
        (objects / (stem + ".csv")).write_bytes(loaded[stem])
    clamp = {(a, b) for a, b in report["clamped"]}
    if clamp:
        pattern = re.compile(REF_SUB, re.I)
        for fit in fits:
            text = fit.read_bytes().decode("latin-1")
            new = pattern.sub(lambda m: m[1] + "0" if (m[2].lower(), int(m[3])) in clamp else m[0], text)
            if new != text:
                fit.write_bytes(new.encode("latin-1"))
    report["pulled"] = sorted(set(report["pulled"]))
    return report


def layer_dirs(mods, mod_id):
    """The campaign first, then its dependencies, nearest first."""
    out, todo = [], [mod_id]
    while todo:
        name = todo.pop(0)
        if name in out or not (mods / name / "mod.json").is_file():
            continue
        out.append(name)
        todo = list(reversed(json.loads((mods / name / "mod.json").read_text(encoding="utf-8")).get("dependencies", []))) + todo
    return [mods / n for n in out]


def stock_pak_reader(base):
    """name -> bytes from paks/stock.mc2pak next to the stock data/objects dir (or inside --base), else None."""
    base = Path(base)
    for pak in (base.parent.parent / "paks/stock.mc2pak", base / "paks/stock.mc2pak"):
        if pak.is_file():
            archive = zipfile.ZipFile(pak)
            names = {n.lower(): n for n in archive.namelist()}
            return lambda name: (archive.read(names["data/objects/" + name.lower()])
                                 if "data/objects/" + name.lower() in names else None)
    return None


def check_mod(mods, mod_id, base):
    layers = [d / "data/objects" for d in layer_dirs(mods, mod_id)] + [Path(base)]
    pak = stock_pak_reader(base)

    def find(name):
        path = next((p for p in (d / name for d in layers) if p.is_file()), None)
        if path is not None:
            return path.read_bytes()
        return pak(name) if pak else None

    refs = set()
    for fit in sorted((mods / mod_id / "data/missions").glob("*.fit")):
        refs |= mission_refs(fit.read_text(encoding="latin-1"))
    missing, orphans = [], []
    compbas = find("compbas.csv")
    if compbas is None:
        raise SystemExit(f"compbas.csv not found for {mod_id} in its layers, in {base} or in the stock pak: cannot check orphan ammo")
    components = component_table(compbas)
    for stem, number in sorted(refs):
        raw = find(stem + ".csv")
        if raw is None:
            continue    # a vehicle or building: not a chassis table
        rows = read_rows(raw)
        if len(rows) < 100:
            continue
        if not has_variant(rows, number):
            missing.append((stem, number))
            number = 0
        orphans += [(stem, number, i) for i in orphan_ammo(rows, number, components)]
    return missing, orphans


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("mods")
    ap.add_argument("--base", required=True)
    ap.add_argument("--mod", action="append")
    a = ap.parse_args(argv)
    mods = Path(a.mods)
    if not mods.is_dir():
        raise SystemExit(f"mods dir not found: {mods}")
    found = 0
    campaigns = a.mod or sorted(p.name for p in mods.iterdir() if (p / "data/missions").is_dir())
    if not campaigns:
        raise SystemExit(f"no campaign mods (a data/missions dir) under {mods}: nothing was checked")
    unknown = [m for m in campaigns if not (mods / m / "data/missions").is_dir()]
    if unknown:
        raise SystemExit(f"unknown --mod {', '.join(unknown)}: no data/missions under {mods}")
    for mod in campaigns:
        missing, orphans = check_mod(mods, mod, a.base)
        found += len(missing) + len(orphans)
        print(f"{mod}: missing_variant={len(missing)} orphan_ammo={len(orphans)}")
        for stem, number in missing:
            print(f"  missing variant {stem}.csv #{number}")
        for stem, number, ammo in orphans:
            print(f"  orphan ammo {ammo} in {stem}.csv #{number}")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
