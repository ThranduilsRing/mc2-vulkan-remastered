#!/usr/bin/env python3
"""merge_install - the ONE standing install every merge window deploys into (review merge-and-lane-speed-1216-opus S2, SSD-WEAR-1215).

A fresh window install cost 6-11 min (make-isolated-deploy + deploy_payload of everything) and ~9-16 GB of SSD writes per window; the second merge of a
day that reused the previous install took 2 min. Every window now uses <seed volume>/merge-standing (A:/mc2-seed/merge-standing since 12-17,
hardlinked from the lean seed; `prepare` prints the path): pc_run's bootstrap_cmds skips the seed copy when
mc2.exe is already there and deploy_payload is incremental (its manifest still proves the install matches HEAD).

  py -3 tools/ops/merge_install.py prepare     -> REUSE | FRESH (prints the path; FRESH = the first deploy creates it) | REBUILD (a stale or broken one was removed)
The install is rebuilt when it is older than MAX_AGE_DAYS, lacks mc2.exe, or holds a `.rebuild` file (write it after a manifest/fingerprint failure).
Only the exact standing path is ever removed.
"""
from __future__ import annotations

import json
import os
import shutil
import sys
import time
from pathlib import Path

INSTALL_ROOT = Path(os.environ.get("MC2_INSTALL_ROOT") or "F:/mc2-installs")  # drive-path: ok PC-only tool; MC2_INSTALL_ROOT overrides


def default_root(install_root: Path = INSTALL_ROOT, real_seed: Path | None = None) -> Path:
    """Where the standing install lives: next to the lean seed's REAL location (F-FLOOR-1217). make-isolated-deploy hardlinks the seed's
    read-only data only on the seed's own volume; on F: (seed behind a junction on A:) the first deploy wrote 17 GB of real copies and F:
    (mostly the owner's data) fell to 12 GB free. MC2_MERGE_INSTALL_ROOT overrides."""
    env = os.environ.get("MC2_MERGE_INSTALL_ROOT")
    if env:
        return Path(env)
    if real_seed is None:
        try:
            real_seed = (Path(install_root) / "_lean-seed").resolve()
        except OSError:
            return Path(install_root)
    return real_seed.parent if real_seed.drive.upper() != Path(install_root).drive.upper() else Path(install_root)


ROOT = default_root()
NAME = "merge-standing"
MAX_AGE_DAYS = 7
MARKER = ".merge-standing.json"


def path(root: Path | None = None) -> Path:
    return (root or ROOT) / NAME


def retire_legacy(root: Path, legacy_root: Path, rmtree=shutil.rmtree) -> list[str]:
    """F-FLOOR-1217: once the standing install lives beside the seed, the old <legacy_root>/merge-standing (+ -sim clone) on F: is 17-28 GB of
    dead copies. Remove them when nothing uses them: the rename fails on Windows while any file inside is open or mapped (a running gate's
    mc2.exe), and then they stay for the next prepare. Only these two exact names are ever touched. -> names removed."""
    gone = []
    try:
        if Path(legacy_root).resolve() == Path(root).resolve():
            return gone
    except OSError:
        return gone
    for name in (NAME, NAME + "-sim"):
        old = Path(legacy_root) / name
        if not old.is_dir() or old.is_symlink():
            continue
        dead = old.with_name(f"{name}.retired-{time.time_ns()}")
        try:
            os.rename(old, dead)
        except OSError:
            continue   # in use: next prepare
        rmtree(dead, ignore_errors=True)
        gone.append(name)
    for dead in Path(legacy_root).glob(f"{NAME}*.retired-*"):   # an interrupted earlier delete
        rmtree(dead, ignore_errors=True)
    return gone


def prepare(root: Path | None = None, now: float | None = None, rmtree=shutil.rmtree) -> tuple[str, Path]:
    """-> (REUSE|FRESH|REBUILD, install path)."""
    now = now or time.time()
    if root is None:   # live call only (tests pass a root): drop the pre-12-17 standing install on F: once nothing uses it
        try:
            for n in retire_legacy(ROOT, INSTALL_ROOT):
                print(f"[merge_install] retired legacy {INSTALL_ROOT.as_posix()}/{n} (the standing install now lives at {ROOT.as_posix()})")
        except OSError:
            pass
    p = path(root)
    if not p.exists():
        return "FRESH", p
    why = None
    if not (p / "mc2.exe").is_file():
        why = "no mc2.exe"
    elif (p / ".rebuild").exists():
        why = ".rebuild requested"
    else:
        m = p / MARKER
        try:
            born = float(json.loads(m.read_text(encoding="utf-8"))["created"])
        except (OSError, ValueError, KeyError):
            born = None
            m.write_text(json.dumps({"created": now}), encoding="utf-8")   # first sight of a deployed install: age counts from here
        if born is not None and now - born > MAX_AGE_DAYS * 86400:
            why = f"older than {MAX_AGE_DAYS} days"
    if why is None:
        return "REUSE", p
    if p.resolve() != path(root).resolve() or p.name != NAME:   # never remove anything but the standing install itself
        raise RuntimeError(f"refusing to remove {p}")
    rmtree(p)
    return "REBUILD", p


# The mods merge_gate's playpath stage needs (scripts/merge_gate.py CANDIDATE_MODS). Their durable source sits beside the lean seed on the build
# drive (MC2_GATE_MODS_SOURCE overrides; merge_gate reads the same default), never under an install that can vanish (12-17: merge-gate/ did).
GATE_MODS = ("MechCommanderOmnitech", "mco-compat", "bt2018_mechs", "exodus-dca4afc8", "mw5_mechs", "mw5-vehicles")


def gate_mods_source(root: Path | None = None) -> Path:
    env = os.environ.get("MC2_GATE_MODS_SOURCE")
    if env:
        return Path(env)
    seed = (root or ROOT) / "_lean-seed"
    try:
        seed = seed.resolve()
    except OSError:
        pass
    return seed.parent / "gate-mods"


def ensure_gate_mods(install: Path, source: Path | None = None, names=GATE_MODS) -> list[str]:
    """Copy each gate mod the standing install lacks from the durable source. -> names copied. Present mods are never copied again (SSD wear)."""
    source, mods, done = Path(source or gate_mods_source()), Path(install) / "mods", []
    for n in names:
        if (mods / n).is_dir() or not (source / n).is_dir():
            continue
        mods.mkdir(parents=True, exist_ok=True)
        shutil.copytree(source / n, mods / n, copy_function=shutil.copy2)
        done.append(n)
    return done


def main(argv=None) -> int:
    a = list(sys.argv[1:] if argv is None else argv)
    if a[:1] != ["prepare"]:
        print(__doc__)
        return 2
    state, p = prepare()
    print(f"{state} {p.as_posix()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
