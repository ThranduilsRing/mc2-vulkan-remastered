"""Push origin/main to the box idle filler and rebuild its install (the filler runs the pose jobs on the idle GPUs).

The filler only ever syncs from what this tool sends: nothing on the box polls git, so without a push it stays pinned to its
last sha (the cause of the stale-filler rc=3 failures). Run it after every merge window:  py -3 tools/box_filler_push.py
It sends an incremental bundle of the tip (minus what the box mirror already has), fetches the bundle's main into the box mirror
(/workspace/toolchains/mirror.git), then runs `/workspace/filler/sync.sh --mirror` directly over ssh (there is no pueue on the box any
more; sync.sh takes its own flock and runs nice/taskset on BUILD_CPUS) and waits for it. current_sha is written last by sync.sh; this
tool exits nonzero unless the box's current_sha equals the pushed sha afterwards.
"""
import argparse, subprocess, sys, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import box_run
from box_run import console_child
from box_run import SSH, SSH_STDIN, run

F = "/workspace/filler"
MIRROR = box_run.MIRROR


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repo", default=str(Path(__file__).resolve().parents[1]))
    ap.add_argument("--ref", default="origin/main")
    ap.add_argument("--no-wait", action="store_true", help="upload the bundle into the mirror and return without running sync.sh")
    a = ap.parse_args(argv)
    repo = Path(a.repo)
    sha = box_run.git("rev-parse", a.ref, repo=repo)
    cur = run([*SSH, f"cat {F}/current_sha 2>/dev/null"], capture_output=True, text=True).stdout.strip()
    if cur == sha:
        print(f"[filler_push] already at {sha[:12]}")
        return 0
    have = run([*SSH, f"git -C {MIRROR} for-each-ref --format='%(objectname)'"], capture_output=True, text=True).stdout.split()
    excl = ["^" + h for h in have if console_child.run_console(subprocess.run, ["git", "-C", str(repo), "cat-file", "-e", h + "^{commit}"], capture_output=True).returncode == 0]
    full = box_run.git("rev-parse", "--symbolic-full-name", a.ref, repo=repo) or a.ref
    bundle = Path(tempfile.gettempdir()) / "box_filler_main.bundle"
    p = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "bundle", "create", "-q", str(bundle), full, *excl], capture_output=True, text=True)
    if p.returncode:
        print(f"[filler_push] bundle failed: {(p.stderr or p.stdout).strip()[-300:]}")
        return 1
    try:
        # staged upload + rename: a cut connection never leaves a half-written bundle under the final name
        r = run([*SSH_STDIN, f"mkdir -p {F}/incoming && cat > {F}/incoming/main.bundle.tmp && mv -f {F}/incoming/main.bundle.tmp {F}/incoming/main.bundle"],
                input=bundle.read_bytes(), capture_output=True)
    finally:
        bundle.unlink(missing_ok=True)
    if r.returncode:
        print("[filler_push] upload failed")
        return 1
    # pipefail + set -e: the exit code is the real one of the fetch / sync.sh, never of a trailing tail
    fetch = f"git -C {MIRROR} fetch -q {F}/incoming/main.bundle +{full}:refs/heads/main"
    cmd = f"set -eo pipefail; {fetch}; rm -f {F}/incoming/main.bundle"
    if not a.no_wait:
        cmd += f"; bash {F}/sync.sh --mirror 2>&1 | tail -25; cat {F}/current_sha"
    out = run([*SSH, cmd], capture_output=True, text=True)
    tail = (out.stdout or "").strip()
    err = (out.stderr or "").strip()
    if out.returncode:
        print(f"[filler_push] FAILED sha={sha[:12]} rc={out.returncode} {(tail + ' ' + err)[-400:]}")
        return out.returncode
    if a.no_wait:
        print(f"[filler_push] sha={sha[:12]} fetched into the mirror (no wait)")
        return 0
    now = tail.splitlines()[-1].strip() if tail else ""
    if now != sha:
        print(f"[filler_push] FAILED sha={sha[:12]} but box current_sha={now[:12] or '?'}: {tail[-300:]}")
        return 1
    print(f"[filler_push] sha={sha[:12]} rc=0 current_sha={now[:12]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
