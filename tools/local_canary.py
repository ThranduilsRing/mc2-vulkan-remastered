#!/usr/bin/env python3
"""Build the sync-validation canary exe in THIS worktree, deploy it, run the canary arm, restore the tree.

    py -3 tools/local_canary.py --install G:/mc2-installs/<lane> [--no-restore-deploy]

WHAT: tests/syncval/canary_producer_handoff_barrier.patch removes one barrier on purpose. The canary row PASSES only if the Khronos
sync-validation layer reports the hazard, which proves a clean syncval run was really validated. Steps: temp commit of the patch
(so the exe fingerprint is attributable and deploy_payload accepts it), incremental ninja build, deploy into the lane install, then
`local_syncval.py canary` (must report the hazard) and `local_syncval.py resize --planted` (the resize grader must FAIL on it).
The temp commit is always undone (reset --hard to the starting sha) and, unless --no-restore-deploy, the clean exe is rebuilt and
redeployed so the install is not left holding the canary.
Run it in a lane worktree only: it rewrites the branch tip temporarily and refuses a dirty tree.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child  # noqa: E402

PATCH = "tests/syncval/canary_producer_handoff_barrier.patch"
PY = sys.executable


def run(argv, **kw):
    print("[canary] $", " ".join(map(str, argv)), flush=True)
    return console_child.run_console(subprocess.run, argv, cwd=str(ROOT), **kw)


def git(*a, check=True):
    p = run(["git", *a], capture_output=True, text=True)
    if check and p.returncode:
        raise SystemExit(f"git {' '.join(a)} failed: {p.stderr.strip()}")
    return p.stdout.strip()


def build_and_deploy(install: str) -> int:
    if run([PY, "scripts/ninja_build.py", "-j3"]).returncode:
        return 1
    return run([PY, "scripts/deploy_payload.py", install, "--ninja", "--allow-new-target", "--skip-kit"]).returncode


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--install", required=True)
    ap.add_argument("--no-restore-deploy", action="store_true", help="leave the clean exe unbuilt/undeployed after the canary run")
    a = ap.parse_args(argv)
    if git("status", "--porcelain", "--untracked-files=no"):
        print("local_canary: tracked tree is dirty; commit first")
        return 2
    start = git("rev-parse", "HEAD")
    rc = 1
    try:
        git("apply", PATCH)
        git("add", "GameOS/gameos/vk_native_producers.cpp")   # the one file the patch touches
        git("commit", "-q", "-m", "TEMP canary (local_canary.py; reset after the run)")
        if build_and_deploy(a.install):
            print("local_canary: canary build/deploy failed")
            return 1
        rc = run([PY, "tools/local_syncval.py", "canary", "--install", a.install]).returncode
        rc |= run([PY, "tools/local_syncval.py", "resize", "--install", a.install, "--planted", "--waive-2070-baseline"]).returncode
    finally:
        git("reset", "--hard", start)
        left = git("status", "--porcelain", "--untracked-files=no")
        print(f"[canary] tree restored to {start[:9]}; tracked changes left: {left or 'none'}")
    if not a.no_restore_deploy and build_and_deploy(a.install):
        print("local_canary: restore rebuild/deploy failed (install may still hold the canary exe)")
        rc |= 1
    print(f"[canary] RESULT {'PASS' if rc == 0 else 'FAIL'}")
    return 0 if rc == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
