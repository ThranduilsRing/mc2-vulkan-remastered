"""DRIVE-A 12-22: no lane game slips in between two games of a merge (host_lease FOLLOW_S), and lanes read whole installs one at a time
(deploy_lease.one_reader). Private lease files, fake clocks, no engine."""
import json
import os
import sys
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scripts import deploy_payload  # noqa: E402
from scripts.smoke_lib import host_lease  # noqa: E402
from test_deploy_folder_lease import deploy_lease, registry  # noqa: E402,F401
from test_launch_queue import _granted, lease, other  # noqa: E402,F401


# ---------------------------------------------------------------- between two games of a merge

@pytest.fixture()
def merge_game_ended(lease, other, monkeypatch):  # noqa: F811
    """A merge window lives (its lease names `other`) and one of its games has just given the card back."""
    state = lease.parent / "ops" / "state"
    state.mkdir()
    window = state / "merge.lease"
    window.write_text(json.dumps({"pid": other["pid"], "pid_start": other["created"], "window": "merge-1222-084906"}), encoding="utf-8")
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert _granted()
    host_lease.release()
    monkeypatch.delenv("MC2_BOX_MERGE")
    return window


def _ended_ago(seconds):
    host_lease._write_record(host_lease.follow_path(), {**host_lease._stamp("at"), "at_boot": host_lease._boot() - seconds})


def test_a_lane_game_does_not_slip_in_before_the_merges_next_game(merge_game_ended, monkeypatch):
    with pytest.raises(host_lease.HostLeaseBusy, match="a merge window runs and its next game is near"):
        host_lease.acquire("run_smoke mine", wait=False, scan=lambda: [], log=lambda m: None)
    assert not host_lease.holds()
    monkeypatch.setenv("MC2_BOX_MERGE", "1")
    assert _granted()                                       # the merge itself waits for nobody


def test_the_card_is_free_again_once_the_merge_is_over_or_plays_no_more(merge_game_ended):
    _ended_ago(host_lease.FOLLOW_S - 5)
    assert not _granted()
    _ended_ago(host_lease.FOLLOW_S + 1)
    assert _granted()
    host_lease.release()
    _ended_ago(0)
    assert not _granted()
    merge_game_ended.unlink()                               # the window pushed and gave its lease back
    assert _granted()


def test_a_tooling_push_or_a_dead_window_keeps_no_card(merge_game_ended):
    rec = json.loads(merge_game_ended.read_text(encoding="utf-8"))
    for change in ({"window": "tooling-push"}, {"pid_start": 1.0}):
        merge_game_ended.write_text(json.dumps({**rec, **change}), encoding="utf-8")
        assert _granted()
        host_lease.release()


def test_no_lane_gives_up_because_the_card_is_kept(merge_game_ended):
    """Past 80 % of its own limit a lane goes on; the keeping alone never costs it its run."""
    assert not _granted(queued=time.time() - 60, timeout_s=100)
    assert _granted(queued=time.time() - 81, timeout_s=100)


def test_a_lanes_own_release_keeps_the_card_for_nobody(lease, other):  # noqa: F811
    assert _granted()
    host_lease.release()
    assert not host_lease.follow_path().exists()


# ---------------------------------------------------------------- one whole-install read at a time

@pytest.fixture()
def drive(registry, tmp_path, monkeypatch):  # noqa: F811
    """No merge game, no real waiting: -> (a lane's reader, its log, the clock)."""
    now, said = [0.0], []
    monkeypatch.setattr(deploy_lease, "_merge_game", lambda drive: "")
    kw = {"log": said.append, "sleep": lambda s: now.__setitem__(0, now[0] + s), "clock": lambda: now[0]}
    return (lambda name="b", **more: deploy_lease.one_reader(str(tmp_path / name), f"deploy {name}", **{**kw, **more})), said, now


def test_the_second_lane_waits_names_the_first_and_then_goes_on(drive, registry):  # noqa: F811
    reader, said, now = drive
    with reader("a") as first:
        assert first and not said
        with reader("b", wait_s=90) as second:
            assert not second and now[0] >= 90                      # the limit ends the wait, not the lane
        assert "deploy a" in said[0] and f"pid {os.getpid()}" in said[0] and "beside the others" in said[-1]
        assert deploy_lease.held_by_pid(os.getpid())                # the second lane's end gave nothing of the first one's back
    with reader("b") as second:
        assert second
    assert not json.loads(registry.read_text())


def test_no_whole_read_starts_while_a_merges_game_has_the_card(drive, monkeypatch):
    reader, said, now = drive
    monkeypatch.setattr(deploy_lease, "_merge_game", lambda drive: "a merge's game has the card (tier1, pid 7)" if now[0] < 40 else "")
    with reader("a", wait_s=300) as alone:
        assert alone and 40 <= now[0] < 60 and "tier1, pid 7" in said[0]


def test_the_default_log_and_a_free_drive(registry, tmp_path, monkeypatch, capsys):  # noqa: F811
    monkeypatch.setattr(deploy_lease, "_merge_game", lambda drive: "a merge's game")
    with deploy_lease.one_reader(str(tmp_path), "deploy", wait_s=0) as alone:
        assert not alone
    assert "reads beside the others now (a merge's game)" in capsys.readouterr().err


def test_a_merges_game_counts_only_on_the_drive_of_its_installs(monkeypatch):
    package = deploy_lease.__name__.rsplit(".", 1)[0]
    deploy_lease._merge_game("Q:")                                  # loads the two modules it reads
    real, paths = sys.modules[package + ".host_lease"], sys.modules[package + ".paths"]
    monkeypatch.setattr(real, "_records", lambda: [("slot", {"pid": os.getpid(), "merge": True, "label": "tier1"})])
    drive = os.path.splitdrive(paths.LEAN_SEED_ROOT)[0]
    assert "tier1" in deploy_lease._merge_game(drive) and deploy_lease._merge_game("Q:") == ""
    monkeypatch.setattr(real, "_records", lambda: [("slot", {"pid": os.getpid(), "merge": False, "label": "lane"})])
    assert deploy_lease._merge_game(drive) == ""


@pytest.mark.parametrize("lane, reuse, full, waits", [(True, False, False, True), (True, True, False, False), (True, True, True, True),
                                                      (False, False, False, False)])
def test_only_a_lanes_whole_read_waits(registry, tmp_path, monkeypatch, lane, reuse, full, waits):  # noqa: F811
    """A redeploy that compares receipts reads little and waits for nobody; a merge never waits."""
    from smoke_lib import lane_pin
    target = tmp_path / "install"
    target.mkdir()
    if reuse:
        (target / deploy_payload.REUSE_NAME).write_text("{}", encoding="utf-8")
    asked = []
    monkeypatch.setattr(lane_pin, "lowest_disk", lambda: lane)
    monkeypatch.setattr(deploy_lease, "one_reader", lambda *a, **k: asked.append(1) or deploy_payload.contextlib.nullcontext())
    monkeypatch.setattr(deploy_payload, "run_deploy", lambda *a: (_ for _ in ()).throw(SystemExit(0)))
    monkeypatch.setattr(deploy_payload, "require_allowed_target", lambda *a: None)
    monkeypatch.setattr(deploy_payload, "sweep_deploy_packs", lambda: None)
    monkeypatch.setattr(sys, "argv", ["deploy_payload.py", str(target), "--ninja"] + (["--full-verify"] if full else []))
    with pytest.raises(SystemExit):
        deploy_payload.main()
    assert bool(asked) is waits
