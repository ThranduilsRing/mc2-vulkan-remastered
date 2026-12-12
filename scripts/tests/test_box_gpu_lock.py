"""GPU lock discipline on the box (owner 2026-12-08): a GPU lock covers exactly ONE game launch.

The lock library (box_run.GPU_LOCK_LIB, the bash that ships inside the remote half) runs here in a local bash with a fake nvidia-smi and the
flock calls swapped for mkdir locks (lk_try / lk_free are the only two functions that touch flock). Nothing touches the box or a real lock file.
"""
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run  # noqa: E402
import console_child  # noqa: E402

BASH = shutil.which("bash")
pytestmark = pytest.mark.skipif(BASH is None or box_run.box_retired(),
                                reason="needs bash, and a live box: "
                                       + "the box is retired (BOX retired=1): bash lock-library timing tests only cover the retired box and are load-sensitive on the PC")

PRELUDE = r'''
set -uo pipefail
BR=${BR:-lane-a}; SHA=abc1234; GPU=${GPU:-auto}; GOT=""; SB=""; SLOT=""; WANTF=""
LWANT=$GL_LOCKS/$BR.want; L=$WORK/lane; OUT=$WORK/out-$BR; mkdir -p "$GL_LOCKS" "$L/tmp" "$OUT"
GPU_SLOTS=${GPU_SLOTS:-2}; GPU0_CPUS=0-1; GPU1_CPUS=2-3
nvidia-smi() { case "$*" in -L) printf 'GPU 0: fake\nGPU 1: fake\n';; *pci.bus_id*) echo 00000000:01:00.0;; *uuid*) echo GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa;; esac; }
gl_prefix() { GLP=(); }
'''
# flock stand-ins: a directory per held lock file (works across the test's bash processes); the real ones are exec N>>file + flock -n N
FAKE_LOCKS = r'''
gr() { gl_run "$@"; }
declare -A HELD
lk_try()  { mkdir "$2.lockd" 2>/dev/null || return 1; HELD[$1]=$2; return 0; }
lk_free() { local f; for f in "$@"; do [ -n "${HELD[$f]:-}" ] && { rmdir "${HELD[$f]}.lockd" 2>/dev/null; unset "HELD[$f]"; }; done; }
held_now() { ls "$GL_LOCKS" 2>/dev/null | grep -c '\.lockd$'; }
owners_now() { ls "$GL_LOCKS" 2>/dev/null | grep -c '\.owner$'; }
stamp() { echo "$1 $(date +%s.%N)"; }
'''


def run_bash(tmp_path, body, env=None, timeout=120, name="t.sh"):
    work = tmp_path
    locks = work / "locks"
    script = work / name
    # the flock stand-ins come AFTER the library so they replace lk_try / lk_free
    script.write_text(PRELUDE + box_run.GPU_LOCK_LIB + FAKE_LOCKS + body, newline="\n")
    e = {"PATH": os.environ["PATH"], "WORK": str(work).replace("\\", "/"), "GL_LOCKS": str(locks).replace("\\", "/"),
         "MC2_BOX_LOCK_POLL": "0.2", "SYSTEMROOT": os.environ.get("SYSTEMROOT", "")}
    e.update(env or {})
    return subprocess.run([BASH, str(script)], capture_output=True, text=True, timeout=timeout, env=e, **console_child.child_kwargs(redirected=True))


def test_lock_is_held_only_during_each_game_launch_never_during_builds_or_compares(tmp_path):
    body = r'''
build()   { [ -z "$GOT" ] && [ "$(held_now)" = 0 ] && [ "$(owners_now)" = 0 ] && echo "NOHOLD:$1"; }
EXCL=""
build "build-before"
GL_LABEL="launch-1"; take_lock
echo "INRUN:1 held=$(held_now) owners=$(owners_now)"
gr bash -c 'echo game1 running; sleep 0.3'; rc1=$?
drop_lock
build "image-compare"
GL_LABEL="launch-2"; take_lock
echo "INRUN:2 held=$(held_now) owners=$(owners_now)"
gr bash -c 'echo game2 running'; rc2=$?
drop_lock
build "gpu-passes-table"
echo "RC $rc1 $rc2"
'''
    r = run_bash(tmp_path, body)
    out = r.stdout
    assert r.returncode == 0, r.stdout + r.stderr
    assert out.count("NOHOLD:") == 3 and "NOHOLD:build-before" in out and "NOHOLD:image-compare" in out and "NOHOLD:gpu-passes-table" in out, out
    assert "INRUN:1 held=1 owners=1" in out and "INRUN:2 held=1 owners=1" in out, out   # exactly one slot and one owner file during a run
    assert "RC 0 0" in out
    rows = (tmp_path / "out-lane-a" / "gpu_holds.tsv").read_text().splitlines()
    assert [r.split("\t")[0] for r in rows] == ["launch-1", "launch-2"]                 # one hold record per launch
    assert not list((tmp_path / "locks").glob("*.owner")) and not list((tmp_path / "locks").glob("*.lockd"))


def test_gr_takes_and_drops_by_itself_when_the_caller_holds_nothing(tmp_path):
    body = r'''
EXCL=""
gr bash -c 'echo inside held=$(ls "$GL_LOCKS" | grep -c lockd)'
echo "after held=$(held_now) got=[$GOT]"
'''
    r = run_bash(tmp_path, body)
    assert "inside held=1" in r.stdout and "after held=0 got=[]" in r.stdout, r.stdout + r.stderr


def test_exclusive_launch_holds_every_slot_of_one_gpu_only_for_its_run(tmp_path):
    body = r'''
EXCL=1; GL_LABEL=perf; take_lock
echo "EXCL held=$(held_now) slot=$SLOT gpu=$GOT"
drop_lock
echo "AFTER held=$(held_now)"
'''
    r = run_bash(tmp_path, body, env={"GPU_SLOTS": "3"})
    assert "EXCL held=4 slot=all" in r.stdout and "AFTER held=0" in r.stdout, r.stdout + r.stderr   # gpu<g> + 3 slot files


def test_watchdog_kills_a_hold_past_the_cap_and_frees_the_gpu(tmp_path):
    body = r'''
EXCL=""; GL_LABEL=hung-run; take_lock
t0=$SECONDS
gr bash -c 'sleep 60'; rc=$?
drop_lock
echo "RC=$rc elapsed=$((SECONDS - t0)) held_after=$(held_now)"
'''
    r = run_bash(tmp_path, body, env={"MC2_BOX_HOLD_CAP_S": "2"}, timeout=60)
    assert "GPU_HOLD_CAP" in r.stdout, r.stdout + r.stderr
    assert "KILLED" in r.stdout and "hung-run" in r.stdout
    last = [l for l in r.stdout.splitlines() if l.startswith("RC=")][0]
    assert not last.startswith("RC=0 ") and "held_after=0" in last
    elapsed = int(last.split("elapsed=")[1].split()[0])
    assert 2 <= elapsed < 15, last                                                       # killed at the cap, not at sleep 60


def test_a_run_shorter_than_the_cap_is_not_flagged(tmp_path):
    body = r'''
EXCL=""; GL_LABEL=ok; take_lock
gr bash -c 'exit 3'; echo "RC=$?"
drop_lock
'''
    r = run_bash(tmp_path, body, env={"MC2_BOX_HOLD_CAP_S": "30"})
    assert "RC=3" in r.stdout and "GPU_HOLD_CAP" not in r.stdout, r.stdout + r.stderr


def test_requeue_prefers_the_gpu_used_last_so_both_ab_arms_share_one_gpu(tmp_path):
    body = r'''
EXCL=1; GL_LABEL=arm-a; take_lock; first=$GOT; drop_lock
# another lane now holds GPU 0 entirely, so a plain auto pick would not land on the first GPU again
GPU=1; mkdir "$GL_LOCKS/gpu0.lockd"
GL_LABEL=arm-b; take_lock; echo "FIRST=$first SECOND=$GOT"; drop_lock
GPU=1; MC2_GPU_STRICT=1; GL_LABEL=arm-c; take_lock; echo "STRICT=$GOT"; drop_lock
'''
    r = run_bash(tmp_path, body, env={"GPU": "auto"})
    assert "SECOND=1" in r.stdout and "STRICT=1" in r.stdout, r.stdout + r.stderr


def test_a_lane_that_releases_and_requeues_goes_behind_the_waiter_it_made_wait(tmp_path):
    """One slot, three lanes. A holds it, C queues behind, A drops and immediately asks again: C must get the GPU first (flock alone would let A barge)."""
    common = r'''
EXCL=""
'''
    a = common + r'''
GL_LABEL=a1; take_lock; stamp A_got_1; sleep 1.5; drop_lock; stamp A_dropped
GL_LABEL=a2; take_lock; stamp A_got_2; sleep 0.3; drop_lock
'''
    c = common + r'''
sleep 0.6; GL_LABEL=c1; take_lock; stamp C_got; sleep 0.3; drop_lock
'''
    (tmp_path / "a.sh").write_text(PRELUDE.replace("${BR:-lane-a}", "lane-a") + box_run.GPU_LOCK_LIB + FAKE_LOCKS + a, newline="\n")
    (tmp_path / "c.sh").write_text(PRELUDE.replace("${BR:-lane-a}", "lane-c") + box_run.GPU_LOCK_LIB + FAKE_LOCKS + c, newline="\n")
    env = {"PATH": os.environ["PATH"], "WORK": str(tmp_path).replace("\\", "/"), "GL_LOCKS": str(tmp_path / "locks").replace("\\", "/"),
           "MC2_BOX_LOCK_POLL": "0.1", "GPU_SLOTS": "1", "SYSTEMROOT": os.environ.get("SYSTEMROOT", "")}
    # one GPU only: the fake nvidia-smi lists two, so pin the candidates to GPU 0 and make GPU 1 busy forever
    (tmp_path / "locks").mkdir(exist_ok=True)
    for s in ("gpu1.s0.lockd", "gpu1.lockd"):
        (tmp_path / "locks" / s).mkdir()
    pa = subprocess.Popen([BASH, str(tmp_path / "a.sh")], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, **console_child.child_kwargs(redirected=True))
    pc = subprocess.Popen([BASH, str(tmp_path / "c.sh")], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, **console_child.child_kwargs(redirected=True))
    oa, _ = pa.communicate(timeout=180)   # 180 not 60: the gate runs modules in parallel and bash starts slowly under that load
    oc, _ = pc.communicate(timeout=180)
    t = {}
    for line in (oa + oc).splitlines():
        if line.split(" ")[0] in ("A_got_1", "A_dropped", "A_got_2", "C_got"):
            t[line.split(" ")[0]] = float(line.split(" ")[1])
    assert set(t) == {"A_got_1", "A_dropped", "A_got_2", "C_got"}, oa + oc
    assert t["A_got_1"] < t["C_got"] < t["A_got_2"], t                                      # C was queued behind A, A re-queued behind C
    assert not list((tmp_path / "locks" / "queue").glob("*")) if (tmp_path / "locks" / "queue").exists() else True   # no ticket left behind


def test_a_dead_waiters_ticket_does_not_block_anyone(tmp_path):
    q = tmp_path / "locks" / "queue"
    q.mkdir(parents=True)
    old = q / f"{int(time.time() * 1e9) - 10**9}-ghost-1"
    old.write_text("S 0 1\n")
    stale = time.time() - 120
    os.utime(old, (stale, stale))
    body = r'''
EXCL=""; GL_LABEL=x; take_lock; echo "GOT=$GOT"; drop_lock
'''
    r = run_bash(tmp_path, body)
    assert "GOT=0" in r.stdout and not old.exists(), r.stdout + r.stderr


def test_an_older_live_exclusive_ticket_blocks_only_after_its_patience(tmp_path):
    q = tmp_path / "locks" / "queue"
    q.mkdir(parents=True)
    fresh = q / f"{int(time.time() * 1e9)}-gate-1"
    fresh.write_text("X 0 1\n")
    body = r'''
EXCL=""; GL_LABEL=x; take_lock; echo "GOT=$GOT"; drop_lock
'''
    r = run_bash(tmp_path, body)
    assert "GOT=0" in r.stdout, r.stdout + r.stderr      # a brand-new exclusive ticket does not stall a free slot
    aged = q / f"{int(time.time() * 1e9) - 120 * 10**9}-gate-2"
    aged.write_text("X 0 1\n")
    body2 = r'''
EXCL=""; GL_LABEL=y; gl_blocked; echo "BLK=[$GL_BLK]"
'''
    r = run_bash(tmp_path, body2, name="t2.sh")
    assert " ".join(r.stdout.split()) == "BLK=[ 0 1 ]", r.stdout + r.stderr   # 120 s old: it now has priority on both GPUs


def test_remote_script_has_no_lazy_lock_for_the_whole_invocation():
    rem = box_run.REMOTE
    assert "LOCKED" not in rem                                  # the old "taken once, held across every game row" flag is gone
    assert rem.count("take_lock") >= 7 and rem.count("drop_lock") >= 6
    assert "valsum_row" in rem and "GL_LABEL=\"valsum:" in rem   # valsum: four launches, four locks
    assert "ab_before" in rem and rem.index('GL_LABEL="$row:capture-before"') < rem.index("BUILD_SHA=$SHA; build_install")   # the tip builds with no lock held
    # the build the tip row needs is not inside any lock window: drop_lock precedes the build_install line of the ab arm
    seg = rem[rem.index('GL_LABEL="$row:gpu-passes-before"'):rem.index("BUILD_SHA=$SHA; build_install")]
    assert "drop_lock" in seg
    assert "ninja -C build64-ninja" not in rem[rem.index('cmd="cd $I && ./mc2_toy_scene'):rem.index('cmd="cd $I && ./mc2_toy_scene') + 200]   # toy/scene build runs before the lock (PRE)
    assert "MC2_BOX_HOLD_CAP_S" in box_run.GPU_LOCK_LIB and "GPU_HOLD_CAP" in box_run.GPU_LOCK_LIB


def test_remote_script_parses_in_bash():
    p = subprocess.run([BASH, "-n"], input=box_run.REMOTE.encode(), capture_output=True, **console_child.child_kwargs(redirected=True))
    assert p.returncode == 0, p.stderr.decode()
