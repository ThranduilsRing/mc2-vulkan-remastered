"""claudewatch loop, status page, toast delivery and the box-qc sampler (fixtures only: no box, no real toast, no process is touched)."""
import os
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
for d in ("tools/ops", "tools/claudewatch", "tools/box", "scripts"):
    sys.path.insert(0, os.path.join(ROOT, d))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # sibling test_watchdog under --import-mode=importlib (scoped runner)
import box_qc  # noqa: E402
import claudewatch as cw  # noqa: E402
import watchdog as wd  # noqa: E402
from test_watchdog import NOW, readings  # noqa: E402
import pytest  # noqa: E402


@pytest.fixture(autouse=True)
def _never_run_a_real_gc(monkeypatch):
    """claudewatch.tick wires the real install_gc action: a test must never start `lane_slot.py gc` (it deletes real installs)."""
    monkeypatch.setattr(wd, "run", lambda argv, timeout, cwd=None: (0, "[lane_slot] gc freed 0.00 GB in 0 dirs"))
    import proof_gc   # tick also wires the daily proofs sweep: never start the real detached one
    monkeypatch.setattr(proof_gc, "_spawn_detached", lambda argv: type("P", (), {"pid": 1})())
    # tick also wires the real dispatcher: fixture slot rows carry no branch/claim, so act_dispatch hands None and the dispatcher would read
    # the LIVE lane_slot pool (12-17 18:50 fix); dispatch is tested in test_dispatch.py with injected hooks
    monkeypatch.setenv("MC2_CW_DISPATCH", "0")


def test_tick_with_injected_fault_toasts_and_writes_alarm_line_and_page(tmp_path, monkeypatch):
    seen = []
    w = cw.Watch(str(tmp_path), notifier=seen.append)
    monkeypatch.setattr(w, "readings", lambda now: readings(now=now))
    r = w.tick(inject="box_idle", now=NOW)
    q = (tmp_path / "W135-queue.txt").read_text(encoding="utf-8")
    assert "WATCHDOG ALARM box_idle [INJECTED]" in q
    assert seen and "box_idle" in seen[0][0]                     # toast path got the new alarm
    page = (tmp_path / "state" / "claudewatch.html").read_text(encoding="utf-8")
    assert "ALARM x1" in page and "box_idle" in page
    assert "box_idle" in (tmp_path / "state" / "ALARMS").read_text(encoding="utf-8") and r["new_alarm"]


def test_clear_page_says_all_clear(tmp_path, monkeypatch):
    w = cw.Watch(str(tmp_path), notifier=lambda l: None)
    monkeypatch.setattr(w, "readings", lambda now: readings(now=now))
    w.tick(now=NOW)
    assert "all clear" in (tmp_path / "state" / "claudewatch.html").read_text(encoding="utf-8")


def test_notifier_failure_never_stops_the_pass(tmp_path, monkeypatch):
    def boom(lines):
        raise RuntimeError("toast broke")
    w = cw.Watch(str(tmp_path), notifier=boom)
    monkeypatch.setattr(w, "readings", lambda now: readings(now=now))
    assert w.tick(inject="merge_head", now=NOW)["new_alarm"]


def test_run_forever_survives_a_failing_pass(tmp_path):
    w = cw.Watch(str(tmp_path), notifier=lambda l: None)
    calls = []
    w.tick = lambda **k: calls.append(1) or (_ for _ in ()).throw(RuntimeError("x"))
    w.run_forever(stop=lambda: len(calls) >= 3, wait=lambda s: None)
    assert len(calls) == 3


def test_box_qc_alarms_surface_as_a_check(tmp_path):
    r = wd.pass_once(wd.Paths(tmp_path), now=NOW, readings=readings(qc_alarms=["ninja -j sum 60 > BUILD_JOBS 16"], qc_expected=True, qc_age=30), actions={})
    r = wd.pass_once(wd.Paths(tmp_path), now=NOW + 60, readings=readings(now=NOW + 60, qc_alarms=["ninja -j sum 60 > BUILD_JOBS 16"], qc_expected=True, qc_age=30), actions={})
    assert r["state"]["checks"]["box_qc_alarms"]["status"] == "ALARM"


def test_box_qc_heartbeat_stale_is_unknown_alarm(tmp_path):
    for t in (NOW, NOW + 60):
        r = wd.pass_once(wd.Paths(tmp_path), now=t, readings=readings(now=t, qc_expected=True, qc_age=900), actions={})
    assert r["state"]["checks"]["box_qc_heartbeat"]["status"] == "UNKNOWN"


def test_toast_script_escapes_quotes():
    s = cw._toast_script("it's", "a 'b'")
    assert "it''s" in s and "a ''b''" in s


# ---- box-qc sampler ----
CORES = "GPU0_CPUS=0-1\nGPU1_CPUS=2-3\nGPU2_CPUS=4-5\nGPU3_CPUS=6-7\nBUILD_JOBS=16\nGATE_GPU=3\n"


def test_box_qc_sample_flags_wide_ninja_bad_pin_stacked_games_and_stale_pc_heartbeat(tmp_path, monkeypatch):
    monkeypatch.setattr(box_qc, "STATE_DIR", str(tmp_path))
    monkeypatch.setattr(box_qc, "FILLER", str(tmp_path / "filler"))
    plist = [(10, ["ninja", "-C", "b", "-j30"]), (11, ["ninja", "-C", "c", "-j30"]),
             (20, ["/w/lanes/a/install/mc2"]), (21, ["/w/lanes/b/install/mc2"])]
    util = {0: {"util": 0, "bus": "A"}, 1: {"util": 0, "bus": "B"}, 3: {"util": 0, "bus": "D"}}
    doc = box_qc.sample(now=NOW, plist=plist, util=util, apps={20: "A", 21: "A"}, cores_text=CORES, affinity=lambda pid: {8, 9} if pid == 20 else {0, 1},
                        dead={10, 11}, previous={})
    text = " | ".join(doc["alarms"])
    assert "ninja -j sum" not in text
    assert "affinity [8, 9] outside GPU 0" in text and "2+ while another has 0" in text
    assert "PC watchdog heartbeat missing" in text


def test_box_qc_filler_stop_without_lease_16_min(tmp_path, monkeypatch):
    f = tmp_path / "filler"
    f.mkdir()
    (f / "STOP").write_text("")
    os.utime(f / "STOP", (NOW - 960, NOW - 960))
    (tmp_path / "pc-heartbeat").write_text(str(int(NOW - 10)))
    monkeypatch.setattr(box_qc, "STATE_DIR", str(tmp_path))
    monkeypatch.setattr(box_qc, "FILLER", str(f))
    doc = box_qc.sample(now=NOW, plist=[], util={0: {"util": 0, "bus": "A"}}, apps={}, cores_text=CORES)
    assert doc["alarms"] == ["filler STOP without a valid lease for 16 min"]
    (f / "STOP.until").write_text(str(int(NOW + 600)))
    assert box_qc.sample(now=NOW, plist=[], util={0: {"util": 0, "bus": "A"}}, apps={}, cores_text=CORES)["alarms"] == []
    box_qc.write(doc, str(tmp_path / "out"))
    assert (tmp_path / "out" / "qc.json").exists() and time.time() > 0


# ---- box_disk: cause alarm + one evict per 30 min (fake status JSON, no box) ----
def _pressured(now, used=89.0, free=37.0, paused=19, **kw):
    d = readings(now=now, **kw)
    d["box"]["doc"]["disk"] = {"free_gb": free, "used_pct": used, "floor_gb": 15, "diskwatch": {"state": "PRESSURE", "paused": paused}}
    d["box"]["doc"]["gpus"] = [{"index": i, "util_pct": 0, "waiters": 0, "procs": []} for i in range(4)]
    return d


def _disk_passes(tmp_path, calls, ts, **kw):
    acts = {"box_evict": lambda: calls.append(1) or (True, "box evict 90: free 37 -> 90 GB")}
    r = None
    for t in ts:
        r = wd.pass_once(wd.Paths(tmp_path), now=t, readings=_pressured(t, **kw), actions=acts)
    return r


def test_box_disk_fires_after_10_min_names_cause_and_leads_box_idle(tmp_path):
    calls = []
    r = _disk_passes(tmp_path, calls, [NOW, NOW + 60, NOW + 300])
    assert r["state"]["checks"]["box_disk"]["status"] == "OK" and not calls          # < 10 min: nothing yet
    r = _disk_passes(tmp_path, calls, [NOW + 660])
    e = r["state"]["checks"]
    assert e["box_disk"]["status"] == "ALARM" and "89.0% used (37.0 GB free), 19 lane procs paused" in e["box_disk"]["detail"]
    assert e["box_idle"]["detail"].startswith("CAUSE box disk 89.0%")                  # the cause shows first on the generic idle alarm
    assert len(calls) == 1
    q = (tmp_path / "W135-queue.txt").read_text(encoding="utf-8")
    assert "AUTO box_disk box evict 90: free 37 -> 90 GB" in q


def test_box_disk_paused_alone_fires_and_low_used_does_not(tmp_path):
    calls = []
    r = _disk_passes(tmp_path, calls, [NOW, NOW + 660], used=70.0, free=80.0, paused=3)
    assert r["state"]["checks"]["box_disk"]["status"] == "ALARM"
    r2 = _disk_passes(tmp_path / "b", [], [NOW, NOW + 660], used=70.0, free=80.0, paused=0)
    assert r2["state"]["checks"]["box_disk"]["status"] == "OK"


def test_evict_runs_at_most_once_per_30_min_via_the_real_lease(tmp_path, monkeypatch):
    ssh = []

    class Box:
        class build_tokens:
            @staticmethod
            def acquire(*a, **k):
                return [object()]
        SSH_POOL = tmp_path

        @staticmethod
        def ssh_out(cmd):
            ssh.append(cmd)
            return "B=37\nA=90\n"
    monkeypatch.setitem(sys.modules, "box_run", Box)
    p = wd.Paths(tmp_path)
    ok, txt = wd.act_box_evict(p, NOW)
    assert ok and txt == "box evict 90: free 37 -> 90 GB" and len(ssh) == 1 and "lane_cleanup.sh evict 90" in ssh[0]
    assert wd.act_box_evict(p, NOW + 600) == (None, "evict lease held") and len(ssh) == 1
    assert wd.act_box_evict(p, NOW + 1900)[0] and len(ssh) == 2


def test_evict_skipped_when_ssh_pool_exhausted(tmp_path, monkeypatch):
    class Box:
        class build_tokens:
            @staticmethod
            def acquire(*a, **k):
                return []
        SSH_POOL = tmp_path

        @staticmethod
        def ssh_out(cmd):
            raise AssertionError("must not ssh")
    monkeypatch.setitem(sys.modules, "box_run", Box)
    assert wd.act_box_evict(wd.Paths(tmp_path), NOW) == (None, "ssh pool exhausted, not evicting")
    assert not (tmp_path / "state" / "box-evict.until").exists()


def test_install_gc_runs_every_30_min_or_at_once_when_g_is_low(tmp_path):
    p = wd.Paths(tmp_path)
    runs = []

    def runner():
        runs.append(1)
        return 0, "[lane_slot] gc deleted X (3.00 GB)\n[lane_slot] gc freed 41.25 GB in 5 dirs\n"
    ok, txt = wd.act_install_gc(p, NOW, free_gb=200, runner=runner)
    assert ok and "freed 41.25 GB in 5 dirs" in txt and len(runs) == 1
    assert wd.act_install_gc(p, NOW + 600, free_gb=200, runner=runner) == (None, "install gc lease held")        # 30 min lease
    assert wd.act_install_gc(p, NOW + 100, free_gb=34, runner=runner) == (None, "install gc lease held")         # low-disk still spaced 5 min
    ok, txt = wd.act_install_gc(p, NOW + 301, free_gb=34, runner=runner)                                         # low installs drive (F:, under 35) ignores the 30 min lease
    assert ok and "low-disk trigger" in txt and len(runs) == 2
    assert wd.act_install_gc(p, NOW + 2200, free_gb=200, runner=runner)[0] and len(runs) == 3


def test_install_gc_failure_is_reported_not_retried_in_a_loop(tmp_path):
    p = wd.Paths(tmp_path)
    ok, txt = wd.act_install_gc(p, NOW, free_gb=200, runner=lambda: (1, "boom"))
    assert ok is False and "failed rc=1" in txt
    assert wd.act_install_gc(p, NOW + 10, free_gb=200, runner=lambda: (1, "boom"))[0] is None


def test_pass_once_logs_install_gc_to_w135(tmp_path):
    p = wd.Paths(tmp_path)
    r = wd.pass_once(p, now=NOW, readings=readings(), actions={"install_gc": lambda: (True, "install gc freed 12.00 GB in 2 dirs (G: free 60 -> 72 GB)")})
    assert "WATCHDOG AUTO install gc freed 12.00 GB in 2 dirs" in p.w135.read_text(encoding="utf-8")
    assert any("install gc freed" in ln for ln in r["lines"])


def test_pass_once_logs_farm_starts_and_survives_a_farm_fault(tmp_path):
    p = wd.Paths(tmp_path)
    r = wd.pass_once(p, now=NOW, readings=readings(), actions={"farm": lambda: (True, "laptop started X on origin/main abc\nmac started Y on origin/main abc")})
    w = p.w135.read_text(encoding="utf-8")
    assert "WATCHDOG AUTO farm laptop started X" in w and "WATCHDOG AUTO farm mac started Y" in w
    p2 = wd.Paths(tmp_path / "b")

    def boom():
        raise RuntimeError("farm exploded")
    r = wd.pass_once(p2, now=NOW, readings=readings(), actions={"farm": boom})   # the pass finishes and says so
    assert "AUTO farm farm feeder failed: RuntimeError: farm exploded" in p2.w135.read_text(encoding="utf-8")


def test_ssh_pool_never_waits_on_the_quiet_xtx_lease(tmp_path, monkeypatch):
    """12-11 16:45-17:26: every box ssh call sat out an XTX timing run's quiet lease (build_tokens.acquire), the 90 s child timeout killed the heartbeat write.
    Since 12-11 22:50 no build waits on the lease at all (builds are BELOW_NORMAL on the compile cores)."""
    import build_tokens
    assert not hasattr(build_tokens, "_quiet_wait")
    got = build_tokens.acquire(1, total=4, minimum=1, directory=str(tmp_path / "ssh"), poll_s=0.01, timeout_s=5, quiet_wait=False)
    assert got
    got.release() if hasattr(got, "release") else None
    import inspect, box_run
    assert "quiet_wait=False" in inspect.getsource(box_run.run)


def test_failed_heartbeat_write_is_logged_to_the_ops_state_file(tmp_path, monkeypatch):
    (tmp_path / "state").mkdir()
    monkeypatch.setattr(wd, "OPS_DEFAULT", str(tmp_path))
    monkeypatch.setattr(wd, "run", lambda argv, timeout, cwd=None: (None, "timed out after 90s"))
    r = cw.collect_qc(NOW)
    assert r["qc_age"] is None
    assert "timed out after 90s" in (tmp_path / "state" / "claudewatch.log").read_text(encoding="utf-8")


def test_tick_runs_the_dispatch_action_with_this_passes_readings(tmp_path, monkeypatch):
    """12-13: Watch.tick passed its own actions dict without 'dispatch', so the service never reached the dispatcher (0 DISPATCH lines ever)."""
    seen = []
    monkeypatch.setattr(wd, "act_dispatch", lambda p, now, rd: seen.append(rd) or (True, "dry-run: would launch 01-a"))
    w = cw.Watch(str(tmp_path), notifier=lambda l: None)
    rd = readings(now=NOW)
    monkeypatch.setattr(w, "readings", lambda now: rd)
    w.tick(now=NOW)
    assert seen == [rd]
    assert "WATCHDOG AUTO dispatch dry-run: would launch 01-a" in (tmp_path / "W135-queue.txt").read_text(encoding="utf-8")


def test_service_action_table_covers_every_watchdog_default_action():
    """The service passes its own actions dict to pass_once; an action added to watchdog.pass_once but not here never runs in the deployed service
    (dispatch 12-13 morning, usage 12-13 night: NOW.md showed `USAGE UNKNOWN ... usage pass not running?`)."""
    import re
    from pathlib import Path
    root = Path(__file__).resolve().parents[2]
    wd_src = (root / "tools" / "ops" / "watchdog.py").read_text(encoding="utf-8")
    cw_src = (root / "tools" / "claudewatch" / "claudewatch.py").read_text(encoding="utf-8")
    default = re.search(r"acts = \{(.*?)\} if actions is None", wd_src, re.S).group(1)
    service = re.search(r"actions=\{(.*?)\}, notify=", cw_src, re.S).group(1)
    keys = lambda text: set(re.findall(r'"(\w+)":\s*(?:lambda|wd\.act_|act_)', text))  # noqa: E731
    assert keys(default) and keys(default) <= keys(service), keys(default) - keys(service)


def test_service_readings_carry_the_build_ledger(tmp_path, monkeypatch):
    """12-17: the service builds its own readings (not watchdog.collect); without `builds` the deployed ClaudeWatch never raises build_unexplained."""
    import build_ledger
    t = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(NOW - 60))
    build_ledger.record({"time": t, "tree": "A:/Games/mc2-slot07/build64-ninja", "kind": "cold", "wall_s": 700}, tmp_path / "state" / "build-ledger.csv")
    for name in ("collect_drives", "collect_orch", "collect_hb"):
        monkeypatch.setattr(wd, name, lambda *a, **k: {} if name == "collect_drives" else None)
    w = cw.Watch(str(tmp_path), notifier=lambda l: None)
    w.heavy, w.heavy_at = {}, NOW   # skip the heavy (box/slots/main_red) readings
    rd = w.readings(NOW)
    assert [r["tree"] for r in rd["builds"]["rows"]] == ["A:/Games/mc2-slot07/build64-ninja"]
