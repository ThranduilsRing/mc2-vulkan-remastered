#!/usr/bin/env python3
"""HARD STOP for an incoherent install: the exe and its shaders/data come from different commits.

WHAT: before a lane or merge run launches the game (run_smoke, run_pilot_sequence, pc_run game rows, the box payload) or
finishes a deploy, compare the install's exe against the rest of its deploy manifest:
  * every manifest row's src_commit must agree with the exe's embedded build sha (same commit, or an ancestor build with no
    build input changed since), and
  * every manifest row's bytes must still match (a file overwritten or deleted out of band is stale or missing).
WHY: an exe-only deploy once left shaders 446 commits stale; DEPLOY_COHERENCE only warned, a day of load-time measurements came
from a broken install, and it caused a crash. A warning was not enough.
OVERRIDE: MC2_ALLOW_INCOHERENT_DEPLOY=1 for a deliberate test (for example a hidden shader for a repro). The override is
printed in the run output every time it is used.
An install with no manifest (never deployed through deploy_payload) is unknowable, not incoherent: it is reported, not stopped.
DEPLOY MARKER: deploy_payload writes <install>/.deploy_in_progress (durably) before its first write and removes it only after the manifest, the
completeness checks and this gate passed. A killed or failed deploy leaves it, and then every entry point that calls enforce() (run_smoke, pilot sequence,
pc_run/box_run game rows, merge proofs) refuses the install; MC2_ALLOW_INCOHERENT_DEPLOY does NOT override it (the bytes are a mix of two builds). The next
full deploy_payload run on that install recovers it (it forces full verification) and clears the marker.

  py -3 scripts/deploy_coherence_gate.py <install_dir> [--exe-name mc2.exe]
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
OVERRIDE_ENV = "MC2_ALLOW_INCOHERENT_DEPLOY"
PREFIX = "[DEPLOY_COHERENCE]"
EXIT_INCOHERENT = 2
MARKER_NAME = ".deploy_in_progress"
_HEX = re.compile(r"^[0-9a-fA-F]{7,40}")


def _imports():
    if str(HERE) not in sys.path:
        sys.path.insert(0, str(HERE))
    import deploy_payload
    import exe_fingerprint
    return deploy_payload, exe_fingerprint


def _manifest_commits(manifest_path: str) -> dict:
    """relpath -> src_commit hex prefix, read straight from the manifest rows."""
    import csv
    out = {}
    with open(manifest_path, newline="", encoding="utf-8") as f:
        for row in list(csv.reader(f))[2:]:
            if len(row) >= 4:
                m = _HEX.match(row[3])
                if m:
                    out[row[0]] = m.group(0).lower()
    return out


def marker_path(install) -> Path:
    return Path(install) / MARKER_NAME


def in_progress(install) -> str | None:
    """The marker's text when a deploy started on this install and never finished, else None."""
    try:
        return marker_path(install).read_text(encoding="utf-8", errors="replace") or "(empty marker)"
    except OSError:
        return None


def write_marker(install, note: str = "") -> None:
    """Durable (fsync'd) marker, written before the deploy's first mutation of the install."""
    import json
    import time
    p = marker_path(install)
    with open(p, "w", encoding="utf-8") as f:
        f.write(json.dumps({"pid": os.getpid(), "started": time.time(), "note": note}))
        f.flush()
        os.fsync(f.fileno())


def clear_marker(install) -> None:
    marker_path(install).unlink(missing_ok=True)


def fix_command(install, exe_name: str | None = None) -> str:
    return f"py -3 scripts/deploy_payload.py {Path(install).as_posix()} --ninja   (a FULL deploy; --shaders-only never refreshes the exe)"


def problems(install, exe_name: str | None = None, repo_root=ROOT) -> list[str]:
    """Return the reasons this install is incoherent (empty = coherent or unknowable)."""
    install = str(install)
    dp, fpmod = _imports()
    rep = dp.staleness_report(install, full=False, notice=lambda m: None)
    if not rep["has_manifest"] or not rep["version_ok"]:
        return []
    found = []
    stale, missing = rep["stale"], rep["missing"]
    if stale:
        found.append(f"{len(stale)} file(s) differ from the deploy manifest (stale or overwritten): "
                     + ", ".join(stale[:6]) + (" ..." if len(stale) > 6 else ""))
    if missing:
        found.append(f"{len(missing)} manifest file(s) missing: " + ", ".join(missing[:6]) + (" ..." if len(missing) > 6 else ""))
    exe = None
    if exe_name:
        exe = Path(install) / exe_name
    else:
        for cand in ("mc2.exe", "mc2"):
            if (Path(install) / cand).is_file():
                exe = Path(install) / cand
                break
    if exe is not None and exe.is_file():
        fp = fpmod.extract(exe)
        esha = fp.get("sha") if fp.get("present") else None
        if esha and not fp.get("dirty"):
            bad, current = {}, {}   # build_current runs git per call: ask once per distinct commit, not once per manifest row
            for rel, commit in _manifest_commits(rep["manifest_path"]).items():
                if fpmod.sha_agrees(esha, commit) is True:
                    continue
                if commit not in current:
                    current[commit] = fpmod.build_current(esha, commit, repo_root, False)
                if not current[commit]:
                    bad.setdefault(commit, []).append(rel)
            for commit, rels in sorted(bad.items()):
                found.append(f"exe is build {esha[:12]} but {len(rels)} deployed file(s) come from {commit[:12]} "
                             f"({', '.join(rels[:4])}{' ...' if len(rels) > 4 else ''})")
        elif esha and fp.get("dirty"):
            pass  # a dirty diag build has no commit to compare; the byte rows above still apply
    return found


def enforce(install, label: str, exe_name: str | None = None, out=None, repo_root=ROOT) -> bool:
    """Stop (SystemExit 2) when the install is incoherent; return True when it ran under the override."""
    out = out or sys.stderr
    marked = in_progress(install)
    if marked is not None:   # no override: an interrupted deploy leaves a mix of two builds, not a deliberate test install
        print(f"{PREFIX} HARD STOP: {label} refused, a deploy to {install} started and never finished ({MARKER_NAME}: {marked[:160]}).\n"
              f"  fix: {fix_command(install, exe_name)}   (the next deploy re-verifies the whole install and clears the marker)", file=out, flush=True)
        raise SystemExit(EXIT_INCOHERENT)
    if (Path(install) / ".refresh_in_progress").exists():   # scripts/standing_install.py: files of two lanes, until it is run again
        print(f"{PREFIX} HARD STOP: {label} refused, {install} is half put back to the seed (.refresh_in_progress).\n  fix: {fix_command(install, exe_name)}",
              file=out, flush=True)
        raise SystemExit(EXIT_INCOHERENT)
    try:
        found = problems(install, exe_name, repo_root)
    except SystemExit:
        raise
    except Exception as e:  # an unreadable manifest must not pass silently as coherent
        found = [f"coherence check could not run: {type(e).__name__}: {e}"]
    if not found:
        return False
    body = "\n".join(f"  - {p}" for p in found)
    if os.environ.get(OVERRIDE_ENV) == "1":
        print(f"{PREFIX} OVERRIDE {OVERRIDE_ENV}=1: {label} is running on an INCOHERENT install {install}; results are NOT "
              f"trustworthy for measurements:\n{body}", file=out, flush=True)
        return True
    print(f"{PREFIX} HARD STOP: {label} refused, install {install} is incoherent (exe vs shaders/data):\n{body}\n"
          f"  fix: {fix_command(install, exe_name)}\n"
          f"  deliberate test (e.g. a hidden shader): set {OVERRIDE_ENV}=1; the override is logged in the run output.",
          file=out, flush=True)
    raise SystemExit(EXIT_INCOHERENT)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("install")
    ap.add_argument("--exe-name")
    a = ap.parse_args(argv)
    try:
        overridden = enforce(a.install, "check", a.exe_name)
    except SystemExit as e:
        return int(e.code or 0)
    if overridden:   # enforce() already printed the findings: do not follow them with a "coherent" line
        print(f"{PREFIX} INCOHERENT but overridden ({OVERRIDE_ENV}=1): {a.install}")
        return 0
    print(f"{PREFIX} coherent (or no manifest to compare): {a.install}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
