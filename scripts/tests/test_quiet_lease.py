"""PERF-40 quiet-XTX lease and PERF-41 paired A/B arms (offline: no game, no GPU)."""
import json
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from smoke_lib import quiet_lease  # noqa: E402
import build_tokens  # noqa: E402
import profile_4k  # noqa: E402


@pytest.fixture(autouse=True)
def private_lease(tmp_path, monkeypatch):
    monkeypatch.setenv(quiet_lease.PATH_ENV, str(tmp_path / "quiet.json"))
    monkeypatch.delenv(quiet_lease.ID_ENV, raising=False)
    yield
    quiet_lease.release()


def foreign_lease(pid=None, expires=None, deadline=None, now=None):
    """Write a lease owned by another process (default: the live parent process)."""
    now = now or quiet_lease.time.time()
    pid = pid or os.getppid()
    rec = {"id": "other", "pid": pid, "created": quiet_lease._created(pid), "tag": "other-run", "acquired": now,
           "expires": expires if expires is not None else now + 600, "deadline": deadline if deadline is not None else now + 3600}
    quiet_lease.path().write_text(json.dumps(rec), encoding="utf-8")
    return rec


def test_no_lease_does_not_wait():
    assert quiet_lease.active() is None
    assert quiet_lease.wait_clear("build", timeout_s=0) < 1


def test_foreign_lease_blocks_until_timeout():
    foreign_lease()
    waits = []
    assert quiet_lease.wait_clear("build", timeout_s=3, sleep=waits.append, log=lambda m: None, clock=iter(range(0, 100)).__next__) is None
    assert waits


def test_holder_and_children_pass():
    quiet_lease.acquire("me")
    assert quiet_lease.wait_clear("build", timeout_s=0) is not None
    rec = quiet_lease.active()
    assert os.environ[quiet_lease.ID_ENV] == rec["id"]
    # a child sees the inherited id, not our pid
    rec["pid"] = os.getppid()
    rec["created"] = quiet_lease._created(rec["pid"])   # else liveness compares our start time to the parent's (only within 2 s when the parent just spawned us)
    quiet_lease.path().write_text(json.dumps(rec), encoding="utf-8")
    assert quiet_lease.is_holder(quiet_lease.active())


def test_expired_dead_and_past_deadline_leases_vanish():
    now = quiet_lease.time.time()
    foreign_lease(expires=now - 1)
    assert quiet_lease.active() is None
    foreign_lease(deadline=now - 1)
    assert quiet_lease.active() is None
    foreign_lease(pid=2 ** 22 + 12345)
    assert quiet_lease.active() is None
    assert quiet_lease.wait_clear("x", timeout_s=0) < 1


def test_renew_never_passes_the_deadline_and_release_frees():
    rec = quiet_lease.acquire("me", ttl_s=10, max_total_s=100)
    out = quiet_lease.renew(ttl_s=10_000)
    assert out["expires"] == rec["deadline"]
    assert quiet_lease.release()
    assert quiet_lease.active() is None


def test_cannot_take_a_live_foreign_lease_and_cannot_release_it():
    foreign_lease()
    with pytest.raises(quiet_lease.QuietLeaseBusy):
        quiet_lease.acquire("me")
    assert not quiet_lease.release()
    assert quiet_lease.active() is not None


def test_stale_lease_is_taken_over():
    foreign_lease(expires=quiet_lease.time.time() - 5)
    assert quiet_lease.acquire("me")["tag"] == "me"


def test_build_tokens_runs_without_a_lease(tmp_path):
    tokens = build_tokens.acquire(2, total=4, directory=str(tmp_path / "tok"), timeout_s=5)
    assert len(tokens) == 2
    tokens.close()


def test_game_launch_waits_for_the_lease(monkeypatch):
    from smoke_lib import host_lease
    foreign_lease()
    # Hermetic: the live host's own lease records / OFF switch must not short-circuit acquire() before the quiet-lease wait
    # (a lane game running on the PC made this test miss its raise).
    monkeypatch.setattr(host_lease, "disabled", lambda log=None: False)
    monkeypatch.setattr(host_lease, "_records", lambda: [])
    monkeypatch.setattr(host_lease, "holds", lambda: False)
    monkeypatch.setenv(host_lease.TIMEOUT_ENV, "0.0001")
    with pytest.raises(host_lease.HostLeaseBusy, match="quiet lease"):
        host_lease.acquire("lane smoke", wait=False)


# ---- PERF-41 --------------------------------------------------------------------------------------------------------

def test_parse_arms():
    (a, env_a, exe_a), (b, env_b, exe_b) = profile_4k.parse_arms(["A:MC2_VK_SUN_CACHE_PX=2048", "B:MC2_VK_SUN_CACHE_PX=4096,exe=G:/x/mc2.exe"])
    assert (a, env_a, exe_a) == ("A", {"MC2_VK_SUN_CACHE_PX": "2048"}, None)
    assert b == "B" and env_b == {"MC2_VK_SUN_CACHE_PX": "4096"} and str(exe_b).endswith("mc2.exe")
    assert profile_4k.parse_arms([]) == []


@pytest.mark.parametrize("bad", [["A:MC2_X=1"], ["A:MC2_X=1", "A:MC2_X=2"], ["A:BAD", "B:MC2_X=1"], ["A:HOME=1", "B:MC2_X=1"],
                                 ["A:MC2_HARNESS_GPU=1", "B:MC2_X=1"], ["A:MC2_X=1,MC2_X=2", "B:MC2_X=1"], ["nolabel", "B:MC2_X=1"]])
def test_bad_arms_rejected(bad):
    with pytest.raises(ValueError):
        profile_4k.parse_arms(bad)


def test_order_alternates():
    assert [profile_4k.arm_order(k, ["A", "B"]) for k in range(4)] == [["A", "B"], ["B", "A"], ["A", "B"], ["B", "A"]]


def test_paired_stats_detect_known_shift_and_not_null():
    a = [10.00, 10.05, 9.98, 10.02, 10.01]
    shifted = profile_4k.paired_stats(a, [v + 0.300 + e for v, e in zip(a, (0.01, -0.01, 0.005, -0.005, 0.0))])
    assert shifted["detected"] and abs(shifted["mean_delta"] - 0.3) < 0.01 and shifted["n"] == 5
    null = profile_4k.paired_stats(a, [v + e for v, e in zip(a, (0.04, -0.03, 0.02, -0.04, 0.01))])
    assert not null["detected"]
    assert not profile_4k.paired_stats([1.0], [1.3])["detected"]   # one pair is not a comparison


def test_paired_report_skips_noisy_and_incomplete_pairs(tmp_path, monkeypatch):
    def fake(name, d, meta):
        base = 10.0 + (0.3 if d.name == "B" else 0.0) + int(d.parent.name[4:]) * 0.001
        return {"gpu_frame": {"p50_ms": base}, "cpu_busy": {"p50_ms": 2.0}, "cpu_frame": {"p50_ms": 3.0}}
    monkeypatch.setattr(profile_4k, "analyze_scene", fake)
    for k in range(4):
        for label in "AB":
            d = tmp_path / "mc2_01" / f"pair{k}" / label
            d.mkdir(parents=True)
            (d / "frames.jsonl").write_text("{}\n", encoding="utf-8")
            (d / "machine-load.json").write_text(json.dumps({"quiet_gate_passed": not (k == 2 and label == "B")}), encoding="utf-8")
    (tmp_path / "mc2_01" / "pair3" / "B" / "machine-load.json").unlink()
    rep = profile_4k.paired_report(tmp_path, "mc2_01", ["A", "B"], 4)
    assert rep["complete_pairs"] == 2 and rep["incomplete_or_noisy_pairs"] == [2, 3]
    assert abs(rep["metrics"]["gpu_p50"]["mean_delta"] - 0.3) < 1e-6
    assert (tmp_path / "paired-mc2_01.md").exists()


def test_battle_arm_env_must_be_forwarded():
    with pytest.raises(RuntimeError, match="not forwarded"):
        with profile_4k.arm_environ("battle-day", {"MC2_VK_SUN_CACHE_PX": "1"}):
            pass
    with profile_4k.arm_environ("battle-day", {"MC2_SIM_OVERLAP": "1"}):
        assert os.environ["MC2_SIM_OVERLAP"] == "1"
    assert os.environ.get("MC2_SIM_OVERLAP") != "1"


def test_drain_waits_for_inflight_work_then_stops_at_the_bound():
    seen = iter([["build pid 1"], ["build pid 1"], []])
    naps = []
    assert profile_4k.drain_background(100, probe=lambda: next(seen), sleep=naps.append, clock=iter(range(0, 99)).__next__)
    assert len(naps) == 2
    assert not profile_4k.drain_background(3, probe=lambda: ["deploy pid 2"], sleep=lambda s: None, clock=iter(range(0, 99)).__next__)


def test_builds_and_deploys_never_wait_on_the_lease(tmp_path):
    import deploy_payload
    foreign_lease()
    assert not hasattr(deploy_payload, "wait_quiet_xtx_lease")
    tokens = build_tokens.acquire(2, total=4, directory=str(tmp_path / "tok2"), timeout_s=5)
    assert len(tokens) == 2          # a live foreign lease no longer holds a build
    tokens.close()


def test_compile_cores_never_overlap_game_cores():
    from smoke_lib import host_lease
    games = sum(host_lease.game_masks())                       # CPU_SPLIT game0 | game1 (the pinned game cores), independent of MC2_NO_CPU_PIN
    compile_mask = host_lease.CPU_SPLIT_DEFAULT["compile"]
    assert games == 0xF                                        # logical CPUs 0-3 = physical cores 0 and 1
    assert games & compile_mask == 0
    assert compile_mask & 0xF == 0   # cores 0/1 (logical 0-3) are never a build core


def test_timing_priority_is_opt_in_and_above_the_lane_default():
    from smoke_lib import host_lease
    assert host_lease.TIMING_PRIORITY_CLASSES["ABOVE_NORMAL"] == 0x8000 and host_lease.TIMING_PRIORITY_CLASSES["NORMAL"] == 0x20
    assert host_lease.TIMING_PRIORITY_ENV not in os.environ     # lane functional games stay BELOW_NORMAL
    with profile_4k.capture_lease("cap", 10, probe=lambda: []):
        assert os.environ[host_lease.TIMING_PRIORITY_ENV] == "ABOVE_NORMAL"
    assert host_lease.TIMING_PRIORITY_ENV not in os.environ


# --- owner rule 12-11: per-capture holds, hard 180 s cap ---

def test_cap_default_is_180s_and_acquire_clamps_deadline():
    assert quiet_lease.MAX_HOLD_S == 180
    rec = quiet_lease.acquire("me", max_total_s=7200, ttl_s=900)
    assert rec["deadline"] - rec["acquired"] <= 180 + 1e-6
    assert rec["expires"] - rec["acquired"] <= 180 + 1e-6
    assert 170 < quiet_lease.remaining_s() <= 180


def test_renew_past_the_cap_refuses_and_logs(capsys):
    t0 = quiet_lease.time.time()
    rec = quiet_lease.acquire("me", clock=lambda: t0)
    assert quiet_lease.renew(clock=lambda: t0 + 100)["expires"] <= rec["acquired"] + 180 + 1e-6
    assert quiet_lease.renew(clock=lambda: t0 + 181) is None
    assert "REFUSED renew" in capsys.readouterr().out


def test_lease_older_than_cap_plus_grace_is_stale_even_with_a_long_deadline():
    now = quiet_lease.time.time()
    foreign_lease(expires=now + 5000, deadline=now + 7200)          # an old-style record: 2 h deadline, live holder
    rec = json.loads(quiet_lease.path().read_text())
    rec["acquired"] = now - (quiet_lease.MAX_HOLD_S + quiet_lease.GRACE_S - 5)
    quiet_lease.path().write_text(json.dumps(rec))
    assert quiet_lease.active(now) is not None                       # inside cap + grace: still held
    rec["acquired"] = now - (quiet_lease.MAX_HOLD_S + quiet_lease.GRACE_S + 5)
    quiet_lease.path().write_text(json.dumps(rec))
    assert quiet_lease.active(now) is None                           # past cap + grace: stale, waiters go through
    assert quiet_lease.wait_clear("build", timeout_s=0) < 1


def test_capture_lease_releases_between_captures_so_waiters_interleave():
    seen = []
    for k in range(3):
        with profile_4k.capture_lease(f"cap{k}", 10, probe=lambda: []):
            assert quiet_lease.is_holder(quiet_lease.active())
            seen.append(quiet_lease.active()["tag"])
        assert quiet_lease.active() is None                          # released: a queued build/launch gets through here
        assert quiet_lease.wait_clear("queued", timeout_s=0) < 1
    assert seen == ["cap0", "cap1", "cap2"]


def test_capture_lease_releases_on_error():
    with pytest.raises(ValueError):
        with profile_4k.capture_lease("boom", 10, probe=lambda: []):
            raise ValueError
    assert quiet_lease.active() is None


def test_capture_lease_drain_retries_release_the_lease_between_attempts():
    busy = iter([["build pid 1"], ["build pid 1"], []])
    held_during_pause = []
    with profile_4k.capture_lease("cap", 1000, attempt_s=0, pause_s=1, probe=lambda: next(busy),
                                  sleep=lambda s: held_during_pause.append(quiet_lease.active())):
        assert quiet_lease.active() is not None
    assert held_during_pause and all(h is None for h in held_during_pause)   # builds could run while we waited


def test_profile_run_has_no_whole_run_hold():
    src = open(profile_4k.__file__, encoding="utf-8").read()
    assert "quiet_lease.held(" not in src.split("def run(args):")[1]


def test_run_one_holds_the_lease_per_run_and_not_while_waiting_on_the_gate(tmp_path, monkeypatch):
    import contextlib
    from types import SimpleNamespace
    seen = []                                               # (step, lease held)
    answers = iter([True, False, True, True, True])         # run 0: gate, busy recheck, gate, recheck; run 1: recheck

    def fake_wait_quiet(cores, max_pct, timeout_s):
        seen.append(("recheck" if timeout_s == profile_4k.QUIET_RECHECK_S else "gate", quiet_lease.active() is not None))
        return next(answers)

    monkeypatch.setattr(profile_4k, "wait_quiet", fake_wait_quiet)
    monkeypatch.setattr(profile_4k, "drain_background", lambda *a, **k: True)
    monkeypatch.setattr(profile_4k, "stock_scene", lambda *a, **k: seen.append(("run", quiet_lease.active() is not None)))
    monkeypatch.setattr(profile_4k, "RETRY_PAUSE_S", 0.0)
    monkeypatch.setattr(profile_4k.subprocess, "run", lambda *a, **k: SimpleNamespace(stdout='{"processes": [], "lease_holds": []}'))
    monkeypatch.setattr(profile_4k.rbb, "hold_install", lambda d, **k: contextlib.nullcontext())
    monkeypatch.setattr(profile_4k.rbb, "machine_load", lambda: {})
    monkeypatch.setattr(profile_4k, "drain_host_lease", lambda *a, **k: None)   # the host drain has its own tests (test_timing_reservation.py)
    lease = SimpleNamespace(exclusive_window=lambda *a, **k: contextlib.nullcontext(), holds=lambda: True, holds_alone=lambda: True, holds_xtx_timing=lambda: False)
    args = SimpleNamespace(quiet_wait_s=600, drain_wait_s=10, onscreen=False, dwell=1.0, sha="x", gpu="xtx")
    monkeypatch.setattr(profile_4k.rbb.ms, "exe_block", lambda exe: {"sha256": "f" * 64})
    gate = {"runs": 0, "passed": 0}
    for k in range(2):
        profile_4k.run_one(args, "mc2_10", tmp_path / f"run{k}", tmp_path / "mc2.exe", {}, None, out=tmp_path, scenario={},
                           exe_hash="f" * 64, size=(1, 1), cores=[0], quiet_pct=50, timing=True, stable_clocks=False, lease=lease, gate=gate)
        assert quiet_lease.active() is not None             # the next run of this call goes in the same turn (since 12-23)
    gate.pop("turn").end()
    assert quiet_lease.active() is None
    ok = [("gate", False), ("recheck", True), ("run", True)]
    assert seen == [("gate", False), ("recheck", True)] + ok + ok[1:]
    assert 0 < gate.pop("remaining") < args.quiet_wait_s
    assert gate == {"runs": 2, "passed": 2}


def profile_request(tmp_path, monkeypatch, *extra):
    monkeypatch.setattr(sys, "argv", ["profile_4k.py", "run", "--gpu", "2070", "--quiet-pct", "50",
                                    "--out", str(tmp_path), "--scenes", "mc2_10,mc2_01", *extra])
    monkeypatch.setenv("MC2_HARNESS_GPU", "2070")
    return profile_4k.main()


@pytest.mark.parametrize("pct", ["0", "-1", "50.01", "nan", "inf"])
def test_xtx_rejects_relaxed_quiet_limit(tmp_path, monkeypatch, capsys, pct):
    monkeypatch.setattr(sys, "platform", "win32")
    assert profile_request(tmp_path, monkeypatch, "--gpu", "xtx", "--quiet-pct", pct) == 1
    assert "0 < --quiet-pct <= 50" in capsys.readouterr().out


@pytest.mark.parametrize("asset", ["paks/loose.mc2pak", "shaders/test.spv"])
def test_preflight_compares_runtime_assets(tmp_path, asset):
    plan = []
    for label in ("A", "B"):
        root = tmp_path / label
        path = root / asset
        path.parent.mkdir(parents=True)
        path.write_bytes(b"one")
        exe = root / "mc2.exe"
        exe.write_bytes(b"exe")
        plan.append(("mc2_01", None, exe, {}, label))
    assert len(profile_4k.preflight(plan, None)) == 2
    (tmp_path / "B" / asset).write_bytes(b"two")
    with pytest.raises(ValueError, match="assets differ"):
        profile_4k.preflight(plan, None)


def test_redeploy_at_install_lock_blocks_launch(tmp_path, monkeypatch, capsys):
    import contextlib
    exe = tmp_path / "mc2.exe"
    exe.write_bytes(b"before")

    @contextlib.contextmanager
    def redeploy(root, **k):
        (root / "mc2.exe").write_bytes(b"after")
        yield

    monkeypatch.setattr(profile_4k.rbb, "hold_install", redeploy)
    monkeypatch.setattr(profile_4k.rbb.host_lease, "acquire", lambda *a, **k: None)
    monkeypatch.setattr(profile_4k.rbb, "machine_load", lambda: {})
    monkeypatch.setattr(profile_4k, "stock_scene", lambda *a, **k: pytest.fail("launched changed exe"))
    assert profile_request(tmp_path, monkeypatch, "--exe", str(exe), "--quiet-pct", "0") == 1
    assert "after preflight" in capsys.readouterr().out


@pytest.mark.parametrize("sha", ["a" * 10, "a" * 40])
def test_bad_sha_or_wrong_second_exe_blocks_first_launch(tmp_path, monkeypatch, capsys, sha):
    def identity(exe):
        return {"sha256": "f" * 64, "embedded_fingerprint": {
            "present": True, "dirty": False, "sha": exe.stem * 12}}

    monkeypatch.setattr(profile_4k.rbb.ms, "exe_block", identity)
    monkeypatch.setattr(profile_4k, "run_one", lambda *a, **kw: pytest.fail("started a capture"))
    assert profile_request(tmp_path, monkeypatch, "--sha", sha, "--arm", "A:exe=a.exe", "--arm", "B:exe=b.exe") == 1
    assert ("40-digit" if len(sha) < 40 else "b.exe") in capsys.readouterr().out


def test_admission_budget_spans_scenes_but_excludes_capture(tmp_path, monkeypatch, capsys):
    import contextlib
    from types import SimpleNamespace
    now, waits = [0], []

    def wait(cores, pct, timeout):
        waits.append(timeout)
        now[0] += min(timeout, 210)
        return timeout >= 210

    def capture(*args, **kwargs):
        now[0] += 400

    monkeypatch.setattr(profile_4k, "time", SimpleNamespace(monotonic=lambda: now[0]))
    monkeypatch.setattr(profile_4k, "wait_quiet", wait)
    monkeypatch.setattr(profile_4k, "stock_scene", capture)
    monkeypatch.setattr(profile_4k.rbb.ms, "exe_block", lambda exe: {"sha256": "f" * 64})
    monkeypatch.setattr(profile_4k.rbb.host_lease, "acquire", lambda *a, **k: None)
    monkeypatch.setattr(profile_4k.rbb, "hold_install", lambda d, **k: contextlib.nullcontext())
    monkeypatch.setattr(profile_4k.rbb, "machine_load", lambda: {})
    assert profile_request(tmp_path, monkeypatch, "--exe", "a.exe") == 1
    assert waits == [300, 90]
    assert "NOT RUN" in capsys.readouterr().out


def test_contended_quiet_lease_respects_fractional_budget():
    foreign_lease()
    now = [0.0]
    with pytest.raises(quiet_lease.QuietLeaseBusy):
        quiet_lease.acquire("profile", wait_s=0.25, clock=lambda: now[0],
                            sleep=lambda seconds: now.__setitem__(0, now[0] + seconds))
    assert now[0] == 0.25


def test_arm_option_drift_prevents_launch(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(profile_4k.rbb.ms, "exe_block", lambda exe: {"sha256": "f" * 64})
    monkeypatch.setattr(profile_4k, "run_one", lambda *a, **kw: pytest.fail("started a capture"))
    assert profile_request(tmp_path, monkeypatch, "--exe", "a.exe",
                           "--arm", "A:MC2_OPTIONS_OVERRIDE=StockOverlayConcrete=0",
                           "--arm", "B:MC2_OPTIONS_OVERRIDE=StockOverlayConcrete=1") == 1
    assert "render options differ" in capsys.readouterr().out
