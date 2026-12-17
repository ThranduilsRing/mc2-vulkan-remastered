#!/usr/bin/env python3
"""merge_install - the ONE standing install every merge window deploys into (review merge-and-lane-speed-1216-opus S2, SSD-WEAR-1215).

A fresh window install cost 6-11 min (make-isolated-deploy + deploy_payload of everything) and ~9-16 GB of SSD writes per window; the second merge of a
day that reused the previous install took 2 min. Every window now uses F:/mc2-installs/merge-standing: pc_run's bootstrap_cmds skips the seed copy when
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

ROOT = Path(os.environ.get("MC2_INSTALL_ROOT") or "F:/mc2-installs")  # drive-path: ok PC-only tool; MC2_INSTALL_ROOT overrides
NAME = "merge-standing"
MAX_AGE_DAYS = 7
MARKER = ".merge-standing.json"


def path(root: Path | None = None) -> Path:
    return (root or ROOT) / NAME


def prepare(root: Path | None = None, now: float | None = None, rmtree=shutil.rmtree) -> tuple[str, Path]:
    """-> (REUSE|FRESH|REBUILD, install path)."""
    now = now or time.time()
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
