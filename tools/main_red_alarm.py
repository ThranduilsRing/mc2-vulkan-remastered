#!/usr/bin/env python3
"""main_red_alarm - after a push to main: prove the pushed tree is the tree that was gated, and flag main red or unverified.

WHY (retrospective-week L03/L12): reds reached main because nothing checked main after the push, and a merge diff once differed from the
diff the gate tested. Three checks, one record file (A:/Games/mc2-ops/state/main-verify.json, env MC2_MAIN_VERIFY_FILE):

  guard  --gated <sha> [--ref origin/main] [--remote]   the ref's tree must equal the gated tip's tree (the diff merged IS the diff gated);
                                                          --remote also needs `git ls-remote origin main` to equal the ref (the push landed)
  verify [-- <cmd> <args>...]                  run the gate on main's tip and record PASS/FAIL for that sha. DEFAULT = box build + unit + smoke-lite
                                                          (`py -3 tools/box_run.py --gpu auto -- build unit smoke-lite`) in a detached worktree of the tip.
                                                          Box retired (BOX file retired=1): box_run runs those rows on this PC, so the default gate's tip
                                                          goes into a claimed make_wt pool root (the compile cache refuses a build anywhere else)
  accept --verdict <gate-verdict.json>                   the merge's own gate receipt (scripts/merge_gate.py verdict: PASS, complete, head = the gated tip) counts as
                                                          main's verification when guard proves origin/main's tree equals that head's tree and the push landed
                                                          (owner 12-14: no separate re-verify of a tree the gate already ran on); records PASS, clears the block
  push   --verdict <gate-verdict.json> [--tooling-only]  the ONLY sanctioned push: refuses unless the verdict is a complete PASS whose head TREE equals the
                                                          tree about to be pushed (HEAD), or HEAD is that tree replayed over tooling-only origin/main commits
                                                          (replayed_over_tooling: every differing path light and byte-equal to origin/main's; accept takes the
                                                          same). After a bisect or a dropped item the surviving stack needs its own PASS;
                                                          --tooling-only waives the verdict when every changed path vs origin/main is tools/scripts/docs/.claude
                                                          AND the merge's contracts row (pc_run lint + contracts + changed pytest files; contracts_row) is
                                                          green on HEAD first (brief 192): red = refused with the failing ids, infra = refused NO_VERDICT,
                                                          PASS = pushed and recorded. `--known-red <id>...` lets a recovery push through ids red on origin/main too
  (verify, tooling-only fast path, owner 12-16: every tooling-only push made main UNVERIFIED and a ~20 min full verify stalled merges. A tip whose
   diff from the newest full PASS touches only tooling/docs paths (light_paths below) inherits green after a bounded quick check, and check never
   reports it UNVERIFIED while that check is pending; anything touching code/ mclib/ GameOS/ shaders/ CMake data or the gate's own build/run
   machinery gets the full verify.)
  check  [--max-age-min 30]                             tick/nightly: RED when the tip's record is FAIL, UNVERIFIED when the tip has no
                                                          record and is older than --max-age-min OR when `git fetch` failed (the tip could not be
                                                          refreshed, so nothing about it is known); exit 0 = ok or still pending, 1 = flagged

Exit codes: 0 ok, 1 flagged, 2 usage/git error. Never pushes, merges or edits a branch.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
import console_child  # noqa: E402

RECORD = os.environ.get("MC2_MAIN_VERIFY_FILE", "A:/Games/mc2-ops/state/main-verify.json")
#: Rows of the default verify: a clang build, the unit tier and the smoke-lite game run, all on the box (never the PC).
VERIFY_ROWS = ["build", "unit", "smoke-lite"]
#: box_run's exit code for BOX_INFRA (lane admission refused, host down...): the gate never ran on the tree, so there is no verdict about main.
INFRA_RC = 77
#: Every gate exit that says "the gate never judged the tree": 77 BOX_INFRA, 76 LOCK_TIMEOUT (a GPU lock wait ran out), 3 pc_run's deploy failure (the
#: retired-box path returns pc_run's codes directly; a compile failure is 1 there, so a genuinely red tree stays FAIL).
INFRA_RCS = (INFRA_RC, 76, 3)
#: `verify` exit when another verify of the same sha is already running (single-flight): nothing was judged by THIS call.
RC_VERIFY_RUNNING = 78


def default_gate() -> list[str]:
    return [sys.executable, "tools/box_run.py", "--gpu", "auto", "--", *VERIFY_ROWS]


def fetch(root: str) -> tuple[bool, str]:
    """(ok, message): a failed fetch means origin/main may be stale, so the caller must not call it verified or ok."""
    rc, out = git(root, "fetch", "--quiet", "origin", "main", timeout=300)
    return rc == 0, "" if rc == 0 else (out or f"git fetch exited {rc}")


def run_gate(cmd: list[str], cwd: str) -> int:
    return console_child.run_console(subprocess.run, cmd, cwd=cwd, stdin=subprocess.DEVNULL).returncode


def box_retired() -> bool:
    sys.path.insert(0, HERE)
    import box_run  # noqa: PLC0415
    return box_run.box_retired()


def gate_in_pool_root(tip: str, use: list[str]) -> int:
    """Run the gate with the tip checked out in a make_wt pool root: a cache-covered path with a warm build tree, unlike a mkdtemp worktree.
    INFRA_RC when no root could be claimed (the gate never ran, so no verdict about main)."""
    sys.path.insert(0, HERE)
    import make_wt  # noqa: PLC0415
    try:
        wt = make_wt.wait_claim(f"main-verify-{os.getpid()}", base=tip)
    except SystemExit as ex:
        print(f"main_red_alarm: no pool root for the verify: {ex}")
        return INFRA_RC
    try:
        return run_gate(use, wt)
    finally:
        try:
            make_wt.release(wt)
        except SystemExit as ex:   # a dirty root stays claimed for a human to look at; the gate's verdict stands
            print(f"main_red_alarm: pool root {wt} not released: {ex}")


def gate_in_tip_worktree(root: str, tip: str, cmd: list[str] | None) -> tuple[int, list[str]]:
    """Run the gate on a detached checkout of the tip (box_run bundles the worktree HEAD), then remove the checkout."""
    import tempfile  # noqa: PLC0415
    if cmd is None and box_retired():
        use = default_gate()
        return gate_in_pool_root(tip, use), use
    wt = tempfile.mkdtemp(prefix=f"main-verify-{tip[:8]}-", dir=os.environ.get("MC2_VERIFY_TMP"))
    os.rmdir(wt)
    rc, out = git(root, "worktree", "add", "--detach", wt, tip, timeout=300)
    if rc:
        raise RuntimeError(f"git worktree add failed: {out}")
    try:
        use = cmd or default_gate()
        return run_gate(use, wt), use
    finally:
        git(root, "worktree", "remove", "--force", wt, timeout=300)


def git(root: str, *args: str, timeout: int = 120, env: dict | None = None) -> tuple[int, str]:
    r = console_child.run_console(subprocess.run, ["git", "-C", root, *args], capture_output=True, text=True,
                                  stdin=subprocess.DEVNULL, timeout=timeout, env=env)
    return r.returncode, r.stdout.strip()


def rev(root: str, ref: str) -> str | None:
    rc, out = git(root, "rev-parse", "--verify", "-q", ref + "^{commit}")
    return out if rc == 0 else None


def tree_diff(root: str, gated: str, ref: str) -> list[str]:
    """Files whose content differs between the gated tip and the ref (empty = identical trees)."""
    rc, out = git(root, "diff", "--name-only", gated, ref)
    if rc:
        raise RuntimeError(f"git diff {gated} {ref} failed")
    return [p for p in out.splitlines() if p]


def undeclared_repins(root: str, since: str, ref: str) -> list[str]:
    """Problem lines for non-merge commits in since..ref that change sim/save pin files without their own Repin-Sim trailer covering them."""
    sys.path.insert(0, HERE)
    import _git_util
    rc, out = git(root, "rev-list", "--no-merges", f"{since}..{ref}")
    problems = []
    for sha in (out.split() if rc == 0 else []):
        rc, files = git(root, "diff-tree", "--root", "--no-commit-id", "--name-only", "-r", sha)
        touched = _git_util.pin_missions(files.splitlines()) if rc == 0 else set()
        if not touched:
            continue
        rc, body = git(root, "log", "-1", "--format=%B", sha)   # Repin-Sim lines anywhere, not only the trailer block (a2490b18a9)
        try:
            declared = _git_util.parse_repin_message(body if rc == 0 else "", f"commit {sha[:9]}")
        except _git_util.RepinDeclarationError as e:
            problems.append(f"malformed sim re-pin declaration: {e}")
            continue
        missing = touched - declared
        if missing:
            problems.append(f"undeclared sim re-pin in {sha[:9]}: {', '.join(sorted(missing))}")
    return problems


def default_since(root: str, ref: str, record_file: str = RECORD) -> str | None:
    """Newest PASS sha in the verify record that is an ancestor of ref (None when there is none)."""
    best = sorted(((rec.get("when", 0), sha) for sha, rec in load(record_file).items() if rec.get("status") == "PASS"), reverse=True)
    for _, sha in best:
        if git(root, "merge-base", "--is-ancestor", sha, ref)[0] == 0:
            return sha
    return None


def guard(root: str, gated: str, ref: str, remote: bool = False, since: str | None = None) -> list[str]:
    """Problems found (empty = the pushed main is exactly what was gated)."""
    problems = []
    gsha, rsha = rev(root, gated), rev(root, ref)
    if not gsha or not rsha:
        return [f"cannot resolve {'gated ' + gated if not gsha else ref}"]
    changed = tree_diff(root, gsha, rsha)
    if changed:
        shown = ", ".join(changed[:8]) + (f" (+{len(changed) - 8} more)" if len(changed) > 8 else "")
        problems.append(f"{ref} {rsha[:9]} differs from the gated {gsha[:9]} in {len(changed)} file(s): {shown}")
    if remote:
        rc, out = git(root, "ls-remote", "origin", "main", timeout=60)
        remote_sha = out.split()[0] if rc == 0 and out else None
        if remote_sha != rsha:
            problems.append(f"origin main is {str(remote_sha)[:9]} but {ref} is {rsha[:9]}: the push did not land or the ref is stale")
    if since:
        problems += undeclared_repins(root, since, rsha)
    return problems


def accept_verdict(root: str, verdict_file: str, ref: str = "origin/main") -> tuple[bool, str]:
    """(ok, message): record PASS for `ref`'s sha when the merge gate's own verdict covers exactly that tree. Never records anything else."""
    try:
        with open(verdict_file, encoding="utf-8") as f:
            v = json.load(f)
    except (OSError, ValueError) as ex:
        return False, f"cannot read gate verdict {verdict_file}: {ex}"
    head = str(v.get("head") or "")
    if v.get("verdict") != "PASS" or not v.get("complete") or not re.fullmatch(r"[0-9a-f]{40}", head):
        return False, f"gate verdict {verdict_file} is not a complete PASS with a head sha (verdict={v.get('verdict')}, complete={v.get('complete')})"
    problems = guard(root, head, ref, remote=True)
    if problems:   # merge_run replayed the gated stack over tooling-only commits that landed during its gate: same runtime tree
        replayed, why = replayed_over_tooling(root, head, ref, ref)
        if replayed and not guard(root, ref, ref, remote=True):
            return True, f"{head} {why}"
        return False, "gate receipt does not cover the pushed tree: " + "; ".join(problems)
    return True, head


#: Paths a stack may touch and still push without a merge_gate verdict (the same set the merge agent skips build/smoke/det for).
TOOLING_PREFIXES = ("tools/", "scripts/", "docs/", ".claude/")


def tree_of(root: str, ref: str) -> str | None:
    rc, out = git(root, "rev-parse", "--verify", "-q", ref + "^{tree}")
    return out if rc == 0 else None


def receipt_covers(root: str, verdict_file: str, ref: str = "HEAD") -> tuple[bool, str]:
    """(ok, message): the gate verdict is a complete PASS for exactly `ref`'s tree (machine-readable push receipt)."""
    try:
        with open(verdict_file, encoding="utf-8") as f:
            v = json.load(f)
    except (OSError, ValueError) as ex:
        return False, f"cannot read gate verdict {verdict_file}: {ex}"
    head = str(v.get("head") or "")
    if v.get("verdict") != "PASS" or not v.get("complete") or v.get("not_run") or v.get("failed") or not re.fullmatch(r"[0-9a-f]{40}", head):
        return False, f"gate verdict {verdict_file} is not a complete PASS (verdict={v.get('verdict')}, complete={v.get('complete')}, not_run={v.get('not_run')})"
    want, have = tree_of(root, ref), tree_of(root, head)
    if not want or not have:
        return False, f"cannot resolve the tree of {ref if not want else head}"
    if want != have:
        replayed, why = replayed_over_tooling(root, head, ref)
        if replayed:
            return True, f"{head} {why}"
        return False, (f"gate verdict head {head[:9]} tree {have[:9]} is not the tree to push ({ref} {want[:9]}): the surviving stack has no PASS of its own"
                       f" ({why})")
    return True, head


def replayed_over_tooling(root: str, gated: str, ref: str, main: str = "origin/main") -> tuple[bool, str]:
    """(ok, message): `ref` is the gated tree plus `main`'s own tooling-only files, nothing else. Every path where the two trees differ is light
    (light_paths: tools/ scripts/ docs/ .claude/ plans/ roadmap/ text files and *.md; never code, data, shaders, CMake, the game build or the gate's
    own build/run machinery) and holds exactly `main`'s blob (no merged or hand-edited content), and `main` is an ancestor of `ref`. merge_run
    replays a gated stack over tooling-only commits that landed on origin/main during its gate (12-17: tooling pushes killed two merges after their
    gates); the runtime tree pushed is then byte-identical to the one the verdict judged."""
    rc, out = git(root, "diff", "--no-renames", "--name-only", gated, ref)
    if rc:
        return False, f"git diff {gated[:9]} {ref} failed"
    changed = [p for p in out.splitlines() if p]
    light, bad = light_paths(changed)
    if not light:
        return False, "not a tooling-only replay: " + (", ".join(bad[:6]) if bad else "no tree difference")
    if git(root, "merge-base", "--is-ancestor", main, ref)[0] != 0:
        return False, f"{main} is not an ancestor of {ref}"

    def blobs(r):
        rc, out = git(root, "ls-tree", "-r", "--full-tree", r, "--", *changed)
        return {ln.split("\t", 1)[1]: ln.split("\t", 1)[0] for ln in out.splitlines() if "\t" in ln} if rc == 0 else None
    have, want = blobs(ref), blobs(main)
    if have is None or want is None:
        return False, f"git ls-tree {ref}/{main} failed"
    odd = sorted(p for p in changed if have.get(p) != want.get(p))
    if odd:
        return False, f"tooling path(s) in {ref} whose content is not {main}'s: {', '.join(odd[:6])}"
    return True, f"(replayed over {len(changed)} tooling-only path(s) from {main})"


def tooling_only(root: str, ref: str = "HEAD", base: str = "origin/main") -> tuple[bool, str]:
    rc, out = git(root, "diff", "--name-only", base, ref)
    if rc:
        return False, f"git diff {base} {ref} failed"
    other = [p for p in out.splitlines() if p and not p.startswith(TOOLING_PREFIXES)]
    return (not other), ("" if not other else "runtime paths changed: " + ", ".join(other[:6]))


#: Tooling-only fast path (owner 12-16). A tip whose diff from the last FULL pass touches only these paths inherits green after `quick_check`.
LIGHT_PREFIXES = ("tools/", "scripts/", "docs/", ".claude/", "plans/", "roadmap/")
LIGHT_EXT = (".py", ".md", ".txt", ".json", ".csv", ".yml", ".yaml", ".toml", ".sh", ".ps1", ".cfg", ".ini", ".allowlist", ".baseline")
#: Tooling paths that ARE the gate's build/run machinery or feed the game build / the gate's game rows: these still need a full verify.
HEAVY_RE = re.compile(
    r"^scripts/(merge_gate|pc_run|make_wt|host_lease|console_child|bootstrap_worktree_build|build_inputs|build_|deploy_|smoke|determinism|saveload)"
    r"|^tools/(box_run|pc_run|deploy_payload|box/|build_|detached_job|cook|content_pipeline|asset_cook|shader_reflect|mech_import|bt2018_|cooked_outputs)"
    r"|(^|/)CMakeLists\.txt$|\.cmake$|cooked_outputs")


def light_paths(paths: list[str]) -> tuple[bool, list[str]]:
    """(all_light, offending paths): every path is tooling/docs and none is gate/build machinery. Empty = not light (nothing to inherit)."""
    bad, seen = [], 0
    for raw in paths:
        f = raw.strip().replace("\\", "/")
        if not f:
            continue
        seen += 1
        ok = (f.endswith(".md") or (f.startswith(LIGHT_PREFIXES) and f.lower().endswith(LIGHT_EXT))) and not HEAVY_RE.search(f)
        if not ok:
            bad.append(f)
    return (not bad and seen > 0), bad


def full_pass_base(root: str, ref: str, record_file: str) -> str | None:
    """Newest PASS in the record that is an ancestor of ref and was NOT itself inherited (so the diff is cumulative from a really-verified tree)."""
    rows = sorted(((rec.get("when", 0), sha) for sha, rec in load(record_file).items()
                   if rec.get("status") == "PASS" and not str(rec.get("note", "")).startswith("inherited")), reverse=True)
    for _, sha in rows:
        if git(root, "merge-base", "--is-ancestor", sha, ref)[0] == 0:
            return sha
    return None


def tooling_only_since_pass(root: str, tip: str, record_file: str) -> tuple[str | None, list[str]]:
    """(base sha, changed paths) when tip's diff from the last full PASS is tooling-only; (None, offenders-or-[]) otherwise."""
    base = full_pass_base(root, tip, record_file)
    if not base or base == tip:
        return None, []
    rc, out = git(root, "diff", "--name-only", base, tip)
    if rc:
        return None, []
    files = [p for p in out.splitlines() if p.strip()]
    ok, bad = light_paths(files)
    return (base, files) if ok else (None, bad)


def quick_check(root: str, tip: str, files: list[str], base: str | None = None) -> tuple[int, str]:
    """Bounded check for a tooling-only tip: compile/json-parse of the changed files and a scripts pytest subset (the changed test files, else the
    alarm/queue tests), on a detached checkout of the tip. -> (rc, note); rc 0 = green.

    The checkout is proven whole (`git ls-files --deleted` empty) before the run and again after a failing run: a red result from a tree
    that lost tracked files (7817d171bd, 12-16: pytest collection died on a vanished cmake/) says nothing about the tip, so that attempt is
    retried once in a fresh checkout and a second broken tree raises (NO_VERDICT), never FAIL. A failing run on a whole tree is a real FAIL."""
    last = ""
    for _attempt in range(2):
        wt = _quick_checkout(root, tip)
        try:
            lost = _lost_files(wt)
            if lost:
                last = f"checkout of {tip[:9]} is missing {len(lost)} tracked file(s) (e.g. {lost[0]})"
                continue
            rc, note = _quick_run(wt, files, base)
            if rc != 0:
                lost = _lost_files(wt)
                if lost:
                    last = f"{note}, but the checkout lost {len(lost)} tracked file(s) during the run (e.g. {lost[0]}): not a verdict"
                    continue
            return rc, note
        finally:
            git(root, "worktree", "remove", "--force", wt, timeout=300)
    raise RuntimeError(f"quick check had no intact checkout in 2 attempts: {last}")


def _quick_checkout(root: str, tip: str) -> str:
    """Detached worktree of tip with the repo's hooks off (the post-checkout hook copies 222 MB of 3rdparty/ per worktree; tooling tests need none
    of it) and LFS smudge skipped (pointer files only)."""
    import shutil  # noqa: PLC0415
    import tempfile  # noqa: PLC0415
    from smoke_lib.paths import SCRATCH_ROOT  # noqa: PLC0415
    tmp = os.environ.get("MC2_VERIFY_TMP") or (SCRATCH_ROOT if os.path.isdir(SCRATCH_ROOT) else None)   # never C: (owner C: rule)
    wt = tempfile.mkdtemp(prefix=f"main-quick-{tip[:8]}-", dir=tmp)
    os.rmdir(wt)
    hooks = tempfile.mkdtemp(prefix="main-quick-nohooks-", dir=tmp)   # git-lfs writes its own hook stubs here: removed whole below
    env = dict(os.environ, GIT_LFS_SKIP_SMUDGE="1")
    try:
        rc, out = git(root, "-c", f"core.hooksPath={hooks}", "worktree", "add", "--detach", wt, tip, timeout=600, env=env)
    finally:
        shutil.rmtree(hooks, ignore_errors=True)
    if rc:
        git(root, "worktree", "remove", "--force", wt, timeout=300)
        raise RuntimeError(f"git worktree add failed: {out}")
    return wt


def _lost_files(wt: str) -> list[str]:
    """Tracked files missing from the checkout (empty = whole tree). An unreadable tree counts as broken."""
    rc, out = git(wt, "ls-files", "--deleted", timeout=300)
    if rc:
        return ["<git ls-files failed>"]
    return [p for p in out.splitlines() if p.strip()]


def _quick_run(wt: str, files: list[str], base: str | None = None) -> tuple[int, str]:
    """Lint the changed .py/.json files, run the callers contract, then the contracts row against `base` (a tree without tools/pc_run.py: pytest
    of the changed test files, else the alarm/queue tests) in wt."""
    for f in files:
        full = os.path.join(wt, f)
        if not os.path.isfile(full):
            continue   # deleted
        try:
            if f.endswith(".py"):
                with open(full, "rb") as fh:
                    compile(fh.read(), f, "exec")
            elif f.endswith(".json"):
                with open(full, encoding="utf-8") as fh:
                    json.load(fh)
        except (SyntaxError, ValueError) as ex:
            return 1, f"lint: {f}: {str(ex)[:120]}"
    # A new tracked script with no caller turns merge_gate's contracts row (script_callers) red for every later merge
    # (tools/ops/test_merge_run.py, 16:24 -> merge-1216-165143): the quick path runs that contract too (~20 s).
    if os.path.isfile(os.path.join(wt, "tools", "callers.py")):
        crc = run_gate([sys.executable, "tools/callers.py", "--check"], wt)
        if crc:
            return crc, f"quick check: tools/callers.py --check exit {crc} (a new script needs a caller or a tests/callers_allowlist.json entry)"
    if os.path.isfile(os.path.join(wt, "tools", "pc_run.py")):
        # brief 192: the merge's tooling-only row (lint + contracts + changed pytest files), full board since `base`: a changed script whose test
        # file did not change is tested too (5 windows on 12-17 found main's contracts row red after such pushes).
        rc, note, log = contracts_row(wt, base or "origin/main")
        if rc in ROW_INFRA_RCS:
            raise RuntimeError(f"contracts row could not judge the tree: {note} (log {log})")
        return rc, f"quick check: lint of {len(files)} file(s) + {note} (log {log})"
    tests = [f for f in files if TEST_FILE_RE.search(f) and os.path.isfile(os.path.join(wt, f))]   # a tree without pc_run (fixtures, very old tips)
    tests = tests or [t for t in ("scripts/tests/test_main_red_alarm.py", "scripts/tests/test_merge_queue.py") if os.path.isfile(os.path.join(wt, t))]
    trc = run_gate([sys.executable, "-m", "pytest", "-q", "-x", "-p", "no:cacheprovider", "--rootdir", wt, *tests], wt) if tests else 0
    return trc, f"quick check: lint of {len(files)} file(s) + pytest {len(tests)} file(s) exit {trc}"


# ------------------------------------------------------------------------------------------------ the contracts row (brief 192, 12-17)
#: merge_run gate_stack's tooling-only pytest selection: the changed files named test_*.py (one selection rule, not a second one).
TEST_FILE_RE = re.compile(r"(^|/)test_[^/]*\.py$")
#: Whole-tree ratchets a python change can break without touching them (12-17: 73310fc252 pak_pin.py and b33a4c4843 row_watchdog.py
#: landed hardcoded drive paths and unlisted spawns; the scoped board never selected these, main went red and the next merges failed on it).
#: A push that changes any .py file runs them in its pytest row.
RATCHET_TESTS = ("scripts/tests/test_new_drive_paths.py", "scripts/tests/test_check_background_launch.py")
CONTRACTS_ROW_TIMEOUT = 600
#: A diff on pc_run's full-board floor (the board's own machinery, the test runners, build files; or a refactor-sized diff) runs every per-merge row
#: and, for a runner change, every pytest module: 913 s wall on wt-193, 2083 s on slot06 (12-17). 600 s there was a certain 124 (NO_VERDICT).
CONTRACTS_FULL_ROW_TIMEOUT = 2700


def row_timeout(files: list[str]) -> int:
    """The contracts row's cap for this diff: CONTRACTS_ROW_TIMEOUT for a scoped board, CONTRACTS_FULL_ROW_TIMEOUT when pc_run runs the full one."""
    try:
        sys.path.insert(0, HERE)
        import pc_run  # noqa: PLC0415
        floor, most = pc_run.FULL_BOARD_PATHS, pc_run.MAX_SCOPED_FILES
    except Exception:   # noqa: BLE001  no pc_run: assume the long board rather than a false NO_VERDICT
        return CONTRACTS_FULL_ROW_TIMEOUT
    return CONTRACTS_FULL_ROW_TIMEOUT if len(files) > most or any(f.startswith(floor) for f in files) else CONTRACTS_ROW_TIMEOUT


#: A row exit that never judged the tree: box/pc_run infra 77, lock timeout 76, deploy 3, timeout 124, row did not run 125, launcher 127.
ROW_INFRA_RCS = (INFRA_RC, 76, 3, 124, 125, 127)
_INFRA_TEXT = re.compile(r"No module named '?(pytest|xdist|console_child|smoke_lib|pc_profile)\b|unrecognized arguments: -n|can't open file .*pc_run\.py")


def run_logged(argv: list[str], cwd: str, log: str, timeout: int, env: dict | None = None) -> int:
    """Run argv with stdout+stderr in `log`; 124 on timeout, 127 when it cannot start."""
    try:
        with open(log, "w", encoding="utf-8", errors="replace") as f:
            return console_child.run_console(subprocess.run, argv, cwd=cwd, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                                             timeout=timeout, env=env).returncode
    except subprocess.TimeoutExpired:
        return 124
    except OSError as ex:
        with open(log, "a", encoding="utf-8") as f:
            f.write(f"cannot start {argv[:3]}: {ex}\n")
        return 127


def _row_log_dir(wt: str, head: str) -> str:
    from smoke_lib.paths import SCRATCH_ROOT  # noqa: PLC0415
    root = os.environ.get("MC2_CONTRACTS_ROW_LOGS") or os.path.join(os.environ.get("MC2_VERIFY_TMP") or SCRATCH_ROOT, "contracts-row")
    d = os.path.join(root, f"{re.sub(r'[^A-Za-z0-9._-]', '_', os.path.basename(os.path.normpath(wt)))}-{head[:12]}-{time.strftime('%m%d-%H%M%S')}")
    os.makedirs(d, exist_ok=True)
    return d


def _node_ids(text: str) -> list[str]:
    """merge_run's own parser for failing pytest node ids (FAILED <id>, merge_gate's FAIL: lines)."""
    sys.path.insert(0, os.path.join(HERE, "ops"))
    try:
        from merge_run import failing_node_ids  # noqa: PLC0415
    except Exception:   # noqa: BLE001  merge_run unimportable: the plain pytest form still names the ids
        return list(dict.fromkeys(m[1] for m in re.finditer(r"FAILED ([\w./\\-]+\.py::\S+)", text)))
    return failing_node_ids(text)


def _row_text(log: str) -> str:
    """The row's own log plus every per-row log pc_run names (`[pc_run] row=<n> rc=.. log=<path>`)."""
    try:
        with open(log, encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError:
        return ""
    for m in re.finditer(r"\[pc_run\] row=\S+ rc=-?\d+ secs=\S+ log=(.+)", text):
        try:
            with open(m[1].strip(), encoding="utf-8", errors="replace") as f:
                text += "\n" + f.read()
        except OSError:
            pass
    return text


def contracts_row(wt: str, base: str, timeout: int | None = None) -> tuple[int, str, str]:
    """The offline row merge_run's gate_stack runs for a tooling-only stack, on wt's HEAD: `tools/pc_run.py -- lint`, `-- contracts` and
    `-- pytest:<changed test_*.py files since base>`, in parallel, each through pc_run (so a PASS receipt from the lane's PRE-GATE or the merge's
    own rows on the same tree is reused). `base` = origin/main for a push (contracts scoped exactly as merge_run's); any other base (a post-push
    check against the last full PASS) runs pc_run's full board with MC2_GATE_BASE = that base, so its rows and pytest modules are the ones the
    commits since the last full PASS reach (pc_run itself scopes only to origin/main; 12-17: before, every module ran against the parked branch).
    `timeout` defaults to row_timeout(the diff). -> (rc, note, summary log). rc 0 green, 1 red (the note names failing node ids), an ROW_INFRA_RCS
    value = no verdict."""
    from concurrent.futures import ThreadPoolExecutor  # noqa: PLC0415
    head = rev(wt, "HEAD") or "HEAD"
    base_sha = rev(wt, base) or base
    rc, out = git(wt, "diff", "--name-only", f"{base_sha}...HEAD")
    files = [p.strip().replace("\\", "/") for p in out.splitlines() if p.strip()] if rc == 0 else []
    timeout = timeout or row_timeout(files)
    tests = sorted({f for f in files if TEST_FILE_RE.search(f)})
    if any(f.endswith(".py") for f in files):
        tests += [t for t in RATCHET_TESTS if t not in tests and os.path.isfile(os.path.join(wt, t))]
    rows = ["lint", "contracts"] + (["pytest:" + " ".join(tests)] if tests else [])
    env = dict(os.environ)
    mb = git(wt, "merge-base", "origin/main", "HEAD")[1]
    if mb != base_sha:
        env["MC2_CONTRACTS_FULL"] = "1"
        env["MC2_GATE_BASE"] = base_sha
    d = _row_log_dir(wt, head)
    summary = os.path.join(d, "contracts-row.log")
    t0 = time.time()

    def one(row):
        log = os.path.join(d, re.sub(r"[^A-Za-z0-9._-]", "_", row)[:60] + ".log")
        argv = [sys.executable, "tools/pc_run.py", "--repo", wt, "--expect-head", head, "--no-build", "--", row]
        return row, run_logged(argv, wt, log, timeout, env), log

    with ThreadPoolExecutor(max_workers=len(rows)) as pool:
        res = list(pool.map(one, rows))
    secs = time.time() - t0
    lines, red, infra, reused, ids, checks = [], [], [], [], [], []
    for row, rrc, log in res:
        text = _row_text(log)
        if rrc != 0 and ("[pc_run] repo=" not in text or _INFRA_TEXT.search(text)):
            rrc = rrc if rrc in ROW_INFRA_RCS else 127   # pc_run itself never started (or its harness is missing): no verdict
        for m in re.finditer(r"\[pc_run\] row=(\S+) reused PASS receipt .*? log=(.+)", text):
            reused.append(f"{m[1]} ({m[2].strip()})")
        lines.append(f"row={row} rc={rrc} log={log}")
        if rrc in ROW_INFRA_RCS:
            infra.append((row, rrc))
        elif rrc != 0:
            red.append(row)
            ids += [i for i in _node_ids(text) if i not in ids]
            checks += [m[1] for m in re.finditer(r"(?m)^\s*lint: (\S+): FAIL", text) if m[1] not in checks]   # a non-pytest red (lint checks)
    with open(summary, "w", encoding="utf-8") as f:
        f.write(f"contracts row on {head[:12]} vs {str(base_sha)[:12]} ({secs:.0f}s){' FULL board' if env.get('MC2_CONTRACTS_FULL') else ''}\n")
        f.write("\n".join(lines) + "\n")
        for r in reused:
            f.write(f"reused {r}\n")
        for i in ids:
            f.write(f"FAILED {i}\n")
    use = f"; reused {', '.join(reused)}" if reused else ""
    if red:
        # a row without a verdict stays in the note: a red row must not hide that another required row never finished (Astra #109)
        lost = f"; {NO_VERDICT_ROWS} {', '.join(f'{r} rc={c}' for r, c in infra)}" if infra else ""
        return 1, f"contracts row RED ({', '.join(red)}) in {secs:.0f}s: failing {' '.join(ids + [f'lint:{c}' for c in checks]) or '(no node ids parsed; see the row logs)'}{lost}{use}", summary
    if infra:
        return infra[0][1], f"contracts row NO_VERDICT ({', '.join(f'{r} rc={c}' for r, c in infra)}) in {secs:.0f}s: infrastructure, not a red tree{use}", summary
    return 0, f"contracts row PASS ({', '.join(rows)}) in {secs:.0f}s{use}", summary


NO_VERDICT_ROWS = "rows without a verdict:"


def red_ids_of(note: str) -> list[str]:
    m = re.search(rf"failing (.*?)(?:; {NO_VERDICT_ROWS}|; reused|$)", note)
    return [i for i in (m[1].split() if m else []) if "::" in i]


def base_reds(root: str, base: str, ids: list[str], record_file: str) -> set[str]:
    """Of `ids`, the node ids that fail on `base` too, each run alone in a scratch checkout of base (merge_run's base_reds idea; cache shared
    with it in <state>/main-red/<base>.json)."""
    cp = os.path.join(os.path.dirname(os.path.abspath(record_file)), "main-red", f"{base}.json")
    try:
        with open(cp, encoding="utf-8") as f:
            cache = json.load(f)
    except (OSError, ValueError):
        cache = {}
    todo = [i for i in ids if _base_verdict(cache.get(i)) is None]   # no verdict is never cached as an answer: probe again
    if todo:
        wt = _quick_checkout(root, base)
        try:
            for i in todo:
                if not os.path.isfile(os.path.join(wt, i.split("::")[0])):
                    cache[i] = {"red": False, "rc": None, "why": "absent on main"}
                    continue
                try:
                    r = console_child.run_console(subprocess.run, [sys.executable, "-m", "pytest", "-q", "-rf", "-p", "no:cacheprovider", i], cwd=wt,
                                                  capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=180)
                    out = (r.stdout or "") + (r.stderr or "")
                    failed = r.returncode == 1 and re.search(r"(?m)^FAILED " + re.escape(i) + r"(?: - .*)?\s*$", out) is not None
                    cache[i] = {"red": failed, "rc": r.returncode, "tail": (r.stdout or "")[-200:]}
                except subprocess.TimeoutExpired:
                    cache[i] = {"red": False, "rc": 124}
        finally:
            git(root, "worktree", "remove", "--force", wt, timeout=300)
        try:
            os.makedirs(os.path.dirname(cp), exist_ok=True)
            with open(cp, "w", encoding="utf-8") as f:
                json.dump(cache, f, indent=1)
        except OSError:
            pass
    unjudged = [i for i in ids if _base_verdict(cache.get(i)) is None]
    if unjudged:   # collection errors, interruptions and timeouts never ran the node: no verdict, never a waiver (Astra #110)
        raise RuntimeError(f"no completed test result for {' '.join(unjudged)} on {base[:9]} (pytest exit {[cache.get(i, {}).get('rc') for i in unjudged]})")
    return {i for i in ids if _base_verdict(cache.get(i))}


def _base_verdict(entry: dict | None) -> bool | None:
    """True = the node completed and failed on base, False = it completed green (or is absent there), None = no verdict (never ran, or an
    older cache entry that took pytest exit 2 for a red)."""
    if not entry:
        return None
    if entry.get("why") == "absent on main":
        return False
    rc = entry.get("rc")
    if rc == 0:
        return False
    if rc == 1 and entry.get("red"):
        return True
    return None


def w135(text: str) -> None:
    sys.path.insert(0, HERE)
    import queue_append  # noqa: PLC0415
    from pathlib import Path  # noqa: PLC0415
    q = os.environ.get("MC2_W135_QUEUE") or queue_append.DEFAULT_QUEUE
    try:
        queue_append.append_entry(Path(q), queue_append.format_entry(text))
    except OSError as ex:
        print(f"main_red_alarm: W135 line not written ({ex}): {text}")


def tooling_push_row(root: str, known_red: list[str], record_file: str, sha: str | None = None) -> tuple[int, str, bool]:
    """push --tooling-only: the contracts row on HEAD against origin/main. -> (rc, message, green). rc 0 = may push (green, or red only on
    --known-red ids that fail on origin/main too), 1 = refused red, INFRA_RC = refused NO_VERDICT. The row runs in a clean detached checkout of `sha`
    (default HEAD), the commit that gets pushed: a dirty worktree must not vouch for it (Astra #108)."""
    sha = sha or rev(root, "HEAD") or "HEAD"
    try:
        wt = _quick_checkout(root, sha)
    except RuntimeError as ex:
        return INFRA_RC, f"NO_VERDICT: no clean checkout of {sha[:9]} to judge: {ex}; push refused", False
    try:
        return _tooling_push_row(root, wt, known_red, record_file)
    finally:
        git(root, "worktree", "remove", "--force", wt, timeout=300)


def _tooling_push_row(root: str, wt: str, known_red: list[str], record_file: str) -> tuple[int, str, bool]:
    rc, note, log = contracts_row(wt, "origin/main")
    if rc == 0:
        return 0, f"{note} (log {log})", True
    if rc != 1:
        return INFRA_RC, f"NO_VERDICT: {note}; push refused, rerun when the row can run (log {log})", False
    if NO_VERDICT_ROWS in note:
        return INFRA_RC, f"NO_VERDICT: {note}; a required row never finished, so no recovery push (log {log})", False
    lost = _lost_files(wt)
    if lost:
        return INFRA_RC, f"NO_VERDICT: {note}, but the worktree is missing {len(lost)} tracked file(s) (e.g. {lost[0]}): not a verdict (log {log})", False
    ids = red_ids_of(note)
    if not known_red:
        return 1, f"{note} (log {log}); a recovery push for ids already red on origin/main takes --known-red <id>...", False
    extra = [i for i in ids if i not in known_red]
    if not ids or extra:
        return 1, f"{note} (log {log}); --known-red does not cover {' '.join(extra) or 'an unparsed red row'}", False
    if "lint" in note.split("RED (", 1)[1].split(")")[0].split(", "):
        return 1, f"{note} (log {log}); the lint row is red: --known-red covers pytest ids only", False
    base = rev(root, "origin/main") or ""
    try:
        at_base = base_reds(root, base, ids, record_file)
    except (RuntimeError, OSError) as ex:
        return INFRA_RC, f"NO_VERDICT: could not probe origin/main for the known-red ids: {ex}", False
    green = [i for i in ids if i not in at_base]
    if green:
        return 1, f"{note} (log {log}); green on origin/main {base[:9]}, so this tip broke them: {' '.join(green)}", False
    w135(f"TOOLING PUSH --known-red {base[:12]}: contracts row red only on ids red on origin/main too: {' '.join(ids)} (log {log})")
    return 0, f"known red on origin/main {base[:9]} too: {' '.join(ids)} (log {log})", False


def kick_quick_verify(root: str, record_file: str) -> bool:
    """Start `verify` detached (single-flight per sha by its own lock) so a tooling-only tip gets its quick check."""
    argv = [sys.executable, os.path.abspath(__file__), "--root", root, "--record-file", record_file, "verify"]
    try:
        console_child.run_console(subprocess.Popen, argv, cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)  # background-launch: allow python gate driver, never the game
        return True
    except OSError:
        return False


def _pid_start(pid: int):
    sys.path.insert(0, os.path.join(HERE, "ops"))
    import merge_lease  # noqa: PLC0415
    return merge_lease.pid_start(pid)


def take_lock(path: str, wait_s: float = 0.0, stale_s: float = 7200.0) -> int | None:
    """Exclusive lock file holding `pid start`; breaks the lock of a dead owner (pid gone or start time differs) or one older than stale_s. -> the holding pid
    when someone else holds it (None = we hold it now)."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    deadline = time.time() + wait_s
    while True:
        try:
            fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            os.write(fd, f"{os.getpid()} {_pid_start(os.getpid())}".encode())
            os.close(fd)
            return None
        except FileExistsError:
            try:
                with open(path, encoding="utf-8") as f:
                    txt = f.read().split()
                age = time.time() - os.path.getmtime(path)
                if not txt:   # the owner created the file and has not written its pid yet
                    alive, pid = age < 5.0, 0
                else:
                    pid, start = int(txt[0]), (txt[1] if len(txt) > 1 else "None")
                    alive = str(_pid_start(pid)) == start and age < stale_s
            except (OSError, ValueError):
                pid, alive = 0, False
            if not alive:
                gone = f"{path}.stale-{os.getpid()}-{time.time_ns()}"
                try:   # one contender wins the rename; all retry the exclusive create
                    os.rename(path, gone)
                    os.remove(gone)
                except OSError:
                    pass
                continue
            if time.time() >= deadline:
                return pid
            time.sleep(0.2)


def drop_lock(path: str) -> None:
    for _ in range(50):   # Windows refuses to delete a file a contender is reading at that instant
        try:
            os.remove(path)
            return
        except FileNotFoundError:
            return
        except OSError:
            time.sleep(0.05)


def load(path: str = RECORD) -> dict:
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def record(sha: str, status: str, note: str = "", path: str = RECORD) -> None:
    """Read-modify-write of the record file under its own lock (concurrent verify/accept/reset-infra writers lost each other's entries and raced one .tmp)."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    lock = path + ".lock"
    held = take_lock(lock, wait_s=30.0, stale_s=60.0) is None   # a record write takes milliseconds: after 30 s of waiting write anyway rather than lose the verdict
    try:
        data = load(path)
        data[sha] = {"status": status, "when": time.time(), "note": note}
        tmp = f"{path}.{os.getpid()}.tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=1)
        os.replace(tmp, path)
    finally:
        if held:
            drop_lock(lock)


def reset_infra(shas: list[str], path: str = RECORD) -> list[str]:
    """Demote FAIL records that only say the gate exited 77 (BOX_INFRA) to NO_VERDICT; `shas` empty = every such record. Returns the shas changed."""
    done = [sha for sha, rec in load(path).items()
            if rec.get("status") == "FAIL" and str(rec.get("note", "")).endswith(f"exited {INFRA_RC}") and (not shas or any(sha.startswith(x) for x in shas))]
    for sha in done:
        record(sha, "NO_VERDICT", f"was FAIL: gate exited {INFRA_RC} (BOX_INFRA, not a red tree)", path)
    return done


#: The watchdog writes this file with main_red_alarm's own output line as its content (see tools/ops/watchdog.py).
_BLOCK_RE = re.compile(r"main_red_alarm: (?:(?:RED|UNVERIFIED): main ([0-9a-f]{7,40}) |UNVERIFIED: fetch failed)")


def block_path(record_file: str) -> str:
    return os.environ.get("MC2_MERGE_BLOCKED_FILE") or os.path.join(os.path.dirname(os.path.abspath(record_file)), "MERGE_BLOCKED")


def clear_block(root: str, tip: str, record_file: str) -> str | None:
    """Main is verified green at `tip`: remove state/MERGE_BLOCKED, but only a block this tool's RED/UNVERIFIED output wrote, for `tip` or an
    older sha (or a fetch-failed UNVERIFIED). Any other content (another tool's reason, a newer/unknown sha) is left alone. Returns a note or None."""
    path = block_path(record_file)
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except OSError:
        return None
    m = _BLOCK_RE.search(text)
    if not m:
        return f"left {path}: not written for RED/UNVERIFIED"
    sha = m.group(1)
    if sha:
        full = rev(root, sha)
        if not full:
            return f"left {path}: block sha {sha} unknown here"
        if full != tip and git(root, "merge-base", "--is-ancestor", full, tip)[0] != 0:
            return f"left {path}: block sha {sha} is not {tip[:9]} or older"
    try:
        os.remove(path)
    except OSError as ex:
        return f"could not remove {path}: {ex}"
    return f"removed {path}"


def state_of(tip: str, commit_time: float, data: dict, now: float, max_age_min: float) -> tuple[str, str]:
    """('RED'|'UNVERIFIED'|'OK'|'PENDING', message) for main's tip."""
    rec = data.get(tip)
    if rec and rec.get("status") == "FAIL":
        return "RED", f"main {tip[:9]} is RED: {rec.get('note') or 'gate failed'}; block the next merge until it is fixed"
    if rec and rec.get("status") == "PASS":
        return "OK", f"main {tip[:9]} verified green"
    if now - commit_time >= max_age_min * 60:
        return "UNVERIFIED", f"main {tip[:9]} has no gate record {int((now - commit_time) / 60)} min after its commit; run `main_red_alarm.py verify`"
    return "PENDING", f"main {tip[:9]} not verified yet (under {max_age_min:g} min old)"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=os.getcwd(), help="repo checkout (default: the CWD)")
    ap.add_argument("--record-file", default=RECORD)
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("guard")
    g.add_argument("--gated", required=True)
    g.add_argument("--ref", default="origin/main")
    g.add_argument("--remote", action="store_true")
    g.add_argument("--since", help="check pin commits in <since>..<ref> for Repin-Sim trailers (default: newest PASS in the verify record that is an ancestor of ref, else the last 50 commits)")
    v = sub.add_parser("verify")
    v.add_argument("gate", nargs="*", help="gate command and arguments after `--` (default: box build + unit + smoke-lite on the tip)")
    a = sub.add_parser("accept", help="record PASS for origin/main from the merge's own complete PASS gate verdict (tree must equal the gated head)")
    a.add_argument("--verdict", required=True)
    pu = sub.add_parser("push", help="refuse unless a complete PASS verdict covers HEAD's tree, then `git push origin HEAD:main`")
    pu.add_argument("--verdict")
    pu.add_argument("--tooling-only", action="store_true")
    pu.add_argument("--dry-run", action="store_true")
    pu.add_argument("--known-red", nargs="+", default=[], metavar="NODE_ID",
                    help="recovery push while main is red: the contracts row may fail only on these pytest ids, and each must fail on origin/main too")
    r = sub.add_parser("reset-infra", help="demote FAIL records that only say the gate exited 77 (BOX_INFRA) to NO_VERDICT")
    r.add_argument("shas", nargs="*", help="sha prefixes (default: every such record)")
    c = sub.add_parser("check")
    c.add_argument("--max-age-min", type=float, default=30.0)
    args = ap.parse_args(argv)
    if args.cmd == "guard":
        since = args.since or default_since(args.root, args.ref, args.record_file)
        if not since:
            since = f"{args.ref}~50"
            print(f"main_red_alarm: no PASS ancestor of {args.ref} in {args.record_file}; re-pin trailer check covers the last 50 commits")
        problems = guard(args.root, args.gated, args.ref, args.remote, since)
        for p in problems:
            print(f"main_red_alarm: GUARD FAIL: {p}")
        if not problems:
            print(f"main_red_alarm: guard ok: {args.ref} tree equals gated {args.gated}")
        return 1 if problems else 0
    if args.cmd == "push":
        push_sha = rev(args.root, "HEAD")   # one commit judged and pushed: HEAD may move while the rows run
        ok, info = receipt_covers(args.root, args.verdict, push_sha or "HEAD") if args.verdict else (False, "no --verdict")
        row_green = False
        if not ok and args.tooling_only:
            ok, info = tooling_only(args.root, push_sha or "HEAD")
            info = info or "tooling-only stack (no runtime path changed)"
            if ok:   # brief 192: no tooling-only push lands without the merge's contracts row on this exact tree
                prc, pmsg, row_green = tooling_push_row(args.root, args.known_red, args.record_file, push_sha)
                if prc:
                    print(f"main_red_alarm: PUSH REFUSED: {pmsg}")
                    if prc == 1:   # a red tooling push is refused loudly: NOW alarm + W135 GUARD line (owner 12-17 12:08 hard caps)
                        import slot_lock  # noqa: PLC0415
                        slot_lock.alarm("tooling_push_red", f"tooling push of {(rev(args.root, 'HEAD') or '?')[:10]} refused: {pmsg}")
                    return prc
                print(f"main_red_alarm: {pmsg}")
                info = f"{info}; {pmsg}"
        if not ok:
            print(f"main_red_alarm: PUSH REFUSED: {info}")
            return 1
        print(f"main_red_alarm: push receipt ok ({info[:60]})")
        if args.dry_run:
            return 0
        head = push_sha
        rc, out = git(args.root, "push", "origin", f"{head or 'HEAD'}:refs/heads/main", timeout=300)
        print(out)
        if rc == 0 and row_green and head:
            base, files = tooling_only_since_pass(args.root, head, args.record_file)
            if base:   # light since a full PASS: the row is the tip's verification (check sees it OK at once, no PENDING window)
                record(head, "PASS", f"inherited green from {base[:9]} (tooling-only push, {len(files)} file(s)); contracts row PASS before push", args.record_file)
                print(f"main_red_alarm: {head[:9]} PASS recorded (contracts row before push; inherited from {base[:9]})")
        return 0 if rc == 0 else 1
    if args.cmd == "reset-infra":
        for sha in reset_infra(args.shas, args.record_file):
            print(f"main_red_alarm: {sha[:9]} FAIL -> NO_VERDICT (gate exited {INFRA_RC}: infrastructure, not a red tree)")
        return 0
    fetched, ferr = fetch(args.root)
    if not fetched:
        print(f"main_red_alarm: UNVERIFIED: git fetch origin main failed ({ferr[:200]}); the tip is unknown, treat main as unverified", file=sys.stderr)
        print("main_red_alarm: UNVERIFIED: fetch failed")
        return 1
    tip = rev(args.root, "origin/main")
    if not tip:
        print("main_red_alarm: origin/main does not resolve", file=sys.stderr)
        return 2
    if args.cmd == "accept":
        ok, info = accept_verdict(args.root, args.verdict)
        if not ok:
            print(f"main_red_alarm: ACCEPT REFUSED: {info}")
            return 1
        gh, how = (info.split(" ", 1) + ["(tree identical)"])[:2]
        record(tip, "PASS", f"merge gate receipt {args.verdict} (head {gh[:9]}) {how}", args.record_file)
        print(f"main_red_alarm: {tip[:9]} PASS (merge gate receipt for {gh[:9]}) {how}")
        note = clear_block(args.root, tip, args.record_file)
        if note:
            print(f"main_red_alarm: {note}")
        return 0
    if args.cmd == "verify":
        vlock = f"{args.record_file}.verify-{tip[:12]}.lock"   # single-flight per sha, whoever calls (watchdog, merge agent, a hand run)
        holder = take_lock(vlock)
        if holder is not None:
            print(f"main_red_alarm: {tip[:9]} verify already running (pid {holder}); not starting a second one")
            return RC_VERIFY_RUNNING
        try:
            return verify_tip(args, tip)
        finally:
            drop_lock(vlock)
    _, ct = git(args.root, "log", "-1", "--format=%ct", tip)
    data = load(args.record_file)
    state, msg = state_of(tip, float(ct or 0), data, time.time(), args.max_age_min)
    if state in ("UNVERIFIED", "PENDING") and tip not in data:
        base, files = tooling_only_since_pass(args.root, tip, args.record_file)
        if base:   # tooling-only since the last full PASS: its quick check is what is pending, never a block
            state, msg = "PENDING", f"main {tip[:9]} is tooling-only since {base[:9]} ({len(files)} file(s)); quick check pending, not UNVERIFIED"
            if os.environ.get("MC2_QUICK_KICK", "1") != "0":
                kick_quick_verify(args.root, args.record_file)
    print(f"main_red_alarm: {state}: {msg}")
    if state == "OK":
        note = clear_block(args.root, tip, args.record_file)
        if note:
            print(f"main_red_alarm: {note}")
    return 1 if state in ("RED", "UNVERIFIED") else 0


def verify_tip(args, tip: str) -> int:
    if not args.gate:
        base, files = tooling_only_since_pass(args.root, tip, args.record_file)
        if base:
            try:
                rc, note = quick_check(args.root, tip, files, base)
            except (RuntimeError, OSError) as ex:
                record(tip, "NO_VERDICT", f"quick check could not start: {ex}", args.record_file)
                print(f"main_red_alarm: {tip[:9]} NO_VERDICT: quick check could not start: {ex}")
                return INFRA_RC
            if rc != 0:
                record(tip, "FAIL", f"tooling-only tip failed its quick check: {note}", args.record_file)
                print(f"main_red_alarm: {tip[:9]} FAIL ({note})")
                return 1
            record(tip, "PASS", f"inherited green from {base[:9]} (tooling-only diff, {len(files)} file(s)); {note}", args.record_file)
            print(f"main_red_alarm: {tip[:9]} PASS (inherited from {base[:9]}; {note})")
            cleared = clear_block(args.root, tip, args.record_file)
            if cleared:
                print(f"main_red_alarm: {cleared}")
            return 0
    try:
        rc, cmd = gate_in_tip_worktree(args.root, tip, args.gate or None)
    except (RuntimeError, OSError) as ex:
        record(tip, "NO_VERDICT", f"gate could not start: {ex}", args.record_file)   # the gate never ran: no verdict about main
        print(f"main_red_alarm: {tip[:9]} NO_VERDICT: gate could not start: {ex}")
        return INFRA_RC
    if rc in (INFRA_RCS if not args.gate else (INFRA_RC,)):   # (a custom gate command's own 3/76 are its verdicts) the gate never judged this tree (box infra, lock timeout, deploy failure): main gets no verdict (neither PASS nor FAIL)
        record(tip, "NO_VERDICT", f"gate exited {rc} (infrastructure, not a red tree; rerun verify)", args.record_file)
        print(f"main_red_alarm: {tip[:9]} NO_VERDICT: gate exited {rc} (infrastructure); rerun verify")
        return INFRA_RC
    record(tip, "PASS" if rc == 0 else "FAIL", "" if rc == 0 else f"gate `{' '.join(cmd)}` exited {rc}", args.record_file)
    print(f"main_red_alarm: {tip[:9]} {'PASS' if rc == 0 else 'FAIL'}")
    if rc == 0:
        note = clear_block(args.root, tip, args.record_file)
        if note:
            print(f"main_red_alarm: {note}")
    return 0 if rc == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
