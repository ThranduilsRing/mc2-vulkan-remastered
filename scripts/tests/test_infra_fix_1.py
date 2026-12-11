"""infra-fix-1 (2026-12-09): lane_slot status never hangs on a wedged git; whose_mc2 / box_run / blender / release-hook items below."""
import os
import subprocess
import sys
import time

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import lane_slot  # noqa: E402
import console_child  # noqa: E402


def test_git_timeout_returns_rc_124_not_a_hang(monkeypatch):
    def hang(argv, **kw):
        assert kw["timeout"] == 3
        raise subprocess.TimeoutExpired(argv, kw["timeout"])
    monkeypatch.setattr(lane_slot.subprocess, "run", hang)
    rc, out, err = lane_slot.git(".", "status", timeout=3)
    assert rc == lane_slot.TIMED_OUT and "timed out" in err


def test_status_answers_fast_when_every_git_call_hangs(monkeypatch, capsys):
    monkeypatch.setattr(lane_slot, "STATUS_GIT_TIMEOUT", 1)

    def hang(argv, **kw):
        raise subprocess.TimeoutExpired(argv, kw["timeout"])
    monkeypatch.setattr(lane_slot.subprocess, "run", hang)
    monkeypatch.setattr(lane_slot, "claims", dict)
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)
    before = (lane_slot.GIT_TIMEOUT, lane_slot.GIT_CREATIONFLAGS)
    t = time.time()
    lane_slot.status()
    assert time.time() - t < 10
    assert (lane_slot.GIT_TIMEOUT, lane_slot.GIT_CREATIONFLAGS) == before   # status leaves no global side effects
    assert "free" in capsys.readouterr().out


def test_slice_preflight_stops_on_symbol_changed_on_integration_ref(tmp_path, monkeypatch):
    """Item 6: the mainline is the integration ref (not the frozen nifty branch), and --base defaults to the fork point."""
    sys.path.insert(0, os.path.join(ROOT, "tools", "repo_intel"))
    import integration_ref
    import repo_query

    def g(*a):
        console_child.run_console(subprocess.run, ["git", "-C", str(tmp_path), "-c", "user.name=t", "-c", "user.email=t@e.invalid", *a], check=True,
                                  capture_output=True)
    g("init", "-b", "main")
    (tmp_path / "a.cpp").write_text("int stale_fn() { return 1; }\n")
    g("add", "."); g("commit", "-m", "base")
    g("switch", "-c", "lane")
    g("switch", "main")
    (tmp_path / "a.cpp").write_text("int stale_fn() { return 2; }\n")
    g("commit", "-am", "someone fixed stale_fn")
    g("branch", "origin-main")           # stands in for origin/main
    g("switch", "lane")
    monkeypatch.setenv("MC2_INTEGRATION_REF", "origin-main")
    assert integration_ref.name() == "origin-main"
    r = repo_query.slice_preflight(str(tmp_path), symbols=["stale_fn"], paths=["a.cpp"])   # no base, no nifty
    assert r["verdict"] == "STOP", r


def test_box_run_has_no_pueue_queue_and_wait_takes_only_a_run_id(monkeypatch):
    import box_run
    src = open(os.path.join(ROOT, "tools", "box_run.py"), encoding="utf-8").read()
    assert "pueue add" not in src and "{PUEUE} add" not in src and not hasattr(box_run, "task_state") and not hasattr(box_run, "pick_gpu")
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--queue", "unit"])
    with pytest.raises(SystemExit):
        box_run.main()                      # --queue no longer exists
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--wait", "42"])
    with pytest.raises(SystemExit):
        box_run.main()                      # a bare task id is refused: only a --detach RUN_ID collects


def test_box_ssh_mux_opt_in_on_windows(monkeypatch):
    import box_run
    box_run.ssh_mux_supported.cache_clear()
    monkeypatch.setenv("MC2_BOX_SSH_MUX", "1")
    assert box_run.ssh_mux_supported() is True
    box_run.ssh_mux_supported.cache_clear()
    monkeypatch.setenv("MC2_BOX_SSH_MUX", "0")
    assert box_run.ssh_mux_supported() is False
    box_run.ssh_mux_supported.cache_clear()


def test_blender_launcher_caps_threads_at_8(monkeypatch):
    sys.path.insert(0, os.path.join(ROOT, "tools", "blender_pipeline"))
    import blender_runner
    for env, want in ((None, "8"), ("64", "8"), ("4", "4"), ("0", "1"), ("x", "8")):
        if env is None:
            monkeypatch.delenv("MC2_BLENDER_THREADS", raising=False)
        else:
            monkeypatch.setenv("MC2_BLENDER_THREADS", env)
        cmd = blender_runner.build_blender_cmd("blender", "recipe.py", {})
        assert cmd[cmd.index("--threads") + 1] == want, (env, cmd)
        assert cmd.index("--threads") < cmd.index("--python")   # a startup option: it must precede the scripts


def test_lane_bg_reaps_only_recorded_helpers_whose_cmdline_names_the_scratch_root(tmp_path):
    pytest.importorskip("psutil")
    import lane_bg
    d = tmp_path / "mc2-tmp"
    d.mkdir()
    poll = d / "poll_wait.py"
    poll.write_text("import time\ntime.sleep(300)\n")
    mine = subprocess.Popen([sys.executable, str(poll)])  # background-launch: allow test helper (hidden console child, killed in the test)
    other = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(300)"])         # not recorded: must survive  # background-launch: allow test helper (hidden console child, killed in the test)
    outside = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(300)  # lane"])  # recorded, but not under mc2-tmp  # background-launch: allow test helper (hidden console child, killed in the test)
    try:
        time.sleep(0.5)
        lane_bg.register("slot03", mine.pid, "poll", root=tmp_path)
        lane_bg.register("slot03", outside.pid, "wrong-place", root=tmp_path)
        dry = {pid: v for pid, _, v in lane_bg.reap("slot03", apply=False, root=tmp_path)}
        assert dry[mine.pid] == "would kill" and dry[outside.pid].startswith("not touched") and mine.poll() is None
        got = {pid: v for pid, _, v in lane_bg.reap("slot03", apply=True, root=tmp_path)}
        assert got[mine.pid] == "killed" and got[outside.pid].startswith("not touched")
        mine.wait(timeout=10)
        assert other.poll() is None and outside.poll() is None
        assert lane_bg.records("slot03", root=tmp_path) == []
    finally:
        for p in (mine, other, outside):
            p.kill()
            p.wait()


def test_whose_mc2_selftest_classifies_orphan_lane_exe_as_lane_stray_exit_5():
    ops = "A:/Games/mc2-ops/whose_mc2.py"   # ops tools are not in git: skip where the ops folder is absent
    if not os.path.isfile(ops):
        pytest.skip("A:/Games/mc2-ops/whose_mc2.py not present")
    r = subprocess.run([sys.executable, ops, "--selftest"], capture_output=True, text=True, timeout=60)  # background-launch: allow test helper (hidden console child, killed in the test)
    assert r.returncode == 0 and "selftest OK" in r.stdout, r.stdout + r.stderr
    assert 'owner="lane-stray"' in open(ops, encoding="utf-8").read()
