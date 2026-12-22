#!/usr/bin/env python3
"""One-command lane gates: run the checks a diff needs, concurrently, and print ONE PASS/FAIL table with log paths.

    py -3 tools/lane_check.py                 # iteration: only the checks the diff since the merge-base can affect
    py -3 tools/lane_check.py --final         # hand-back: every gate (lint, contracts, scoped+full pytest), no scoping
    py -3 tools/lane_check.py --box           # also run the unit + smoke-lite rows when runtime code changed (on the PC 2070 when the box is gone: box_run falls back to tools/pc_run.py)
    py -3 tools/lane_check.py --plan          # print the plan only

Scoping only chooses WHICH checks run for an iteration: a check whose inputs the diff cannot touch is reported SKIP with the
reason, and --final never skips. A gate's meaning is unchanged: nothing here weakens a check, it only avoids re-running a
check on files it does not read. Exit 0 only if every selected check passes (and, with --final, none was skipped).
Logs: E:/mc2-live/proofs/lane-check/<branch>/<sha8>/<check>.log (override with MC2_LANE_CHECK_OUT).
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child  # noqa: E402
import pc_profile  # noqa: E402
PY = [sys.executable, "-B"]

RUNTIME = re.compile(r"^(code|mclib|GameOS|GameAdapters|RenderCore|shaders|gui|network|audio|GameAdapters|cmake|data|CMakeLists\.txt)(/|$)|\.(cpp|h|hpp|c|slang|glsl|vert|frag|comp|spv)$")
CODE = re.compile(r"\.(cpp|h|hpp|c|inl)$|^CMakeLists\.txt$|\.cmake$")
DOC_ONLY = re.compile(r"\.(md|txt|png|jpg|json)$|^docs/")
SCRIPTY = re.compile(r"\.(py|sh|ps1|bat)$|^CMakeLists\.txt$|\.cmake$|^tests/callers_allowlist\.json$")


def plan(changed: list[str], final: bool, box: bool) -> list[dict]:
    """Pure: the check list for a change set. Each entry: name, cmd (None = box), run (bool), why."""
    any_change = bool(changed)
    code = any(CODE.search(p) for p in changed)
    scripty = any(SCRIPTY.search(p) for p in changed)
    runtime = any(RUNTIME.search(p) for p in changed) and not all(DOC_ONLY.search(p) for p in changed)
    py_tests = sorted({t for p in changed for t in _tests_for(p)})
    rows = [
        # lint reads the whole tree (ratchets, doc links, tags): any change can move it; its own checks are already concurrent
        {"name": "lint", "cmd": PY + ["tools/lane_merge.py", "--lint", "HEAD", "--base", "origin/main"], "run": True, "why": "always"},
        {"name": "contracts", "cmd": [_bash(), "scripts/check-contracts.sh", "--quiet"],
         "run": final or code or scripty or runtime, "why": "no code, script or runtime file changed"},
        {"name": "pytest-scoped", "cmd": PY + ["-m", "pytest", "-q", "-p", "no:cacheprovider", *py_tests],
         "run": bool(py_tests) and not final, "why": "no test maps to the changed files" if not final else "covered by the full suite"},
        {"name": "pytest-full", "cmd": PY + ["-m", "pytest", "scripts/tests/", "-q", "-p", "no:cacheprovider", "-n", str(pc_profile.pytest_workers())],
         "run": final, "why": "iteration runs only the scoped tests; --final runs everything"},
    ]
    if box:
        brows = []
        if code or runtime:
            brows += ["unit"]
        if runtime:
            brows += ["smoke-lite"]
        rows.append({"name": "box:" + "+".join(brows or ["none"]), "cmd": PY + ["tools/box_run.py", "--gpu", "auto", "--", *brows],
                     "run": bool(brows), "why": "docs/tests/tools only: no box row needed"})
    if not any_change:
        for r in rows:
            r["run"], r["why"] = False, "no diff against the merge-base"
    return rows


def _tests_for(path: str) -> list[str]:
    """scripts/tests files that cover a changed path: the changed test itself, or test_<module>*.py for scripts/<module>.py / tools/<module>.py"""
    p = Path(path)
    if p.parts[:2] == ("scripts", "tests") and p.name.startswith("test_") and (ROOT / path).is_file():
        return [path]
    if p.suffix == ".py" and p.parts and p.parts[0] in ("scripts", "tools"):
        stem = p.stem
        found = {t for pat in (f"test_{stem}*.py", f"test_{stem.split('_')[0]}_*.py") for t in (ROOT / "scripts/tests").glob(pat)}   # box_run -> test_box_*.py
        return sorted(str(t.relative_to(ROOT)).replace("\\", "/") for t in found)
    return []


def git_out(*a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(ROOT), *a], capture_output=True, text=True, check=True).stdout.strip()


def changed_files(base: str) -> tuple[list[str], str]:
    def git(*a):
        return console_child.run_console(subprocess.run, ["git", "-C", str(ROOT), *a], capture_output=True, text=True, check=True).stdout.strip()
    mb = git("merge-base", "HEAD", base)
    names = set(git("diff", "--name-only", f"{mb}..HEAD").splitlines())
    names |= set(git("diff", "--name-only", "HEAD").splitlines())   # uncommitted edits count for an iteration check
    return sorted(n for n in names if n), mb


def _bash() -> str:
    """Git's bash on Windows: CreateProcess resolves a bare `bash` to System32's WSL launcher, which has no `py`."""
    found = shutil.which("bash")
    git = shutil.which("git")
    for cand in ([Path(git).parents[2] / "bin" / "bash.exe"] if git and len(Path(git).parents) > 2 else []):
        if cand.is_file():
            return str(cand)
    return found or "bash"


def _env() -> dict:
    """The child env with the `py` launcher's directory on PATH: check-contracts.sh calls `py -3`, and bash under a Python parent can lack it."""
    env = dict(os.environ)
    launcher = shutil.which("py")
    if launcher:
        env["PATH"] = str(Path(launcher).parent) + os.pathsep + env.get("PATH", "")
    return env


def run_check(row: dict, logdir: Path) -> tuple[str, str, float, Path]:
    log = logdir / (re.sub(r"[^\w.+-]", "_", row["name"]) + ".log")
    t0 = time.monotonic()
    with open(log, "wb") as f:
        # background-launch: allow runs the repo gates (py/bash/box_run), never the game; hidden console via child_kwargs
        rc = subprocess.run(row["cmd"], cwd=ROOT, stdout=f, stderr=subprocess.STDOUT, env=_env(), **console_child.child_kwargs(redirected=True)).returncode
    return row["name"], "PASS" if rc == 0 else f"FAIL rc={rc}", time.monotonic() - t0, log


def last_error(log: Path) -> str:
    try:
        lines = [l for l in log.read_text(errors="replace").splitlines() if l.strip()]
    except OSError:
        return ""
    bad = [l for l in lines if re.search(r"FAIL|Error|error:|red", l)]
    return (bad[-1] if bad else (lines[-1] if lines else ""))[:150]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--final", action="store_true", help="hand-back: run every gate, never scope")
    ap.add_argument("--box", action="store_true", help="also run the box rows the diff needs (blocks until done)")
    ap.add_argument("--plan", action="store_true", help="print the plan and exit")
    ap.add_argument("--base", default="origin/main")
    a = ap.parse_args(argv)
    changed, mb = changed_files(a.base)
    rows = plan(changed, a.final, a.box)
    sha = git_out("rev-parse", "--short=8", "HEAD")
    branch = re.sub(r"[^\w.-]", "_", git_out("rev-parse", "--abbrev-ref", "HEAD"))
    logdir = Path(os.environ.get("MC2_LANE_CHECK_OUT", "E:/mc2-live/proofs/lane-check")) / branch / sha
    logdir.mkdir(parents=True, exist_ok=True)
    print(f"lane_check: {len(changed)} changed file(s) vs {mb[:8]}; mode={'FINAL' if a.final else 'iteration'}; logs {logdir}")
    if a.plan:
        for r in rows:
            print(f"  {'RUN ' if r['run'] else 'SKIP'} {r['name']}" + ("" if r["run"] else f"  ({r['why']})"))
        return 0
    t0 = time.monotonic()
    results = {}
    todo = [r for r in rows if r["run"]]
    with cf.ThreadPoolExecutor(max_workers=max(1, len(todo))) as pool:
        for name, verdict, secs, log in (f.result() for f in [pool.submit(run_check, r, logdir) for r in todo]):
            results[name] = (verdict, secs, log)
    width = max(len(r["name"]) for r in rows)
    bad = 0
    print(f"{'check'.ljust(width)}  verdict      secs  log")
    for r in rows:
        if r["name"] in results:
            v, s, log = results[r["name"]]
            bad += v != "PASS"
            print(f"{r['name'].ljust(width)}  {v.ljust(11)} {s:5.0f}  {log}" + ("" if v == "PASS" else f"\n{' ' * width}  -> {last_error(log)}"))
        else:
            if a.final and changed and r["name"] != "pytest-scoped" and not r["name"].startswith("box:"):   # an empty diff has nothing to gate
                bad += 1
            print(f"{r['name'].ljust(width)}  SKIP              {r['why']}")
    print(f"lane_check: {'PASS' if not bad else 'FAIL'} wall={time.monotonic() - t0:.0f}s")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
