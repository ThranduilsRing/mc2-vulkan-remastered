"""Box reset guards (lane box-reset-1, plan A:/Games/mc2-ops/reviews/box-reset-plan.md): the core map, the slot-major GPU spread, the pins, the CPU-row tokens,
the host_lease Linux no-op and the box-health checks that would each have caught one of the plan's root causes R1..R12.
Fakes only: a local bash with a fake nvidia-smi and mkdir locks, a fake /proc and a fake sysfs. Nothing touches the box."""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import types
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "box"))
sys.path.insert(0, str(ROOT / "tools" / "box" / "filler"))
sys.path.insert(0, str(ROOT / "scripts"))
try:
    import fcntl  # noqa: F401
except ImportError:
    sys.modules["fcntl"] = types.ModuleType("fcntl")
import box_run  # noqa: E402
import box_health_remote as bhr  # noqa: E402
import box_supervisor as sup  # noqa: E402
import console_child  # noqa: E402

CORES_ENV = ROOT / "tools" / "box" / "cores.env"
BOX_RUN = ROOT / "tools" / "box_run.py"
ENV_SH = ROOT / "tools" / "box" / "env.sh"
BASH = shutil.which("bash")
needs_bash = pytest.mark.skipif(BASH is None, reason="needs bash")


def env_of(path=CORES_ENV):
    return bhr.cores_env_map(path.read_text())


# --- the repo map ---------------------------------------------------------------------------------------------------------------------

def test_repo_map_is_the_reset_plan_map():
    e = env_of()
    assert [e[f"GPU{n}_CPUS"] for n in range(4)] == ["0-1", "2-3", "4-5", "6-7"]
    assert (e["BUILD_CPUS"], e["BUILD_JOBS"], e["BUILDS"], e["GPU_SLOTS"], e["CPU_ROW_TOKENS"], e["GATE_GPU"], e["GAME_SIBLING_OFFSET"]) == \
        ("8-31,40-63", "16", "2", "2", "3", "3", "32")


def fake_sysfs(root, threads=64):
    for c in range(threads):
        d = root / "devices" / "system" / "cpu" / f"cpu{c}" / "topology"
        d.mkdir(parents=True, exist_ok=True)
        (d / "thread_siblings_list").write_text(f"{c % 32},{c % 32 + 32}\n")   # EPYC 7502: siblings N and N+32


def test_repo_map_passes_the_cores_check_on_the_real_topology(tmp_path, monkeypatch):
    fake_sysfs(tmp_path)
    monkeypatch.setattr(bhr, "SYSFS", str(tmp_path))
    probs = []
    bhr.cores_check(probs, [0, 1, 2, 3], nproc=64, path=str(CORES_ENV))
    assert probs == []


def test_no_sibling_of_a_game_core_is_in_build_cpus_and_the_sets_do_not_overlap(tmp_path, monkeypatch):
    # R2/R6: the old map (BUILD_CPUS 16-63) ran a clang on the hyperthread of every game core 0-15
    fake_sysfs(tmp_path)
    monkeypatch.setattr(bhr, "SYSFS", str(tmp_path))
    bad = tmp_path / "bad.env"
    bad.write_text("GPU0_CPUS=0-7\nGPU1_CPUS=4-7\nBUILD_CPUS=16-63\nGAME_SIBLING_OFFSET=32\n")
    probs = []
    bhr.cores_check(probs, [0, 1, 2], nproc=64, path=str(bad))
    assert any("SMT sibling of game core 0" in p for p in probs)      # 32 builds on core 0's hyperthread
    assert any("GPU0_CPUS and GPU1_CPUS overlap" in p for p in probs)
    assert any("no GPU2_CPUS" in p for p in probs)                    # a GPU nvidia-smi lists but the map does not name: no silent default


def test_a_wrong_sibling_offset_is_caught_against_the_kernel_topology(tmp_path, monkeypatch):
    fake_sysfs(tmp_path)
    monkeypatch.setattr(bhr, "SYSFS", str(tmp_path))
    bad = tmp_path / "off.env"
    bad.write_text("GPU0_CPUS=0-1\nBUILD_CPUS=8-31,40-63\nGAME_SIBLING_OFFSET=16\n")
    probs = []
    bhr.cores_check(probs, [0], nproc=64, path=str(bad))
    assert any("GAME_SIBLING_OFFSET=16" in p for p in probs)


def test_no_core_default_survives_in_box_run_or_env_sh():
    # R6: three readers had three defaults (4N.., 8N.., cores.env); only cores.env remains
    for p in (BOX_RUN, ENV_SH, ROOT / "tools" / "box" / "filler" / "sync.sh"):
        t = p.read_text()
        assert not re.search(r"4\*N|8\*N|\$\(\(8\*gpu\)\)", t), p
    assert "nproc" not in re.search(r"BCPUS=\$\{BUILD_CPUS:-[^}]*\}", box_run.REMOTE).group(0)
    assert "BUILD_CPUS:-16-" not in box_run.REMOTE


def test_budget_fits_the_quota_and_a_map_sized_from_nproc_fails_loudly(tmp_path, monkeypatch):
    # R3: the old map assumed 64 CPUs; the quota is 30.72
    locks = tmp_path / "locks"
    locks.mkdir()
    monkeypatch.setattr(sup, "LOCKS", str(locks))
    shutil.copy(CORES_ENV, locks / "cores.env")
    probs, warns = [], []
    bhr.budget_check(probs, warns, 30.7)
    assert probs == [] and warns and "worst-case" in warns[0]         # 16 + 10 + 3 + 2.5 = 31.5 > 30.7 only with games at 1.25
    (locks / "cores.env").write_text(CORES_ENV.read_text().replace("BUILD_JOBS=16", "BUILD_JOBS=48"))   # the nproc-sized map
    probs = []
    bhr.budget_check(probs, [], 30.7)
    assert probs and "cgroup quota 30.7" in probs[0]


# --- GPU lock: spread, pins, tokens ---------------------------------------------------------------------------------------------------

PRELUDE = r'''
set -uo pipefail
BR=lane-a; SHA=abc1234; GPU=${GPU:-auto}; GOT=""; SB=""; SLOT=""; WANTF=""
LWANT=$GL_LOCKS/$BR.want; L=$WORK/lane; OUT=$WORK/out; mkdir -p "$GL_LOCKS" "$L/tmp" "$OUT"
GPU_SLOTS=2; GPU0_CPUS=0-1; GPU1_CPUS=2-3; GPU2_CPUS=4-5; GPU3_CPUS=6-7; GAME_SIBLING_OFFSET=32; GATE_GPU=3
nvidia-smi() { case "$*" in -L) printf 'GPU 0: f\nGPU 1: f\nGPU 2: f\nGPU 3: f\n';; *pci.bus_id*) echo 00000000:01:00.0;; *uuid*) echo GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa;; esac; }
gl_prefix() { GLP=(); }
'''
FAKE_LOCKS = r'''
declare -A HELD
lk_try()  { mkdir "$2.lockd" 2>/dev/null || return 1; HELD[$1]=$2; return 0; }
lk_free() { local f; for f in "$@"; do [ -n "${HELD[$f]:-}" ] && { rmdir "${HELD[$f]}.lockd" 2>/dev/null; unset "HELD[$f]"; }; done; }
take_other_lane() { GPU=${ASK:-auto}; GL_LABEL=x; take_lock; echo "TAKE gpu=$GOT slot=$SLOT core=$CORE mc2slot=$MC2_SLOT"; GOT=""; SB=""; SLOT=""; }   # keep the lock, forget it: another lane holds it
'''


def run_lock(tmp_path, body, env=None):
    script = tmp_path / "t.sh"
    script.write_text(PRELUDE + box_run.GPU_LOCK_LIB + FAKE_LOCKS + body, newline="\n")
    e = {"PATH": os.environ["PATH"], "WORK": str(tmp_path).replace("\\", "/"), "GL_LOCKS": str(tmp_path / "locks").replace("\\", "/"),
         "MC2_BOX_LOCK_POLL": "0.2", "SYSTEMROOT": os.environ.get("SYSTEMROOT", "")}
    e.update(env or {})
    return subprocess.run([BASH, str(script)], capture_output=True, text=True, timeout=120, env=e, **console_child.child_kwargs(redirected=True))


def takes(r):
    return [dict(kv.split("=") for kv in ln.split()[1:]) for ln in r.stdout.splitlines() if ln.startswith("TAKE ")]


@needs_bash
def test_lane_games_spread_over_the_gpus_slot_major(tmp_path):
    # R5: before, gpu0.s0..s2 filled before gpu1 was tried: three games on GPU 0, GPUs 1-3 idle
    r = run_lock(tmp_path, "EXCL=''\nfor i in 1 2 3 4 5 6; do take_other_lane; done")
    t = takes(r)
    assert [x["gpu"] for x in t[:3]] == ["0", "1", "2"], r.stdout + r.stderr   # 3 takes -> 3 different GPUs, never the gate GPU 3
    assert [(x["gpu"], x["slot"]) for x in t[3:]] == [("0", "1"), ("1", "1"), ("2", "1")]
    assert all(x["gpu"] != "3" for x in t)


@needs_bash
def test_slot_k_of_gpu_n_pins_one_whole_physical_core_and_its_sibling(tmp_path):
    # R4: before, one logical thread per game (and the PC's whole core per game is the parity target)
    r = run_lock(tmp_path, "EXCL=''\nfor i in 1 2 3 4 5 6; do take_other_lane; done")
    cores = {(x["gpu"], x["slot"]): x["core"] for x in takes(r)}
    assert cores == {("0", "0"): "0,32", ("1", "0"): "2,34", ("2", "0"): "4,36", ("0", "1"): "1,33", ("1", "1"): "3,35", ("2", "1"): "5,37"}, r.stdout + r.stderr
    assert all(x["mc2slot"] == x["slot"] for x in takes(r))             # R7: MC2_SLOT is exported, host_lease leaves the engine alone


@needs_bash
def test_an_exclusive_gate_row_gets_every_core_and_sibling_of_the_gate_gpu(tmp_path):
    # R11: gate and perf rows got one thread although they hold the whole GPU
    r = run_lock(tmp_path, "EXCL=1; take_other_lane", env={"MC2_BOX_GATE": "1"})
    t = takes(r)
    assert t and t[0]["gpu"] == "3" and t[0]["slot"] == "all" and t[0]["core"] == "6,38,7,39", r.stdout + r.stderr
    assert t[0]["mc2slot"] == "0"                                       # a number, never "all" (harness code int()s MC2_SLOT)


@needs_bash
def test_gpu_n_falls_back_to_the_least_loaded_gpu_when_n_already_has_a_game(tmp_path):
    # R5: lanes pass `--gpu 0`; without --gpu-strict a second one must not pile onto GPU 0 while GPU 1 idles
    r = run_lock(tmp_path, "EXCL=''; ASK=0; take_other_lane; take_other_lane")
    assert [x["gpu"] for x in takes(r)] == ["0", "1"], r.stdout + r.stderr
    r = run_lock(tmp_path / "s", "EXCL=''; ASK=0; take_other_lane; take_other_lane", env={"MC2_GPU_STRICT": "1"}) if (tmp_path / "s").mkdir() is None else None
    assert [(x["gpu"], x["slot"]) for x in takes(r)] == [("0", "0"), ("0", "1")]   # strict still insists


@needs_bash
def test_a_gpu_missing_from_the_core_map_is_an_error_not_a_default(tmp_path):
    r = run_lock(tmp_path, "EXCL=''; unset GPU2_CPUS; ASK=2; MC2_GPU_STRICT=1; take_other_lane")
    assert r.returncode == 77 and "has no GPU2_CPUS" in r.stdout, r.stdout + r.stderr


@needs_bash
def test_cpu_row_tokens_cap_concurrent_cpu_rows_then_run_anyway(tmp_path):
    body = r'''
CPU_ROW_TOKENS=2; MC2_BOX_CPUROW_WAIT_S=1; MC2_BOX_CPUROW_POLL=0.1
cr_acquire; echo "A=$CRK"
cr_acquire; echo "B=$CRK"
cr_acquire; echo "C=[$CRK]"
'''
    r = run_lock(tmp_path, body)
    assert "A=0" in r.stdout and "B=1" in r.stdout and "C=[]" in r.stdout and "CPU_ROW_WAIT" in r.stdout, r.stdout + r.stderr   # two tokens; the third waited the cap, then ran
    r = run_lock(tmp_path / "u", "CPU_ROW_TOKENS=0; cr_acquire; echo UNLIMITED") if (tmp_path / "u").mkdir() is None else None
    assert "UNLIMITED" in r.stdout                                      # an old cores.env without the key: no limit


def test_the_remote_half_still_parses_in_bash():
    if BASH is None:
        pytest.skip("needs bash")
    p = subprocess.run([BASH, "-n"], input=box_run.REMOTE.encode(), capture_output=True, **console_child.child_kwargs(redirected=True))
    assert p.returncode == 0, p.stderr.decode()
    p = subprocess.run([BASH, "-n", str(ENV_SH)], capture_output=True, **console_child.child_kwargs(redirected=True))
    assert p.returncode == 0, p.stderr.decode()


# --- host_lease on Linux ----------------------------------------------------------------------------------------------------------------

def test_host_lease_never_repins_a_box_engine_nor_uses_range_16(monkeypatch):
    from smoke_lib import host_lease
    assert "range(16)" not in (ROOT / "scripts" / "smoke_lib" / "host_lease.py").read_text()
    monkeypatch.setattr(host_lease.sys, "platform", "linux")
    monkeypatch.setenv("MC2_SLOT", "0")
    assert host_lease.apply_affinity(None) is None                      # box_run exported MC2_SLOT: a no-op, proc untouched
    seen = {}
    monkeypatch.setattr(os, "sched_setaffinity", lambda pid, cpus: seen.update(pid=pid, cpus=set(cpus)), raising=False)
    monkeypatch.setattr(os, "cpu_count", lambda: 64)
    host_lease._set_affinity(None, 123, (1 << 40) | (1 << 8))
    assert seen["cpus"] == {8, 40}                                      # cores above 15 survive


# --- box-health checks ------------------------------------------------------------------------------------------------------------------

@pytest.fixture
def box(tmp_path, monkeypatch):
    d = types.SimpleNamespace(proc=tmp_path / "proc", locks=tmp_path / "locks", w=tmp_path / "w")
    for p in (d.proc, d.locks, d.w):
        p.mkdir()
    monkeypatch.setattr(sup, "PROC", str(d.proc))
    monkeypatch.setattr(sup, "LOCKS", str(d.locks))
    monkeypatch.setattr(sup, "W", str(d.w))
    shutil.copy(CORES_ENV, d.locks / "cores.env")

    def add(pid, cmd, parent=1, allowed=None):
        p = d.proc / str(pid)
        p.mkdir(exist_ok=True)
        (p / "cmdline").write_bytes(cmd.replace(" ", "\0").encode() + b"\0")
        (p / "stat").write_text(f"{pid} (x) " + " ".join(["S", str(parent)] + ["0"] * 17 + ["777"]) + "\n")
        if allowed is not None:
            (p / "status").write_text(f"Name:\tx\nCpus_allowed_list:\t{allowed}\n")
    d.add = add
    return d


def test_the_sum_of_running_ninja_j_is_checked_against_build_jobs(box):
    # R1: two `ninja -j30` at once
    box.add(10, "ninja -C build64-ninja -j8 mc2")
    box.add(11, "ninja -C build64-ninja -j8 mc2")
    box.add(12, "bash -c cd x && ninja -C build64-tests -j30")        # a shell that merely mentions ninja is not a ninja
    probs = []
    assert bhr.ninja_width(probs) == 16 and probs == []
    box.add(13, "ninja -C build64-ninja -j30 mc2")
    assert bhr.ninja_width(probs) == 46 and probs and "BUILD_JOBS 16" in probs[0]


def test_a_game_engine_must_sit_inside_its_gpus_cores(box):
    # R7: box-lane-06's harness on core 0 had its engine at 4-7 (another GPU's cores)
    (box.locks / "gpu0.s0.owner").write_text("100 lane sha t\n")
    (box.locks / "gpu1.s0.owner").write_text("101 lane sha t\n")
    box.add(100, "bash /workspace/lanes/.box_lane_a.sh")
    box.add(101, "bash /workspace/lanes/.box_lane_b.sh")
    box.add(200, "./mc2 --profile stock", parent=100, allowed="0,32")        # inside GPU 0
    box.add(201, "./mc2 --profile stock", parent=101, allowed="4-7")         # GPU 1's engine on GPU 2/3's cores
    box.add(202, "./mc2 --headless", parent=1, allowed="8-31,40-63")         # a headless row: no owner above it, ignored
    probs, warns = [], []
    assert bhr.engine_affinity(probs, warns) == 1
    assert len(probs) == 1 and "engine pid 201" in probs[0] and "GPU 1" in probs[0] and not warns


def test_an_engine_with_one_thread_is_a_warning(box):
    (box.locks / "gpu0.s0.owner").write_text("100 lane sha t\n")
    box.add(100, "bash x")
    box.add(200, "./mc2", parent=100, allowed="0")
    probs, warns = [], []
    bhr.engine_affinity(probs, warns)
    assert probs == [] and warns and "1 thread" in warns[0]


def gpu_doc(held):
    return [{"index": g, "slots": [{"locked": True, "filler": False}] * n + [{"locked": False, "filler": False}] * (2 - n)} for g, n in held.items()]


def test_packed_games_are_a_warning_and_a_spread_is_not(box):
    warns = []
    assert bhr.game_spread(gpu_doc({0: 2, 1: 0, 2: 0, 3: 0}), warns) == {0: 2, 1: 0, 2: 0}   # GPU 3 is the gate GPU
    assert warns and "packed" in warns[0]
    warns = []
    bhr.game_spread(gpu_doc({0: 1, 1: 1, 2: 1, 3: 0}), warns)
    assert warns == []
    bhr.game_spread(gpu_doc({0: 2, 1: 2, 2: 1, 3: 0}), warns)
    assert warns == []


def test_a_detached_setsid_job_is_not_an_orphan(box, tmp_path):
    # R9: every healthy detached job has ppid 1 (setsid -f); eleven of them were reported as "orphan lane builds"
    import time
    job = tmp_path / "jobs" / "detached-aaa"
    job.mkdir(parents=True)
    (job / "run.log").write_text("building\n")
    (job / "lock").write_text("")
    cmd = f"bash -c SCRIPT box-job {job} /workspace/lanes/detached-aaa/out/aaa bash {job}/.box_lane_detached-aaa.sh 0 detached-aaa"
    box.add(300, cmd)
    box.add(301, "ninja -C build64-ninja -j8 mc2", parent=300)
    now = time.time()
    assert bhr.real_orphan(box_cmd(box, 300), now) is False            # recent log, live child, no rc: healthy
    old = now - bhr.ORPHAN_STALE_S - 60
    os.utime(job / "run.log", (old, old))
    assert bhr.real_orphan(box_cmd(box, 300), now) is True             # no rc and the log quiet longer than the row timeout + 30 min
    (job / "rc").write_text("0\n")
    assert bhr.real_orphan(box_cmd(box, 300), now) is False            # finished
    w = []
    bq = bhr.build_queue(now, w)
    assert bq["orphans"] == [] and not any("orphan" in x for x in w)


def box_cmd(box, pid):
    return sup.cmdline(pid)


def test_a_blocking_lane_script_reparented_to_init_is_still_an_orphan(box):
    import time
    box.add(400, "bash /workspace/lanes/.box_lane_lost.sh 0 lost")
    w = []
    assert bhr.build_queue(time.time(), w)["orphans"] == [{"lane": "lost", "pid": 400}]


def test_installed_cores_env_must_equal_the_deployed_copy(box):
    cur = box.w / "mc2-box" / "current"
    cur.mkdir(parents=True)
    shutil.copy(CORES_ENV, cur / "cores.env")
    warns = []
    assert bhr.cores_drift(warns) is True and warns == []
    (box.locks / "cores.env").write_text(CORES_ENV.read_text().replace("GATE_GPU=3", "GATE_GPU=0"))
    assert bhr.cores_drift(warns) is False and "differs from the deployed" in warns[0]


def test_psi_and_throttle_hold_back_only_lane_admission(box, tmp_path, monkeypatch):
    psi = tmp_path / "psi"
    psi.write_text("some avg10=53.00 avg60=51.00 avg300=43.00 total=1\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=0\n")
    monkeypatch.setattr(bhr, "PSI", str(psi))
    assert bhr.psi_some_avg60() == 51.0
    trend = str(box.w / "health-cpu-trend.json")   # the path cpu() uses
    assert bhr.throttle_trend(1000.0, 1000, 10, trend) is None                    # first sample: nothing to compare
    assert bhr.throttle_trend(1100.0, 2000, 50, trend) == 0.04                    # 40 throttled of 1000 periods in 100 s: 4 % > 2 %
    cg = tmp_path / "cg"
    cg.mkdir()
    (cg / "cpu.max").write_text("3071999 100000\n")
    (cg / "cpu.stat").write_text("nr_periods 3000\nnr_throttled 100\nthrottled_usec 1\n")
    monkeypatch.setattr(bhr, "CGROUP", str(cg))
    monkeypatch.setattr(os, "getloadavg", lambda: (55.0, 1.0, 1.0), raising=False)
    for name in ("gpus", "filler", "supervisor", "disk", "cores_check", "ninja_width", "engine_affinity", "corrected", "starvation", "queued_lane_rows", "cores_drift", "toolchain", "rows", "filler_rows"):
        monkeypatch.setattr(bhr, name, lambda *args: [])
    for purpose in ("merge", "lane"):
        doc = bhr.build(now=1200.0, purpose=purpose)
        assert doc["ok"] == (purpose == "merge"), doc
        for message in ("cpu pressure", "cgroup throttling", "load 55"):
            assert any(message in p for p in doc["pressure"])


def test_cgroup_pressure_overrides_host_wide_load_and_psi(box, tmp_path, monkeypatch):
    # 12-10: the host (other tenants) was at load 40 / PSI 35 % while our cgroup was idle: lane admission was refused as BOX_INFRA for hours
    cg = tmp_path / "cg2"
    cg.mkdir()
    (cg / "cpu.max").write_text("3071999 100000\n")
    (cg / "cpu.stat").write_text("nr_periods 3000\nnr_throttled 0\nthrottled_usec 0\n")
    (cg / "cpu.pressure").write_text("some avg10=0.00 avg60=0.10 avg300=0.40 total=1\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=0\n")
    host = tmp_path / "hostpsi"
    host.write_text("some avg10=53.00 avg60=51.00 avg300=43.00 total=1\n")
    monkeypatch.setattr(bhr, "PSI", "")
    monkeypatch.setattr(bhr, "HOST_PSI", str(host))
    monkeypatch.setattr(bhr, "CGROUP", str(cg))
    monkeypatch.setattr(os, "getloadavg", lambda: (55.0, 1.0, 1.0), raising=False)
    assert bhr.psi_some_avg60() == 0.1
    for name in ("gpus", "filler", "supervisor", "disk", "cores_check", "ninja_width", "engine_affinity", "corrected", "starvation", "queued_lane_rows", "cores_drift", "toolchain", "rows", "filler_rows"):
        monkeypatch.setattr(bhr, name, lambda *args: [])
    for purpose in ("merge", "lane"):
        doc = bhr.build(now=1200.0, purpose=purpose)
        assert doc["ok"], doc
        assert not any("load 55" in p for p in doc["pressure"])
    (cg / "cpu.pressure").write_text("")   # no cgroup PSI: the host-wide file is the fallback and still blocks lanes
    assert bhr.psi_some_avg60() == 51.0
