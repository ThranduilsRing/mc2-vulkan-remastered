"""box_run robustness (lane box-run-robust-1): no silent PC fallback, probe retry/backoff, SSH-drop tolerant polling, host lease before GPU."""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run  # noqa: E402
import run_visual_capture  # noqa: E402


def test_box_rejects_only_requested_pins_changed_since_fork(monkeypatch, tmp_path):
    mc10 = "tests/smoke/sim_determinism/mc2_10.json"
    saveload = "tests/saveload/baselines/linux/mc2_01.json"
    mc24 = "tests/smoke/sim_determinism/mc2_24.json"
    monkeypatch.setattr(box_run.integration_ref, "resolve", lambda repo: "origin/main")
    replies = {
        ("rev-parse", "origin/main"): "upstream",
        ("merge-base", "lane", "upstream"): "fork",
        ("diff", "--name-only", "fork", "upstream", "--", saveload, mc10, mc24): f"{mc10}\n{saveload}",
        ("diff", "--name-only", "lane", "upstream", "--", mc10, saveload): mc10,
    }
    monkeypatch.setattr(box_run, "git", lambda *args, repo: replies[args])
    assert box_run.stale_sim_pins(tmp_path, ["determinism:mc2_10:audit", "saveload",
                                             "determinism:mc2_24", "capture:mc2_01:foo"], "lane") == (
        "origin/main", [mc10])
    assert box_run.stale_sim_pins(tmp_path, ["capture:mc2_01:foo"], "lane") == (None, [])


def test_box_capture_budget_covers_observed_slow_4k_run(monkeypatch):
    default = re.search(r"export MC2_CAPTURE_MIN_FPS=\$\{MC2_CAPTURE_MIN_FPS:-(\d+)\}", box_run.REMOTE)
    assert default
    monkeypatch.setenv("MC2_CAPTURE_MIN_FPS", default[1])
    # The old 98 s budget ended at frame 300 at about 2.4 fps.
    assert run_visual_capture.default_duration(1, 431, 30) > (431 + 30) / 2.4


def _main(monkeypatch, *argv, probe_rc=1):
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    monkeypatch.setattr(box_run, "probe", lambda: probe_rc)
    monkeypatch.delenv("MC2_BOX_LOCAL", raising=False)
    monkeypatch.delenv("MC2_BOX_AUTO_LOCAL", raising=False)
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), *argv])
    return box_run.main()


def _pc_run(monkeypatch):
    import pc_run
    seen = []
    monkeypatch.setattr(pc_run, "run_rows", lambda rows, repo, **k: seen.append(list(rows)) or 0)
    return seen


def test_box_requested_probe_fails_is_loud_failure_not_pc(monkeypatch, capsys):
    seen = _pc_run(monkeypatch)
    assert _main(monkeypatch, "--gpu", "auto", "--", "unit") == box_run.UNREACHABLE_EXIT == 6
    assert seen == [] and "BOX_UNREACHABLE" in capsys.readouterr().err


def test_queue_and_gate_and_numeric_gpu_also_fail_loudly(monkeypatch):
    seen = _pc_run(monkeypatch)
    for argv in (["--detach", "--", "unit"], ["--gate"], ["--gpu", "2", "--", "smoke-lite"]):
        assert _main(monkeypatch, *argv) == box_run.UNREACHABLE_EXIT, argv
    assert seen == []


def test_allow_local_opts_into_pc_fallback(monkeypatch, capsys):
    seen = _pc_run(monkeypatch)
    assert _main(monkeypatch, "--allow-local", "--", "unit") == 0
    assert seen == [["unit"]] and "--allow-local" in capsys.readouterr().err


def test_old_auto_local_default_is_gone_but_env_opt_in_works(monkeypatch):
    seen = _pc_run(monkeypatch)
    assert _main(monkeypatch, "--", "unit") == box_run.UNREACHABLE_EXIT
    monkeypatch.setenv("MC2_BOX_AUTO_LOCAL", "1")
    monkeypatch.setattr(box_run, "probe", lambda: 1)
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), "--", "unit"])
    assert box_run.main() == 0 and seen == [["unit"]]


def test_explicit_local_still_runs_on_pc_without_probe(monkeypatch):
    seen = _pc_run(monkeypatch)
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    monkeypatch.setattr(box_run, "probe", lambda: (_ for _ in ()).throw(AssertionError("no probe for --local")))
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), "--local", "--", "unit"])
    assert box_run.main() == 0 and seen == [["unit"]]


def _probe_setup(monkeypatch, results):
    calls, waits = [], []
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    monkeypatch.setattr(box_run, "_backoff", waits.append)

    def fake_run(cmd, **kw):
        calls.append((cmd, kw))
        r = results[len(calls) - 1]
        if isinstance(r, Exception):
            raise r
        return SimpleNamespace(returncode=r)
    monkeypatch.setattr(box_run, "run", fake_run)
    return calls, waits


def test_probe_retries_five_times_with_growing_backoff_and_loaded_host_timeouts(monkeypatch):
    calls, waits = _probe_setup(monkeypatch, [subprocess.TimeoutExpired("ssh", 120), 255, 255, 255, 255])
    assert box_run.probe() != 0
    assert len(calls) == 5 and waits == [5, 10, 15, 20]
    cmd, kw = calls[0]
    assert "ConnectTimeout=90" in cmd and "BatchMode=yes" in cmd and "for-each-ref" in cmd[-1] and kw["timeout"] == 120


def test_probe_succeeds_on_late_attempt(monkeypatch):
    calls, _ = _probe_setup(monkeypatch, [255, 255, 255, 0])
    assert box_run.probe() == 0 and len(calls) == 4


def test_poll_survives_a_long_ssh_drop_then_reports_link_lost(monkeypatch, capsys):
    waits, n = [], []
    monkeypatch.setattr(box_run, "_backoff", waits.append)

    def drop(cmd, **kw):
        n.append(1)
        return SimpleNamespace(returncode=255, stderr=b"broken pipe", stdout=b"")
    monkeypatch.setattr(box_run, "run", drop)
    try:
        box_run.retry_ssh(["ssh", "x"], attempts=box_run.POLL_ATTEMPTS, backoff_cap=30, capture_output=True)
    except box_run.LinkLost:
        pass
    else:
        raise AssertionError("LinkLost expected")
    assert len(n) == box_run.POLL_ATTEMPTS and max(waits) == 30 and sum(waits) >= 150


def test_link_lost_prints_resume_command_and_exit_7(monkeypatch, capsys):
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    monkeypatch.setattr(box_run, "attach_job", lambda *a, **k: (_ for _ in ()).throw(box_run.LinkLost("down")))
    rid = "lane-x/0123abcd/" + "f" * 32
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), "--wait", rid])   # --wait RUN_ID is --resume
    assert box_run.main() == box_run.LINK_LOST_EXIT == 7
    assert f"--resume {rid}" in capsys.readouterr().err


def test_remote_script_takes_host_lease_check_before_gpu_in_gl_run():
    body = box_run.GPU_LOCK_LIB
    gl_run = body[body.index("gl_run() {"):]
    assert gl_run.index("take_lock; own=1") < gl_run.index("gl_lease_gate") < gl_run.index("gl_prefix")
    gate = body[body.index("gl_lease_gate() {"):body.index("gl_run() {")]
    # busy lease: the GPU is dropped (drop_lock) BEFORE sleeping, then re-queued by take_lock
    assert gate.index("drop_lock") < gate.index("sleep") < gate.index("take_lock")
    assert "HOST_LEASE_FIRST" in gate and "MC2_BOX_LEASE_PRE_S" in gate


def test_lease_gate_shell_releases_gpu_while_busy_then_retakes():
    import shutil
    bash = shutil.which("bash")
    if not bash:
        pytest.skip("bash not available")
    lib = box_run.GPU_LOCK_LIB
    gate = lib[lib.index("gl_lease_free() {"):lib.index("gl_run() {")]
    script = r'''
SECONDS=0; GOT=1; n=0; log=""
drop_lock() { GOT=""; log="$log drop"; }
take_lock() { GOT=1; log="$log take"; }
gl_lease_free() { n=$((n+1)); [ $n -ge 3 ]; }
sleep() { :; }
''' + gate[gate.index("gl_lease_gate() {"):] + '''
gl_lease_gate; echo "$log|$GOT|$GL_RETAKEN"
'''
    import console_child
    r = console_child.run_console(subprocess.run, [bash, "-c", script], capture_output=True, text=True)
    last = r.stdout.strip().splitlines()[-1]
    assert last == " drop take|1|1", r.stdout + r.stderr


def test_lease_gate_shell_rechecks_the_lease_after_a_blocking_retake():
    """take_lock blocks on the GPU queue: a lease that turned busy while it waited must send the GPU back, not launch on it."""
    import shutil
    bash = shutil.which("bash")
    if not bash:
        pytest.skip("bash not available")
    lib = box_run.GPU_LOCK_LIB
    gate = lib[lib.index("gl_lease_free() {"):lib.index("gl_run() {")]
    script = r'''
SECONDS=0; GOT=""; n=0; log=""
drop_lock() { GOT=""; log="$log drop"; }
take_lock() { GOT=1; log="$log take"; }
gl_lease_free() { n=$((n+1)); [ $n -ne 2 ]; }   # free, busy right after the take, then free again
sleep() { :; }
''' + gate[gate.index("gl_lease_gate() {"):] + '''
gl_lease_gate; echo "$log|$GOT|$GL_RETAKEN"
'''
    import console_child
    r = console_child.run_console(subprocess.run, [bash, "-c", script], capture_output=True, text=True)
    assert r.stdout.strip().splitlines()[-1] == " take drop take|1|1", r.stdout + r.stderr


def test_host_lease_free_subcommand(tmp_path, monkeypatch):
    from smoke_lib import host_lease
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "lease.json"))
    monkeypatch.setenv("MC2_HOST_GAME_SLOTS", "1")
    assert host_lease.main(["free"]) == 0
    monkeypatch.setattr(host_lease, "_records", lambda: [(tmp_path / "x", {"pid": 1})])
    monkeypatch.setattr(host_lease, "_holder_alive", lambda rec: True)
    assert host_lease.main(["free"]) == 1
    monkeypatch.setattr(host_lease, "_holder_alive", lambda rec: False)
    assert host_lease.main(["free"]) == 0


def test_help_documents_exit_codes_and_flags():
    src = Path(box_run.__file__).read_text(encoding="utf-8")
    assert re.search(r"--allow-local", src) and "--detach" in src and "Exit 6 = box unreachable" in src


def _slow_clock(monkeypatch, step=5.0):
    """box_run.time.monotonic advances `step` s per call: a probe then has a real wall time (the command time is clamped to it)."""
    t = [0.0]
    def mono():
        t[0] += step
        return t[0]
    monkeypatch.setattr(box_run.time, "monotonic", mono)


def test_probe_is_one_call_that_also_lists_mirror_refs_and_logs_handshake_vs_command(monkeypatch, capsys):
    sha_a, sha_b = "a" * 40, "b" * 40
    out = f"banner\n@@T 100.000 100.030\n{sha_a}\n{sha_b}\n"
    calls = []
    _slow_clock(monkeypatch)
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    monkeypatch.setattr(box_run, "MIRROR_REFS", None)
    monkeypatch.setattr(box_run, "run", lambda cmd, **kw: calls.append(cmd) or SimpleNamespace(returncode=0, stdout=out))
    assert box_run.probe() == 0
    err = capsys.readouterr().err
    assert len(calls) == 1 and "command=0.03s" in err and "handshake=" in err and "mirror_refs=2" in err
    assert box_run.MIRROR_REFS == {sha_a, sha_b}
    # ref tips need no further round trip
    assert box_run.box_has(sha_a) is True and len(calls) == 1
    monkeypatch.setattr(box_run, "run", lambda *a, **k: (_ for _ in ()).throw(AssertionError("bundle_exclusions must use the probe's listing")))
    monkeypatch.setattr(box_run.console_child, "run_console",
                        lambda *a, **k: SimpleNamespace(stdout=f"{sha_a} commit 123\n{sha_b} commit 456\n"))
    have, excl = box_run.bundle_exclusions(ROOT)
    assert set(have) == {sha_a, sha_b} and set(excl) == {"^" + sha_a, "^" + sha_b}


def test_ssh_call_timeout_is_far_above_the_measured_40s_handshake():
    assert box_run.SSH_CALL_TIMEOUT >= 150 and box_run.PROBE_TIMEOUT >= 100 and box_run.PROBE_CONNECT_TIMEOUT >= 60


def test_retry_ssh_and_probe_pass_the_audited_timeouts_to_run(monkeypatch):
    seen = []
    def fake(cmd, **kw):
        seen.append(kw.get("timeout"))
        return SimpleNamespace(returncode=0, stdout="@@T 1.0 1.1\n")
    monkeypatch.setattr(box_run, "run", fake)
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)
    box_run.retry_ssh(["ssh", "x"], capture_output=True)
    assert box_run.probe() == 0
    assert seen == [box_run.SSH_CALL_TIMEOUT, box_run.PROBE_TIMEOUT]


def test_poll_job_asks_retry_ssh_for_the_drop_tolerant_attempts(monkeypatch, tmp_path):
    got = {}
    def fake(cmd, **kw):
        got.update(kw)
        return f"rc {box_run.RC_BOX_INFRA}"
    monkeypatch.setattr(box_run, "retry_ssh", fake)
    box_run.poll_job("job", tmp_path)
    assert got["attempts"] == box_run.POLL_ATTEMPTS and got["backoff_cap"] == 30


def test_probe_clears_the_mirror_listing_and_handles_missing_marker_and_clock_steps(monkeypatch, capsys):
    sha = "c" * 40
    _slow_clock(monkeypatch)
    monkeypatch.setattr(box_run, "box_retired", lambda *a, **k: False)

    def probe_with(stdout):
        monkeypatch.setattr(box_run, "run", lambda cmd, **kw: SimpleNamespace(returncode=0, stdout=stdout))
        return box_run.probe()
    monkeypatch.setattr(box_run, "MIRROR_REFS", {sha})
    assert probe_with("banner only, no marker\n") == 0
    assert box_run.MIRROR_REFS is None   # the earlier listing is gone: box_has no longer trusts it
    assert probe_with("@@T 1.0 1.0\n") == 0 and box_run.MIRROR_REFS is None   # empty listing
    capsys.readouterr()
    assert probe_with("@@T 200.0 100.0\n" + sha + "\n") == 0   # the box clock stepped back: the command time is clamped, not negative
    assert "command=0.00s" in capsys.readouterr().err and box_run.MIRROR_REFS == {sha}


def test_box_has_miss_asks_the_box_and_every_attempt_counts_as_an_ssh_call(monkeypatch):
    monkeypatch.setattr(box_run, "MIRROR_REFS", {"a" * 40})
    calls = []
    monkeypatch.setattr(box_run, "retry_ssh", lambda cmd, **kw: calls.append(cmd) or "present\n")
    assert box_run.box_has("b" * 40) is True and len(calls) == 1
    monkeypatch.setattr(box_run, "ssh_mux_supported", lambda: False)
    monkeypatch.setattr(box_run, "SSH_CALLS", 0)
    monkeypatch.setattr(box_run.build_tokens, "acquire", lambda *a, **k: __import__("contextlib").nullcontext(1))
    monkeypatch.setattr(box_run, "_backoff", lambda s: None)
    monkeypatch.setattr(box_run.time, "sleep", lambda s: None)
    rcs = iter([255, 255, 0])
    monkeypatch.setattr(box_run.subprocess, "run", lambda *a, **k: SimpleNamespace(returncode=next(rcs), stderr=b"timed out during banner exchange", stdout=b""))
    box_run.run(["ssh", "x"], capture_output=True)
    assert box_run.SSH_CALLS == 3


def _stale_git(monkeypatch, ancestor, behind):
    monkeypatch.delenv("MC2_BOX_ALLOW_STALE", raising=False)
    monkeypatch.setattr(box_run.integration_ref, "resolve", lambda repo: "origin/main")

    def fake_run(fn, cmd, **kw):
        if "--is-ancestor" in cmd:
            return SimpleNamespace(returncode=0 if ancestor else 1, stdout="")
        return SimpleNamespace(returncode=0, stdout=f"{behind}\n")
    monkeypatch.setattr(box_run.console_child, "run_console", fake_run)


def test_stale_client_refuses_diverged_and_far_behind(monkeypatch, tmp_path):
    _stale_git(monkeypatch, ancestor=False, behind=363)
    msg = box_run.stale_client(tmp_path)
    assert msg and "A:/Games/mc2-maintools" in msg and "exit 9" in msg


def test_stale_client_allows_ancestor_or_near_tip(monkeypatch, tmp_path):
    _stale_git(monkeypatch, ancestor=True, behind=363)
    assert box_run.stale_client(tmp_path) is None
    _stale_git(monkeypatch, ancestor=False, behind=20)
    assert box_run.stale_client(tmp_path) is None


def test_stale_client_override_and_no_ref(monkeypatch, tmp_path):
    _stale_git(monkeypatch, ancestor=False, behind=363)
    monkeypatch.setenv("MC2_BOX_ALLOW_STALE", "1")
    assert box_run.stale_client(tmp_path) is None
    monkeypatch.delenv("MC2_BOX_ALLOW_STALE")
    monkeypatch.setattr(box_run.integration_ref, "resolve", lambda repo: None)
    assert box_run.stale_client(tmp_path) is None
