#!/usr/bin/env python3
"""post_push - the v0.4 deploy after a merge push, off the merge's critical path (review merge-and-lane-speed-1216-opus S7/C4).

The merge session starts this DETACHED right after its push + queue flips + maintools refresh, writes `hb done` and exits; the next merge window no
longer waits the 4-5 min of whose_mc2 + deploy_payload (owner 12-14: deploy v0.4 after every main push, unless the owner's game runs).

  py -3 tools/detached_job.py start --name post-push-<sha12> -- py -3 tools/ops/post_push.py --sha <push sha> --verdict <ABS gate-verdict.json> [--tree <gated worktree> --head <stack tip>]

Steps: whose_mc2 (exit 3 = owner game running: no deploy), then `deploy_payload.py <v0.4> --target game --ninja --verdict V` run from the GATED tree.
A skipped or failed deploy appends `DEPLOY-PENDING <sha12> <reason>` to W135-queue.txt (the orchestrator / dispatcher retries it). exit 0 deployed, 1 pending.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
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


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sha", required=True)
    ap.add_argument("--verdict", required=True)
    ap.add_argument("--tree", default=os.getcwd(), help="the GATED worktree (the one the verdict names), never maintools")
    ap.add_argument("--head", default="", help="the stack tip the gate ran on; the deploy is refused when --tree no longer sits on it")
    ap.add_argument("--ops-dir", default=str(OPS))
    a = ap.parse_args(argv)
    return run(a.sha, a.verdict, a.tree, Path(a.ops_dir), head=a.head)


if __name__ == "__main__":
    sys.exit(main())
