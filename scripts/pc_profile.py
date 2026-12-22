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

Derived values (8 cores = the 5800X3D, 16 cores = the 5900XT since 12-16):
  cores              8      16
  logical CPUs      16      32     2 per core (SMT siblings adjacent; on the 5900XT CCD0 = CPUs 0-15, CCD1 = 16-31)
  game_cpus          4       8     CPU_SPLIT game0=0x3 (core 0) | game1=0xC (core 1); 16 cores: cores 2-3 (CPUs 4-7) also stay off the compile
                                   mask, for a third concurrent game (854x480, frame-capped) and the harness/agents/python beside the games
  jobs               4       6     ninja -j per lane build (A:/Games/mc2-ops/JOBS): 16 cores: two lane builds fill the lane share at once
  build_pool        12      24     host-wide build tokens (BUILD_POOL first number) = every compile CPU
  build_floor        3       8     tokens one build reserves at least (BUILD_POOL second number)
  merge_reserve      0      12     BUILD_POOL third number: tokens no lane/warm/owner build may hold, so the merge build (it gates main) starts at
                                   once at >= 12 wide, up to all 24 (build_tokens.merge_reserve; owner 12-17 12:05 core budget)
  compile_mask  0xFFF0 0xFFFFFF00  CPU_SPLIT compile=: every logical CPU above the game CPUs
  pytest_workers     3       6     pytest -n and lint concurrency, so they never eat the build cores
  active_lanes       6       6     lanes editing/linting at once (16 cores: the one XTX, not the CPU, is the limit; dispatch CAP stays 6)
  compile_lanes      4       2     lanes whose build runs at once
MEASURED 12-16 (reviews/new-pc-restructure-1216.md; uncached cold build of mc2 + asset_viewer, 1449 edges): -j28 all CPUs 229 s,
-j16 271 s, -j8 372 s, -j16 on CCD1 only (8 cores) 375 s; incremental (2 .cpp + link) 13-15 s at any width (link-bound).
CORE BUDGET 12-17 (owner: "16 cores now so we need better core management"): width past 16 buys little (-j28 229 s vs -j16 271 s), so 4 CPUs
go back to games/harness and the rest is split by priority: the merge build gets a reserved half, lanes share the other half
(MEASURED 12-17, merge + 2 lane builds at once: the merge no longer waits 60 s for the whole pool; scripts/build_tokens.py acquire).
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

OPS = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok PC ops dir; MC2_OPS_DIR overrides
CORES_FILE = Path(os.environ.get("MC2_PC_CORES_FILE") or OPS / "PC_CORES")
GAME_CPUS = 4   # 8-core PC: logical CPUs reserved for game runs (CPU_SPLIT game0=0x3 + game1=0xC); everything above compiles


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
    game = GAME_CPUS
    if n <= 8:   # the 8-core PC: 12 build tokens, 3 per build floor -> four builds at once
        jobs = max(2, n // 2)
        pool, floor, compile_lanes = max(4, logical - game), 3, 4
    else:        # 12-17 core budget: cores 0-3 for games + harness, the other 12 cores compile; half the pool is the merge reserve
        # (a merge build starts at once >= -j12 and may take all of it: merge_jobs = the pool), lanes share the other half, 2 at -j6
        game = 8
        pool = logical - game
        jobs, floor, compile_lanes = (pool - pool // 2) // 2, 8, 2
    return {
        "cores": n, "logical": logical, "jobs": jobs, "build_pool": pool, "build_floor": floor, "merge_reserve": pool // 2 if n > 8 else 0,
        "compile_mask": (1 << logical) - (1 << game), "pytest_workers": max(2, n * 3 // 8),
        "active_lanes": 6, "compile_lanes": compile_lanes,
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
    reserve = f" {p['merge_reserve']}" if p.get("merge_reserve") else ""
    return {"JOBS": f"{p['jobs']}\n", "BUILD_POOL": f"{p['build_pool']} {p['build_floor']}{reserve}\n", "CPU_SPLIT": "\n".join(lines) + "\n"}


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
