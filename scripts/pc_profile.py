#!/usr/bin/env python3
"""pc_profile.py -- the ONE knob for PC sizing: how many physical cores the PC has.

WHY: build width, the host build pool, the compile CPU mask, test workers and the lane count all scale with the core count. They used to be
five hand-edited numbers (A:/Games/mc2-ops/JOBS, BUILD_POOL, CPU_SPLIT, pytest -n, "at most 4 lanes compile"). Going from 8 to 16 cores is now
ONE change: set the core count (or do nothing: it is autodetected from the logical CPU count, 2 per core with SMT).

Source, first hit wins:
  1. env MC2_PC_CORES=<n>
  2. the file A:/Games/mc2-ops/PC_CORES (one integer; env MC2_PC_CORES_FILE overrides the path)
  3. autodetect: os.cpu_count() // 2

  py -3 scripts/pc_profile.py                # print the derived profile
  py -3 scripts/pc_profile.py --cores 16     # print the profile for a core count
  py -3 scripts/pc_profile.py --apply        # rewrite A:/Games/mc2-ops/JOBS, BUILD_POOL and the compile line of CPU_SPLIT from it (orchestrator only)
  py -3 scripts/pc_profile.py --apply --dry-run

Derived values (8 cores = today, 16 cores = after the upgrade):
  cores              8      16
  logical CPUs      16      32     2 per core (SMT siblings adjacent)
  jobs               4       8     ninja -j per build (A:/Games/mc2-ops/JOBS)
  build_pool        12      16     host-wide build tokens (BUILD_POOL first number)
  build_floor        3       8     tokens one build reserves at least (BUILD_POOL second number): 4 builds at 8 cores, 2 at 16
  compile_mask  0xFFF0 0xFFFFFFF0  CPU_SPLIT compile=: every logical CPU except the two game cores (game0=0x3, game1=0xC stay)
  pytest_workers     3       6     pytest -n and lint concurrency, so they never eat the build cores
  active_lanes       6       8     lanes editing/linting at once (the practical ceiling)
  compile_lanes      4       2     lanes whose build runs at once
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

OPS = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok PC ops dir; MC2_OPS_DIR overrides
CORES_FILE = Path(os.environ.get("MC2_PC_CORES_FILE") or OPS / "PC_CORES")
GAME_CPUS = 4   # logical CPUs reserved for game runs (CPU_SPLIT game0=0x3 + game1=0xC); everything above compiles


def detected_cores() -> int:
    return max(2, (os.cpu_count() or 16) // 2)


def cores() -> int:
    """Physical core count: env, then the PC_CORES file, then autodetect."""
    env = os.environ.get("MC2_PC_CORES", "").strip()
    if env.isdigit() and int(env) >= 2:
        return int(env)
    try:
        n = int(CORES_FILE.read_text(encoding="utf-8").split()[0])
        if n >= 2:
            return n
    except (OSError, ValueError, IndexError):
        pass
    return detected_cores()


def profile(n: int | None = None) -> dict:
    """Pure: every derived number for a core count."""
    n = cores() if n is None else n
    logical = 2 * n
    jobs = max(2, n // 2)
    if n <= 8:   # today's PC: 12 build tokens, 3 per build floor -> four builds at once
        pool, floor, compile_lanes = max(4, logical - GAME_CPUS), 3, 4
    else:        # two simultaneous builds of -j(n/2): sccache makes warm builds I/O-bound, so more width does not pay
        pool, floor, compile_lanes = 2 * jobs, jobs, 2
    return {
        "cores": n, "logical": logical, "jobs": jobs, "build_pool": pool, "build_floor": floor,
        "compile_mask": (1 << logical) - (1 << GAME_CPUS), "pytest_workers": max(2, n * 3 // 8),
        "active_lanes": 6 if n <= 8 else 8, "compile_lanes": compile_lanes,
    }


def jobs() -> int:
    return profile()["jobs"]


def pytest_workers() -> int:
    return profile()["pytest_workers"]


def render_files(p: dict, cpu_split_text: str = "") -> dict:
    """Pure: new text of JOBS, BUILD_POOL and CPU_SPLIT. CPU_SPLIT keeps every other line; compile= and the legacy lane= follow the profile."""
    mask = f"0x{p['compile_mask']:X}"
    lines, seen = [], set()
    for line in cpu_split_text.splitlines():
        key = line.partition("=")[0].strip()
        if key in ("compile", "lane") and not line.lstrip().startswith("#"):
            lines.append(f"{key}={mask}")
            seen.add(key)
        else:
            lines.append(line)
    for key in ("compile", "lane"):
        if key not in seen:
            lines.append(f"{key}={mask}")
    return {"JOBS": f"{p['jobs']}\n", "BUILD_POOL": f"{p['build_pool']} {p['build_floor']}\n", "CPU_SPLIT": "\n".join(lines) + "\n"}


def apply(p: dict, ops: Path = OPS, dry_run: bool = False) -> list:
    """Write the three ops files from the profile; returns [(name, old, new)] for the files that change."""
    ops = Path(ops)
    try:
        split = (ops / "CPU_SPLIT").read_text(encoding="utf-8")
    except OSError:
        split = "game0=0x0003\ngame1=0x000C\n"
    changed = []
    for name, text in render_files(p, split).items():
        path = ops / name
        old = path.read_text(encoding="utf-8") if path.is_file() else ""
        if old.strip() != text.strip():
            changed.append((name, old, text))
            if not dry_run:
                path.write_text(text, encoding="utf-8")
    return changed


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cores", type=int, help="profile for this core count instead of the configured one")
    ap.add_argument("--apply", action="store_true", help="rewrite JOBS, BUILD_POOL and CPU_SPLIT's compile line in the ops dir")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--ops-dir", default=str(OPS))
    a = ap.parse_args(argv)
    p = profile(a.cores)
    src = "--cores" if a.cores else ("env MC2_PC_CORES" if os.environ.get("MC2_PC_CORES") else (str(CORES_FILE) if CORES_FILE.is_file() else "autodetect"))
    print(f"pc_profile: cores={p['cores']} (source: {src})")
    for k, v in p.items():
        print(f"  {k:15s} {('0x%X' % v) if k == 'compile_mask' else v}")
    if a.apply:
        changed = apply(p, Path(a.ops_dir), a.dry_run)
        for name, old, new in changed:
            show = (lambda t: re.search(r"^compile=\S+", t, re.M).group(0)) if name == "CPU_SPLIT" else (lambda t: t.strip() or "(absent)")
            print(f"{'would write' if a.dry_run else 'wrote'} {name}: {show(old) if old else '(absent)'} -> {show(new)}")
        if not changed:
            print("ops files already match the profile")
    return 0


if __name__ == "__main__":
    sys.exit(main())
