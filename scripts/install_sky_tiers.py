#!/usr/bin/env python3
"""install_sky_tiers.py -- put the cooked per-mission sky tiers into an install's data/hdr (owner 12-08: "yes B and D").

WHY: releases ship every mission's picked sky as a cooked BC6H KTX2 tier (8K, or 4K with --tier 4) instead of the 16K masters
(tools/cook_sky_tiers.py; RenderCore/IblHdriRegistry.h picks the highest tier present). The tiers are generated, not tracked
(about 256 MiB at 8K), so they live under E:/mc2-live/release-inputs/sky-ship-1/hdr-tiers with a sha256 manifest, and the release cut
installs them into $DEPLOY/data/hdr before packaging (scripts/build_release.sh). The 16K masters stay in
E:/mc2-live/release-inputs/sky-ship-1/masters-16k and never ship (tools/assets/pack_assets.py is_release_excluded_sky).

  py -3 scripts/install_sky_tiers.py <install-or-deploy-dir> [--tier 8|4] [--source DIR] [--dry-run] [--check]

--check exits 0 only when every required tier is already present with the manifest sha256. Files are written to a temp name and
renamed over the target entry so a hardlinked install member is never rewritten in place (lane-rules: never copy into an install).
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import sys
from pathlib import Path

SOURCE = Path("E:/mc2-live/release-inputs/sky-ship-1")  # drive-path: ok release inputs live on the cut machine's G: drive; --source overrides
MANIFEST = "hdr-tiers.manifest"
# Sky files the registry names (RenderCore/IblHdriRegistry.h), without the _16k suffix.
STEMS = ("pizzo_pernice_puresky", "citrus_orchard_puresky", "belfast_sunset_puresky", "mud_road_puresky",
         "NightSkyHDRI007", "NightSkyHDRI008")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_manifest(source: Path) -> dict[str, tuple[str, int]]:
    rows = {}
    for line in (source / MANIFEST).read_text(encoding="utf-8").splitlines():
        if line.strip():
            digest, size, name = line.split(None, 2)
            rows[name.strip()] = (digest, int(size))
    return rows


def required(tier: int) -> list[str]:
    return [f"{stem}_{tier}k.ktx2" for stem in STEMS]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("target")
    ap.add_argument("--tier", type=int, choices=(4, 8), default=8)
    ap.add_argument("--source", type=Path, default=SOURCE)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)
    manifest = read_manifest(args.source)
    dest = Path(args.target) / "data" / "hdr"
    names = required(args.tier)
    missing = [n for n in names if n not in manifest]
    if missing:
        print(f"[sky_tiers] FAIL: manifest has no entry for {missing}", file=sys.stderr)
        return 2
    total = 0
    stale = []
    for name in names:
        digest, size = manifest[name]
        total += size
        target = dest / name
        ok = target.is_file() and target.stat().st_size == size and sha256(target) == digest
        print(f"[sky_tiers] {'ok     ' if ok else 'INSTALL'} {name} {size / 2**20:.1f} MiB")
        if not ok:
            stale.append(name)
    print(f"[sky_tiers] tier={args.tier}k files={len(names)} total={total / 2**20:.1f} MiB into {dest}")
    if args.check:
        return 1 if stale else 0
    if args.dry_run or not stale:
        return 0
    dest.mkdir(parents=True, exist_ok=True)
    for name in stale:
        src = args.source / "hdr-tiers" / name
        if not src.is_file() or sha256(src) != manifest[name][0]:
            print(f"[sky_tiers] FAIL: source {src} missing or does not match the manifest", file=sys.stderr)
            return 2
        tmp = dest / (name + ".tmp")
        shutil.copyfile(src, tmp)
        os.replace(tmp, dest / name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
