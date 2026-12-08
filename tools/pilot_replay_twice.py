#!/usr/bin/env python3
"""Pilot-mode determinism proof: record the same scripted pilot session twice and compare the sim digests.

Each recording is a tools/command_replay.py record run with MC2_PILOT_MODE=1 and one MC2_INPUT_SCRIPT. The replay file carries one
`H` row per sim tick (the subsystem hashes) and one `P` row per tick of pilot input. Two independent runs of the same script must give
the same `H` rows (the sim digest) and the same `P` rows (what the pilot input became per tick).
"""
from __future__ import annotations

import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.append(str(ROOT / "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each)


def rows(path: Path, kind: str) -> list[str]:
    return [line for line in path.read_text(encoding="utf-8").splitlines() if line.startswith(kind + " ")]


def digest(lines: list[str]) -> str:
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()[:16]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--script", default=Path("tests/pilot/replay.pilot"), type=Path)
    ap.add_argument("--mission", default="mc2_01")
    ap.add_argument("--ticks", type=int, default=1500)
    ap.add_argument("--duration", type=int, default=60)
    ap.add_argument("--sim-speed", type=int, default=2)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    files = []
    for tag in ("a", "b"):
        rp = a.out / f"run_{tag}.replay"
        cmd = [sys.executable, str(ROOT / "tools/command_replay.py"), "record", str(rp), "--install", str(a.install), "--mission", a.mission,
               "--ticks", str(a.ticks), "--duration", str(a.duration), "--sim-speed", str(a.sim_speed),
               "--pilot-script", str(a.script), "--out", str(a.out / f"run_{tag}")]
        # the recorder (tools/command_replay.py) launches the game itself; this wrapper only runs it to completion, hidden console
        r = subprocess.run(cmd, cwd=ROOT, **console_child.child_kwargs())
        if r.returncode != 0 or not rp.exists():
            print(f"[pilot_replay_twice] FAIL: record {tag} rc={r.returncode}")
            return 1
        files.append(rp)
    ha, hb = rows(files[0], "H"), rows(files[1], "H")
    pa, pb = rows(files[0], "P"), rows(files[1], "P")
    same_h, same_p = ha == hb and len(ha) > 0, pa == pb and len(pa) > 0
    print(f"[pilot_replay_twice] H rows a={len(ha)} b={len(hb)} digest a={digest(ha)} b={digest(hb)} identical={same_h}")
    print(f"[pilot_replay_twice] P rows a={len(pa)} b={len(pb)} digest a={digest(pa)} b={digest(pb)} identical={same_p}")
    if not same_h:
        for i, (x, y) in enumerate(zip(ha, hb)):
            if x != y:
                print(f"[pilot_replay_twice] first H divergence at row {i}: {x} != {y}")
                break
    print("[pilot_replay_twice] " + ("PASS" if same_h and same_p else "FAIL"))
    return 0 if same_h and same_p else 1


if __name__ == "__main__":
    sys.exit(main())
