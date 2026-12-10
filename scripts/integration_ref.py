#!/usr/bin/env python3
"""integration_ref.py -- the one place that names the ref lanes integrate against (origin/main).

WHY: lane_slot / lane_merge / lane_finish_check each pinned a branch (claude/nifty-mendeleev, claude/play-1113 = 12eec0e49, 1327 commits behind
main), so `status` showed merged=False for ancestors of main, releases detached at a dead tip and the finish check graded against it.
Source of truth: first non-comment line of A:/Games/mc2-ops/INTEGRATION_REF; MC2_INTEGRATION_REF overrides; default origin/main.
"""
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import console_child  # noqa: E402

REF_FILE = Path(os.environ.get("MC2_INTEGRATION_REF_FILE", "A:/Games/mc2-ops/INTEGRATION_REF"))
DEFAULT = "origin/main"


def name():
    """The configured ref name (not checked against any repo)."""
    configured = os.environ.get("MC2_INTEGRATION_REF", "").strip()
    if configured:
        return configured
    try:
        for line in REF_FILE.read_text(encoding="utf-8").splitlines():
            if line.strip() and not line.lstrip().startswith("#"):
                return line.strip()
    except OSError:
        pass
    return DEFAULT


def resolve(root, timeout=120, creationflags=0):
    """The configured ref when it resolves to a commit in `root`; None otherwise (a fixture repo without that remote, or a git call
    over `timeout` seconds: a wedged git must not hang `lane_slot status`)."""
    ref = name()
    extra = {"creationflags": creationflags} if creationflags else {}
    try:
        r = console_child.run_console(subprocess.run, ["git", "-C", str(root), "rev-parse", "--verify", "-q", ref + "^{commit}"],
                                      capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=timeout, **extra)
    except subprocess.TimeoutExpired:
        return None
    return ref if r.returncode == 0 else None


if __name__ == "__main__":
    print(resolve(sys.argv[1] if len(sys.argv) > 1 else ".") or "UNRESOLVED " + name())
