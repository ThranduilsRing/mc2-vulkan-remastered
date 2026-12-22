#!/usr/bin/env python3
"""post_push - the v0.4 deploy after a merge push, off the merge's critical path (review merge-and-lane-speed-1216-opus S7/C4).

The merge session starts this DETACHED right after its push + queue flips + maintools refresh, writes `hb done` and exits; the next merge window no
longer waits the 4-5 min of whose_mc2 + deploy_payload (owner 12-14: deploy v0.4 after every main push, unless the owner's game runs).

  py -3 tools/detached_job.py start --name post-push-<sha12> -- py -3 tools/ops/post_push.py --sha <push sha> --verdict <ABS gate-verdict.json> [--tree <gated worktree> --head <stack tip>]

Steps: whose_mc2 (exit 3 = owner game running: no deploy), then `deploy_payload.py <v0.4> --target game --ninja --verdict V` run from the GATED tree.
Then `lane_slot.py refresh-free` (free slots to the new main + warm). A skipped or failed deploy appends `DEPLOY-PENDING <sha12> <reason>` to W135-queue.txt (the orchestrator / dispatcher retries it). exit 0 deployed, 1 pending.
"""
from __future__ import annotations

import argparse
import contextlib
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

OPS = Path(os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops"))  # drive-path: ok
V04 = os.environ.get("MC2_V04_INSTALL", "A:/Games/mc2-opengl/mc2-win64-v0.4")  # drive-path: ok owner-authorised deploy target (owner 12-14)
OWNER_GAME = 3


def _run(argv, cwd=None, timeout=3000) -> tuple[int, str]:
    try:
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
        import console_child  # noqa: PLC0415
        r = console_child.run_console(subprocess.run, argv, cwd=cwd, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return 124, "timeout"
    except OSError as ex:
        return 127, str(ex)
    return r.returncode, ((r.stdout or "") + (r.stderr or "")).strip()


def pending(ops: Path, sha: str, reason: str, now: float | None = None) -> None:
    now = now or time.time()
    p = Path(ops) / "W135-queue.txt"
    with p.open("ab") as f:
        f.write(f"{time.strftime('%H:%M', time.localtime(now))} DEPLOY-PENDING {sha[:12]} {reason}\n".encode("utf-8"))


def run(sha: str, verdict: str, tree: str, ops: Path = OPS, runner=_run, target: str = V04, py: str | None = None, head: str = "") -> int:
    py = py or sys.executable
    if not Path(verdict).is_absolute():
        pending(ops, sha, f"verdict path not absolute: {verdict}")
        return 1
    rc, out = runner([py, str(Path(ops) / "whose_mc2.py")])
    if rc == OWNER_GAME:
        pending(ops, sha, "owner game running (whose_mc2 exit 3)")
        return 1
    if head:   # the dispatcher frees the merge's slot when the merge exits: a tree that moved since the gate is never deployed
        rc, out = runner(["git", "-C", tree, "rev-parse", "HEAD"])
        if rc != 0 or not out.strip().startswith(head):
            pending(ops, sha, f"gated tree {tree} moved off {head[:12]} (now {out.strip()[:12]}); deploy from a gated tree")
            return 1
    rc, out = runner([py, "scripts/deploy_payload.py", target, "--target", "game", "--ninja", "--verdict", verdict], cwd=tree)
    if rc != 0:
        pending(ops, sha, f"deploy_payload rc={rc}: {out.splitlines()[-1][:160] if out else ''}")
        return 1
    return 0


DISPATCH_TASK = "mc2-dispatch"   # owner-approved on-demand Windows task (runs as Joe; how the dispatcher is launched)


def trigger_dispatch(runner=_run, ops: Path = OPS) -> int:
    """Start the dispatcher NOW so the next merge window launches within ~1 min of this push, not at the next scheduled trigger (12-16: a merge pushed
    11:16, the next one launched 11:29). post_push is started after the merge wrote `hb done`, so the dispatcher sees the finished merge. Best effort."""
    rc, out = runner(["schtasks", "/Run", "/TN", DISPATCH_TASK], timeout=60)
    if rc != 0:
        with (Path(ops) / "W135-queue.txt").open("ab") as f:
            f.write(f"{time.strftime('%H:%M')} post_push: schtasks /Run /TN {DISPATCH_TASK} rc={rc}: {(out.splitlines() or [''])[-1][:160]}\n".encode("utf-8"))
    return rc


def refresh_slots(ops: Path = OPS, runner=_run, py: str | None = None, lane_slot: str | None = None) -> int:
    """After every main push: detach each FREE lane slot at the new origin/main and warm its ninja + unit trees (lane_slot.py refresh-free), so the next
    lane's first build is incremental from main (review merge-and-lane-speed-1216 S9). Best effort: a failure is logged to W135, never changes the deploy rc."""
    py = py or sys.executable
    lane_slot = lane_slot or str(Path(__file__).resolve().parents[1] / "lane_slot.py")
    rc, out = runner([py, lane_slot, "refresh-free"], timeout=600)
    if rc != 0:
        with (Path(ops) / "W135-queue.txt").open("ab") as f:
            f.write(f"{time.strftime('%H:%M')} post_push: lane_slot refresh-free rc={rc}: {(out.splitlines() or [''])[-1][:160]}\n".encode("utf-8"))
    return rc


def hold_path(ops: Path, window: str) -> Path:
    return Path(ops) / "state" / "post-push" / f"{window}.json"


def hold_slot(ops: Path, window: str, pid: int | None = None) -> Path:
    """While the deploy reads the gated slot tree, the dispatcher must not hand that slot to a lane (it would switch the branch under the deploy):
    dispatch.post_push_holds() skips releasing the window's slot while this file names a live pid. merge_run exits right after the push, so
    without it the dispatcher (which this script triggers first) freed the slot within a minute.
    Published atomically (own temp file + os.replace; Astra #134): a reader sees the old record or the new one, never a truncated file."""
    p = hold_path(ops, window)
    p.parent.mkdir(parents=True, exist_ok=True)
    fd, name = tempfile.mkstemp(prefix=p.name + ".", suffix=".tmp", dir=str(p.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump({"pid": pid or os.getpid(), "at": time.time()}, f)
        for n in range(20):   # the dispatcher may have the record open for a moment (Windows sharing violation)
            try:
                os.replace(name, p)
                break
            except PermissionError:
                if n == 19:
                    raise
                time.sleep(0.1)
    finally:
        with contextlib.suppress(OSError):
            os.unlink(name)
    return p


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sha", required=True)
    ap.add_argument("--verdict", required=True)
    ap.add_argument("--tree", default=os.getcwd(), help="the GATED worktree (the one the verdict names), never maintools")
    ap.add_argument("--head", default="", help="the stack tip the gate ran on; the deploy is refused when --tree no longer sits on it")
    ap.add_argument("--ops-dir", default=str(OPS))
    ap.add_argument("--window", default="", help="the merge window whose slot this deploy reads: the slot is held until the deploy ends")
    a = ap.parse_args(argv)
    hold = hold_slot(Path(a.ops_dir), a.window) if a.window else None
    try:
        trigger_dispatch(ops=Path(a.ops_dir))   # first: the deploy below is off the critical path, the next merge window is not
        rc = run(a.sha, a.verdict, a.tree, Path(a.ops_dir), head=a.head)
    finally:
        if hold:
            hold.unlink(missing_ok=True)
    refresh_slots(Path(a.ops_dir))   # after the deploy (and the slot hold): warm builds are the lowest pool class and never delay it
    return rc


if __name__ == "__main__":
    sys.exit(main())
