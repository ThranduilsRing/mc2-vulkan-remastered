#!/usr/bin/env python3
"""Pilot -> portrait manifests (offline; the runtime reads only these and the individual image files).

Every pilot profile (data/missions/warriors/<stem>.fit) names its portrait file explicitly:
  stock pilot            -> the stock data/art/pilots/NN.png of its stock PictureIndex
  mod pilot, stock art   -> that same stock file (its sheet cell is pixel-equal to the stock portrait)
  mod pilot, own art     -> a file sliced from the mod's portrait sheet: data/art/pilots/<modid>/NN.png
  no art (blank, missing sheet, index outside the sheet) -> the default portrait
The decision is made here once; the runtime never touches a sheet grid or an index.

  py -3 tools/pilot_portrait_manifest.py stock --install <game dir> --out <repo or game root>
  py -3 tools/pilot_portrait_manifest.py mod <mod dir> [--root <game root holding data/art/pilots>]
  py -3 tools/pilot_portrait_manifest.py validate --mods <mods dir> [--root <repo>]   # prints pilot -> source -> file; exit 1 on a bad row
"""
import argparse
import io
import json
import os
import re
import sys
from pathlib import Path

from PIL import Image

STOCK_COUNT = 28          # data/art/pilots/00..27: portraits, the helmet (26) and the dead-pilot skull (27)
DEFAULT_FILE = "data/art/pilots/26.png"
DEAD_FILE = "data/art/pilots/27.png"
SAME_AS_STOCK = 14.0      # mean absolute channel difference below which a sheet cell is the stock portrait
PILOTS = "data/art/pilots"


def picture_index(text):
    m = re.search(r"(?im)^\s*l\s+PictureIndex\s*=\s*(\d+)", text)
    return int(m[1]) if m else None


def stock_manifest(pilots):
    """pilots: {stem: PictureIndex or None}. Stock records map to their stock file; a record without art gets the default."""
    files = {"_dead": DEAD_FILE, "_helmet": DEFAULT_FILE}
    for stem, index in sorted(pilots.items()):
        files[stem.lower()] = f"{PILOTS}/{index:02d}.png" if index is not None and index < STOCK_COUNT else DEFAULT_FILE
    return {"version": 1, "default": DEFAULT_FILE, "pilots": files}


def _block_value(block, key):
    m = re.search(r"(?im)^\s*\w+\s+" + key + r'\s*=\s*("[^"]+"|\w+)', block)
    return m[1].strip('"') if m else None


def sheet_layout(art_dirs, read_sheet=None):
    """(sheet, cell w, cell h) from the first usable [PilotIcon] layout, or None."""
    for art in art_dirs:
        for layout in sorted(art.glob("*deploymentteams*.fit")):
            block = re.search(r"(?is)\[PilotIcon\](.*?)(?=\n\[|\Z)", layout.read_text(encoding="latin1"))
            if not block:
                continue
            name, w, h = (_block_value(block[1], k) for k in ("FileName", "Width", "Height"))
            if not (name and w and h):
                continue
            stem = name.lower().removesuffix(".tga")
            sheet = next((p for d in art_dirs for p in d.glob("*.tga") if p.stem.lower() == stem), None)
            if sheet:
                return (sheet, int(w), int(h))
            if read_sheet and (content := read_sheet(f"data/art/{stem}.tga")):
                return (io.BytesIO(content), int(w), int(h))
    return None


def columns(sheet_w, cell_w):
    # The 20x28 sheets keep twelve cells per 256 px of width (a 512 sheet holds 24, not 25).
    return max(1, round(sheet_w * 12 / 256)) if cell_w == 20 else max(1, sheet_w // cell_w)


def cell_of(sheet, cell_w, cell_h, index):
    cols = columns(sheet.width, cell_w)
    x, y = index % cols * cell_w, index // cols * cell_h
    if x + cell_w > sheet.width or y + cell_h > sheet.height:
        return None
    return sheet.crop((x, y, x + cell_w, y + cell_h))


def blank(cell):
    return max(max(px[:3]) for px in cell.getdata()) < 12 or all(px[3] == 0 for px in cell.getdata())


def matches_stock(cell, stock_dir, index):
    stock_file = stock_dir / f"{index:02d}.png"
    if not stock_file.is_file():
        return False
    ref = Image.open(stock_file).convert("RGBA").resize(cell.size, Image.LANCZOS)
    a, b = cell.convert("RGBA").getdata(), ref.getdata()
    diff = sum(abs(p[c] - q[c]) for p, q in zip(a, b) for c in range(3))
    return diff / (3 * len(a)) < SAME_AS_STOCK


def mod_id(mod_dir):
    try:
        return json.loads((mod_dir / "mod.json").read_text(encoding="utf-8"))["id"]
    except (OSError, KeyError, ValueError):
        return mod_dir.name


def build_mod(mod_dir, stock_dir, art_dirs=None, read_sheet=None):
    """Returns (manifest dict, {relative file: PIL image}, rows [(stem, source, file)])."""
    mod_dir, stock_dir = Path(mod_dir), Path(stock_dir)
    ident = re.sub(r"[^a-z0-9._-]", "_", mod_id(mod_dir).lower())
    layout = sheet_layout([Path(d) for d in (art_dirs or [])] + [mod_dir / "data/art"], read_sheet)
    sheet = Image.open(layout[0]).convert("RGBA") if layout else None
    pilots, files, rows, cache = {}, {}, [], {}
    for fit in sorted((mod_dir / "data/missions/warriors").glob("*.fit")):
        stem, index = fit.stem.lower(), picture_index(fit.read_text(encoding="latin1"))
        if index is None:
            pilots[stem] = DEFAULT_FILE; rows.append((stem, "no PictureIndex -> default", DEFAULT_FILE)); continue
        if index not in cache:
            cell = cell_of(sheet, layout[1], layout[2], index) if sheet else None
            if not sheet:   # the mod mounts no sheet of its own: stock indices keep the stock portraits, the rest has no art
                cache[index] = (f"{PILOTS}/{index:02d}.png", "stock") if index < STOCK_COUNT else (DEFAULT_FILE, "no art")
            elif cell is None or blank(cell):
                cache[index] = (DEFAULT_FILE, "no art")
            elif index < STOCK_COUNT and matches_stock(cell, stock_dir, index):
                cache[index] = (f"{PILOTS}/{index:02d}.png", "stock")
            else:
                rel = f"{PILOTS}/{ident}/{index:02d}.png"
                files[rel] = cell
                cache[index] = (rel, "mod sheet")
        pilots[stem] = cache[index][0]
        rows.append((stem, cache[index][1], cache[index][0]))
    manifest = {"version": 1, "default": DEFAULT_FILE, "pilots": pilots}
    return manifest, files, rows, ident


def write_mod(mod_dir, stock_dir, art_dirs=None, read_sheet=None):
    manifest, files, rows, ident = build_mod(mod_dir, stock_dir, art_dirs, read_sheet)
    if not manifest["pilots"]:
        return rows
    out = Path(mod_dir) / PILOTS
    # Written beside the target and renamed over it: a mod install can hardlink its files to a shared seed, and an in-place
    # write would change every install that shares the inode.
    for rel, image in files.items():
        dest = Path(mod_dir) / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        tmp = dest.with_name(dest.name + ".tmp")
        image.save(tmp, format="PNG", optimize=False)
        os.replace(tmp, dest)
    out.mkdir(parents=True, exist_ok=True)
    manifest_file = out / f"manifest.{ident}.json"
    tmp = manifest_file.with_name(manifest_file.name + ".tmp")
    tmp.write_text(json.dumps(manifest, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    os.replace(tmp, manifest_file)
    print(f"[PILOT_PORTRAIT_MANIFEST] {ident}: {len(manifest['pilots'])} pilots, {len(files)} portraits sliced")
    return rows


ATLAS_REF = re.compile(r"mcui_|_low2|_med2|_high2|pilots_high|#|\?|:\d")   # a manifest value is a plain image path, never a sheet or a cell


def check_rows(manifest, available, label):
    """Problems for one manifest: every value must be a plain individual image file that exists."""
    bad = []
    for stem, file in sorted(manifest["pilots"].items()):
        if ATLAS_REF.search(file) or not file.startswith(PILOTS + "/") or not file.endswith(".png"):
            bad.append(f"{label}: {stem} -> {file} is an atlas/cell reference")
        elif file not in available:
            bad.append(f"{label}: {stem} -> {file} does not exist")
    return bad


def validate(mods_dir, root, out=print):
    """Walks the stock manifest and every mod with pilot profiles; prints pilot -> source -> file. Returns the problem list."""
    root = Path(root)
    stock_dir = root / PILOTS
    stock_manifest_file = stock_dir / "manifest.json"
    stock = json.loads(stock_manifest_file.read_text(encoding="utf-8"))
    on_disk = {f"{PILOTS}/{p.name}" for p in stock_dir.glob("*.png")}
    problems = check_rows(stock, on_disk, "stock")
    out(f"== stock: {len(stock['pilots'])} pilots")
    for stem, file in sorted(stock["pilots"].items()):
        out(f"{stem}\tstock\t{file}")
    for mod in sorted(Path(mods_dir).iterdir()) if mods_dir and Path(mods_dir).is_dir() else []:
        if not any((mod / "data/missions/warriors").glob("*.fit")):
            continue
        ident = re.sub(r"[^a-z0-9._-]", "_", mod_id(mod).lower())
        path = mod / PILOTS / f"manifest.{ident}.json"
        try:
            manifest = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(manifest.get("pilots"), dict) or not all(
                isinstance(file, str) for file in manifest["pilots"].values()
            ):
                raise ValueError("invalid pilots map")
        except (OSError, ValueError, AttributeError) as exc:
            problems.append(f"{ident}: cannot read {path.name}: {exc}")
            continue
        own_files = {p.relative_to(mod).as_posix() for p in (mod / PILOTS).rglob("*.png")}
        problems += check_rows(manifest, on_disk | own_files, ident)
        stems = {f.stem.lower() for f in (mod / "data/missions/warriors").glob("*.fit")}
        problems += [f"{ident}: pilot {s} has no manifest entry" for s in sorted(stems - set(manifest["pilots"]))]
        out(f"== {ident}: {len(manifest['pilots'])} pilots, {len(own_files)} own portraits")
        for stem, file in sorted(manifest["pilots"].items()):
            out(f"{stem}\t{'mod' if file in own_files else 'stock'}\t{file}")
    return problems


def stock_pilots_from_install(install):
    sys.path.insert(0, str(Path(__file__).resolve().parent / "mc2x_import"))
    import fst
    import tempfile
    pilots = {}
    for fst_file in sorted(Path(install).glob("*.fst")):
        for entry in fst.fst_entries(str(fst_file)):
            name = entry[3]
            if name.startswith("data/missions/warriors/") and name.endswith(".fit"):
                with tempfile.TemporaryDirectory() as tmp:
                    target = os.path.join(tmp, "p.fit")
                    fst.extract_fst_file(str(fst_file), name, target)
                    pilots[Path(name).stem.lower()] = picture_index(open(target, encoding="latin1").read())
    return pilots


def main(argv=None):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    st = sub.add_parser("stock")
    st.add_argument("--install", required=True)
    st.add_argument("--out", required=True)
    va = sub.add_parser("validate")
    va.add_argument("--mods", required=True)
    va.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    md = sub.add_parser("mod")
    md.add_argument("mod_dir")
    md.add_argument("--root", default=".")
    args = ap.parse_args(argv)
    if args.cmd == "stock":
        manifest = stock_manifest(stock_pilots_from_install(args.install))
        dest = Path(args.out) / PILOTS / "manifest.json"
        dest.write_text(json.dumps(manifest, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print(f"[PILOT_PORTRAIT_MANIFEST] stock: {len(manifest['pilots'])} entries -> {dest}")
    elif args.cmd == "validate":
        problems = validate(args.mods, args.root)
        for line in problems:
            print("FAIL " + line)
        return 1 if problems else 0
    else:
        write_mod(args.mod_dir, Path(args.root) / PILOTS)
    return 0


if __name__ == "__main__":
    sys.exit(main())
