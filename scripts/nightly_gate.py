"""Schedule the published nifty's nightly/weekly gate: on the farm laptop, or on the PC when the laptop does not answer.

    py -3 scripts/nightly_gate.py [--dry-run] [--weekly]

The PC invokes tools/laptop_gate.py nightly (Sundays: --weekly): the laptop runs the tier and the PC provisions/pulls, or
(tools/laptop_gate.py pc_nightly) the same rows run in this script's detached nifty worktree (ROOT), every game row under the host lease.
Results: E:/mc2-live/proofs/merge-gate/nightly-<date>/gate-verdict.json.
Planning/receipt helpers remain available to the laptop and existing receipt readers.
"""
import argparse
import datetime
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN_ROOT = os.path.dirname(HERE)   # the repo this script lives in (mc2-main); only used for refs, never built or gated
NIGHTLY_ROOT = os.environ.get("MC2_NIGHTLY_ROOT", "A:/Games/mc2-nightly")   # merge_gate.NIGHTLY_ROOT reads the same variable
ROOT = NIGHTLY_ROOT   # where merge_gate.py / gate_wait.py / the build run
sys.path.insert(0, HERE)
import console_child  # noqa: E402  (BELOW_NORMAL + CREATE_NO_WINDOW for every child)
import integration_ref  # noqa: E402  (the one place that names the integration ref: origin/main)

from smoke_lib.paths import INSTALL_ROOT, PROOF_ROOT, SCRATCH_ROOT

PROOF_ROOT = (PROOF_ROOT + '/merge-gate')
# The ref the nightly tests. It WAS the pin "claude/play-1113" (= 12eec0e499, Dec 3): the 12-13 07:05 PC fallback checked that out
# while the tool tree ran from origin/main, so merge_gate.py rejected the stage list. Now the integration ref (origin/main).
NIFTY = integration_ref.name()
TMP_DIR = SCRATCH_ROOT
LEASE_WAIT_S = 10 * 60
CPU_ROWS = ("deploy", "contracts", "harnesses")   # no game launch: these still run when the host lease stays held


def child_env():
    """Scheduled tasks do not inherit Git Bash's coreutils PATH."""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("MC2_")}
    env.update(TMP=TMP_DIR, TEMP=TMP_DIR, TMPDIR=TMP_DIR)
    env["PATH"] = os.path.dirname(sys.executable) + os.pathsep + env.get("PATH", "")   # python/python3 for check-contracts.sh rows
    if os.name == "nt":
        usr_bin = os.path.join(os.environ.get("ProgramFiles", "C:/Program Files"), "Git", "usr", "bin")
        env["PATH"] = usr_bin + os.pathsep + env.get("PATH", "")
    return env


def git(*a, cwd=None):
    """git in `cwd` (default: the main repo, whose refs are the same ones the nightly worktree sees)."""
    return console_child.run_console(subprocess.run, ["git", "-C", cwd or MAIN_ROOT, *a], capture_output=True, text=True, env=child_env()).stdout.strip()


def refusal():
    """The nightly worktree is the only tree that can block the night: tracked changes there. mc2-main's branch and state are irrelevant."""
    if os.path.isdir(ROOT) and git("status", "--porcelain", "--untracked-files=no", cwd=ROOT):
        return f"{ROOT} (the nightly worktree) is dirty"
    return None


def run_child(cmd, label):
    """One BELOW_NORMAL child in the nightly worktree; its rc (a failure is printed)."""
    env = child_env()
    os.makedirs(TMP_DIR, exist_ok=True)
    rc = console_child.run_console(subprocess.run, cmd, cwd=ROOT, env=env).returncode
    if rc:
        print(f"[nightly_gate] {label} failed rc={rc}")
    return rc


def prepare_worktree():
    """Create (once), move to nifty, configure (first use) and build (keeps the tree warm). -> reason string on failure, else None."""
    py = [sys.executable]
    target = git("rev-parse", "--verify", "--quiet", NIFTY + "^{commit}", cwd=ROOT if os.path.isdir(ROOT) else None)   # worktrees share refs
    if not target:
        return f"{NIFTY} does not resolve to a commit in {MAIN_ROOT}"
    if not os.path.isdir(ROOT):
        out = console_child.run_console(subprocess.run, ["git", "-C", MAIN_ROOT, "worktree", "add", "--detach", ROOT, NIFTY], capture_output=True, text=True, env=child_env())
        if out.returncode:
            return f"git worktree add {ROOT} failed: {out.stderr.strip()}"
    else:
        if run_child(["git", "reset", "--hard", "HEAD"], "git reset nightly checkout"):
            return f"git reset failed in {ROOT}"
        if run_child(["git", "checkout", "--detach", "--force", NIFTY], "git checkout --detach"):
            return f"git checkout --detach {NIFTY} failed in {ROOT}"
    head = git("rev-parse", "HEAD", cwd=ROOT)
    print(f"[nightly_gate] testing {NIFTY} = {target[:10]}; {ROOT} HEAD = {head[:10]}", flush=True)
    if head != target:
        return f"{ROOT} is at {head[:10]} but the nightly was asked to test {NIFTY} = {target[:10]}"
    if git("status", "--porcelain", "--untracked-files=all", cwd=ROOT):
        return f"{ROOT} is not clean after nightly reset (untracked inputs must be removed by the owner)"
    if run_child(py + ["scripts/provision_deps.py"], "provision_deps"):
        return "provision_deps failed"
    if not os.path.isfile(os.path.join(ROOT, "build64-ninja", "build.ninja")) and run_child(py + ["scripts/configure_ninja.py"], "configure_ninja"):
        return "configure_ninja failed"
    if run_child(py + ["scripts/ninja_build.py"], "ninja_build"):   # the gate never builds; deploy refuses a stale exe
        return "ninja_build failed"
    return None


def wait_for_lease(timeout_s=LEASE_WAIT_S, acquire=None, release=None):
    """True when the host lease could be taken (so it is free now) within timeout_s; host_lease.acquire does the waiting.
    The probe lease is released at once: the gate's own rows take it themselves."""
    from smoke_lib import host_lease
    acquire, release = acquire or host_lease.acquire, release or host_lease.release
    print(f"[nightly_gate] checking the host lease (waits up to {timeout_s / 60:.0f} min if held)", flush=True)
    try:
        acquire("nightly-gate-probe", timeout_s=timeout_s)
    except host_lease.HostLeaseBusy as exc:
        print(f"[nightly_gate] host lease still held after {timeout_s / 60:.0f} min: {exc}")
        return False
    release()
    return True


def cpu_only(names):
    """(the rows that need no game, the game rows that are NOT RUN without the lease)."""
    return [n for n in names if n in CPU_ROWS], [n for n in names if n not in CPU_ROWS]


def current_window():
    """The newest merge window number named in nifty's recent subjects ('merge ... w128', 'merge fix W137:', 'W138a'), or None."""
    import re
    nums = [int(m) for m in re.findall(r"\bw(\d{2,4})[a-z]?\b", git("log", "-40", "--format=%s", NIFTY), re.IGNORECASE)]
    return max(nums) if nums else None


def nightly_base():
    """merge_gate's --base: the previous published window (second-newest nifty-green-<W>-<sha> tag on HEAD's history).

    merge_gate refuses without a comparison base unless build64-ninja/merge-window.json names HEAD (it names the last
    stage window, so it never does for the published nifty). The previous window's tip makes the diff span the whole
    newest window, so its runtime rows are not skipped as unaffected. None when fewer than two tags are reachable."""
    import re
    tags = {}
    for name in git("tag", "-l", "nifty-green-*", "--merged", NIFTY).split():
        m = re.fullmatch(r"nifty-green-(\d+)([a-z]?)-[0-9a-f]+", name)   # 138b, 138c are windows too: order (number, suffix)
        if m:
            tags[(int(m[1]), m[2])] = name
    if len(tags) < 2:
        return None
    return git("rev-parse", "--verify", "--quiet", tags[sorted(tags)[-2]] + "^{commit}") or None


RECEIPT_MAX_AGE_H = 8 * 24


def receipt_key(weekly, stage):
    """Hash of everything one stage's result depends on: the published tree, the mode and the stage."""
    import hashlib
    blob = "\n".join([git("rev-parse", NIFTY + "^{tree}"), "weekly" if weekly else "nightly", stage])
    return hashlib.sha256(blob.encode()).hexdigest()


def _load(path):
    import json
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def passed_stages(verdict, required):
    """The required stages that executed green in this verdict. A scheduled run passes --stages, so its overall verdict is PARTIAL by
    design; per-stage status is the only honest signal. A verdict with failed rows issues nothing."""
    import merge_gate
    if not verdict or verdict.get("failed"):
        return []
    ex = verdict.get("executed") or {}
    return [n for n in required if merge_gate.stage_passed(str((ex.get(n) or {}).get("status", "")))]


def find_stage_receipts(proof_root, weekly, required, now=None):
    """stage -> newest recent nightly dir holding a receipt for that stage's key whose own verdict shows the stage green."""
    import glob
    import time
    now = time.time() if now is None else now
    found = {}
    for d in sorted(glob.glob(os.path.join(proof_root, "nightly-*")), reverse=True):
        r = _load(os.path.join(d, "receipt.json"))
        v = _load(os.path.join(d, "gate-verdict.json"))
        if not r or not v or (now - float(r.get("written") or 0)) / 3600 > RECEIPT_MAX_AGE_H:
            continue
        ok = passed_stages(v, required)
        for n in required:
            if n not in found and n in ok and (r.get("stages") or {}).get(n) == receipt_key(weekly, n):
                found[n] = d
    return found


def write_receipts(proof, weekly, required):
    """One receipt per stage, issued on that stage's own PASS (not on the overall verdict, which is PARTIAL for a --stages run)."""
    import json
    import time
    ok = passed_stages(_load(os.path.join(proof, "gate-verdict.json")), required)
    if ok:
        with open(os.path.join(proof, "receipt.json"), "w", encoding="utf-8") as f:
            json.dump({"written": time.time(), "stages": {n: receipt_key(weekly, n) for n in ok}}, f, indent=1)
    return ok


def reuse_receipts(found, proof, weekly, required, now=None):
    """Every required stage already has a same-tree receipt: carry them into a fresh verdict with honest REUSED statuses."""
    import json
    import time
    now = time.time() if now is None else now
    first = _load(os.path.join(found[required[0]], "gate-verdict.json"))
    executed = {n: dict((_load(os.path.join(found[n], "gate-verdict.json")).get("executed") or {})[n],
                        status=f"REUSED: {found[n]}") for n in required}
    v = dict(first, written=now, executed=executed, failed=[], reused_from=sorted(set(found.values())))
    receipt = {"written": now, "stages": {n: receipt_key(weekly, n) for n in required}, "reused_from": v["reused_from"]}
    for name, body in (("gate-verdict.json", v), ("receipt.json", receipt)):
        with open(os.path.join(proof, name), "w", encoding="utf-8") as f:
            json.dump(body, f, indent=1)


def stage_names(weekly):
    """deploy plus every tier-1 (nightly) or tier-1/2 (weekly) stage. Nightly carries the slim, non-blocking mods-slim check;
    weekly carries the full mods battery instead."""
    import merge_gate
    tier = 2 if weekly else 1
    return [n for n, _c, _e in merge_gate.plan(1)
            if merge_gate.tier_includes(n, tier)]


def missing_stages(names, root=None):
    """The stages in `names` that the merge_gate.py in `root` (the tree under test; default ROOT) does not know, or None when that tree's
    stage list could not be read. The tool tree builds `names` from its own merge_gate; a tested tree from another commit can lack some
    ("unknown stages: determinism-mc2_10-stock", 12-13 07:05): that is a hard error, not a run with 0 rows."""
    import json
    code = ("import json, sys; sys.path.insert(0, 'scripts'); import merge_gate; "
            "print(json.dumps([s[0] for s in merge_gate.plan(1)]))")
    r = console_child.run_console(subprocess.run, [sys.executable, "-c", code], cwd=root or ROOT, capture_output=True, text=True,
                                  env=child_env())
    try:
        available = set(json.loads(r.stdout.strip().splitlines()[-1]))
    except (IndexError, ValueError):
        return None
    return [n for n in names if n not in available]


def stage_mismatch_reason(names, root=None):
    """None when every stage in `names` exists in the tested tree; else a one-line reason naming the stages and the tree."""
    missing = missing_stages(names, root)
    root = root or ROOT
    if missing is None:
        return f"could not read the stage list of {root}/scripts/merge_gate.py"
    if missing:
        return (f"stage list mismatch: {root} (HEAD {git('rev-parse', '--short', 'HEAD', cwd=root)}) has no stage(s) {', '.join(missing)}; "
                f"the stage names came from {MAIN_ROOT}. Nothing was run.")
    return None


def required_stages(names):
    """The stages a receipt (and promotion) needs green: non-blocking rows report but never gate."""
    import merge_gate
    return [n for n in names if n not in merge_gate.NON_BLOCKING_STAGES]


def make_plan(weekly, today, names=None):
    """-> (plan, None) or (None, reason). plan = names, base, window, proof, cmd. Reads refs only (mc2-main's branch and state are irrelevant)."""
    window = current_window()
    names = list(stage_names(weekly) if names is None else names)
    base = nightly_base()
    if base is None:
        return None, f"no previous nifty-green-<W> tag on {NIFTY}'s history (merge_gate needs --base)"
    proof = f"{PROOF_ROOT}/nightly-{today.isoformat()}"
    return dict(names=names, base=base, window=window, proof=proof, cmd=gate_cmd(weekly, names, base, window, proof)), None


def gate_cmd(weekly, names, base, window, proof):
    py = [sys.executable]
    return py + [f"{ROOT}/scripts/gate_wait.py", "--timeout", "7200", "--log", f"{proof}/gate_wait.log", "--"] + py + [
        f"{ROOT}/scripts/merge_gate.py", "--weekly" if weekly else "--nightly", "--proofs-dir", proof, "--isolated-verdict",
        "--base", base, "--keep-going", "--install", INSTALL_ROOT + "/merge-gate",
        *(["--window", str(window)] if window else []), "--stages"] + names


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--weekly", action="store_true", help="default: only on Sundays")
    ap.add_argument("--force", action="store_true", help="compatibility option; laptop runs always execute")
    args = ap.parse_args(argv)
    today = datetime.date.today()
    weekly = args.weekly or today.weekday() == 6
    cmd = [sys.executable, os.path.join(MAIN_ROOT, "tools", "laptop_gate.py"), "nightly"]
    if weekly:
        cmd += ["--", "--weekly"]
    print("[nightly_gate] " + " ".join(cmd))
    if args.dry_run:
        return 0
    env = child_env()
    os.makedirs(TMP_DIR, exist_ok=True)
    return subprocess.run(cmd, cwd=MAIN_ROOT, env=env, **console_child.child_kwargs()).returncode


if __name__ == "__main__":
    sys.exit(main())
