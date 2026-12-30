#!/usr/bin/env python3
"""restore_release_inputs.py -- rebuild the release inputs an incremental cut needs from the published vulkan-0.1.4 assets.

WHY: E:/mc2-live/release-inputs (sky tiers, shoreline sand, the 4x UI remaster, the Remastered Trees pack) went with the dead G:
drive, and the incremental cut (scripts/build_release.sh with MC2_RELEASE_PRIOR_ZIPS) stops at scripts/install_sky_tiers.py without
them (lane 575, E:/mc2-live/proofs/575/cut-incremental-blocked.log). The bytes the cut needs all shipped in the 0.1.4 release: the
sand layer and UI art loose in mc2-base-pt2.zip, the 8K sky tiers and the tree pack inside mc2-update-0.1.4.zip (paks/extras.mc2pak,
a zip container read here, never rewritten). This tool takes them back out, read-only, into the layout the cut reads:

  sky-ship-1/hdr-tiers/<stem>_<N>k.ktx2 + sky-ship-1/hdr-tiers.manifest   scripts/install_sky_tiers.py
  shoreline-sand/beach_sand_normal.ktx2                                   release_packer.LATE_DATA_DIR (sha pin SAND_SHA256)
  ui-remaster-4x/<set>/<file>                                             release_packer.UI_REMASTER_ROOT (pins release-ui-remaster-<set>.sha256)
  tree-maker-2/pack-v2/{manifest,models}.json + GLB/KTX2                  MC2_RELEASE_TREE_PACK (sha per file in manifest.json)
  terrain-detail-bake-r3/baked/<name>.ktx2 (--loose-pak only)            MC2_BAKED_DETAIL_SRC (pins tools/mc2texcook/baked_detail_set.sha256)

Every file is checked against its repo pin (or the tree manifest) before it is written; a file whose bytes are not in the payload, or
whose bytes differ from the pin, is reported MISSING and never substituted. The sky manifest is written from the shipped tier bytes.

  py -3.14 scripts/restore_release_inputs.py --zips DIR [--download] [--out E:/mc2-live/release-inputs] [--log FILE]
  py -3.14 scripts/restore_release_inputs.py --loose-pak <v0.4 paks/loose.mc2pak> [--out ...] [--log FILE]   (the baked set only)

--download fetches the assets with `gh release download` (read-only; never posts or edits a release) when a zip is absent.
Exit 0 = every required input restored; 1 = something required is MISSING (listed); 2 = the zips do not match SHA256SUMS.txt.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
sys.path.insert(0, str(REPO / "tools"))
import console_child  # noqa: E402
import install_sky_tiers  # noqa: E402
import release_packer  # noqa: E402

TAG = "vulkan-0.1.4"
GH_REPO = "ThranduilsRing/mc2-vulkan-remastered"
OUT = Path("E:/mc2-live/release-inputs")  # drive-path: ok release inputs on the cut machine; --out overrides
SUMS = "SHA256SUMS.txt"
ZIPS = ("mc2-base-pt2.zip", "mc2-update-0.1.4.zip")   # the only parts holding these inputs
PAKS = ("paks/extras.mc2pak",)                         # zip containers inside those parts that hold the sky tiers and the tree pack
SKY_TIERS = (8, 4)
BAKED_DIR = "terrain-detail-bake-r3/baked"            # deploy_payload.BAKED_DETAIL_SRC default, read by the cut as MC2_BAKED_DETAIL_SRC
REQUIRED_SKY_TIER = 8                                  # build_release.sh default MC2_RELEASE_SKY_TIER
TREE_DIR = "tree-maker-2/pack-v2"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(zips: Path, tag: str = TAG, repo: str = GH_REPO) -> None:
    """Read-only fetch of the missing parts plus SHA256SUMS.txt (gh release download; never upload, edit or tag)."""
    zips.mkdir(parents=True, exist_ok=True)
    want = [name for name in (SUMS, *ZIPS) if not (zips / name).is_file()]
    if not want:
        return
    patterns = [arg for name in want for arg in ("-p", name)]
    console_child.run_console(subprocess.run, ["gh", "release", "download", tag, "-R", repo, "--dir", str(zips), *patterns], check=True)


def verify_zips(zips: Path, names=ZIPS) -> list[str]:
    """Problems with the needed parts against the release's SHA256SUMS.txt (empty = all match)."""
    sums = {}
    for line in (zips / SUMS).read_text(encoding="utf-8").splitlines():
        if line.strip():
            digest, name = line.split(None, 1)
            sums[name.strip().lstrip("*")] = digest.lower()
    problems = []
    for name in names:
        path = zips / name
        if name not in sums:
            problems.append(f"{name}: not listed in {SUMS}")
        elif not path.is_file():
            problems.append(f"{name}: absent from {zips}")
        elif file_sha256(path) != sums[name]:
            problems.append(f"{name}: sha256 differs from {SUMS}")
    return problems


class Payload:
    """Read-only index of the release payload: loose zip members first, then the members of the listed paks (each pak is
    copied out of its part into a temp file so the nested zip can seek; the copy is deleted on close)."""

    def __init__(self, zips: Path, parts=ZIPS, paks=PAKS):
        self._temp = tempfile.TemporaryDirectory(prefix="restore-inputs-")
        self._open: list[zipfile.ZipFile] = []
        self.index: dict[str, tuple[zipfile.ZipFile, str]] = {}
        for part in parts:
            outer = self._zip(zips / part)
            for name in outer.namelist():
                self.index.setdefault(name.casefold(), (outer, name))
            for pak in paks:
                if pak in outer.namelist():
                    local = Path(self._temp.name) / f"{part}.{Path(pak).name}"
                    with outer.open(pak) as src, open(local, "wb") as dst:
                        shutil.copyfileobj(src, dst, 1 << 20)
                    inner = self._zip(local)
                    for name in inner.namelist():
                        self.index.setdefault(name.casefold(), (inner, name))
                    self._add_aliases(inner)

    def _add_aliases(self, pak: zipfile.ZipFile) -> None:
        """A pak stores identical bytes once and names the other copies in mc2pak.aliases ('alias<TAB>target<TAB>name' per line,
        tools/assets/pack_assets.pack_zip); an alias reads its target's bytes."""
        if "mc2pak.aliases" not in pak.namelist():
            return
        stored = {name.casefold(): name for name in pak.namelist()}
        for line in pak.read("mc2pak.aliases").decode("utf-8").splitlines():
            fields = line.split("\t")
            if len(fields) >= 2 and fields[1].casefold() in stored:
                self.index.setdefault(fields[0].casefold(), (pak, stored[fields[1].casefold()]))

    def _zip(self, path: Path) -> zipfile.ZipFile:
        archive = zipfile.ZipFile(path)
        self._open.append(archive)
        return archive

    def read(self, name: str) -> bytes | None:
        hit = self.index.get(name.casefold())
        return hit[0].read(hit[1]) if hit else None

    def close(self) -> None:
        for archive in self._open:
            archive.close()
        self._temp.cleanup()


def plan(pins_dir: Path | None = None) -> list[tuple[str, str, str | None, bool]]:
    """(payload name, output path, expected sha256 or None, required) for every pinned input except the tree pack, whose list comes
    from its own manifest. Sky tiers carry no repo pin: their manifest is written from the shipped bytes."""
    pins_dir = pins_dir or release_packer.UI_REMASTER_PIN_DIR
    rows = []
    for tier in SKY_TIERS:
        for name in install_sky_tiers.required(tier):
            rows.append((f"data/hdr/{name}", f"sky-ship-1/hdr-tiers/{name}", None, tier == REQUIRED_SKY_TIER))
    for rel, digest in release_packer.LATE_DATA.items():
        ground = rel in release_packer.ground_look_files()
        rows.append((rel, f"{Path(release_packer.GROUND_LOOK_DIR).name}/{rel}" if ground else f"{Path(release_packer.LATE_DATA_DIR).name}/{Path(rel).name}", digest, True))
    for name in release_packer.UI_REMASTER_SETS:
        for rel, digest in sorted(release_packer.ui_remaster_pins((name,), pins_dir).items()):
            rows.append((rel, f"{Path(release_packer.UI_REMASTER_ROOT).name}/{name}/{Path(rel).name}", digest, True))
    return rows


def tree_plan(payload: Payload) -> list[tuple[str, str, str | None, bool]]:
    """The tree pack: manifest.json and models.json (pinned by manifest.models_sha256) plus every variant file at its manifest sha."""
    raw = payload.read("data/tree_maker/manifest.json")
    rows = [("data/tree_maker/manifest.json", f"{TREE_DIR}/manifest.json", sha256(raw) if raw else None, True)]
    if raw is None:
        return rows
    manifest = json.loads(raw)
    rows.append(("data/tree_maker/models.json", f"{TREE_DIR}/models.json", manifest["models_sha256"], True))
    for variant in manifest["variants"].values():
        for name, row in sorted(variant["files"].items()):
            rows.append((f"data/tree_maker/{name}", f"{TREE_DIR}/{name}", row["sha256"], True))
    return rows


def write_atomic(target: Path, data: bytes) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(target.name + ".tmp")
    tmp.write_bytes(data)
    os.replace(tmp, target)


def restore(payload: Payload, out: Path, rows, log) -> tuple[list[str], list[str]]:
    """Write every row whose payload bytes match its pin. Returns (required MISSING, optional MISSING) as 'name: reason'."""
    missing, optional = [], []
    for source, dest, expected, required in rows:
        data = payload.read(source)
        reason = None
        if data is None:
            reason = "not in the 0.1.4 payload"
        elif expected and sha256(data) != expected:
            reason = f"payload sha256 {sha256(data)} != pin {expected}"
        if reason:
            (missing if required else optional).append(f"{dest}: {reason}")
            log(f"MISSING{'' if required else ' (optional)'} {dest} ({reason})")
            continue
        digest = sha256(data)
        target = out / dest
        if target.is_file() and target.stat().st_size == len(data) and file_sha256(target) == digest:
            log(f"ok      {digest} {len(data):>10} {dest}")
        else:
            write_atomic(target, data)
            log(f"WROTE   {digest} {len(data):>10} {dest}")
    return missing, optional


def write_sky_manifest(out: Path, log) -> int:
    """hdr-tiers.manifest ('<sha256> <bytes> <name>' per line, the format install_sky_tiers.read_manifest reads) over the restored tiers."""
    tiers = out / "sky-ship-1/hdr-tiers"
    lines = [f"{file_sha256(p)} {p.stat().st_size} {p.name}" for p in sorted(tiers.glob("*.ktx2"))] if tiers.is_dir() else []
    if lines:
        write_atomic(out / "sky-ship-1" / install_sky_tiers.MANIFEST, ("\n".join(lines) + "\n").encode())
        log(f"WROTE   sky-ship-1/{install_sky_tiers.MANIFEST} ({len(lines)} tiers)")
    return len(lines)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    source = ap.add_mutually_exclusive_group(required=True)
    source.add_argument("--zips", type=Path, help="dir holding the vulkan-0.1.4 parts and SHA256SUMS.txt")
    source.add_argument("--loose-pak", type=Path, help="restore only the pinned baked ground detail set from this loose.mc2pak (read only)")
    ap.add_argument("--out", type=Path, default=OUT)
    ap.add_argument("--download", action="store_true", help="gh release download the missing parts first (read-only)")
    ap.add_argument("--log", type=Path)
    args = ap.parse_args(argv)
    lines: list[str] = []

    def log(text: str) -> None:
        print(f"[restore] {text}", flush=True)
        lines.append(text)

    try:
        if args.loose_pak:
            # The ten baked ground files (not in git) shipped inside v0.4's loose.mc2pak, a zip container opened read-only.
            import release_incremental as inc
            with zipfile.ZipFile(args.loose_pak) as archive:
                class BakedPayload:
                    def read(self, name):
                        try:
                            return archive.read(name)
                        except KeyError:
                            return None
                rows = [(rel, f"{BAKED_DIR}/{Path(rel).name}", digest, True) for rel, digest in inc.baked_pins().items()]
                missing, _ = restore(BakedPayload(), args.out, rows, log)
                log(f"{len(missing)} required MISSING" if missing else f"baked set restored: {args.out / BAKED_DIR} (MC2_BAKED_DETAIL_SRC)")
                return 1 if missing else 0
        if args.download:
            download(args.zips)
        problems = verify_zips(args.zips)
        for problem in problems:
            log(f"FAIL {problem}")
        if problems:
            return 2
        log(f"{', '.join(ZIPS)} match {SUMS} ({TAG})")
        payload = Payload(args.zips)
        try:
            rows = plan() + tree_plan(payload)
            missing, optional = restore(payload, args.out, rows, log)
        finally:
            payload.close()
        write_sky_manifest(args.out, log)
        # Never shipped, so never in any payload: the 16K sky masters (pack_assets.is_release_excluded_sky drops them).
        optional.append("sky-ship-1/masters-16k: never shipped (release excludes the 16K masters)")
        log("MISSING (optional) sky-ship-1/masters-16k (never shipped)")
        log(f"restored {len(rows) - len(missing) - (len(optional) - 1)} of {len(rows)} files into {args.out}; "
            f"required MISSING {len(missing)}, optional MISSING {len(optional)}")
        return 1 if missing else 0
    finally:
        if args.log:
            args.log.parent.mkdir(parents=True, exist_ok=True)
            args.log.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    sys.exit(main())
