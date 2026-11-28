#!/usr/bin/env python3
"""check_fresh_install_equiv: is an install the same game as a fresh deploy of the same payload?

  py -3 scripts/check_fresh_install_equiv.py <candidate> --reference <fresh install> [--user-dir <dir>] [--receipt <json>]

Read-only on both installs. Prints names and counts, never values of launcher_env.json or any key that looks like a
credential. Steps (install-drift-audit 5.4, static part): 1 exe identity, 2 payload manifest, 3 residue, 4 options.cfg,
5 launcher_env.json, 6 mods mounted by a stock campaign, 9 user cache families. The two --run steps (effective state
under the harness and under the player path) are not part of this script. Exit 0 = no FAIL.
"""
from __future__ import annotations

import argparse
import csv
import fnmatch
import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_lib import render_options_pin as pin  # noqa: E402

RUNTIME_ALLOW = ("cache/**", "data/textures/*.txm", "data/textures/*.lst", "data/tgl/**/*.cookstamp", "mods/*/.modindex-cache",
                 "mods/.campaign-auto.json", "saved_bookmarks/**", "crashes/**", "debug_state/**", "imgui.ini", "options.cfg",
                 "launcher_env.json", "campaign-auto.log")
LOADABLE = (".dll", ".exe", ".bat", ".cfg", ".fst", ".pak")
LOADABLE_PREFIX = ("data/", "mods/", "shaders/")
DEAD_OPTION_KEYS = ("shadowcsm", "shadowboundednearfit", "propshadowreceive")
LAUNCHER_OK = ("last_campaign", "last_base", "tex_pack_mod", "last_addons", "last_data_driven")
LAUNCHER_OK_PREFIX = ("start_", "launch_")
BUNDLED_PACKS = {"mc2-industrial-kit", "mc2-vehicle-kit"}
KNOWN_CACHE_FAMILIES = {"vulkan", "content-model", "prop-mesh", "veg-population", "vfs", "terrain", "shadow", "icons"}
EXE_FILES = ("mc2.exe", "mc2.pdb", "mc2_asset_viewer.exe", "crashpad_handler.exe")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_manifest(install: Path) -> dict:
    path = install / ".deployed_manifest.csv"
    rows: dict = {}
    if not path.is_file():
        return rows
    with path.open(encoding="utf-8-sig", newline="") as f:
        for row in csv.reader(f):
            if len(row) >= 2 and len(row[1]) == 64:
                rows[row[0].replace("\\", "/")] = row[1]
    return rows


def allowed_runtime(rel: str) -> bool:
    return any(fnmatch.fnmatch(rel, pat) for pat in RUNTIME_ALLOW)


def step_exe(cand: Path, ref: Path, out: list) -> None:
    names = list(EXE_FILES) + sorted(p.name for p in ref.glob("*.dll"))
    for name in names:
        a, b = cand / name, ref / name
        if not b.is_file():
            continue
        if not a.is_file():
            out.append(("FAIL", "exe", f"{name} missing in candidate"))
        elif sha256(a) != sha256(b):
            out.append(("FAIL", "exe", f"{name} differs from the reference"))


def step_payload(cand: Path, ref: Path, out: list) -> dict:
    ref_rows, cand_rows = read_manifest(ref), read_manifest(cand)
    if not ref_rows:
        out.append(("FAIL", "payload", "reference has no .deployed_manifest.csv"))
    for rel, digest in ref_rows.items():
        p = cand / rel
        if not p.is_file():
            out.append(("FAIL", "payload", f"missing {rel}"))
        elif cand_rows.get(rel) != digest and sha256(p) != digest:
            out.append(("FAIL", "payload", f"differs {rel}"))
    extra = sorted(set(cand_rows) - set(ref_rows))
    if extra:
        out.append(("WARN", "payload", f"{len(extra)} manifest rows only in candidate, e.g. {extra[0]}"))
    return ref_rows


def step_residue(cand: Path, manifest: dict, out: list) -> None:
    skip = {".deployed_manifest.csv"}
    bad, warn = [], []
    for p in cand.rglob("*"):
        if not p.is_file():
            continue
        rel = p.relative_to(cand).as_posix()
        if rel in manifest or rel in skip or allowed_runtime(rel):
            continue
        low = rel.lower()
        (bad if low.endswith(LOADABLE) or low.startswith(LOADABLE_PREFIX) else warn).append(rel)
    if bad:
        out.append(("FAIL", "residue", f"{len(bad)} loadable file(s) outside the payload, e.g. {', '.join(sorted(bad)[:5])}"))
    if warn:
        out.append(("WARN", "residue", f"{len(warn)} other file(s) outside the payload, e.g. {', '.join(sorted(warn)[:3])}"))


def step_options(cand: Path, out: list) -> None:
    path = cand / "options.cfg"
    if not path.is_file():
        return
    rec = pin.record(cand)
    defaults = {o.key: o.default for o in pin.table()}
    for key, value in rec["values"].items():
        if value != defaults[key]:
            out.append(("WARN", "options", f"{key} = {value} (default {defaults[key]})"))
    for key in pin.cfg_values(path.read_text(encoding="latin-1")):
        if key in DEAD_OPTION_KEYS:
            out.append(("FAIL", "options", f"dead key {key} (no engine reader)"))


def step_launcher(cand: Path, out: list) -> None:
    path = cand / "launcher_env.json"
    if not path.is_file():
        return
    try:
        keys = list(json.loads(path.read_text(encoding="utf-8-sig")))
    except (OSError, ValueError):
        out.append(("FAIL", "launcher_env", "unreadable"))
        return
    bad = [k for k in keys if not (k in LAUNCHER_OK or k.startswith(LAUNCHER_OK_PREFIX))]
    if bad:
        out.append(("FAIL", "launcher_env", "keys a player install must not carry: " + ", ".join(sorted(bad))))


def stock_mounts(install: Path) -> set:
    """Packs a pre-install-equivalence stock campaign auto-mounted (mclib/vfs.cpp, code/purchase_catalog.h mountInstalled)."""
    mods = install / "mods"
    found = set()
    if not mods.is_dir():
        return found
    for d in mods.iterdir():
        try:
            mj = json.loads((d / "mod.json").read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            continue
        if not isinstance(mj, dict):
            continue
        typ = mj.get("type", "")
        data = d / "data"
        campaign = bool(mj.get("campaign")) or (data / "campaign").exists() or (data / "campaigns").exists()
        units = (mj.get("id") == "mc2-vehicle-kit" or "package_chassis" in (mj.get("capabilities") or [])
                 or (data / "objects").exists() or (data / "defs" / "equipment").exists())
        if typ not in ("campaign", "dependency") and not campaign and (typ == "assets" or units):
            found.add(d.name)
    return found


def step_mods(cand: Path, ref: Path, out: list) -> None:
    """The engine now mounts only selected or bundled packs in stock mode, so the auto-mount set is informational;
    a stray pack still fails when the reference does not carry it (it would be offered to the player)."""
    extra = sorted(stock_mounts(cand) - stock_mounts(ref) - BUNDLED_PACKS)
    if extra:
        out.append(("FAIL", "mods", "asset packs the reference does not have: " + ", ".join(extra)))


def step_user_cache(user_dir: Path, out: list) -> None:
    cache = user_dir / "cache"
    if not cache.is_dir():
        return
    for fam in sorted(p for p in cache.iterdir() if p.is_dir()):
        size = sum(f.stat().st_size for f in fam.rglob("*") if f.is_file())
        out.append(("WARN" if fam.name in KNOWN_CACHE_FAMILIES else "FAIL", "user-cache", f"{fam.name} {size // (1 << 20)} MB"))
        if fam.name == "terrain":
            for sub in sorted(p for p in fam.iterdir() if p.is_dir()):
                out.append(("FAIL", "user-cache", f"terrain/{sub.name}: unknown family (swept at startup)"))


def check(cand: Path, ref: Path, user_dir: "Path | None" = None) -> list:
    out: list = []
    step_exe(cand, ref, out)
    manifest = step_payload(cand, ref, out)
    step_residue(cand, manifest, out)
    step_options(cand, out)
    step_launcher(cand, out)
    step_mods(cand, ref, out)
    if user_dir:
        step_user_cache(user_dir, out)
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("candidate", type=Path)
    ap.add_argument("--reference", type=Path, required=True)
    ap.add_argument("--user-dir", type=Path)
    ap.add_argument("--receipt", type=Path)
    args = ap.parse_args(argv)
    results = check(args.candidate, args.reference, args.user_dir)
    for level, step, msg in results:
        print(f"[{level}] {step}: {msg}")
    fails = sum(1 for r in results if r[0] == "FAIL")
    print(f"[equiv] {fails} FAIL, {sum(1 for r in results if r[0] == 'WARN')} WARN")
    if args.receipt:
        args.receipt.write_text(json.dumps({"results": results, "fail": fails}, indent=1), encoding="utf-8")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
