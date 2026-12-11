"""Box hygiene: BOX address file, disk guard (BOX_INFRA), lane cleanup, STATUS.json, core map, GPU fallback, row log names, hooks.
No box, no ssh: the remote bash snippets run under local bash with a fake df; ssh callers are mocked."""
import importlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

import pytest

pytestmark = pytest.mark.timeout(120)  # bound shell fixtures and reap their descendants via the repo watchdog

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "box" / "filler"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run
import console_child
import gate_hosts

BOX = ROOT / "tools" / "box"
BASH = shutil.which("bash") or "bash"   # not a bare "bash": on Windows CreateProcess finds the WSL launcher, which mangles $ in -c text


def bash(script, env=None, **kw):
    # Never pass the script as a -c argument: Git Bash's MSYS2 runtime parses the CreateProcess command line
    # itself, and its parser corrupts escaped quotes and truncates the argument once its quote tracking
    # desyncs (the ~10 KB lane_cleanup preamble died at 8186 chars: "unexpected EOF while looking for
    # matching `'`'), while a reference MSVCRT parse of the same command line is exact. Hand it to bash
    # as a file instead; the file path is a short, clean argument.
    fd, path = tempfile.mkstemp(prefix="mc2bash-", suffix=".sh")
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="") as f:
            f.write(script)
        return subprocess.run([BASH, path], capture_output=True, text=True, env={**os.environ, **(env or {})},
                              **console_child.child_kwargs(redirected=True, **kw))
    finally:
        os.unlink(path)


def between(text, a, b):
    i = text.index(a)
    return text[i:text.index(b, i) + len(b)]


# --- BOX address file ---------------------------------------------------------------------------------------------

def test_box_file_parsed_and_comments_skipped(tmp_path):
    f = tmp_path / "BOX"
    f.write_text("# comment\nhost=root@1.2.3.4\nport=999\nkey=C:/k/id\n")
    assert box_run.load_box_config(f) == {"host": "root@1.2.3.4", "port": "999", "key": "C:/k/id"}


def test_missing_box_file_falls_back_to_constants(tmp_path):
    assert box_run.load_box_config(tmp_path / "nope") == {}


def test_precedence_env_then_file_then_constants(tmp_path, monkeypatch):
    f = tmp_path / "BOX"
    f.write_text("host=root@file\nport=111\n")
    monkeypatch.setenv("MC2_BOX_FILE", str(f))
    monkeypatch.delenv("MC2_BOX_HOST", raising=False)
    monkeypatch.delenv("MC2_BOX_PORT", raising=False)
    monkeypatch.delenv("MC2_BOX_KEY", raising=False)
    m = importlib.reload(box_run)
    try:
        assert (m.HOST, m.PORT) == ("root@file", "111")
        assert m.KEY == "C:/SPB_Data/.ssh/mc2farm_ed25519"      # not in the file: the constant
        monkeypatch.setenv("MC2_BOX_HOST", "root@env")
        assert importlib.reload(box_run).HOST == "root@env"      # env beats the file
    finally:
        monkeypatch.undo()
        importlib.reload(box_run)


def test_real_box_file_has_the_three_keys():
    p = Path("A:/Games/mc2-ops/BOX")
    if not p.exists():
        pytest.skip("ops dir not on this machine")
    assert {"host", "port", "key"} <= set(box_run.load_box_config(p))


# --- disk guard ---------------------------------------------------------------------------------------------------

def guard():
    return between(box_run.REMOTE, "#@@DISK_GUARD@@", "#@@END_DISK_GUARD@@")


def _bash_runs_stub_df():
    """The guard's real precondition: bash can invoke a stub df placed first on PATH."""
    import tempfile
    try:
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "df").write_text('#!/bin/sh\necho Avail\necho "7G"\n')
            (Path(d) / "df").chmod(0o755)
            r = bash("df -BG --output=avail /workspace | tail -1 | tr -dc 0-9",
                     env={"PATH": f"{Path(d).as_posix()}{os.pathsep}{os.environ['PATH']}"})
            return r.stdout.strip() == "7"
    except OSError:
        return False


@pytest.mark.skipif(gate_hosts.current_host() != "pc" and not _bash_runs_stub_df(),
                    reason="bash cannot invoke the stub df on this gate host")
@pytest.mark.parametrize("avail,floor,rc", [(5, None, 77), (14, None, 77), (15, None, 0), (40, None, 0), (20, "30", 77), (20, "10", 0)])
def test_disk_guard_floor(avail, floor, rc, tmp_path):
    (tmp_path / "df").write_text(f'#!/bin/sh\necho Avail\necho "{avail}G"\n')   # a fake df first on PATH
    (tmp_path / "df").chmod(0o755)
    env = {"PATH": f"{tmp_path.as_posix()}{os.pathsep}{os.environ['PATH']}"}
    r = bash('unset MC2_BOX_MIN_FREE_GB\n' + (f"export MC2_BOX_MIN_FREE_GB={floor}\n" if floor else "") + guard() + "\necho PASSED", env=env)
    assert r.returncode == rc, r.stdout + r.stderr
    assert ("BOX_INFRA" in r.stdout) == (rc == 77)
    assert ("PASSED" in r.stdout) == (rc == 0)


def test_guard_runs_before_source_and_build():
    assert box_run.REMOTE.index("#@@DISK_GUARD@@") < box_run.REMOTE.index("git -C $MIRROR worktree add") < box_run.REMOTE.index("ninja -C build64-ninja")


def test_box_infra_verdict_is_not_green():
    assert box_run.verdict(77) == ("BOX_INFRA", 77)   # the exit code is the rc (275646b64: was 3)
    assert box_run.verdict(0, ("0",)) == ("PASS", 0)


def test_ccache_and_diskwatch_paths():
    dw = (BOX / "mc2-diskwatch.sh").read_text()
    assert "/workspace/lanes/*" in dw and "lane_cleanup.sh" in dw and "evict" in dw
    assert "ccache -M" not in dw and "ccache -c" in dw   # diskwatch trims to max_size, never shrinks or wipes the cache
    assert "ccache -M 25G" in (BOX / "deploy.sh").read_text()


# --- lane_cleanup.sh ----------------------------------------------------------------------------------------------

def test_golden_parity_names_missing_and_changed_assets(tmp_path):
    for rel in ("data/tgl/jagermech.glb", "data/tgl/128/a_treeclump1.ktx2", "art.fst"):
        asset = tmp_path / rel
        asset.parent.mkdir(parents=True, exist_ok=True)
        asset.write_bytes(b"abc")
    remote = {"art.fst": "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "data/tgl/128/a_treeclump1.ktx2": "old"}
    files = box_run.golden_files(tmp_path)
    files["data/tgl/jaegermech.tgl"] = b"abc"
    assert list(box_run.golden_mismatches(files, remote)) == [
        ("data/tgl/128/a_treeclump1.ktx2", "hash mismatch"),
        ("data/tgl/jagermech.glb", "missing"),
        ("data/tgl/jaegermech.tgl", "missing"),
    ]


@pytest.mark.skipif(os.name == "nt", reason="uses Linux /proc descriptor layout")
def test_cleanup_distinguishes_orphan_watchdog_from_runner(tmp_path):
    proc = tmp_path / "proc"
    (proc / "fd").mkdir(parents=True)
    for fd in ("0", "1", "2"):
        (proc / "fd" / fd).symlink_to("/dev/null")
    script = (BOX / "lane_cleanup.sh").read_text().split('case "${ARGS[0]:-}"')[0]
    test = tmp_path / "watchdog.sh"
    test.write_text(script + f'''
set -e
script=/workspace/lanes/.box_lane_zz_t.sh
legacy_watchdog "{proc}" 1 "bash $script auto zz_t" "$script"
! legacy_watchdog "{proc}" 42 "bash $script auto zz_t" "$script"
touch "{proc}/fd/255"
! legacy_watchdog "{proc}" 1 "bash $script auto zz_t" "$script"
''')
    result = bash(f'bash "{test.as_posix()}"')
    assert result.returncode == 0, result.stdout + result.stderr


@pytest.fixture
def lanes(tmp_path):
    w = tmp_path / "w"
    (w / "lanes" / "zz_t" / "out" / "a1b2c3d4").mkdir(parents=True)
    (w / "lanes" / ".box_lane_zz_t.sh").write_text("x")
    m = tmp_path / "m.git"
    console_child.run_console(subprocess.run, ["git", "init", "-q", "--bare", str(m)], check=True)
    console_child.run_console(subprocess.run, ["git", "-C", str(m), "config", "user.name", "test"], check=True)
    console_child.run_console(subprocess.run, ["git", "-C", str(m), "config", "user.email", "test@localhost"], check=True)
    (w / "locks").mkdir()
    q = tmp_path / "queue.txt"      # stand-in for `pueue status --json`: one line of command/path/label per queued or running task
    q.write_text("")
    env = {"W": w.as_posix(), "LANES": (w / "lanes").as_posix(), "MIRROR": m.as_posix(), "NO_PROC_SCAN": "1",
           "PUEUE_ACTIVE_FILE": q.as_posix(), "LOCKS": (w / "locks").as_posix(), "IDLE_MIN": "10"}
    if os.name == "nt":      # MSYS has no `ps -eo` or flock: stand-ins that report an idle machine (real liveness is covered on the box)
        shim = tmp_path / "shim.sh"
        shim.write_text("ps() { :; }\nflock() { return 0; }\n")
        env["BASH_ENV"] = shim.as_posix()
    return w, m, env


def cleanup(env, *args):
    return bash(f'bash "{(BOX / "lane_cleanup.sh").as_posix()}" ' + " ".join(args), env=env)


def test_cleanup_dry_run_changes_nothing(lanes):
    w, m, env = lanes
    r = cleanup(env, "one", "zz_t", "--dry-run")
    assert r.returncode == 0 and r.stdout.count("would:") == 1, r.stdout + r.stderr
    assert (w / "lanes" / "zz_t").is_dir() and (w / "lanes" / ".box_lane_zz_t.sh").exists()


def test_daily_retains_idle_builds(lanes):
    w, m, env = lanes
    _touch_lock(w, "box-lane-02", 3)
    r = cleanup(env, "daily")
    assert r.returncode == 0 and _build(w, "box-lane-02").is_dir(), r.stdout + r.stderr


def test_cleanup_removes_install_and_outputs_and_keeps_build(lanes):
    w, m, env = lanes
    d = w / "lanes" / "zz_t"
    _build(w, "zz_t").mkdir(parents=True)
    (d / "install").mkdir()
    r = cleanup(env, "one", "zz_t")
    assert r.returncode == 0, r.stdout + r.stderr
    assert not (d / "out").exists() and not (d / "install").exists()
    assert _build(w, "zz_t").is_dir() and (w / "lanes" / ".box_lane_zz_t.sh").exists()


@pytest.mark.parametrize("key", ["", "../x", "a/b", ".hidden"])
def test_cleanup_rejects_bad_keys(lanes, key):
    assert cleanup(lanes[2], "one", f"'{key}'").returncode == 2


@pytest.mark.skipif(os.name == "nt", reason="liveness uses the /proc cwd scan (a full scan takes minutes under MSYS); runs on the box")
def test_cleanup_refuses_a_lane_with_a_live_process(lanes):
    w, m, env = lanes
    p = subprocess.Popen(["sleep", "30"], cwd=w / "lanes" / "zz_t")
    try:
        r = cleanup({**env, "NO_PROC_SCAN": "0"}, "one", "zz_t")
        assert r.returncode == 3 and "RUNNING" in r.stdout
        assert (w / "lanes" / "zz_t").is_dir()
    finally:
        p.kill()
        p.wait()


@pytest.mark.skipif(not Path("/proc/self/cwd").exists(), reason="uses find -mmin and /proc (the box)")
def test_outs_drops_only_old_out_dirs(lanes):
    w, m, env = lanes
    old = w / "lanes" / "zz_t" / "out" / "old00000"
    old.mkdir()
    t = time.time() - 3 * 86400
    os.utime(old, (t, t))
    r = cleanup(env, "outs", "1440")
    assert r.returncode == 0, r.stdout + r.stderr
    assert not old.exists() and (w / "lanes" / "zz_t" / "out" / "a1b2c3d4").exists()


def test_script_syntax():
    for s in ("lane_cleanup.sh", "deploy.sh", "mc2-diskwatch.sh", "env.sh", "filler/sync.sh", "filler/worker.sh", "filler/run.sh", "filler/stop.sh"):
        r = subprocess.run([BASH, "-n", (BOX / s).as_posix()], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
        assert r.returncode == 0, f"{s}: {r.stderr}"


def test_cron_runs_daily_and_mirror_upkeep():
    c = (BOX / "mc2-box-hygiene.cron").read_text()
    assert "lane_cleanup.sh daily" in c and "lane_cleanup.sh mirror" in c
    mirror = (BOX / "lane_cleanup.sh").read_text()
    assert "repack -d -q --geometric=2" in mirror and "worktree prune" in mirror


def test_box_run_cleanup_calls_the_remote_script(monkeypatch):
    seen = []
    monkeypatch.setattr(box_run, "run", lambda cmd, **kw: seen.append(cmd) or subprocess.CompletedProcess(cmd, 0, "ok", ""))
    assert box_run.box_cleanup("claude/some-lane", True) == 0
    assert seen[0][-1] == "bash /workspace/mc2-box/lane_cleanup.sh one claude_some-lane --dry-run"


# --- core map -----------------------------------------------------------------------------------------------------

def test_cores_env_is_the_one_map():
    env = dict(ln.split("=", 1) for ln in (BOX / "cores.env").read_text().splitlines() if re.match(r"^[A-Z0-9_]+=", ln))
    gpus = {k: v for k, v in env.items() if re.match(r"^GPU\d+_CPUS$", k)}
    assert env["BUILD_CPUS"] == "8-31,40-63" and gpus == {"GPU0_CPUS": "0-1", "GPU1_CPUS": "2-3", "GPU2_CPUS": "4-5", "GPU3_CPUS": "6-7"}   # 2 physical cores per GPU, every GPU named (no default), builds on the other 24 cores
    assert ". /workspace/locks/cores.env" in box_run.REMOTE and "BCPUS=${BUILD_CPUS:-}" in box_run.REMOTE
    assert "cores.env" in (BOX / "env.sh").read_text() and "cores.env" in (BOX / "filler" / "sync.sh").read_text()


def test_game_cpus_come_from_cores_env_and_have_no_fallback(tmp_path):
    line = next(ln for ln in box_run.REMOTE.splitlines() if 'cv=GPU${N}_CPUS' in ln)
    expr = line[line.index("cv="):line.index("CPUS=${!cv:-}") + len("CPUS=${!cv:-}")]
    assert bash(f"N=2; GPU2_CPUS=4-5; {expr}; echo $CPUS").stdout.strip() == "4-5"
    assert bash(f"N=2; {expr}; echo \"[$CPUS]\"").stdout.strip() == "[]"   # a GPU the map does not name is an error in take_lock, never a guessed range


# --- STATUS.json --------------------------------------------------------------------------------------------------

def test_status_build_reads_locks(tmp_path, monkeypatch):
    import status
    # The one core map: 4 GPUs, the gate GPU is 3 (one exclusive slot); GPUs 0-2 have K=3 game slots.
    (tmp_path / "cores.env").write_text("BUILD_CPUS=32-63\nGATE_GPU=3\nGPU0_CPUS=0-7\nGPU1_CPUS=8-15\nGPU2_CPUS=16-23\nGPU3_CPUS=24-31\n")
    (tmp_path / "gpu1.s0.owner").write_text(f"{os.getpid()} claude_x abcdef0123 2026-11-05T00:00:00+00:00")
    (tmp_path / "gpu1.s0.row").write_text("smoke-lite\n")
    (tmp_path / "gpu2.s1.owner").write_text("999999 gone deadbeef00 t")
    monkeypatch.setattr(status, "LOCKS", str(tmp_path))
    monkeypatch.setattr(status, "FILLER", str(tmp_path / "f"))
    monkeypatch.setattr(status, "locked_inodes", lambda: set())
    real_exists = os.path.exists
    monkeypatch.setattr(status.os.path, "exists", lambda p: str(p) == f"/proc/{os.getpid()}" or (not str(p).startswith("/proc/") and real_exists(p)))
    monkeypatch.setattr(status.shutil, "disk_usage", lambda p: type("D", (), {"free": 20 * 2**30, "used": 80 * 2**30, "total": 100 * 2**30})())
    monkeypatch.setattr(status.os, "getloadavg", lambda: (1.0, 2.0, 3.0), raising=False)
    s = status.build()
    assert s["free_gb"] == 20.0 and s["load"] == [1.0, 2.0, 3.0] and sorted(s["gpus"]) == ["0", "1", "2", "3"]
    g1 = s["gpus"]["1"]
    assert (g1["holder"], g1["alive"], g1["row"]) == ("claude_x@abcdef01", True, "smoke-lite")
    assert s["gpus"]["2"]["alive"] is None and s["gpus"]["0"]["holder"] is None   # a dead owner on a free slot is not shown as the GPU holder
    assert g1["k"] == 3 and [x["row"] for x in g1["slots"]] == ["smoke-lite", None, None] and g1["held"] == 0 and g1["waiters"] == 0
    assert s["gpus"]["3"]["k"] == 3 and s["gpus"]["3"]["slots"][0]["holder"] is None   # the gate GPU has the K game slots too (a gate/perf row takes them all plus the legacy gate file)


def test_status_counts_held_slots_and_waiters(tmp_path, monkeypatch):
    import status
    # GPU 0 is a game GPU (the gate GPU is 3 in this test), so it has the K slot files (K=2 via MC2_BOX_GPU_SLOTS).
    (tmp_path / "cores.env").write_text("BUILD_CPUS=32-63\nGATE_GPU=3\nGPU0_CPUS=0-7\n")
    monkeypatch.setattr(status, "LOCKS", str(tmp_path))
    monkeypatch.setenv("MC2_BOX_GPU_SLOTS", "2")
    for k in range(2):
        (tmp_path / f"gpu0.s{k}").write_text("")
    (tmp_path / "gpu0.want").write_text("")
    inodes = {os.stat(tmp_path / "gpu0.s1").st_ino}
    e = status.gpu_entry(0, time.time(), inodes)
    assert (e["k"], e["held"], e["locked"], e["waiters"]) == (2, 1, True, 1) and e["idle_waiter_s"] == 0   # a waiter with a free slot just started the clock
    os.utime(tmp_path / ".gpu0.idle_waiter", (time.time() - 90, time.time() - 90))
    assert status.gpu_entry(0, time.time(), inodes)["idle_waiter_s"] >= 90
    e = status.gpu_entry(0, time.time(), inodes | {os.stat(tmp_path / "gpu0.s0").st_ino})
    assert e["held"] == 2 and e["idle_waiter_s"] == 0 and not (tmp_path / ".gpu0.idle_waiter").exists()   # all slots held: waiting is the queue, not a fault



def test_status_no_id_prints_json(monkeypatch, capsys):
    monkeypatch.setattr(box_run, "run", lambda cmd, **kw: subprocess.CompletedProcess(cmd, 0, '{"free_gb": 9}\n', ""))
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--status"])
    assert box_run.main() == 0
    assert '"free_gb": 9' in capsys.readouterr().out


def test_status_loop_and_row_file_wiring():
    sup = (BOX / "box_supervisor.py").read_text()
    assert "import status" in sup and "status.build(" in sup
    assert "/workspace/locks/$SB.row" in box_run.REMOTE


# --- GPU fallback, row log names, refspec -------------------------------------------------------------------------

def cand(gpu, cap0=0, strict=0, count=3):
    a = box_run.REMOTE.index('  if [ "$GPU" != auto ]; then\n    case " $AVAILABLE "')
    snip = box_run.REMOTE[a:box_run.REMOTE.index('\n  [ -n "$EXCL" ] && kind=X', a)]   # the candidate-GPU choice inside take_lock
    avail = " ".join(str(i) for i in range(count)) + " "
    nogate = next(ln for ln in box_run.REMOTE.splitlines() if ln.startswith("gl_nogate() {"))   # the real helper; GG empty = no gate GPU reserved here
    return bash(f'{nogate}\nGG=""; GL_ISGATE=""\nf() {{ local o kind=S\n{snip}\n}}\nGPU={gpu}; CAP0={cap0}; MC2_GPU_STRICT={strict}; AVAILABLE="{avail}"; f; echo "$cand"').stdout.strip()


def test_busy_gpu_falls_back_to_the_others_unless_strict():
    assert cand("1") == "1 0 2"          # requested first, then the rest: the first free one wins at once
    assert cand("1", strict=1) == "1"
    assert cand("auto") == "0 1 2" and cand("auto", cap0=1) == "0"
    assert "does not exist" in cand("3")
    assert cand("2", cap0=1) == "2 0"
    assert cand("auto", count=1) == "0" and cand("0", count=1) == "0"
    assert "does not exist" in cand("1", count=1)


def test_gpu_strict_flag_reaches_the_remote_command():
    assert "--gpu-strict" in Path(box_run.__file__).read_text() and "MC2_GPU_STRICT=1" in Path(box_run.__file__).read_text()


def test_long_free_text_row_gets_a_short_log_name():
    line = next(ln for ln in box_run.REMOTE.splitlines() if ln.lstrip().startswith("name=$(printf"))
    expr = line[line.index("name=$("):line.index('; echo "[box_run] row=')]
    row = "sh:" + "x" * 400 + " && echo 'a b/c'"
    out = bash(f'RIDX=3; row="{row}"; {expr}; echo "$name"').stdout.strip()
    assert re.fullmatch(r"row3-\d+", out) and len(out) < 30
    assert bash(f'RIDX=1; row="smoke-lite"; {expr}; echo "$name"').stdout.strip() == "smoke-lite"


def test_lane_fetch_refspec_forces():
    src = Path(box_run.__file__).read_text()
    assert "+{ref}:refs/lanes/{branch}" in src and "fetch -q -f" in src


# --- merge hooks --------------------------------------------------------------------------------------------------

def test_deploy_box_tars_tools_box_and_runs_apply(monkeypatch):
    seen = {}
    monkeypatch.setattr(box_run, "run", lambda cmd, **kw: seen.update(cmd=cmd, input=kw.get("input")) or subprocess.CompletedProcess(cmd, 0))
    assert box_run.deploy_box() == 0
    assert "deploy.sh apply" in seen["cmd"][-1] and len(seen["input"]) > 1000
    assert box_run.deploy_box("") == 0 and "deploy.sh revert" in seen["cmd"][-1]


# --- lane-dir free-space floor + eviction ---------------------------------------------------------------------------

def _build(w, key):
    return w / "lanes" / key / "src" / "build64-ninja"


def _touch_lock(w, key, age_days):
    d = w / "lanes" / key
    (d / "out").mkdir(parents=True, exist_ok=True)
    build = _build(w, key)
    build.mkdir(parents=True, exist_ok=True)
    f = d / ".lane.lock"
    f.write_text("")
    t = time.time() - age_days * 86400
    for p in (f, d / "out", build, build.parent, d):
        os.utime(p, (t, t))


def test_evict_dry_run_lists_oldest_first_and_spares_the_keep_lane(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_new", 1)
    _touch_lock(w, "zz_old", 9)
    _touch_lock(w, "zz_mid", 5)
    _touch_lock(w, "zz_keep", 30)
    r = cleanup({**env, "FAKE_FREE_GB": "10"}, "evict", "30", "zz_keep", "--dry-run")
    names = re.findall(r"would remove build dirs in (\S+)", r.stdout)
    assert "zz_keep" not in names and names.index("zz_old") < names.index("zz_mid") < names.index("zz_new"), r.stdout
    assert all(_build(w, n).is_dir() for n in names)


def test_evict_removes_by_name_and_reports_when_nothing_is_left(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_old", 9)
    r = cleanup({**env, "FAKE_FREE_GB": "10"}, "evict", "30", "zz_t")      # the constant fake never reaches the floor
    assert r.returncode == 1 and "no evictable lane build left" in r.stdout, r.stdout + r.stderr
    assert not _build(w, "zz_old").exists() and _build(w, "zz_old").parent.is_dir()
    assert (w / "lanes" / "zz_old" / "out").is_dir()
    assert "zz_t" in r.stdout and "unique=" in r.stdout      # the holders table follows the failure
    assert re.search(r" removed zz_old reason=evict floor=30GB", (w / "lanes" / "EVICTIONS.log").read_text())


def test_evict_is_a_no_op_above_the_floor(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_old", 9)
    r = cleanup({**env, "FAKE_FREE_GB": "30"}, "evict", "30")
    assert r.returncode == 0 and "0 lane build(s) evicted" in r.stdout and _build(w, "zz_old").is_dir()


def _evict_all(lanes_fixture):
    w, m, env = lanes_fixture
    r = cleanup({**env, "FAKE_FREE_GB": "10"}, "evict", "30")
    return w, r


def test_evict_never_removes_a_lane_with_a_queued_pueue_task(lanes):
    """the w121-combo defect: the lane had no process and no lock between two queued tasks"""
    w, m, env = lanes
    for k in ("zz_combo", "zz_cmd", "zz_idle"):
        _touch_lock(w, k, 9)
    (w / "lanes" / ".box_lane_zz_combo.sh").write_text("x")
    Path(env["PUEUE_ACTIVE_FILE"]).write_text(
        "bash /workspace/lanes/.box_lane_zz_combo.sh /workspace\n/workspace/lanes/zz_cmd/box_tests.sh /workspace/lanes/zz_cmd\n")
    w, r = _evict_all(lanes)
    assert (w / "lanes" / "zz_combo").is_dir() and (w / "lanes" / ".box_lane_zz_combo.sh").exists(), r.stdout
    assert (w / "lanes" / "zz_cmd").is_dir()
    assert _build(w, "zz_combo").is_dir() and _build(w, "zz_cmd").is_dir()
    assert not _build(w, "zz_idle").exists()
    assert "QUEUED" in r.stdout      # the holders table says why they stayed


def test_evict_never_removes_a_lane_with_a_want_file(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_wait", 9)
    (w / "locks" / "zz_wait.want").write_text("")
    w, r = _evict_all(lanes)
    assert _build(w, "zz_wait").is_dir() and "WANT" in r.stdout


def test_evict_removes_nothing_when_the_queue_is_unreadable(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_old", 9)
    env = {k: v for k, v in env.items() if k != "PUEUE_ACTIVE_FILE"}
    pueue = w / "pueue"
    pueue.write_text("#!/bin/sh\nexit 1\n")
    pueue.chmod(0o755)
    r = cleanup({**env, "PUEUE": pueue.as_posix(), "FAKE_FREE_GB": "10"}, "evict", "30")
    assert _build(w, "zz_old").is_dir() and "QUEUE-UNKNOWN" in r.stdout, r.stdout


def test_cleanup_without_pueue_allows_idle_lane(lanes):
    w, m, env = lanes
    env = {k: v for k, v in env.items() if k != "PUEUE_ACTIVE_FILE"}
    r = cleanup({**env, "PUEUE": (w / "missing-pueue").as_posix()}, "one", "zz_t")
    assert r.returncode == 0 and not (w / "lanes" / "zz_t" / "out").exists(), r.stdout + r.stderr


def test_cleanup_without_pueue_keeps_live_gpu_owner(lanes):
    w, m, env = lanes
    env = {k: v for k, v in env.items() if k != "PUEUE_ACTIVE_FILE"}
    # $$ is a live bash PID even under MSYS; the owner must block cleanup.
    r = bash(f'echo "$$ zz_t abc now" > "{w.as_posix()}/locks/gpu0.owner"; '
             f'bash "{(BOX / "lane_cleanup.sh").as_posix()}" one zz_t',
             env={**env, "PUEUE": (w / "missing-pueue").as_posix()})
    assert r.returncode == 3 and "RUNNING" in r.stdout, r.stdout + r.stderr


def test_evict_spares_a_recently_active_lane(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_fresh", 0)
    w, r = _evict_all(lanes)
    assert _build(w, "zz_fresh").is_dir() and "RECENT" in r.stdout


def test_one_refuses_a_queued_or_wanted_lane(lanes):
    w, m, env = lanes
    Path(env["PUEUE_ACTIVE_FILE"]).write_text("bash /workspace/lanes/.box_lane_zz_t.sh\n")
    r = cleanup(env, "one", "zz_t")
    assert r.returncode == 3 and "QUEUED" in r.stdout and (w / "lanes" / "zz_t").is_dir()
    Path(env["PUEUE_ACTIVE_FILE"]).write_text("")
    (w / "locks" / "zz_t.want").write_text("")
    r = cleanup(env, "one", "zz_t")
    assert r.returncode == 3 and "WANT" in r.stdout and (w / "lanes" / "zz_t").is_dir()


def test_holders_reports_unique_size_age_and_last_activity(lanes):
    w, m, env = lanes
    _touch_lock(w, "zz_big", 3)
    (w / "lanes" / "zz_big" / "blob").write_bytes(b"x" * 3 * 1024 * 1024)
    for p in ("blob", ""):      # writing the blob touched the dir: age both again
        os.utime(w / "lanes" / "zz_big" / p, (time.time() - 3 * 86400,) * 2)
    r = cleanup(env, "holders")
    line = next(l for l in r.stdout.splitlines() if "zz_big" in l)
    assert re.search(r"unique=\s*[3-9] MB\s+age=\s*\d+ h\s+last_activity=\s*4[0-9]{3} min ago", line), r.stdout


def test_status_prints_the_eviction_log_and_the_remote_guards_against_eviction(monkeypatch, capsys):
    calls = []

    def fake_run(cmd, **kw):
        calls.append(cmd[-1])
        out = '{"gpus": []}' if "STATUS.json" in cmd[-1] else "2026-11-05T01:02:03Z removed claude_x reason=evict floor=30GB"
        return subprocess.CompletedProcess(cmd, 0, out, "")
    monkeypatch.setattr(box_run, "run", fake_run)
    assert box_run.box_status() == 0
    out = capsys.readouterr().out
    assert any("EVICTIONS.log" in c for c in calls) and "removed claude_x reason=evict" in out
    blk = between(box_run.REMOTE, "#@@LANE_FLOOR@@", "#@@END_LANE_FLOOR@@")
    assert "EVICTIONS.log" in blk      # a lane that was evicted is told why when it next starts
    assert "LWANT=/workspace/locks/$BR.want" in box_run.REMOTE and 'touch "$WANTF" "$LWANT"' in box_run.REMOTE
    assert 'rm -f "$WANTF" "$LWANT"' in box_run.GPU_LOCK_LIB      # the want file goes away with the run


def test_remote_checks_the_lane_floor_before_creating_the_lane_dir():
    r = box_run.REMOTE
    blk = between(r, "#@@LANE_FLOOR@@", "#@@END_LANE_FLOOR@@")
    assert "[ ! -d $L ]" not in blk and "MC2_BOX_LANE_FLOOR_GB:-30" in blk and "lane_cleanup.sh evict" in blk and "exit 77" in blk
    assert r.index("#@@END_LANE_FLOOR@@") < r.index("mkdir -p /workspace/locks $L $OUT")
    assert "*" not in blk.replace("*/", "")      # no wildcard deletion anywhere in the floor block


# --- box-cleanup-1 (2026-12-07): idle eviction, object trim, shared model cache, log copy-back, hardlinked install ------

def test_diskwatch_evicts_builds_below_floor_before_pausing_live_lanes():
    dw = (BOX / "mc2-diskwatch.sh").read_text()
    assert 'evict "$LANE_FLOOR"' in dw and "MC2_BOX_LANE_FLOOR_GB:-30" in dw
    crit = between(dw, "    CRITICAL)", ";;")
    assert crit.index("pressure_cleanup") < crit.index("kill -STOP") and 'pct)" -ge 90' in crit   # paused only if STILL full after the cleanup
    assert 'bash "$CLEAN" idle' not in dw and 'bash "$CLEAN" trim' not in dw


@pytest.mark.skipif(os.name == "nt", reason="hardlink inode checks run on the box")
def test_pool_shares_identical_model_caches_by_hardlink(lanes):
    w, m, env = lanes
    for key in ("zz_a", "zz_b"):
        _touch_lock(w, key, 1)
        c = w / "lanes" / key / "install" / "cache" / "content-model"
        c.mkdir(parents=True)
        (c / "model-aaaa.mci").write_bytes(b"same" * 1000)
    (w / "lanes" / "zz_b" / "install" / "cache" / "content-model" / "model-bbbb.mci").write_bytes(b"own")
    r = cleanup(env, "pool")
    assert r.returncode == 0, r.stdout + r.stderr
    a = w / "lanes" / "zz_a" / "install" / "cache" / "content-model" / "model-aaaa.mci"
    b = w / "lanes" / "zz_b" / "install" / "cache" / "content-model" / "model-aaaa.mci"
    assert a.stat().st_ino == b.stat().st_ino and a.stat().st_nlink == 3      # two lanes + the pool
    assert (w / "cache-pool" / "content-model" / "model-bbbb.mci").exists()


def test_install_exe_is_a_hardlink_and_new_installs_seed_the_model_cache():
    src = box_run.REMOTE
    assert "ln -f build64-ninja/mc2 $I/mc2" in src and "cp -aln /workspace/cache-pool/content-model/." in src
    assert "cp -f build64-ninja/mc2 $I/mc2 &&" not in src


def _checkpoint(tmp_path, files):
    out = tmp_path / "out"
    job = out / ".job"
    job.mkdir(parents=True)
    (job / "mark").write_text("")
    old = time.time() - 60
    os.utime(job / "mark", (old, old))      # everything written below is newer than the mark
    for rel, data in files.items():
        f = out / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data)
    msys = lambda p: re.sub(r"^([A-Za-z]):", lambda m: "/" + m.group(1).lower(), p.as_posix())   # tar reads "C:/x" as host C
    script = box_run.CHECKPOINT + f'\ncheckpoint "{msys(out)}" "{msys(job)}" 1\n'
    r = bash(script)
    assert r.returncode == 0, r.stdout + r.stderr
    import tarfile
    with tarfile.open(job / "1.tar") as tf:
        return {n.removeprefix("./"): tf.extractfile(n).read() for n in tf.getnames() if tf.getmember(n).isfile()}


def test_checkpoint_returns_subdir_logs_and_txt_not_only_json_png(tmp_path):
    got = _checkpoint(tmp_path, {"smokes/run1/smoke.log": b"diag\n", "seq/seq_summary.txt": b"sum\n", "a.json": b"{}", "x.bin": b"nope"})
    assert {"smokes/run1/smoke.log", "seq/seq_summary.txt", "a.json"} <= set(got) and "x.bin" not in got


def test_checkpoint_tails_logs_over_the_cap_and_never_ships_the_job_dir(tmp_path):
    big = b"".join(b"line %d\n" % i for i in range(400000))
    assert len(big) > box_run.LOGCAP_KB * 1024
    got = _checkpoint(tmp_path, {"smokes/big.log": big})
    assert "smokes/big.log" not in got and got[".tails/smokes_big.log"].count(b"\n") == 200
    assert not any(n.startswith(".job/") for n in got)


def test_copy_back_command_has_the_same_log_rule():
    b = box_run.BACK
    assert "-name '*.log' -o -name '*.txt'" in b and "-not -path './.job/*'" in b and "@KB@" not in b


def test_status_live_owner_pid_counts_as_held_when_proc_locks_misses_it(tmp_path, monkeypatch):
    """12-10: /proc/locks listed none of gpu1's locks while an exclusive row held them, so a waiter looked like it had free slots (0/2 held)."""
    import status
    (tmp_path / "cores.env").write_text("BUILD_CPUS=32-63\nGATE_GPU=3\nGPU1_CPUS=2-3\n")
    monkeypatch.setattr(status, "LOCKS", str(tmp_path))
    monkeypatch.setenv("MC2_BOX_GPU_SLOTS", "2")
    for n in ("gpu1.s0", "gpu1.s1", "gpu1", "gpu1.want"):
        (tmp_path / n).write_text("")
    (tmp_path / "gpu1.owner").write_text(f"{os.getpid()} lane abcdef012345 2026-12-11T02:41:16+00:00\n")   # a live pid; no /proc/locks entry at all
    if not os.path.exists(f"/proc/{os.getpid()}"):
        pytest.skip("needs /proc")
    fds = [open(tmp_path / n) for n in ("gpu1.s0", "gpu1.s1", "gpu1")]   # the holder keeps the lock files open
    e = status.gpu_entry(1, time.time(), set())
    [f.close() for f in fds]
    assert e["held"] == e["k"] == 3 and e["idle_waiter_s"] == 0   # exclusive row: every slot (and the legacy file) is held; waiting is the queue


# --- infra-small (2026-12-10): resume check first, status before cleanup, cleanups under timeout ---------------------

def test_diskwatch_resumes_first_writes_status_early_and_times_out_cleanups():
    dw = (BOX / "mc2-diskwatch.sh").read_text()
    loop = dw[dw.index("while true; do"):]
    assert loop.index("resume_if_cool") < loop.index("case \"$new\" in") and loop.index("write_status") < loop.index("case \"$new\" in")
    assert 'timeout "$CLEAN_TIMEOUT" bash "$CLEAN"' in dw and 'bash "$CLEAN" daily' not in dw


@pytest.mark.skipif(os.name == "nt" or not shutil.which("timeout"), reason="needs a POSIX df/timeout/bash")
def test_diskwatch_simulation_resumes_while_cleanup_hangs(tmp_path):
    ws = tmp_path / "ws"
    (ws / "lanes").mkdir(parents=True)
    (ws / "mc2-box").mkdir()
    (ws / "mc2-box" / "lane_cleanup.sh").write_text("#!/bin/bash\nsleep 30\n")
    sleeper = subprocess.Popen(["sleep", "60"])
    (ws / "diskwatch.paused").write_text(f"{sleeper.pid}\n")
    fake = tmp_path / "bin"
    fake.mkdir()
    (fake / "df").write_text('#!/bin/bash\nif [[ "$*" == *pcent* ]]; then echo Use%; echo " 84%"; else echo Avail; echo "40G"; fi\n')
    (fake / "df").chmod(0o755)
    src = (BOX / "mc2-diskwatch.sh").read_text().replace("/workspace", str(ws))
    script = tmp_path / "dw.sh"
    script.write_text(src)
    env = dict(os.environ, PATH=f"{fake}:{os.environ['PATH']}", DISKWATCH_CLEAN_TIMEOUT="2", DISKWATCH_INTERVAL="1")
    try:
        subprocess.run(["bash", str(script)], env=env, timeout=4, capture_output=True, **console_child.child_kwargs(redirected=True))
    except subprocess.TimeoutExpired:
        pass
    sleeper.kill()
    assert (ws / "diskwatch.paused").read_text() == ""                    # resumed at 84 % although the cleanup was hanging
    assert '"used_pct":84' in (ws / "diskwatch.status").read_text()      # status written before the cleanup finished


# --- thru-deadlock (2026-12-10): age-based reclaim works on diskwatch-paused lanes; pool has a budget and never runs under pressure ----------

def _old(path, minutes):
    t = time.time() - minutes * 60
    os.utime(path, (t, t))


def _reclaim_lane(w, key, runs, install=True, lock_age_min=300):
    d = w / "lanes" / key
    for name, age in runs.items():
        (d / "out" / name).mkdir(parents=True)
        _old(d / "out" / name, age)
    if install:
        (d / "install").mkdir(parents=True)
        _old(d / "install", lock_age_min)
    (d / ".lane.lock").write_text("")
    _old(d / "out", lock_age_min)
    _old(d / ".lane.lock", lock_age_min)
    _old(d, lock_age_min)
    return d


def test_reclaim_frees_a_paused_lane_with_a_free_lock_but_keeps_young_runs(lanes):
    w, m, env = lanes
    d = _reclaim_lane(w, "box-lane-03", {"old00001": 300, "old00002": 200, "young001": 30})
    r = cleanup({**env, "PAUSED_FORCE": "box-lane-03"}, "reclaim", "120")
    assert r.returncode == 0, r.stdout + r.stderr
    assert not (d / "out" / "old00001").exists() and not (d / "out" / "old00002").exists()
    assert (d / "out" / "young001").exists()           # a run younger than 120 min is never touched
    assert (d / "install").exists()                    # a run 30 min old = the lane was active recently: install stays


def test_reclaim_keeps_the_install_of_a_lane_that_ran_recently(lanes):
    w, m, env = lanes
    d = _reclaim_lane(w, "box-lane-04", {"old00001": 300}, lock_age_min=20)
    r = cleanup({**env, "PAUSED_FORCE": "box-lane-04"}, "reclaim", "120")
    assert r.returncode == 0 and (d / "install").exists() and not (d / "out" / "old00001").exists(), r.stdout + r.stderr


def test_reclaim_removes_the_install_of_a_paused_lane_idle_over_the_age(lanes):
    w, m, env = lanes
    d = _reclaim_lane(w, "box-lane-09", {"old00001": 300})
    r = cleanup({**env, "PAUSED_FORCE": "box-lane-09"}, "reclaim", "120")
    assert r.returncode == 0 and not (d / "install").exists() and not (d / "out" / "old00001").exists(), r.stdout + r.stderr


def test_one_on_a_paused_lane_reclaims_instead_of_refusing(lanes):
    w, m, env = lanes
    d = _reclaim_lane(w, "box-lane-03", {"old00001": 300, "young001": 30})
    r = cleanup({**env, "PAUSED_FORCE": "box-lane-03"}, "one", "box-lane-03")
    assert r.returncode == 0 and "DISKWATCH-PAUSED" not in r.stdout + r.stderr, r.stdout + r.stderr
    assert not (d / "install").exists() and not (d / "out" / "old00001").exists() and (d / "out" / "young001").exists()


@pytest.mark.skipif(os.name == "nt", reason="needs a real flock (the box)")
def test_reclaim_never_touches_a_held_lock_lane_unless_paused_and_then_only_old_non_newest_runs(lanes):
    w, m, env = lanes
    live = _reclaim_lane(w, "box-lane-05", {"old00001": 300})
    frozen = _reclaim_lane(w, "box-lane-06", {"old00001": 300, "old00002": 200, "young001": 30})
    holders = [subprocess.Popen(["bash", "-c", f'exec 8>>"{(w / "lanes" / k / ".lane.lock").as_posix()}"; flock -n 8 && sleep 20'], **console_child.child_kwargs(redirected=True))
               for k in ("box-lane-05", "box-lane-06")]
    time.sleep(1)
    try:
        r = cleanup({**env, "PAUSED_FORCE": "box-lane-06"}, "reclaim", "120")
        assert r.returncode == 0, r.stdout + r.stderr
        assert (live / "out" / "old00001").exists() and (live / "install").exists()        # held, not paused: untouched
        assert not (frozen / "out" / "old00001").exists() and not (frozen / "out" / "old00002").exists()   # held + paused: old runs go
        assert (frozen / "out" / "young001").exists() and (frozen / "install").exists()    # install kept, young run kept
    finally:
        for h in holders:
            h.kill()
            h.wait()


def test_reclaim_spares_queued_and_wanted_lanes(lanes):
    w, m, env = lanes
    q = _reclaim_lane(w, "box-lane-07", {"old00001": 300})
    wt = _reclaim_lane(w, "box-lane-08", {"old00001": 300})
    Path(env["PUEUE_ACTIVE_FILE"]).write_text(f"bash {q.as_posix()}/run.sh /x label\n")
    (w / "locks" / "box-lane-08.want").write_text("")
    r = cleanup({**env, "PAUSED_FORCE": "box-lane-07 box-lane-08"}, "reclaim", "120")
    assert r.returncode == 0 and (q / "out" / "old00001").exists() and (wt / "out" / "old00001").exists(), r.stdout + r.stderr


def test_pool_has_a_hard_budget_and_a_skip_switch(lanes):
    w, m, env = lanes
    src = (BOX / "lane_cleanup.sh").read_text()
    assert "POOL_BUDGET_SECS" in src and "BUDGET EXHAUSTED" in src and "POOL_SKIP" in src
    r = cleanup({**env, "POOL_SKIP": "1"}, "pool")
    assert r.returncode == 0 and "skipped" in r.stdout
    for key in ("zz_a", "zz_b"):
        c = w / "lanes" / key / "install" / "cache" / "content-model"
        c.mkdir(parents=True)
        (c / "model-aaaa.mci").write_bytes(b"x")
    r = cleanup({**env, "POOL_BUDGET_SECS": "0"}, "pool")      # budget already spent: it stops at once and reports partial
    assert r.returncode == 0 and "BUDGET EXHAUSTED" in r.stdout, r.stdout + r.stderr


def test_diskwatch_reclaims_before_pausing_and_never_runs_pool_under_pressure():
    dw = (BOX / "mc2-diskwatch.sh").read_text()
    crit = between(dw, "    CRITICAL)", ";;")
    assert crit.index("reclaim_old") < crit.index("pressure_cleanup") < crit.index("kill -STOP")
    pc = between(dw, "pressure_cleanup() {", "\n}\n")
    assert "run_clean pool" not in pc and "POOL_SKIP=1 run_clean daily" in pc
    assert "reclaim_old" in between(dw, "    PRESSURE)", ";;") and "reclaim_old" in between(dw, "    WARN)", ";;")   # handback reclaim every lane pass from WARN up
    assert "run_clean pool" in between(dw, "lane_pool() {", "\n}\n") and "lane_pool" not in between(dw, "    PRESSURE)", ";;")


@pytest.mark.skipif(os.name == "nt" or not shutil.which("timeout"), reason="needs a POSIX df/timeout/bash")
def test_diskwatch_simulation_critical_runs_reclaim_before_stopping_anything(tmp_path):
    ws = tmp_path / "ws"
    (ws / "lanes").mkdir(parents=True)
    (ws / "mc2-box").mkdir()
    calls = ws / "calls.txt"
    (ws / "mc2-box" / "lane_cleanup.sh").write_text(f'#!/bin/bash\necho "$@" >> {calls}\n')
    fake = tmp_path / "bin"
    fake.mkdir()
    (fake / "df").write_text('#!/bin/bash\nif [[ "$*" == *pcent* ]]; then echo Use%; echo " 91%"; else echo Avail; echo "20G"; fi\n')
    (fake / "df").chmod(0o755)
    script = tmp_path / "dw.sh"
    script.write_text((BOX / "mc2-diskwatch.sh").read_text().replace("/workspace", str(ws)))
    env = dict(os.environ, PATH=f"{fake}:{os.environ['PATH']}", DISKWATCH_INTERVAL="1")
    try:
        subprocess.run(["bash", str(script)], env=env, timeout=4, capture_output=True, **console_child.child_kwargs(redirected=True))
    except subprocess.TimeoutExpired:
        pass
    seen = calls.read_text().splitlines()
    assert seen[0].startswith("reclaim 120") and not any(c.startswith("pool") for c in seen)
    assert '"state":"CRITICAL"' in (ws / "diskwatch.status").read_text()
