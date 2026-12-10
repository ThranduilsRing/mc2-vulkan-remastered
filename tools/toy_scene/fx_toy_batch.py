#!/usr/bin/env python3
"""Run a list of toy captures from a jobs file (one toy argv string per job).

WHAT: lets a box row stay short: the jobs file lives in the repo, the row only names it.
WHY: box_run truncates long free-text rows, and the toy-vs-game parity sweep needs ~20 captures on one GPU hold.
Jobs file: JSON list of {"out": "name.png", "args": "<toy args without --capture>"}.
"""
import argparse, json, shlex, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
try:
    import console_child  # noqa: E402
except Exception:  # the box has no console_child
    class console_child:  # noqa: N801
        @staticmethod
        def child_kwargs(**_):
            return {}

ap = argparse.ArgumentParser()
ap.add_argument("jobs")
ap.add_argument("--exe", required=True)
ap.add_argument("--cwd", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()
out = Path(a.out)
out.mkdir(parents=True, exist_ok=True)
bad = 0
for j in json.load(open(a.jobs)):
    cmd = [a.exe] + shlex.split(j["args"]) + ["--capture", str(out / j["out"])]
    r = subprocess.run(cmd, cwd=a.cwd, capture_output=True, text=True, errors="replace", **console_child.child_kwargs(redirected=True))  # background-launch: allow runs the toy scene, never the game
    (out / (j["out"] + ".log")).write_text(r.stdout + r.stderr)
    print(j["out"], r.returncode)
    bad += r.returncode != 0
sys.exit(1 if bad else 0)
