import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import detached_job  # noqa: E402

PY = sys.executable


def test_a_job_started_in_the_old_scratch_root_is_still_found(tmp_path, monkeypatch):
    """12-21: scratch moved while jobs ran. The later start wins when both roots hold the name; writes go to the new root only."""
    import json
    from smoke_lib import paths as roots
    new, old = tmp_path / "new", tmp_path / "old"
    monkeypatch.delenv("MC2_JOBS_DIR", raising=False)
    monkeypatch.delenv("MC2_TMP", raising=False)
    monkeypatch.setattr(roots, "scratch_roots", lambda: (str(new), str(old)))
    monkeypatch.setattr(detached_job, "jobs_dir", lambda: str(new / "jobs"))
    (old / "jobs").mkdir(parents=True)
    (old / "jobs" / "b.json").write_text(json.dumps({"name": "b", "started": 10, "state": "running"}))
    assert detached_job.read_state("b")["started"] == 10 and detached_job.read_state("none") is None
    detached_job.write_state({"name": "b", "started": 20, "state": "starting"})
    assert detached_job.read_state("b")["started"] == 20 and (new / "jobs" / "b.json").is_file()
    monkeypatch.setenv("MC2_TMP", str(new))   # a caller with its own root never looks elsewhere
    (new / "jobs" / "b.json").unlink()
    assert detached_job.read_state("b") is None


def test_start_wait_captures_exit_code_and_log(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    st = detached_job.start([PY, "-c", "print('hi'); raise SystemExit(3)"], name="a")
    assert st["name"] == "a"
    st = detached_job.wait("a", timeout=60)
    assert st["state"] == "done" and st["rc"] == 3 and st["pid"] and st["supervisor_pid"]
    assert "hi" in open(st["log"]).read()
    assert detached_job.verdict_line(st).startswith("FAIL rc=3 ")


def test_job_survives_the_starting_process_and_reattaches(tmp_path, monkeypatch):
    """Start from a child python that exits at once; the job keeps running, status sees it, a second start re-attaches, wait gets rc."""
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    launcher = tmp_path / "launch.py"
    launcher.write_text(
        "import sys\nsys.path.insert(0, %r)\nimport detached_job\n"
        "detached_job.start([sys.executable, '-c', 'import time; time.sleep(4); print(\"done\")'], name='b')\n" % os.path.join(ROOT, "tools"))
    # background-launch: allow runs a tiny python launcher under sys.executable (test); never the game
    subprocess.run([PY, str(launcher)], check=True, env=dict(os.environ, MC2_JOBS_DIR=str(tmp_path)), timeout=60)
    st = detached_job.status("b")   # the launching process is gone
    assert st["state"] == "running" and detached_job.pid_alive(st["supervisor_pid"])
    again = detached_job.start([PY, "-c", "raise SystemExit(9)"], name="b")   # re-attach, no second copy
    assert again["supervisor_pid"] == st["supervisor_pid"]
    st = detached_job.wait("b", timeout=60)
    assert st["state"] == "done" and st["rc"] == 0
    assert detached_job.run([PY, "-c", "pass"], name="b")[0] == 0   # a finished name may be reused


def test_timeout_kills_and_reports_124(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    rc, _, st = detached_job.run([PY, "-c", "import time; time.sleep(60)"], name="t", timeout=1)
    assert rc == 124 and st["state"] == "done"


def test_unknown_command_is_127_and_dead_supervisor_is_lost(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    rc, _, st = detached_job.run(["definitely-not-a-command-xyz"], name="n")
    assert rc == 127
    detached_job.write_state({"name": "dead", "cmd": ["x"], "cwd": ".", "log": "x", "started": time.time() - 100, "state": "running",
                              "supervisor_pid": 2 ** 22 + 12345, "pid": None, "rc": None, "ended": None})
    assert detached_job.status("dead")["state"] == "lost"
    assert detached_job.run([PY, "-c", "pass"], name="dead")[0] == 0   # a lost job is relaunched, not waited on forever


def test_cli_status_and_wait(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    assert detached_job.main(["run", "--name", "c", "--", PY, "-c", "pass"]) == 0
    assert capsys.readouterr().out.startswith("PASS rc=0 ")
    assert detached_job.main(["status", "c"]) == 0
    assert detached_job.main(["wait", "c"]) == 0
    assert detached_job.main(["status", "nope"]) == 2


def test_concurrent_starts_of_one_name_launch_one_supervisor(tmp_path, monkeypatch):
    """Astra #96: two `start(name="gate")` calls both saw no job before either wrote its state and both launched a supervisor."""
    import threading
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    launched, seen = [], []
    real_status = detached_job.status
    gate = threading.Barrier(2)

    def racing_status(name):
        st = real_status(name)
        if len(seen) < 2:   # the two check-phase reads meet here (unless one is serialized behind the other)
            seen.append(st)
            try:
                gate.wait(timeout=2)
            except threading.BrokenBarrierError:
                pass
        return st

    class FakeSupervisor:
        def __init__(self, argv, **kw):
            launched.append(argv)
            self.pid = 1

        def poll(self):
            return 0

    monkeypatch.setattr(detached_job, "status", racing_status)
    monkeypatch.setattr(detached_job.subprocess, "Popen", FakeSupervisor)
    ts = [threading.Thread(target=detached_job.start, args=([PY, "-c", "pass"],), kwargs={"name": "gate"}) for _ in range(2)]
    for t in ts:
        t.start()
    for t in ts:
        t.join(60)
    assert len(launched) == 1


def test_a_stale_supervisor_never_runs_or_overwrites_a_newer_execution(tmp_path, monkeypatch):
    """Astra #96: each execution has its own identity; a supervisor for an older run of the name exits without touching the state."""
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    marker = tmp_path / "ran.txt"
    st = {"name": "g", "cmd": [PY, "-c", f"open({str(marker)!r}, 'w').write('x')"], "cwd": str(tmp_path), "log": str(tmp_path / "g.log"),
          "timeout": None, "started": time.time(), "state": "starting", "supervisor_pid": None, "pid": None, "rc": None, "ended": None,
          "run_id": "newer"}
    detached_job.write_state(st)
    detached_job.supervise(detached_job.state_path("g"), "older")
    assert not marker.exists() and detached_job.read_state("g") == st


def test_a_failed_running_snapshot_kills_and_reaps_the_child(tmp_path, monkeypatch):
    """Astra #97: an OSError writing the running snapshot (ledger-lock timeout) left the launched command running untracked."""
    monkeypatch.setenv("MC2_JOBS_DIR", str(tmp_path))
    st = {"name": "k", "cmd": [PY, "-c", "import time; time.sleep(60)"], "cwd": str(tmp_path), "log": str(tmp_path / "k.log"),
          "timeout": None, "started": time.time(), "state": "starting", "supervisor_pid": None, "pid": None, "rc": None, "ended": None,
          "run_id": "r1"}
    detached_job.write_state(st)
    children = []
    real_popen, real_write = detached_job.subprocess.Popen, detached_job.write_state

    def popen(*a, **k):
        p = real_popen(*a, **k)   # background-launch: allow test spawns a sleeping python under sys.executable; never the game
        children.append(p)
        return p

    def write(s, **k):
        if s.get("state") == "running":
            raise OSError("timed out acquiring ledger lock")
        return real_write(s, **k)
    monkeypatch.setattr(detached_job.subprocess, "Popen", popen)
    monkeypatch.setattr(detached_job, "write_state", write)
    try:
        detached_job.supervise(detached_job.state_path("k"))
        assert children and children[0].poll() is not None   # killed and reaped before the supervisor returned
        final = detached_job.read_state("k")
        assert final["state"] == "done" and final["rc"] != 0
    finally:
        for p in children:
            if p.poll() is None:
                p.kill()
                p.wait()
