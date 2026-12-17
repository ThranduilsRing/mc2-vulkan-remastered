"""post-checkout hook helper (12-17 owner 12:36: "add regression checks ... so this cannot happen again").

Appends one line to <ops>/state/slot-moves.log whenever a pool slot's HEAD changes (A:/Games/mc2-slotNN, branch checkouts only), naming the
process chain that did it: on 12-17 live lane 150's slot03 was detached four times and it took an hour to find the caller (a test run).
ClaudeWatch's lane_slot_moved alarm quotes the slot's last line here.

Installed as one line in the shared hook (A:/Games/mc2-opengl-src/.git/hooks/post-checkout), run through pythonw (`pyw`), so it can never open
a console window. Never fails the checkout: every error is swallowed. Usage (from the hook): slot_move_log.py <old> <new> <flag>
"""
from __future__ import annotations

import os
import re
import sys
import time
from pathlib import Path

SLOT = re.compile(r"[\\/](mc2-slot\d\d)$", re.I)


def chain(depth: int = 7) -> list[str]:
    """Ancestor command lines, nearest first (sh -> git -> the caller ...)."""
    try:
        import psutil  # noqa: PLC0415
    except ImportError:
        return [f"ppid {os.getppid()} (psutil missing)"]
    out = []
    try:
        p = psutil.Process().parent()
        while p is not None and len(out) < depth:
            try:
                cmd = " ".join(p.cmdline())[:300] or p.name()
            except (psutil.Error, OSError):
                cmd = "?"
            if "post-checkout" not in cmd and "slot_move_log" not in cmd:   # the hook's own pyw/sh frames name nothing
                out.append(f"{p.pid}:{cmd}")
            p = p.parent()
    except (psutil.Error, OSError):
        pass
    return out


def main(argv: list[str]) -> int:
    try:
        old, new, flag = (argv + ["", "", ""])[:3]
        m = SLOT.search(os.getcwd().rstrip("\\/"))
        if not m or flag != "1":   # same sha still counts: a branch switch at one commit is a move (a merge branch made at origin/main)
            return 0
        ops = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok
        head = ""   # read the HEAD file, no git child from inside a hook
        try:
            g = Path(".git")
            gitdir = Path(g.read_text(encoding="utf-8").split("gitdir:", 1)[1].strip()) if g.is_file() else g
            head = (gitdir / "HEAD").read_text(encoding="utf-8").strip().replace("ref: refs/heads/", "")
        except (OSError, IndexError):
            pass
        line = f"{time.strftime('%Y-%m-%d %H:%M:%S')} {m[1].lower()} {old[:10]} -> {new[:10]} ({head[:60] or '?'}) by " + " <- ".join(chain())
        (ops / "state").mkdir(parents=True, exist_ok=True)
        with open(ops / "state" / "slot-moves.log", "a", encoding="utf-8") as f:
            f.write(line.replace("\n", " ") + "\n")
    except Exception:  # noqa: BLE001 -- a logging hook never fails a checkout
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
