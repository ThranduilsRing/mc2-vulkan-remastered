#!/usr/bin/env python3
"""Builds the read-mostly install the career scenario tests (tests/unit/test_career_scenarios.cpp) run in, and prints its path.

Everything is a junction or a small copy (a few MB, no game files duplicated): the lean seed's directories are junctioned, system.cfg is
rewritten to point at the seed's .fst archives, the Carver V mod is junctioned from a stock install (read-only), and data/savegame is the one
real directory the tests write. Idempotent. MC2_CAREER_SCENARIO_ROOT, MC2_CAREER_SEED and MC2_CAREER_CARVER override the defaults."""
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts"))
import console_child  # noqa: E402
from smoke_lib.paths import SCRATCH_ROOT  # noqa: E402

SEED = os.environ.get("MC2_CAREER_SEED", r"A:\mc2-seed\_lean-seed")
CARVER = os.environ.get("MC2_CAREER_CARVER", r"A:\Games\mc2-opengl\mc2-win64-v0.4\mods\carver-v-marik-intervention-4d783818")
ROOT = os.path.normpath(os.environ.get("MC2_CAREER_SCENARIO_ROOT", os.path.join(SCRATCH_ROOT, "career-scenario", "ci")))   # mklink refuses forward slashes


def junction(link, target):
    subprocess.run(["cmd", "/c", "mklink", "/J", link, target], check=True, stdout=subprocess.DEVNULL, **console_child.child_kwargs(redirected=True))


def main():
    if not os.path.isdir(SEED) or not os.path.isdir(CARVER):
        print("missing seed or Carver mod", file=sys.stderr)
        return 1
    os.makedirs(os.path.join(ROOT, "data", "savegame"), exist_ok=True)
    os.makedirs(os.path.join(ROOT, "mods"), exist_ok=True)
    for name in os.listdir(SEED):
        src, dst = os.path.join(SEED, name), os.path.join(ROOT, name)
        if name in ("data", "mods") or os.path.exists(dst):
            continue
        if os.path.isdir(src):
            junction(dst, src)
        elif name.endswith((".cfg", ".json")):
            shutil.copy(src, dst)
    for name in os.listdir(os.path.join(SEED, "data")):
        src, dst = os.path.join(SEED, "data", name), os.path.join(ROOT, "data", name)
        if os.path.exists(dst):
            continue
        if os.path.isdir(src):
            junction(dst, src)
        else:
            shutil.copy(src, dst)
    cfg_path = os.path.join(ROOT, "system.cfg")
    cfg = open(cfg_path).read()
    if SEED.replace("\\", "/") not in cfg:
        for i in range(32):
            cfg = re.sub(r'(st File%d=")([^"/\\]+)(")' % i, lambda m: m.group(1) + (SEED + "\\" + m.group(2)).replace("\\", "/") + m.group(3), cfg)
        open(cfg_path, "w").write(cfg)
    link = os.path.join(ROOT, "mods", os.path.basename(CARVER))
    if not os.path.exists(link):
        junction(link, CARVER)
    print(ROOT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
