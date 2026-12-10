"""claudewatch loop, status page, toast delivery and the box-qc sampler (fixtures only: no box, no real toast, no process is touched)."""
import os
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
for d in ("tools/ops", "tools/claudewatch", "tools/box", "scripts"):
    sys.path.insert(0, os.path.join(ROOT, d))
import box_qc  # noqa: E402
import claudewatch as cw  # noqa: E402
import watchdog as wd  # noqa: E402
from test_watchdog import NOW, readings  # noqa: E402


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
    killed = []
    doc = box_qc.sample(now=NOW, plist=plist, util=util, apps={20: "A", 21: "A"}, cores_text=CORES, affinity=lambda pid: {8, 9} if pid == 20 else {0, 1},
                        kill=lambda pid, sig: killed.append(pid), prev_events=[])
    text = " | ".join(doc["alarms"])
    # box-enforce-1: an over-wide ninja is TERMed by box-qc (so it no longer shows as a standing width alarm); the bad pin and stacked games still alarm
    assert sorted(killed) == [10, 11] and "ninja -j sum" not in text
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
