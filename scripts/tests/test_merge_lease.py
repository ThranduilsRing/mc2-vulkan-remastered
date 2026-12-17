"""Exclusive merge lease (state/merge.lease), merge admission under MERGE_BLOCKED, failed-launch cleanup (hardening 12-14 items 2+3)."""
import json
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(ROOT, "..", "tools", "ops"))
sys.path.insert(0, os.path.dirname(__file__))
import dispatch as dp  # noqa: E402
import merge_lease as ml  # noqa: E402
import test_dispatch as td  # noqa: E402
import test_merge_autostart as tma  # noqa: E402
import test_watchdog as tw  # noqa: E402

NOW = 1_800_000_000.0
ME = os.getpid()


def live(pid):
    return 111 if pid == ME else None


def test_second_acquire_is_refused_while_the_owner_is_live(tmp_path):
    ok, lease = ml.acquire(tmp_path, "merge-a", ME, NOW, start=live)
    assert ok
    ok2, other = ml.acquire(tmp_path, "merge-b", ME, NOW + 1, start=live)
    assert not ok2 and other["session"] == lease["session"]


def test_dead_or_reused_pid_frees_the_lease_at_once(tmp_path):
    ml.acquire(tmp_path, "merge-a", ME, NOW, start=live)
    assert ml.held(tmp_path, NOW + 5, start=lambda p: None) is None                      # owner dead
    assert ml.held(tmp_path, NOW + 5, start=lambda p: 222) is None                       # pid reused: start time differs (fenced)
    ok, _ = ml.acquire(tmp_path, "merge-b", ME, NOW + 6, start=lambda p: 222 if p == 4242 else None)
    assert ok and ml.read(tmp_path)["window"] == "merge-b"


def test_done_heartbeat_frees_the_lease_after_handoff(tmp_path):
    ok, lease = ml.acquire(tmp_path, "merge-a", ME, NOW, start=live)
    hb = tmp_path / "state" / "hb"
    hb.mkdir(parents=True)
    (hb / "merge-a").write_text("{}")
    assert ml.handoff(tmp_path, lease["session"], ME, "merge-a", NOW, start=live)
    assert ml.held(tmp_path, NOW + 600, start=live)
    (hb / "merge-a").unlink()                                                             # `lanes.py hb merge-a done` removes it
    assert ml.held(tmp_path, NOW + 600, start=live) is None


def test_pidless_hand_started_lease_lives_by_its_heartbeat_and_a_hung_one_is_fenced(tmp_path):
    ok, _ = ml.acquire(tmp_path, "merge-m", None, NOW)
    assert ok and ml.held(tmp_path, NOW + 10)                                             # grace: first beat not written yet
    hb = tmp_path / "state" / "hb" / "merge-m"
    hb.parent.mkdir(parents=True)
    hb.write_text("{}")
    os.utime(hb, (NOW + 100, NOW + 100))
    assert ml.held(tmp_path, NOW + 1000)
    assert ml.held(tmp_path, NOW + 100 + ml.HB_LIVE_S + 5) is None                        # silent beyond the limit
    assert ml.held(tmp_path, NOW + ml.LEASE_MAX_S + 1) is None


def test_dispatch_takes_the_lease_before_the_claim_and_a_second_pass_does_not_launch(tmp_path):
    tma.mq(tmp_path, tma.READY)
    seen = []

    def claim(b):
        seen.append(ml.read(tmp_path)["window"])      # the lease already exists while the slot is being claimed
        return True, str(tmp_path / "slotX")
    tma.step(tmp_path, NOW)
    ok, txt = dp.do_merge_launch(dp.Q(tmp_path), NOW + 400, claim, lambda a, c, l: os.getpid())
    assert ok and seen and seen[0].startswith("merge-")
    ok2, txt2 = dp.do_merge_launch(dp.Q(tmp_path), NOW + 401, claim, lambda a, c, l: 1)
    assert not ok2 and "lease held" in txt2 and len(seen) == 1


def test_failed_launch_releases_slot_and_lease(tmp_path):
    released = []
    rel = lambda s: (released.append(s) or True, "ok")  # noqa: E731  real_release returns (ok, last line)

    def start(a, c, l):
        raise OSError("boom")
    ok, txt = dp.do_merge_launch(dp.Q(tmp_path), NOW, lambda b: (True, str(tmp_path / "slot02")), start, rel)   # a merge slot (12-17)
    assert not ok and released == ["slot02"] and ml.read(tmp_path) is None
    ok, txt = dp.do_merge_launch(dp.Q(tmp_path), NOW, lambda b: (False, "no slot"), start, rel)
    assert not ok and ml.read(tmp_path) is None


def test_live_lease_blocks_integration_admission_and_is_not_an_impl_lane(tmp_path):
    td.brief(tmp_path, "10-int", cls="integration")
    td.brief(tmp_path, "20-impl", cls="impl")
    q = dp.Q(tmp_path)
    sl = td.slots(free=("slot03",), busy=("slot01", "slot04"), stale=())
    d = dp.decide(dp.read_queue(q, q.ready), [], sl, False, 0, False, lambda p: True, merge_leased=True)
    assert d["brief"]["name"] == "20-impl" and any("integration at WIP limit" in s for s in d["skipped"])
    # three busy slots, one of them the merge session: impl count is 2, so the third impl lane still fits
    sl = td.slots(free=("slot03",), busy=("slot01", "slot04", "slot06"), stale=())
    d = dp.decide(dp.read_queue(q, q.ready), [], sl, False, 0, False, lambda p: True, merge_leased=True)
    assert d["action"] == "launch" and d["brief"]["name"] == "20-impl"


def test_merge_autostart_respects_merge_blocked_but_not_recovery_work(tmp_path):
    (tmp_path / "state").mkdir(parents=True)
    (tmp_path / "state" / "MERGE_BLOCKED").write_text("main_red_alarm: RED: main abc1234 is RED")
    tma.mq(tmp_path, tma.READY)
    claims = []

    def step(now):   # blocked=None: dispatch reads state/MERGE_BLOCKED itself
        return dp.step(tmp_path, "launch", now, tma.mslots(), None, alive=lambda p: False,
                       claim=lambda b: (claims.append(b) or True, str(tmp_path / "slotX")), start=lambda a, c, l: 4242)
    step(NOW)
    assert step(NOW + 400) == (None, "") and not claims                                    # blocked: the normal tip waits
    tma.mq(tmp_path, tma.READY, "READY 12-14 main-recovery claude/main-recovery abc999 (fix main)")
    ok, txt = step(NOW + 500)
    assert ok and len(claims) == 1                                                         # recovery work is admitted at once (no fixed delay)
    (tmp_path / "state" / "MERGE_BLOCKED").unlink()


def test_started_integration_brief_refused_while_a_merge_lease_is_live(tmp_path, monkeypatch):
    td.brief(tmp_path, "10-int", cls="integration")
    ml.acquire(tmp_path, "merge-a", ME)
    (tmp_path / "state" / "hb").mkdir(parents=True, exist_ok=True)
    (tmp_path / "state" / "hb" / "merge-a").write_text("{}")
    assert dp.main(["--ops-dir", str(tmp_path), "started", "10-int", "--slot", "slot03"]) == 1
    assert (tmp_path / "queue" / "ready" / "10-int.md").exists()


def test_watchdog_keeps_merge_blocked_through_unknown_until_a_positive_verify(tmp_path):
    tw.run_pass(tmp_path, tw.readings(main_red={"rc": 1, "text": "main abc is RED"}))
    blocked = tmp_path / "state" / "MERGE_BLOCKED"
    assert blocked.exists()
    tw.run_pass(tmp_path, tw.readings(main_red={"rc": None, "text": "git fetch failed"}), now=tw.NOW + 60)
    assert blocked.exists()                                                                 # UNKNOWN keeps it
    tw.run_pass(tmp_path, tw.readings(main_red={"rc": 0, "text": "ok"}), now=tw.NOW + 120)
    assert not blocked.exists()
