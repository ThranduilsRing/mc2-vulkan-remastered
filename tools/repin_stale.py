#!/usr/bin/env python3
"""List determinism and saveload baselines whose recorded exe is far behind HEAD; re-pin them at the merged HEAD on request.

  py -3 tools/repin_stale.py [--max-behind 50]                         # list; exit 1 when any is stale
  py -3 tools/repin_stale.py --repin [--only mc2_01,mc2_03] --install NAME_OR_DIR   # re-record the stale ones with the baseline's own settings

WHY: baselines left 120 commits behind made each lane bundle an unrelated re-pin. The merge window re-pins them once, at the merged HEAD,
from an install deployed from that HEAD (tools/lane_merge.py's merge flow, .claude/agents/mc2-merge.md). Re-pin = the same recording
commands a lane would run: saveload `--baseline` inherits save_at/load_at/sim_speed/mask from the file; determinism re-runs the pair for
`--det-duration` seconds and write-baseline keeps the file's frames and env.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import subprocess
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
DET_DIR = os.path.join(ROOT, "tests", "smoke", "sim_determinism")
SAVE_DIR = os.path.join(ROOT, "tests", "saveload", "baselines")
from smoke_lib.paths import MERGE_GATE_INSTALL
import console_child  # noqa: E402

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


GATE_INSTALL = os.environ.get("MC2_GATE_INSTALL", MERGE_GATE_INSTALL)
LEASE_RC = 3   # every failed row failed for want of the host lease: merge_run reads this as the environment, not the tip


@contextmanager
def merge_batch():
    """A merge's declared re-pin (merge_run sets MC2_BOX_MERGE) holds merge_gate's own exclusive merge-gate batch for one row's game chain
    (check before, re-record, check after), so it takes the gate's priority over lane leases. Dry run 12-20 (854): queued as a plain lane, the
    re-pin waited out every 600 s lease bound behind a perf lane's run_smoke loop. A lane's re-pin queues as before. Raises HostLeaseBusy."""
    if not os.environ.get("MC2_BOX_MERGE"):
        yield
        return
    import merge_gate
    with merge_gate.game_batch() as env:
        saved = {k: os.environ.get(k) for k in env}
        os.environ.update(env)   # gate_check and the re-record commands inherit os.environ
        try:
            yield
        finally:
            for k, v in saved.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v


def git(*args: str) -> str:
    r = console_child.run_console(subprocess.run, ["git", "-C", ROOT, *args], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)  # background-launch: allow git query, console tool
    return r.stdout.strip() if r.returncode == 0 else ""


def commits_behind(sha: str | None) -> int | None:
    """First-parent commits in HEAD past the baseline's exe sha (a merge window counts once, not as its lane originals plus the "merge lane:" copies);
    None when the sha is unknown to this repo."""
    if not sha or not git("cat-file", "-t", sha):
        return None
    out = git("rev-list", "--first-parent", "--count", f"{sha}..HEAD")
    return int(out) if out.isdigit() else None


def scan(det_dir: str = DET_DIR, save_dir: str = SAVE_DIR) -> list[dict]:
    rows = []
    for kind, folder, pick in (("determinism", det_dir, lambda d: d.get("sha")),
                               ("saveload", save_dir, lambda d: (d.get("exe") or {}).get("sha"))):
        for path in sorted(glob.glob(os.path.join(folder, "mc2_*.json"))):
            try:
                with open(path, encoding="utf-8") as fh:
                    data = json.load(fh)
                if not isinstance(data, dict):
                    raise ValueError("baseline is not a JSON object")
            except (OSError, ValueError) as exc:  # never drop it: an unreadable baseline must fail the audit
                rows.append({"kind": kind, "mission": os.path.basename(path)[:-5], "path": path, "sha": None, "behind": None,
                             "data": {}, "invalid": str(exc)})
                continue
            sha = pick(data)
            rows.append({"kind": kind, "mission": data.get("mission") or os.path.basename(path)[:-5], "path": path,
                         "sha": sha, "behind": commits_behind(sha), "data": data})
    return rows


def stale(rows: list[dict], max_behind: int) -> list[dict]:
    """Unknown shas count as stale: a baseline pinned to a commit this repo cannot see cannot be reasoned about."""
    return [r for r in rows if r["behind"] is None or r["behind"] > max_behind]


GATE_DROP_WITH_VALUE = ("--install", "--out", "--save-dir", "--mission")


def gate_form(kind: str, mission: str) -> list[str]:
    """The merge gate's own flags for this row (scripts/merge_gate.plan): headless-both/ticks/sim-speed/single for determinism,
    mask/first-save-only/headless for saveload. Taken from the plan, never restated, so a re-pin cannot record in another form.
    The command word, mission, --install, --out and --save-dir are the caller's."""
    for extra in (os.path.join(ROOT, "tools"), os.path.join(ROOT, "scripts")):
        if extra not in sys.path:
            sys.path.insert(0, extra)
    import merge_gate
    name = ("determinism-" if kind == "determinism" else "saveload-") + mission
    for step, cmd, _env in merge_gate.plan(1, "PROOF"):
        if step == name:
            args = list(cmd[4:] if kind == "determinism" else cmd[3:])  # drop py, script, check, mission (saveload: py, script, check)
            flags, i = [], 0
            while i < len(args):
                if args[i] in GATE_DROP_WITH_VALUE:
                    i += 2
                    continue
                flags.append(args[i])
                i += 1
            return flags
    raise SystemExit(f"repin_stale: the merge gate has no row {name}; cannot record in the gate's form")


def scratch_root(explicit: str | None = None) -> str:
    """Parent of the re-pin run dirs: --out-root, else a fresh dir under the slot scratch ($MC2_LANE_SCRATCH), else a fresh tempdir.
    Never a fixed shared path."""
    if explicit:
        return explicit
    lane = os.environ.get("MC2_LANE_SCRATCH")
    if lane:
        os.makedirs(lane, exist_ok=True)
        return tempfile.mkdtemp(prefix="repin_", dir=lane)
    return tempfile.mkdtemp(prefix="repin_")


def fresh_out_dir(path: str) -> str:
    """A run dir must not hold an earlier run (the stale log would be re-pinned): refuse loudly, rc 2."""
    if os.path.exists(path) and (not os.path.isdir(path) or os.listdir(path)):
        raise SystemExit(f"repin_stale: out dir {path} already exists and is not empty; pass another --out-root (rc 2)")
    return path


def run_dir(tmp: str, row: dict) -> str:
    """One run dir per (kind, mission): a mission re-pinned for both kinds must not share one."""
    return os.path.join(tmp, f"repin_{row['kind']}_{row['mission']}")


def repin_command(row: dict, install: str, det_duration: int, tmp: str) -> list[list[str]]:
    py = [sys.executable, "-B"]
    m = row["mission"]
    if row["kind"] == "saveload":
        out = run_dir(tmp, row)
        return [py + [os.path.join(ROOT, "tools", "saveload_roundtrip.py"), "baseline", "--mission", m, "--install", install,
                      "--out", out, "--save-dir", os.path.join(out, "savegame")] + gate_form("saveload", m)]
    out = run_dir(tmp, row)
    sd = os.path.join(ROOT, "tools", "sim_determinism.py")
    env = [x for k, v in (row["data"].get("env") or {}).items() for x in ("--env", f"{k}={v}")]
    form = [f for f in gate_form("determinism", m) if f != "--single"]  # --single is check-only: a re-pin records from a pair
    if ("--headless-both" in form or "--headless" in form) and "--ticks" not in form:
        frames = row["data"].get("frames")
        if type(frames) is not int or frames <= 0:
            raise SystemExit(f"repin_stale: {m} needs a positive recorded frame count for --ticks")
        form += ["--ticks", str(frames)]  # run does not infer ticks from the baseline, unlike check
    return [py + [sd, "run", m, "--duration", str(det_duration), "--install", install, "--out", out] + form + env,
            py + [sd, "write-baseline", "@LOG@", "--frames", str(row["data"].get("frames", 0)), "--mission", m, "--install", install] + env]


def verified_install(install: str) -> str:
    import sim_determinism as sd
    from exe_fingerprint import extract, sha_agrees
    install = sd.resolve_install(install)
    if not Path(install).is_dir() or not Path(GATE_INSTALL).is_dir():
        raise ValueError("re-pin and gate installs must exist")
    fp = extract(Path(install) / "mc2.exe")
    if not fp.get("present") or fp.get("dirty") or not sha_agrees(fp.get("sha"), git("rev-parse", "HEAD")):
        raise ValueError("install exe must match clean HEAD")
    manifest = sd.load_overlay_manifest(os.path.join(ROOT, "tests/smoke/sim_determinism/data_overlay.json"))
    actual, gate = (sd.data_fingerprint(path, manifest) for path in (install, GATE_INSTALL))
    if actual.get("problems") or gate.get("problems") or actual["digest"] != gate["digest"]:
        raise ValueError("install data fingerprint must match the gate install")
    return install


def gate_check(row: dict, install: str, tmp: str, phase: str) -> int:
    import merge_gate
    name = row["kind"] + "-" + row["mission"]
    steps = [s for s in merge_gate.plan(1, os.path.join(tmp, phase)) if s[0] == name]
    if not steps:
        raise ValueError(f"the merge gate has no row {name}")
    _, cmd, env = merge_gate.install_plan(steps, Path(install))[0]
    try:
        return subprocess.call(cmd, cwd=ROOT, env=dict(os.environ, **env), timeout=600, **_cc_kw())  # background-launch: allow gate's baseline check harness
    except subprocess.TimeoutExpired:
        print(f"  {name}: gate check timed out after 600s")
        return 124


def repin(row: dict, install: str, det_duration: int, tmp: str) -> bool:
    fresh_out_dir(run_dir(tmp, row))
    try:
        install = verified_install(install)
    except (OSError, ValueError) as exc:
        print(f"  refusing re-pin: {exc}")
        return False
    if gate_check(row, install, tmp, "before") == 0:
        print("  stale by distance, still valid")
        return True
    path = Path(row["path"])
    original = path.read_bytes()
    accepted = False
    try:
        for cmd in repin_command(row, install, det_duration, tmp):
            if "@LOG@" in cmd:
                logs = glob.glob(os.path.join(run_dir(tmp, row), "**", row["mission"] + ".log"), recursive=True)
                if not logs:
                    print(f"  no run log for {row['mission']}; not re-pinned")
                    return False
                cmd = [logs[0] if c == "@LOG@" else c for c in cmd]
            print("  " + " ".join(cmd[2:]))
            if subprocess.call(cmd, cwd=ROOT, **_cc_kw()) != 0:  # background-launch: allow runs the repo baseline tools (saveload_roundtrip/run_smoke) printed above
                return False
        keep_unknown_keys(row)
        accepted = gate_check(row, install, tmp, "after") == 0
        return accepted
    finally:
        if not accepted:
            temporary = None
            try:
                with tempfile.NamedTemporaryFile(dir=path.parent, prefix=path.name + ".", delete=False) as fh:
                    temporary = Path(fh.name)
                    fh.write(original)
                os.replace(temporary, path)
            finally:
                if temporary is not None:
                    temporary.unlink(missing_ok=True)
            print("  restored original baseline after failed re-pin")


def keep_unknown_keys(row: dict) -> None:
    """A re-pin rewrites the file from scratch; restore top-level keys the old file had (e.g. schema_migration) that the new one lacks."""
    try:
        with open(row["path"], encoding="utf-8") as fh:
            new = json.load(fh)
    except (OSError, ValueError):
        return
    lost = {k: v for k, v in (row.get("data") or {}).items() if k not in new}
    if isinstance(new, dict) and lost:
        new.update(lost)
        with open(row["path"], "w", encoding="utf-8") as fh:
            json.dump(new, fh, indent=2)
            fh.write("\n")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--max-behind", type=int, default=50, help="stale when the recorded exe is more than N commits behind HEAD (default 50)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--repin", action="store_true", help="re-record the stale baselines now (needs --install: an install deployed from HEAD)")
    mode.add_argument("--check-valid", action="store_true", help="check every stale row with the gate harness without rewriting baselines (needs --install)")
    ap.add_argument("--only", help="comma-separated missions to restrict the listing / re-pin to")
    ap.add_argument("--declared", metavar="REV_RANGE", help="limit --only to the missions Repin-Sim lines in REV_RANGE commit messages declare; an undeclared --only mission, or a range declaring none, is refused")
    ap.add_argument("--install", help="install name or dir for --repin / --check-valid")
    ap.add_argument("--det-duration", type=int, default=30, help="seconds per determinism re-pin run (default 30)")
    ap.add_argument("--out-root", help="parent of the re-pin run dirs (default: a fresh dir under $MC2_LANE_SCRATCH, else a tempdir)")
    args = ap.parse_args(argv)
    if args.declared:
        import _git_util
        try:
            declared = _git_util.declared_repins(ROOT, args.declared)
        except _git_util.RepinDeclarationError as e:
            print(f"repin_stale: REFUSED: {e}")
            return 2
        if not declared:   # never "succeed" by selecting zero rows (a2490b18a9: an unparsed declaration re-pinned nothing)
            print(f"repin_stale: REFUSED: no Repin-Sim declaration found in {args.declared}; nothing would be re-pinned. "
                  "Declare with a line 'Repin-Sim: <mission>[,<mission>] -- <why>' in a commit message of that range")
            return 2
        asked = {m.strip() for m in args.only.split(",")} if args.only else declared
        if asked - declared:
            print(f"repin_stale: REFUSED: not declared by a Repin-Sim trailer in {args.declared}: {', '.join(sorted(asked - declared))}")
            return 2
        args.only = ",".join(sorted(asked))
    rows = scan()
    if args.only:
        keep = {s.strip() for s in args.only.split(",")}
        rows = [r for r in rows if r["mission"] in keep]
    invalid = [r for r in rows if r.get("invalid")]
    rows = [r for r in rows if not r.get("invalid")]
    for r in invalid:
        print(f"INVALID {r['kind']:11} {r['mission']:8} {r['path']}: {r['invalid']}")
    bad = stale(rows, args.max_behind)
    for r in rows:
        mark = "STALE" if r in bad else "ok"
        behind = "unknown sha" if r["behind"] is None else f"{r['behind']} commits behind"
        print(f"{mark:5} {r['kind']:11} {r['mission']:8} {r['sha'] or '-':14} {behind}")
    print(f"repin_stale: {len(bad)} stale of {len(rows)} (limit {args.max_behind})")
    if invalid:
        print(f"repin_stale: FAILED {len(invalid)} unreadable or malformed baseline(s); nothing was re-pinned or checked")
        return 1
    if not ((args.repin or args.check_valid) and bad):
        return 1 if bad else 0
    if not args.install:
        print("repin_stale: --repin / --check-valid needs --install")
        return 2
    root = scratch_root(args.out_root)
    if args.repin:   # the gate checks <kind dir>/<mission>.json; another file naming the mission (mc2_10-stock.json) is a reference, not a pin
        for r in [r for r in bad if Path(r["path"]).stem != r["mission"]]:
            print(f"skip {r['kind']} {Path(r['path']).name}: not a gate pin (the gate checks {r['mission']}.json)")
            bad.remove(r)
    if args.check_valid:
        import sim_determinism as sd
        install = sd.resolve_install(args.install)
        failed = []
        for row in bad:
            rc = gate_check(row, install, root, "valid")
            print(f"{'INVALID' if rc else 'VALID'} {row['kind']}:{row['mission']} (gate rc={rc})")
            if rc:
                failed.append(row)
        return 1 if failed else 0
    from smoke_lib.host_lease import HostLeaseBusy
    failed, busy = [], []
    for r in bad:
        print(f"re-pin {r['kind']} {r['mission']}")
        try:
            with merge_batch():
                ok = repin(r, args.install, args.det_duration, root)
        except HostLeaseBusy as exc:
            print(f"  no host lease for the re-pin: {exc}")
            ok = False
            busy.append(r)
        if not ok:
            failed.append(r)
    print("repin_stale: " + ("FAILED " + ", ".join(f"{r['kind']}:{r['mission']}" for r in failed) if failed else "re-pinned all"))
    return (LEASE_RC if len(busy) == len(failed) else 1) if failed else 0


if __name__ == "__main__":
    sys.exit(main())
