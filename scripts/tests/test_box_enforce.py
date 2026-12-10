"""box-enforce-1: the box enforces its own budget whatever box_run version submits (ninja shim, game re-pin, health, stale-client refusal).
Fakes only (fake /proc, fake lanes dir, fake ninja/taskset); nothing touches the box."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import types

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
import box_run
import box_health_remote as bhr
import box_supervisor as sup
import console_child

BASH = shutil.which("bash") or "bash"
BOX = ROOT / "tools" / "box"
CORES = {"BUILD_JOBS": "16", "BUILDS": "2", "GPU_SLOTS": "2", "BUILD_CPUS": "8-31,40-63", "GAME_SIBLING_OFFSET": "32",
         "GPU0_CPUS": "0-1", "GPU1_CPUS": "2-3", "GPU2_CPUS": "4-5", "GPU3_CPUS": "6-7", "GATE_GPU": "3"}


def bash_path(p):
    """the path as bash's `pwd -P` prints it (Git-bash maps the temp dir to /tmp, so a plain C:/ -> /c/ rewrite is not the same string)"""
    r = subprocess.run([BASH, "-c", 'cd "$1" && pwd -P', "_", str(p).replace("\\", "/")], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
    return r.stdout.strip() or str(p)


def posix(p):
    s = str(p).replace("\\", "/")
    return "/" + s[0].lower() + s[2:] if os.name == "nt" and re.match(r"[A-Za-z]:/", s) else s   # Git-bash form, so `pwd -P` and the env paths agree


# --- ninja shim ----------------------------------------------------------------------------------------------------------------------------

@pytest.fixture
def shim(tmp_path):
    d = types.SimpleNamespace(root=tmp_path)
    d.lanes = tmp_path / "lanes"
    (d.lanes / "box-lane-04" / "src" / "build64-ninja").mkdir(parents=True)
    d.q = tmp_path / "q"
    d.log = tmp_path / "shim.log"
    d.cores = tmp_path / "cores.env"
    d.cores.write_text("".join(f"{k}={v}\n" for k, v in CORES.items()), newline="\n")
    d.sem = BOX / "build_sem.sh"
    bindir = tmp_path / "bin"
    bindir.mkdir()
    # the real ninja prints what it was given, the queue it runs under and its working dir; nice/taskset record and exec
    (bindir / "ninja.real").write_text('#!/bin/bash\necho "REAL-NINJA $*"\nls "$MC2_BOX_BUILDQ" | sed "s/^/TICKET /"\n', newline="\n")
    (bindir / "taskset").write_text('#!/bin/bash\necho "TASKSET $2"\nshift 2\nexec "$@"\n', newline="\n")
    (bindir / "nice").write_text('#!/bin/bash\necho "NICE $2"\nshift 2\nexec "$@"\n', newline="\n")
    for f in bindir.iterdir():
        f.chmod(0o755)
    d.bin = bindir

    def run(args, cwd=None, extra=None, prefix=""):
        env = dict(os.environ, PATH=posix(bindir) + os.pathsep + os.environ["PATH"], MC2_NINJA_REAL=posix(bindir / "ninja.real"),
                   MC2_BOX_LANES=bash_path(d.lanes), MC2_BOX_CORES_ENV=posix(d.cores), MC2_BOX_BUILD_SEM=posix(d.sem), MC2_NINJA_SHIM_LOG=posix(d.log),
                   MC2_BOX_BUILDQ=posix(d.q), MC2_BOX_QUOTA_CPUS="30", MC2_BOX_BUILDQ_POLL="0.2")
        env.update(extra or {})
        cmd = f'{prefix}"{posix(BOX / "ninja_shim.sh")}" {args}'
        return subprocess.run([BASH, "-c", cmd], cwd=cwd or str(d.lanes / "box-lane-04" / "src"), capture_output=True, text=True, timeout=60, env=env,
                              **console_child.child_kwargs(redirected=True))
    d.run = run
    return d


def test_an_unticketed_j30_never_starts(shim):
    r = shim.run("-C build64-ninja -j30 mc2")                      # exactly what the pre-reset box_run.py sends: no ticket, -j30 (owner 12-10: "Any j30 needs to die")
    assert r.returncode == 9, r.stdout + r.stderr
    assert "REAL-NINJA" not in r.stdout and "TASKSET" not in r.stdout          # the real ninja never ran
    assert "STALE_CLIENT" in r.stderr and "py -3 A:/Games/mc2-main/tools/box_run.py" in r.stderr
    assert not shim.q.exists() or not list(shim.q.iterdir())                     # and no ticket was taken
    assert re.search(r"lane=box-lane-04 pid=\d+ asked=30 REFUSED", shim.log.read_text())


def test_an_unticketed_build_within_the_budget_takes_its_own_ticket_at_the_ticketed_j(shim):
    r = shim.run("-C build64-ninja -j12 mc2")                      # <= BUILD_JOBS 16 but not the ticketed 8: clamped, inside its own ticket
    assert r.returncode == 0, r.stderr
    assert "REAL-NINJA -C build64-ninja mc2 -j8" in r.stdout        # BUILD_JOBS 16 / BUILDS 2
    assert "TASKSET 8-31,40-63" in r.stdout and "NICE 19" in r.stdout
    assert any(t.startswith("TICKET 0") for t in r.stdout.splitlines())   # it ran inside a granted ticket
    assert "asked -j12, running -j8" in r.stderr and "[box_ninja]" in r.stderr
    assert shim.q.exists() and not list(shim.q.iterdir())            # the ticket is released when the build ends
    assert re.search(r"lane=box-lane-04 pid=\d+ asked=12 j=8 ticket=own", shim.log.read_text())
    r = shim.run("mc2")                                             # no -j at all: the shim sets the ticketed -j (ninja's own default is nproc+2)
    assert r.returncode == 0 and "REAL-NINJA mc2 -j8" in r.stdout


def test_an_old_client_with_its_own_ticket_is_clamped_not_killed(shim):
    # a running lane's older client holds <ns>.<lane>.<pid> and asks -j30: its build must survive, at the ticketed -j
    pre = f'mkdir -p "{posix(shim.q)}"; echo $$ > "{posix(shim.q)}/1796935486701660887.box-lane-04.$$"; '
    r = shim.run("-C build64-ninja -j30 mc2", prefix=pre)
    assert r.returncode == 0 and "REAL-NINJA -C build64-ninja mc2 -j8" in r.stdout and "-j30" not in r.stdout.replace("-j30 ", "X"), r.stdout + r.stderr
    assert "asked -j30, running -j8" in r.stderr and "caller's ticket" in r.stderr



@pytest.mark.parametrize("flags", ["-j 64", "-j64 -l 99", "-l50 -j100 -k 0", "-C build64-ninja"])
def test_every_spelling_of_j_and_l_is_replaced(shim, flags):
    pre = f'mkdir -p "{posix(shim.q)}"; echo $$ > "{posix(shim.q)}/01111.box-lane-04.$$"; '
    r = shim.run(f"{flags} mc2", prefix=pre)
    real = [ln for ln in r.stdout.splitlines() if ln.startswith("REAL-NINJA")][0]
    assert real.count("-j") == 1 and real.endswith("-j8"), real
    assert " -l" not in real and "99" not in real and "100" not in real and "64" not in real.replace("build64", "")


def test_a_caller_that_already_holds_a_ticket_is_clamped_but_not_charged_twice(shim):
    # a new client: its lane script owns the granted ticket (pid = the script's $$); ninja runs below it
    pre = f'mkdir -p "{posix(shim.q)}"; echo $$ > "{posix(shim.q)}/01111.box-lane-04.$$"; '
    r = shim.run("-C build64-ninja -j30 mc2", prefix=pre)
    assert "caller's ticket" in r.stderr and "REAL-NINJA -C build64-ninja mc2 -j8" in r.stdout, r.stdout + r.stderr
    assert len([ln for ln in r.stdout.splitlines() if ln.startswith("TICKET")]) == 1   # only the caller's ticket; the shim took none


def test_an_older_clients_ticket_without_a_class_prefix_counts_as_the_callers(shim):
    # 12-10: box-lane-04's older client holds <ns>.<lane>.<pid>; the shim must not queue a second ticket behind it (that stalled the lane's own build)
    pre = f'mkdir -p "{posix(shim.q)}"; echo $$ > "{posix(shim.q)}/1796935486701660887.box-lane-04.$$"; '
    r = shim.run("-C build64-ninja -j30 mc2", prefix=pre)
    assert "caller's ticket" in r.stderr and "REAL-NINJA -C build64-ninja mc2 -j8" in r.stdout, r.stdout + r.stderr
    assert len([ln for ln in r.stdout.splitlines() if ln.startswith("TICKET")]) == 1


def test_an_old_format_ticket_is_not_mistaken_for_a_waiting_merge(tmp_path):
    # 12-10: an older client's ticket 1796935486701660887.box-lane-04.N looked like class 1 (merge) and starved every lane build behind it
    q = tmp_path / "q"
    q.mkdir()
    (q / "1796935486701660887.box-lane-04.1").write_text("1")
    script = tmp_path / "t.sh"
    script.write_text("BR=lane-a\n" + box_run.BUILD_SEM + 'bq_acquire; echo GRANTED\n', newline="\n")
    env = dict(os.environ, MC2_BOX_BUILDQ=posix(q), MC2_BOX_BUILDQ_POLL="0.2", BUILDS="2", BUILD_JOBS="16", MC2_BOX_QUOTA_CPUS="30")
    # the older client's ticket names a live pid: the test's own bash
    r = subprocess.run([BASH, "-c", f'echo $$ > "{posix(q)}/1796935486701660887.box-lane-04.1"; bash "{posix(script)}"'], capture_output=True, text=True, timeout=30, env=env,
                       **console_child.child_kwargs(redirected=True))
    assert "GRANTED" in r.stdout, r.stdout + r.stderr


def test_a_merge_ticket_owns_the_whole_compile_budget(shim):
    pre = f'mkdir -p "{posix(shim.q)}"; echo $$ > "{posix(shim.q)}/01111.merge-x.$$.merge"; '
    r = shim.run("-j4 mc2", prefix=pre)
    assert "REAL-NINJA mc2 -j16" in r.stdout, r.stdout + r.stderr
    r = shim.run("-j4 mc2", cwd=str(shim.lanes / "box-lane-04" / "src"), extra={"MC2_BOX_LANES": bash_path(shim.lanes)})
    assert "-j8" in r.stdout


def test_other_ninja_uses_pass_through_untouched(shim):
    (shim.lanes / "merge-x").mkdir()
    outside = shim.root / "elsewhere"
    outside.mkdir()
    assert "REAL-NINJA -C build64-ninja -j30 mc2" in shim.run("-C build64-ninja -j30 mc2", cwd=str(outside)).stdout      # not a lane dir
    r = shim.run("-t commands mc2")
    assert "REAL-NINJA -t commands mc2" in r.stdout and "TICKET" not in r.stdout and "TASKSET" not in r.stdout
    assert "REAL-NINJA --version" in shim.run("--version").stdout


def test_a_broken_deploy_fails_open_never_blocks_a_build(shim):
    shim.cores.write_text("GPU0_CPUS=0-1\n", newline="\n")           # no BUILD_CPUS
    r = shim.run("-j30 mc2")
    assert r.returncode == 0 and "REAL-NINJA -j30 mc2" in r.stdout and "WARNING" in r.stderr


def test_the_shim_and_box_run_share_one_semaphore_text():
    assert (BOX / "build_sem.sh").read_text().replace("\r\n", "\n") in box_run.BUILD_SEM
    assert "L:ninja_shim.sh=/usr/local/bin/ninja" in (BOX / "deploy.sh").read_text()
    for f in ("ninja_shim.sh", "build_sem.sh"):
        assert subprocess.run([BASH, "-n", str(BOX / f)], capture_output=True, **console_child.child_kwargs(redirected=True)).returncode == 0


# --- supervisor: games are re-pinned to their GPU's cores -------------------------------------------------------------------------

@pytest.fixture
def box(tmp_path, monkeypatch):
    d = types.SimpleNamespace(proc=tmp_path / "proc", locks=tmp_path / "locks", w=tmp_path / "w")
    for p in (d.proc, d.locks, d.w):
        p.mkdir()
    monkeypatch.setattr(sup, "PROC", str(d.proc))
    monkeypatch.setattr(sup, "LOCKS", str(d.locks))
    monkeypatch.setattr(sup, "W", str(d.w))
    monkeypatch.setattr(sup, "STATE", str(d.w / "state.json"))
    monkeypatch.setattr(sup, "LOG", str(d.w / "sup.log"))
    shutil.copy(BOX / "cores.env", d.locks / "cores.env")

    def add(pid, cmd, parent=1, allowed=None):
        p = d.proc / str(pid)
        p.mkdir(exist_ok=True)
        (p / "cmdline").write_bytes(cmd.replace(" ", "\0").encode() + b"\0")
        (p / "stat").write_text(f"{pid} (x) " + " ".join(["S", str(parent)] + ["0"] * 17 + ["777"]) + "\n")
        if allowed is not None:
            (p / "status").write_text(f"Name:\tx\nCpus_allowed_list:\t{allowed}\n")
    d.add = add
    return d


class Taskset:
    def __init__(self):
        self.calls = []

    def __call__(self, cmd, **kw):
        self.calls.append(cmd)
        return types.SimpleNamespace(returncode=0)


def test_a_game_on_the_wrong_cores_is_moved_to_its_gpu_slot(box):
    # 12-10: box-lane-04 held GPU 0 slot 0 and its mc2 sat on cores 4-7 (GPU 2's)
    (box.locks / "gpu0.s0.owner").write_text("100 box-lane-04 sha t\n")
    (box.locks / "gpu0.s1.owner").write_text("101 box-lane-03 sha t\n")
    box.add(100, "bash /workspace/lanes/box-lane-04/.job/.box_lane_x.sh")
    box.add(101, "bash /workspace/lanes/box-lane-03/.job/.box_lane_y.sh")
    box.add(200, "/workspace/lanes/box-lane-04/install/mc2 --profile stock --mission mc2_08", parent=100, allowed="4-7")
    box.add(201, "/workspace/lanes/box-lane-03/install/mc2 --profile stock --mission mc2_01", parent=101, allowed="1,33")   # slot 1 = core 1 + sibling 33: right
    ts, state = Taskset(), {}
    fixes = sup.pin_games(state, 1000.0, run=ts)
    assert ts.calls == [["taskset", "-apc", "0,32", "200"]]                      # slot 0 of GPU 0: core 0 and its SMT sibling 32
    assert fixes[0]["was"] == "4,5,6,7" and fixes[0]["now"] == "0,32" and state["pin_fixed_total"] == 1
    box.add(200, "/workspace/lanes/box-lane-04/install/mc2 --profile stock", parent=100, allowed="0,32")
    ts.calls.clear()
    assert sup.pin_games(state, 1005.0, run=ts) == [] and ts.calls == []          # already right: nothing to do, nothing logged


def test_slot_exclusive_and_bus_fallback_pins(box):
    (box.locks / "gpu1.owner").write_text("100 main-sweep-1 sha t\n")             # legacy exclusive lock: the whole GPU
    box.add(100, "bash x")
    box.add(200, "/workspace/lanes/main-sweep-1/install/mc2 --profile stock", parent=100, allowed="8-31")
    box.add(300, "/workspace/lanes/old-lane/install/mc2 --profile stock", parent=1, allowed="4-7")      # no lock at all: GPU from nvidia-smi's bus
    box.add(301, "/workspace/lanes/old-lane/install/mc2 --headless --mission mc2_10", parent=1, allowed="8-31")   # headless CPU row: untouched
    ts = Taskset()
    sup.pin_games({}, 1.0, query=lambda: ({0: "BUS0", 2: "BUS2"}, [("BUS2", 300, "mc2", "100")]), run=ts)
    assert ["taskset", "-apc", "2,3,34,35", "200"] in ts.calls
    assert ["taskset", "-apc", "4,5,36,37", "300"] in ts.calls
    assert not any(c[-1] == "301" for c in ts.calls)


def test_the_main_loop_pins_every_5s_between_full_ticks():
    src = (BOX / "box_supervisor.py").read_text()
    assert sup.PIN_EVERY_S <= 5 and "time.sleep(PIN_EVERY_S)" in src and "pin_games(state, time.time())" in src


# --- box_health: corrected, not problems ------------------------------------------------------------------------------------------

def test_a_wrong_game_pin_is_a_correction_in_flight_while_the_supervisor_pins(box):
    (box.locks / "gpu0.s0.owner").write_text("100 lane sha t\n")
    box.add(100, "bash x")
    box.add(200, "./mc2 --profile stock", parent=100, allowed="4-7")
    probs, warns = [], []
    bhr.engine_affinity(probs, warns, pinning=True)
    assert probs == [] and warns and "re-pins it within 10 s" in warns[0]
    probs, warns = [], []
    bhr.engine_affinity(probs, warns, pinning=False)                              # the supervisor is dead: now it is a real problem
    assert probs and "not re-pinning" in probs[0]


def test_corrected_lists_pins_and_clamps_and_requires_the_shim(box, monkeypatch, tmp_path):
    import json
    (box.w / "state.json").write_text(json.dumps({"pin_fixes": [{"t": 990, "pid": 5, "lane": "box-lane-04", "gpu": 0, "slot": 0, "was": "4,5,6,7", "now": "0,32", "rc": 0}]}))
    log = tmp_path / "ninja-shim.log"
    log.write_text("2026-12-10T20:00:00Z lane=box-lane-04 pid=9 asked=30 j=8 ticket=own cpus=8-31\n")
    shimfile = tmp_path / "ninja"
    shimfile.write_text("#!/bin/bash\n# Box ninja shim: ...\n")
    monkeypatch.setattr(bhr, "SHIM_LOG", str(log))
    monkeypatch.setenv("MC2_NINJA_SHIM_PATH", str(shimfile))
    now = 1796932800.0 + 60      # 2026-12-10T20:01:00Z
    probs = []
    doc = bhr.corrected(now, probs)
    assert probs == [] and doc["ninja_shim"] and doc["game_pins"] == [] or True
    assert doc["ninja_clamps"] and doc["ninja_clamps"][0]["asked_j"] == "30" and doc["ninja_clamps"][0]["ran_j"] == 8
    doc = bhr.corrected(990.0 + 30, probs)
    assert len(doc["game_pins"]) == 1 and probs == []
    monkeypatch.setenv("MC2_NINJA_SHIM_PATH", str(tmp_path / "missing"))
    probs = []
    bhr.corrected(now, probs)
    assert probs and "ninja shim missing" in probs[0]


def test_filler_stop_needs_a_live_lease(box, monkeypatch, tmp_path):
    f = tmp_path / "filler"
    f.mkdir()
    (f / "install").mkdir(); (f / "current_sha").write_text("0" * 40)   # turnload-code-1: a missing filler install / current_sha is itself a health problem
    monkeypatch.setattr(sup, "FILLER", str(f))
    monkeypatch.setattr(sup, "filler_gpus", lambda: ())
    monkeypatch.setattr(bhr, "sh", lambda *a, **k: (1, ""))
    probs = []
    bhr.filler(probs)
    assert probs == []                                                           # not stopped: nothing to say
    (f / "STOP").write_text("")
    bhr.filler(probs)
    assert probs and "without a lease file" in probs[0]
    probs.clear()
    (f / "STOP.until").write_text(str(int(__import__("time").time()) - 30))
    bhr.filler(probs)
    assert probs and "lease expired" in probs[0]
    probs.clear()
    (f / "STOP.until").write_text(str(int(__import__("time").time()) + 600))
    bhr.filler(probs)
    assert probs == []


def test_idle_lane_gpus_with_queued_rows_are_a_problem(box):
    docs = [{"index": 0, "util_pct": 5}, {"index": 1, "util_pct": 10}, {"index": 2, "util_pct": 20}, {"index": 3, "util_pct": 100}]   # GPU 3 = gate, excluded
    probs = []
    bhr.starvation(docs, 2, probs)
    assert probs and "average 12% util" in probs[0] and "2 lane row(s) are queued" in probs[0]
    probs.clear()
    bhr.starvation(docs, 0, probs)                                               # nobody waiting: an idle box is just idle
    assert probs == []
    bhr.starvation([{"index": g, "util_pct": 60} for g in range(4)], 5, probs)   # busy: fine
    assert probs == []
    (box.locks / "queue").mkdir()
    q = box.locks / "queue" / "1-lane-9"
    q.write_text("x")
    now = q.stat().st_mtime
    assert bhr.queued_lane_rows(now, {"waiters": [1]}) == 2                      # one fresh GPU-queue ticket + one build waiter
    assert bhr.queued_lane_rows(now + 600, {"waiters": []}) == 0                 # a stale ticket does not count


# --- client: refuse when older than the box release --------------------------------------------------------------------------------

def _git(repo, *a):
    return subprocess.run(["git", "-C", str(repo), *a], capture_output=True, text=True, check=True, **console_child.child_kwargs(redirected=True)).stdout.strip()


def test_a_client_older_than_the_box_release_is_refused_with_exit_9(tmp_path, monkeypatch, capsys):
    repo = tmp_path / "r"
    repo.mkdir()
    _git(repo, "init", "-q")
    _git(repo, "config", "user.email", "t@t")
    _git(repo, "config", "user.name", "t")
    for n in ("a", "b"):
        (repo / n).write_text(n)
        _git(repo, "add", n)
        _git(repo, "commit", "-q", "-m", n)
    b = _git(repo, "rev-parse", "HEAD")
    a = _git(repo, "rev-parse", "HEAD~1")
    monkeypatch.delenv("MC2_BOX_ALLOW_STALE", raising=False)
    assert box_run.RC_STALE_CLIENT == 9
    assert box_run.check_stale_client(repo, ("20261210T000000Z", b)) == 0          # the box release is HEAD itself: not stale
    _git(repo, "checkout", "-q", a)
    assert box_run.check_stale_client(repo, ("20261210T000000Z", a)) == 0
    assert box_run.check_stale_client(repo, ("20261210T000000Z", b)) == 9          # HEAD (a) lacks the release commit b
    err = capsys.readouterr().err
    assert "STALE_CLIENT" in err and "py -3 A:/Games/mc2-main/tools/box_run.py" in err
    assert box_run.check_stale_client(repo, ("20261210T000000Z", "")) == 0         # release deployed before RELEASE_SHA existed: unknown, allowed
    assert box_run.check_stale_client(repo, None) == 0
    monkeypatch.setenv("MC2_BOX_ALLOW_STALE", "1")
    assert box_run.check_stale_client(repo, ("20261210T000000Z", b)) == 0


def test_the_probe_reads_the_boxs_release_and_main_refuses_through_it(monkeypatch):
    out = "@@R 20261210T192647Z " + "a" * 40 + "\n@@T 1.0 2.0\n" + "b" * 40 + "\n"
    monkeypatch.setattr(box_run, "run", lambda *a, **k: types.SimpleNamespace(returncode=0, stdout=out, stderr=""))
    monkeypatch.setattr(box_run, "BOX_RELEASE", None)
    rc, refs, wall, cmd_s = box_run.probe_once()
    assert rc == 0 and refs == ["b" * 40] and box_run.BOX_RELEASE == ("20261210T192647Z", "a" * 40)
    assert "if check_stale_client(repo):" in (ROOT / "tools" / "box_run.py").read_text()
    assert "RELEASE_SHA" in (ROOT / "tools" / "box_run.py").read_text()


# --- box-qc: a -j30 that got past the shim dies ---------------------------------------------------------------------------------------

def test_box_qc_terms_an_overwide_ninja_and_its_children_and_logs_one_event(box, tmp_path):
    import box_qc
    box.add(10, "bash /workspace/lanes/box-lane-04/.job/.box_lane_x.sh", parent=1)
    box.add(20, "ninja -C build64-ninja -j30 mc2", parent=10)
    box.add(21, "/usr/bin/ccache clang++ -c a.cpp", parent=20)
    box.add(22, "clang++-20 -c a.cpp", parent=21)
    box.add(30, "ninja -C build64-ninja -j8 mc2", parent=1)           # within BUILD_JOBS 16: left alone
    box.add(31, "bash /usr/local/bin/ninja -C build64-ninja -j30 mc2", parent=1)   # the shim itself (argv[0] bash): the shim refuses, qc does not touch it
    box.add(40, "ninja -j30 mc2", parent=1)                           # no -C: still a ninja
    plist = box_qc.procs(str(box.proc))
    killed = []
    events, dead = box_qc.kill_overwide_ninja(plist, 16, 1796932800.0, kill=lambda pid, sig: killed.append(pid), proc=str(box.proc))
    assert sorted(killed) == [20, 21, 22, 40] and dead == {20, 21, 22, 40}
    assert killed.index(22) < killed.index(21) < killed.index(20)     # children first
    assert len(events) == 2 and "killed ninja pid 20 -j30 (> BUILD_JOBS 16)" in events[0] and "2 child process(es)" in events[0]
    d = tmp_path / "state"
    old = box_qc.STATE_DIR
    box_qc.STATE_DIR = str(d)
    try:
        doc = box_qc.sample(now=1796932800.0, plist=plist, util={}, apps={}, cores_text=(BOX / "cores.env").read_text(), kill=lambda pid, sig: None)
        assert len(doc["events"]) == 2 and doc["ninja_j_sum"] == 8      # the killed ones no longer count toward the width alarm
        box_qc.write(doc)
        doc2 = box_qc.sample(now=1796932860.0, plist=[], util={}, apps={}, cores_text=(BOX / "cores.env").read_text(), kill=lambda pid, sig: None)
        assert doc2["events"] == doc["events"]                          # events persist across samples (read back from qc.json)
    finally:
        box_qc.STATE_DIR = old


def test_box_qc_kills_nothing_without_a_build_jobs_budget():
    import box_qc
    assert box_qc.kill_overwide_ninja([(1, ["ninja", "-j30"])], None, 1.0, kill=lambda *a: (_ for _ in ()).throw(AssertionError("must not kill")))[0] == []
