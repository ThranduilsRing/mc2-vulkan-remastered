"""box-lease-1: game rows lease PER GPU on the box, and the merge gate (GATE_GPU, GPU 3) outranks lane rows.

Why this exists: the host game lease (scripts/smoke_lib/host_lease.py) was one host-wide file plus a scan for "foreign engines" (any mc2 not under the
Windows lane roots), so on the box one lane's game on ANY GPU blocked every other lane's launch for the whole 600 s row timeout (rc=124).
The GPU lock library (box_run.GPU_LOCK_LIB, bash) runs here in a local bash with a fake 4-GPU nvidia-smi and mkdir stand-ins for flock, exactly like
test_box_gpu_lock.py. Nothing here touches the box or a real lock file.
"""
import os
import shutil
import subprocess
import sys
import textwrap
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run  # noqa: E402
import console_child  # noqa: E402

BASH = shutil.which("bash")
needs_bash = pytest.mark.skipif(BASH is None or box_run.box_retired(),
                                reason="needs bash, and a live box: "
                                       + "the box is retired (BOX retired=1): bash lock-library timing tests only cover the retired box and are load-sensitive on the PC")

PRELUDE = r'''
set -uo pipefail
BR=${BR:-lane-a}; SHA=abc1234; GPU=${GPU:-auto}; GOT=""; SB=""; SLOT=""; WANTF=""; EXCL=${EXCL:-}
LWANT=$GL_LOCKS/$BR.want; L=$WORK/lane; OUT=$WORK/out-$BR; mkdir -p "$GL_LOCKS" "$L/tmp" "$OUT"
GPU_SLOTS=${GPU_SLOTS:-1}; GATE_GPU=${GATE_GPU:-3}; GPU0_CPUS=0-1; GPU1_CPUS=2-3; GPU2_CPUS=4-5; GPU3_CPUS=6-7   # the core map names every GPU (no default)
nvidia-smi() { case "$*" in -L) printf 'GPU 0: fake\nGPU 1: fake\nGPU 2: fake\nGPU 3: fake\n';; *pci.bus_id*) echo 00000000:01:00.0;; *uuid*) echo GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa;; esac; }
gl_prefix() { GLP=(); }
'''
FAKE_LOCKS = r'''
gr() { gl_run "$@"; }
declare -A HELD
lk_try()  { mkdir "$2.lockd" 2>/dev/null || return 1; HELD[$1]=$2; return 0; }
lk_free() { local f; for f in "$@"; do [ -n "${HELD[$f]:-}" ] && { rmdir "${HELD[$f]}.lockd" 2>/dev/null; unset "HELD[$f]"; }; done; }
stamp() { echo "$1 $(date +%s.%N)"; }
'''


def script(tmp_path, name, br, body):
    path = tmp_path / f"{name}.sh"
    path.write_text(PRELUDE.replace("${BR:-lane-a}", br) + box_run.GPU_LOCK_LIB + FAKE_LOCKS + body, newline="\n")
    return path


def env_for(tmp_path, **extra):
    e = {"PATH": os.environ["PATH"], "WORK": str(tmp_path).replace("\\", "/"), "GL_LOCKS": str(tmp_path / "locks").replace("\\", "/"),
         "MC2_BOX_LOCK_POLL": "0.1", "SYSTEMROOT": os.environ.get("SYSTEMROOT", "")}
    e.update(extra)
    return e


def start(path, env):
    return subprocess.Popen([BASH, str(path)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env,
                            **console_child.child_kwargs(redirected=True))


def kill_tree(p):
    """Kill bash AND its children: Popen.kill() on Windows ends only bash, and the script's `sleep` keeps the stdout pipe open, so the
    following communicate() hangs forever (the old 60 s / infinite stall of these tests on a Windows host)."""
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(p.pid)], capture_output=True, timeout=30, **console_child.child_kwargs(redirected=True))
    else:
        p.kill()


def finish(p):
    """Kill the tree, then collect its output without ever blocking forever (a surviving child holds the pipe open under load)."""
    for _ in range(3):
        kill_tree(p)
        try:
            return p.communicate(timeout=20)[0] or ""
        except subprocess.TimeoutExpired as e:
            partial = e.output or ""
            if partial:
                return partial if isinstance(partial, str) else partial.decode("utf-8", "replace")
    return ""


def stamps(*outs):
    t = {}
    for line in "\n".join(outs).splitlines():
        parts = line.split(" ")
        if len(parts) == 2 and parts[0].endswith(("_got", "_dropped")):
            t[parts[0]] = float(parts[1])
    return t


@needs_bash
def test_lanes_on_different_gpus_do_not_wait_for_each_other_and_lease_per_gpu(tmp_path):
    """Two lanes on GPU 0 and GPU 1 hold their locks at the same time, each with its OWN host lease file."""
    body = r'''
GPU=%s; MC2_GPU_STRICT=1; GL_LABEL=%s; take_lock; stamp %s_got; echo "%s LEASE=$MC2_HOST_LEASE_PATH SLOTS=$MC2_HOST_GAME_SLOTS GOT=$GOT"
sleep 1.2; drop_lock; stamp %s_dropped
'''
    env = env_for(tmp_path)
    pa = start(script(tmp_path, "a", "lane-a", body % ("0", "row-a", "A", "A", "A")), env)
    pb = start(script(tmp_path, "b", "lane-b", body % ("1", "row-b", "B", "B", "B")), env)
    oa, _ = pa.communicate(timeout=60)
    ob, _ = pb.communicate(timeout=60)
    t = stamps(oa, ob)
    assert abs(t["A_got"] - t["B_got"]) < 0.8, (oa, ob)                       # neither waited for the other's 1.2 s hold
    assert t["B_got"] < t["A_dropped"] and t["A_got"] < t["B_dropped"], t    # the holds overlapped
    la = [l for l in oa.splitlines() if l.startswith("A LEASE=")][0]
    lb = [l for l in ob.splitlines() if l.startswith("B LEASE=")][0]
    assert "/hostlease/gpu0/host_game_lease.json" in la and "GOT=0" in la, la
    assert "/hostlease/gpu1/host_game_lease.json" in lb and "GOT=1" in lb, lb  # a different lease file per GPU


@needs_bash
def test_same_gpu_still_serialises_and_the_wait_names_the_holder(tmp_path):
    a = r'''
GPU=0; MC2_GPU_STRICT=1; GL_LABEL=smoke-lite; take_lock; stamp A_got; gr bash -c 'sleep 1.6'; drop_lock; stamp A_dropped
'''
    b = r'''
sleep 0.5; GPU=0; MC2_GPU_STRICT=1; GL_LABEL=capture; take_lock; stamp B_got; drop_lock
'''
    env = env_for(tmp_path, MC2_BOX_WHO_EVERY="1")
    pa = start(script(tmp_path, "a", "lane-a", a), env)
    pb = start(script(tmp_path, "b", "lane-b", b), env)
    oa, _ = pa.communicate(timeout=60)
    ob, _ = pb.communicate(timeout=60)
    t = stamps(oa, ob)
    assert t["B_got"] >= t["A_dropped"] - 0.05, t                              # one slot: B got the GPU only after A dropped it
    assert "waiting on GPU 0" in ob
    assert "gpu0 holder: lane=lane-a row=smoke-lite started=" in ob, ob      # lane, row and start time of the holder are printed while waiting
    assert "still waiting" in ob, ob                                         # and again on every report interval


@needs_bash
def test_merge_row_preempts_older_lane_tickets_on_the_gate_gpu_without_killing_the_running_game(tmp_path):
    """GPU 3 is busy with a lane game. A lane row queues for GPU 3 first, then a merge row. When the game ends the MERGE row goes first."""
    game = r'''
GPU=3; MC2_GPU_STRICT=1; GL_LABEL=running-game; take_lock; stamp G_got; gr bash -c 'sleep 1.8; echo game-finished-normally'; echo "RC=$?"; drop_lock; stamp G_dropped
'''
    lane = r'''
sleep 0.5; GPU=3; MC2_GPU_STRICT=1; GL_LABEL=lane-row; take_lock; stamp L_got; sleep 0.3; drop_lock
'''
    merge = r'''
sleep 1.0; MC2_BOX_GATE=1; MC2_BOX_MERGE=1; EXCL=1; GL_LABEL=merge-row; take_lock; stamp M_got; sleep 0.3; drop_lock
'''
    env = env_for(tmp_path)
    pg = start(script(tmp_path, "g", "lane-g", game), env)
    pl = start(script(tmp_path, "l", "lane-l", lane), env)
    pm = start(script(tmp_path, "m", "lane-m", merge), env)
    og, _ = pg.communicate(timeout=60)
    ol, _ = pl.communicate(timeout=60)
    om, _ = pm.communicate(timeout=60)
    t = stamps(og, ol, om)
    assert "game-finished-normally" in og and "RC=0" in og, og                  # the running game was never killed
    assert t["G_dropped"] <= t["M_got"] + 0.05, t
    assert t["M_got"] < t["L_got"], t                                          # the merge row, queued LATER, ran before the older lane row
    assert "as a MERGE row" in om, om


@needs_bash
def test_lane_row_yields_the_gate_gpu_while_a_merge_ticket_is_queued(tmp_path):
    q = tmp_path / "locks" / "queue"
    q.mkdir(parents=True)
    merge_ticket = q / f"{int(time.time() * 1e9) + 5 * 10**9}-merge-1"        # YOUNGER than the lane row, still wins
    merge_ticket.write_bytes(b"G 3\n")   # LF, as the remote bash writes it (write_text would add a CR on Windows)
    body = r'''
GPU=3; MC2_GPU_STRICT=1; GL_LABEL=lane-row; take_lock; echo "GOT=$GOT"; drop_lock
'''
    p = start(script(tmp_path, "l", "lane-l", body), env_for(tmp_path))
    try:
        out, _ = p.communicate(timeout=15)   # was 3 s: bash start-up alone exceeds it when the gate runs modules in parallel
        raise AssertionError("a lane row took the gate GPU while a merge ticket was queued: " + out)
    except subprocess.TimeoutExpired:
        out = finish(p)
    assert "GOT=" not in out and "waiting on GPU 3" in out, out
    # the same lane row on GPU 2 is not held up by the merge ticket
    body2 = body.replace("GPU=3", "GPU=2")
    r = subprocess.run([BASH, str(script(tmp_path, "l2", "lane-l2", body2))], capture_output=True, text=True, timeout=30, env=env_for(tmp_path),
                       **console_child.child_kwargs(redirected=True))
    assert "GOT=2" in r.stdout, r.stdout + r.stderr


@needs_bash
def test_auto_never_hands_a_lane_row_the_gate_gpu_but_a_merge_row_gets_it(tmp_path):
    lane = r'''
GPU=auto; GL_LABEL=lane; take_lock; echo "LANE_GOT=$GOT cand=[$cand]"; drop_lock
'''
    merge = r'''
GPU=auto; MC2_BOX_GATE=1; EXCL=1; GL_LABEL=merge; take_lock; echo "MERGE_GOT=$GOT cand=[$cand]"; drop_lock
'''
    r = subprocess.run([BASH, str(script(tmp_path, "l", "lane-l", lane))], capture_output=True, text=True, timeout=30, env=env_for(tmp_path),
                       **console_child.child_kwargs(redirected=True))
    assert "LANE_GOT=0 cand=[0 1 2]" in r.stdout, r.stdout + r.stderr
    r = subprocess.run([BASH, str(script(tmp_path, "m", "lane-m", merge))], capture_output=True, text=True, timeout=30, env=env_for(tmp_path),
                       **console_child.child_kwargs(redirected=True))
    assert "MERGE_GOT=3 cand=[3]" in r.stdout, r.stdout + r.stderr
    # GPUs 0-2 busy: a lane row waits instead of falling onto the idle gate GPU 3
    for g in (0, 1, 2):
        (tmp_path / "locks").mkdir(exist_ok=True)
        (tmp_path / "locks" / f"gpu{g}.s0.lockd").mkdir()
    p = start(script(tmp_path, "l3", "lane-l3", lane), env_for(tmp_path))
    try:
        out, _ = p.communicate(timeout=15)   # was 3 s: bash start-up alone exceeds it when the gate runs modules in parallel
        raise AssertionError("a lane row fell onto the gate GPU: " + out)
    except subprocess.TimeoutExpired:
        out = finish(p)
    assert "LANE_GOT=" not in out and "all of (0 1 2) busy" in out, out


@needs_bash
def test_a_one_gpu_box_reserves_nothing(tmp_path):
    body = r'''
nvidia-smi() { case "$*" in -L) printf 'GPU 0: fake\n';; *pci.bus_id*) echo 00000000:01:00.0;; *uuid*) echo GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa;; esac; }
GATE_GPU=0; GPU=auto; GL_LABEL=lane; take_lock; echo "GOT=$GOT"; drop_lock
'''
    r = subprocess.run([BASH, str(script(tmp_path, "l", "lane-l", body))], capture_output=True, text=True, timeout=30, env=env_for(tmp_path),
                       **console_child.child_kwargs(redirected=True))
    assert "GOT=0" in r.stdout, r.stdout + r.stderr


def test_choose_gpu_skips_the_gate_gpu_for_lane_rows_and_picks_it_for_merge_rows():
    ids = ["0", "1", "2", "3"]
    assert box_run.choose_gpu(ids, {"0": 2, "1": 1, "2": 1, "3": 0}, "3") == "1"           # GPU 3 is idle but reserved
    assert box_run.choose_gpu(ids, {"0": 2, "1": 5, "2": 4, "3": 0}, "3") == "0"
    assert box_run.choose_gpu(ids, {"3": 9}, "3", gate=True) == "3"                         # merge rows take the gate GPU
    assert box_run.choose_gpu(["0"], {}, "0") == "0"                                        # one GPU: nothing reserved
    assert box_run.choose_gpu(ids, {"1": 1}, "") == "1"                                     # no gate GPU configured
    assert box_run.choose_gpu(["0", "1"], {}, "7", gate=True) == "0"                        # the gate GPU does not exist


def test_box_cores_env_names_gpu_3_as_the_gate():
    env = (ROOT / "tools" / "box" / "cores.env").read_text()
    assert "\nGATE_GPU=3\n" in env


# --- the host lease itself: the real scripts/smoke_lib/host_lease.py under per-GPU private lease files ---------------------------------------------
PROBE = textwrap.dedent('''
    import sys, time
    sys.path.insert(0, sys.argv[1])
    from smoke_lib import host_lease
    try:
        host_lease.acquire("probe " + sys.argv[2], wait=False)
    except host_lease.HostLeaseBusy as exc:
        print("BUSY", sys.argv[2], str(exc)[:80], flush=True)
        sys.exit(0)
    print("HELD", sys.argv[2], flush=True)
    time.sleep(float(sys.argv[3]))
''')


def _probe(tmp_path, lease, tag, hold):
    script_path = tmp_path / "probe.py"
    script_path.write_text(PROBE)
    env = dict(os.environ, MC2_HOST_LEASE_PATH=str(lease), MC2_HOST_GAME_SLOTS="1", MC2_HOST_LEASE_EXCLUSIVE="")
    env.pop("MC2_IN_GATE", None)
    return subprocess.Popen([sys.executable, "-I", str(script_path), str(ROOT / "scripts"), tag, str(hold)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, env=env, **console_child.child_kwargs(redirected=True))


def test_host_lease_files_per_gpu_do_not_block_each_other_but_one_file_still_serialises(tmp_path):
    gpu0, gpu1 = tmp_path / "gpu0" / "host_game_lease.json", tmp_path / "gpu1" / "host_game_lease.json"
    gpu0.parent.mkdir()
    gpu1.parent.mkdir()
    a = _probe(tmp_path, gpu0, "a-gpu0", 4)
    deadline = time.time() + 20
    first = ""
    while time.time() < deadline and "HELD" not in first:
        first = a.stdout.readline()
    assert first.startswith("HELD a-gpu0"), first
    b = _probe(tmp_path, gpu1, "b-gpu1", 0.1)                                   # another GPU's lease: free at once
    c = _probe(tmp_path, gpu0, "c-gpu0", 0.1)                                   # the same GPU's lease: busy while a holds it
    ob, eb = b.communicate(timeout=30)
    oc, ec = c.communicate(timeout=30)
    a.kill()
    a.communicate()
    assert ob.startswith("HELD b-gpu1"), ob + eb
    assert oc.startswith("BUSY c-gpu0") and "held by" in oc, oc + ec
