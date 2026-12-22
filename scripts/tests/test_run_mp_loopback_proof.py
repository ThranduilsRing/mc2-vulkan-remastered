"""run_mp_loopback_proof.py: Linux-only options are refused, and --render needs a capture per selected peer."""
from __future__ import annotations

import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_mp_loopback_proof as lp  # noqa: E402


@pytest.mark.parametrize("extra", [["--complete-mission", "--ticks", "64"], ["--host-orders", "h.txt"],
                                   ["--client-orders", "c.txt"], ["--orders-plan", "p.json"], ["--mission-fit", "m.fit"]])
def test_linux_only_options_are_refused_before_any_run(tmp_path, monkeypatch, capsys, extra):
    out = tmp_path / "proof"
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(out), *extra])
    monkeypatch.setattr(lp, "run_pair", lambda *a, **k: pytest.fail("a run was started"))
    assert lp.main() == 2
    assert not out.exists()
    assert "run_mp_pair_linux.py" in capsys.readouterr().err


def _peers(tmp_path, with_png):
    peers = [tmp_path / "host", tmp_path / "client"]
    for i, p in enumerate(peers):
        p.mkdir()
        if i in with_png:
            (p / "cap.png").write_bytes(b"x")
    return peers


@pytest.mark.parametrize("render,with_png,missing", [
    ("both", (0,), ["client"]), ("both", (1,), ["host"]), ("both", (0, 1), []), ("both", (), ["host", "client"]),
    ("host", (1,), ["host"]), ("client", (0,), ["client"]), ("host", (0,), []), ("none", (), [])])
def test_each_selected_peer_needs_a_capture(tmp_path, render, with_png, missing):
    assert lp.missing_captures(render, _peers(tmp_path, with_png)) == missing


def test_killed_peer_is_exempt_from_capture(tmp_path):
    assert lp.missing_captures("both", _peers(tmp_path, (0,)), killed=1) == []


@pytest.mark.parametrize("render, want", [("host", ["card", "folder", "plays", "folder back", "card back"]), ("none", ["folder", "plays", "folder back"])])
def test_a_rendered_role_takes_the_card_before_its_folder(tmp_path, monkeypatch, render, want):
    """The other way round host_lease refuses (LockOrderError), so until 12-22 no rendered role ever ran."""
    did = []

    def peer_start(install, directory, *a, **k):
        did.append("plays")
        (Path(directory) / "stderr.log").write_text("[SHUTDOWN] audio end")
        return SimpleNamespace(wait=lambda timeout=None: 0, poll=lambda: 0, returncode=0, pid=1)
    monkeypatch.setattr(lp, "peer_start", peer_start)
    monkeypatch.setattr(lp.host_lease, "acquire", lambda *a, **k: did.append("card"))
    monkeypatch.setattr(lp.host_lease, "release", lambda: did.append("card back"))
    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: did.append("folder"))
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a: did.append("folder back"))
    args = SimpleNamespace(role="host", render=render, install=tmp_path, ticks=64, force_desync=0, combat=False, roster=0, port=23460, timeout=5, address="127.0.0.1")
    assert lp.run_role(args, tmp_path / "out")["result"] == "PASS" and did == want


def _marker(reason="lost", path="C:/long path/session.trace", ms=20):
    return f"[MP_STOP v1] at_menu reason={reason} log={path} ms={ms} quickstart=0 units_before=3 units_after=3\n"


@pytest.mark.parametrize("rc", [0, 3])
def test_lobby_exit_is_not_a_menu_verdict(rc):
    with pytest.raises(ValueError, match="survivor exited"):
        lp.stop_verdict(lobby=True, rc=rc, log=_marker(), trace="STOP MP peer disconnected", reason="lost", elapsed=29)


@pytest.mark.parametrize("reason", ["lost", "left", "desync", "fault", "versions"])
def test_alive_menu_requires_matching_reason_and_unchanged_campaign(reason):
    result = lp.stop_verdict(lobby=True, rc=None, log=_marker(reason), trace="STOP fault", reason=reason, elapsed=1)
    assert result["destination"] == "menu" and result["reason"] == reason
    with pytest.raises(ValueError, match="wrong or late"):
        lp.stop_verdict(lobby=True, rc=None, log=_marker("other"), trace="STOP fault", reason=reason, elapsed=1)
    with pytest.raises(ValueError, match="campaign inventory"):
        lp.stop_verdict(lobby=True, rc=None, log=_marker(reason).replace("units_after=3", "units_after=4"),
                        trace="STOP fault", reason=reason, elapsed=1)


def test_missing_arrival_is_a_direct_failure_not_a_pair_timeout():
    with pytest.raises(ValueError, match="missing menu-arrival"):
        lp.stop_verdict(lobby=True, rc=None, log="", trace="STOP MP peer disconnected", reason="lost", elapsed=1)


def test_headless_transport_can_take_29_seconds():
    assert lp.STOP_TIMEOUT >= 40
    assert lp.stop_verdict(lobby=False, rc=3, log="", trace="STOP MP peer disconnected", reason="lost", elapsed=29)["rc"] == 3


def test_driver_ignores_widget_positions_before_last_stop(tmp_path):
    peers = _peers(tmp_path, ())
    for root in peers:
        (root / "lobby.script").write_text("")
        (root / "stderr.log").write_text("[COOP_UI] Multiplayer 10 20\n" + _marker())
    driver = lp.LobbyDriver(peers)
    driver.pump()
    assert driver.steps == [0, 0]
    for root in peers:
        with (root / "stderr.log").open("a") as out:
            out.write("[COOP_UI] Multiplayer 30 40\n")
    driver.pump()
    assert driver.steps == [1, 1]
    assert all(action["x"] == 30 for action in driver.actions)


def test_comparison_uses_second_match_trace_and_orders(tmp_path):
    peers = _peers(tmp_path, ())
    for root in peers:
        (root / "session.trace").write_text("H 1 old 0 0 0 0\nSTOP MP peer disconnected\n")
        path = root / "session.2.trace"
        path.write_text("H 1 new 0 0 0 0\nH 2 new 0 0 0 1\nC 1 accepted-order\n")
        (root / "stderr.log").write_text(_marker() + f"[MP_TRACE v1] log={path}\n")
    assert lp.compare_traces(*peers, 2, max_extra=0)["commands"] == 1


def _fake_stop_pair(tmp_path, monkeypatch, *, lobby, marker=True, code=3, replay=False, exit_lobby=False,
                    launches=None, ticks=900, render="none"):
    """Exercise run_pair itself, with no game, GPU, network or wall-clock wait."""
    state = SimpleNamespace(now=0.0, killed=None)
    def now():
        state.now += 0.1
        return state.now
    monkeypatch.setattr(lp.time, "monotonic", now)
    monkeypatch.setattr(lp.time, "sleep", lambda _: None)
    monkeypatch.setattr(lp.host_lease, "acquire", lambda *a, **k: None)
    monkeypatch.setattr(lp.host_lease, "release", lambda: None)
    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a, **k: None)
    class Socket:
        def __enter__(self): return self
        def __exit__(self, *a): pass
        def bind(self, *a): pass
        def sendto(self, *a): pass
    monkeypatch.setattr(lp.socket, "socket", lambda *a, **k: Socket())
    monkeypatch.setattr(lp.select, "select", lambda *a: ([], [], []))
    monkeypatch.setattr(lp, "missing_captures", lambda *a: [])
    class Driver:
        steps = [4, 3]
        actions = []
        def __init__(self, *a): pass
        def pump(self): pass
    monkeypatch.setattr(lp, "LobbyDriver", Driver)
    procs = []
    class Process:
        def __init__(self, root, slot):
            self.root, self.slot, self.pid, self.returncode = root, slot, 100 + slot, None
        def poll(self):
            if (not lobby or exit_lobby) and state.killed is not None and state.now - state.killed >= (1 if exit_lobby else 29) and self.returncode is None:
                self.returncode = code
            return self.returncode
        def kill(self):
            self.returncode = -9
            if state.killed is None:
                state.killed = state.now
                survivor = procs[1-self.slot]
                path = survivor.root / "session.trace"
                with path.open("a") as out:
                    out.write("STOP MP peer disconnected\n")
                text = "[SHUTDOWN] audio end\n" if not lobby or exit_lobby else _marker(path=str(path)) if marker else ""
                (survivor.root / "stderr.log").write_text(text)
        def wait(self, timeout=None):
            assert self.poll() is not None, "proof waited on a live menu process"
            return self.returncode
    real_start = lp.peer_start
    def start(install, directory, slot, *a, **k):
        root = Path(directory)
        (root / "session.trace").write_text("LISTENING\n" + "".join(f"H {tick} 1 2 3 4 5\n" for tick in range(1, 601)))
        (root / "stderr.log").write_text("")
        proc = Process(root, slot)
        procs.append(proc)
        def spawn(argv, **kwargs):
            if launches is not None:
                launches.append(dict(argv=argv, **kwargs))
            return proc
        monkeypatch.setattr(lp.nofocus, "spawn", spawn)
        return real_start(install, directory, slot, *a, **k)
    monkeypatch.setattr(lp, "peer_start", start)
    args = SimpleNamespace(install=tmp_path, client_install=tmp_path, ticks=ticks, force_desync=0,
                           combat=False, roster=0, port=23460, timeout=50, render=render, address="127.0.0.1",
                           loss=0, latency=0, jitter=0, stall_ms=0, kill_tick=600, wall_clock=False, lobby=lobby, replay=replay)
    return lp.run_pair(args, tmp_path / "run", "host")


def test_run_pair_accepts_live_lobby_survivor(tmp_path, monkeypatch):
    result = _fake_stop_pair(tmp_path, monkeypatch, lobby=True)
    assert result["result"] == "PASS", result
    assert result["at_menu"] and not result["graceful_shutdown"]


def test_run_pair_missing_menu_marker_fails_quickly(tmp_path, monkeypatch):
    result = _fake_stop_pair(tmp_path, monkeypatch, lobby=True, marker=False)
    assert result["result"] == "FAIL"
    assert "within 5 seconds" in result["error"]
    assert result["wall_seconds"] < 10


def test_run_pair_accepts_headless_exit_after_29_seconds(tmp_path, monkeypatch):
    result = _fake_stop_pair(tmp_path, monkeypatch, lobby=False)
    assert result["result"] == "PASS", result


def test_stop_pair_replays_with_the_survivor_only(tmp_path, monkeypatch):
    calls = []
    monkeypatch.setattr(lp, "run_replay", lambda *args: calls.append(args[-1]) or {"equal_ticks": 600})
    result = _fake_stop_pair(tmp_path, monkeypatch, lobby=True, replay=True)
    assert result["result"] == "PASS", result
    assert calls == [1] and result["replay"]["equal_ticks"] == 600


def test_run_pair_rejects_lobby_exit_3(tmp_path, monkeypatch):
    result = _fake_stop_pair(tmp_path, monkeypatch, lobby=True, exit_lobby=True)
    assert result["result"] == "FAIL", result
    assert "menu" in result["error"]


def test_replay_keeps_used_process_and_compares_new_trace(tmp_path, monkeypatch):
    peers = _peers(tmp_path, ())
    used = 1
    original = peers[used] / "session.trace"
    original.write_text("old match evidence")
    (peers[used] / "stderr.log").write_text(_marker(path=str(original)))
    processes = [SimpleNamespace(poll=lambda: -9, wait=lambda: -9), SimpleNamespace(poll=lambda: None)]
    trace = "".join(f"H {tick} 1 2 3 4 5\n" for tick in range(1, 601)) + "C 4 ordered\n"
    started = []
    class Fresh:
        returncode = None
        pid = 102
        def poll(self): return self.returncode
        def kill(self): self.returncode = -9
        def wait(self): return self.returncode
    def start(install, directory, slot, *a, **k):
        root = Path(directory)
        started.append(slot)
        assert "desync" not in (root / "orders.txt").read_text()
        (root / "session.trace").write_text(trace)
        return Fresh()
    monkeypatch.setattr(lp, "peer_start", start)
    class Driver:
        actions = ["second match"]
        def __init__(self, *a): pass
        def pump(self):
            path = peers[used] / "session.2.trace"
            path.write_text(trace)
            (peers[used] / "stderr.log").write_text(_marker(path=str(original)) + f"[MP_TRACE v1] log={path}\n")
    monkeypatch.setattr(lp, "LobbyDriver", Driver)
    args = SimpleNamespace(roster=0, port=23460, timeout=50, address="127.0.0.1")
    result = lp.run_replay(args, tmp_path / "run", peers, processes, [tmp_path, tmp_path], None, used)
    assert started == [0]
    assert result["equal_ticks"] == 600 and result["commands"] == 1
    assert original.read_text() == "old match evidence"
    assert Path(result["traces"][used]).name == "session.2.trace"


@pytest.mark.parametrize("late_row", ["H 2 a b c d e", "C 2 accepted-order", "R 2 rejected-order"])
def test_comparison_rejects_work_after_stop(tmp_path, late_row):
    peers = _peers(tmp_path, ())
    for root in peers:
        before = "C 1 accepted-order\nH 1 a b c d e\n"
        if not late_row.startswith("H "):
            before += "H 2 a b c d e\n"
        (root / "session.trace").write_text(before + "STOP MP_DESYNC tick=1\n" + late_row + "\n")
    with pytest.raises(ValueError, match="after STOP"):
        lp.compare_traces(*peers, 2)


def test_replay_launch_reserves_ticks_for_both_matches(tmp_path, monkeypatch):
    launches = []
    # The fixed smoke clock counts across missions in one process. A 900-tick
    # budget would quit 300 ticks into match 2 after a stop at tick 600.
    monkeypatch.setattr(lp, "run_replay", lambda *a: {"equal_ticks": 600}, raising=False)
    _fake_stop_pair(tmp_path, monkeypatch, lobby=True, replay=True, launches=launches)
    assert len(launches) == 2
    for launch in launches:
        argv = launch["argv"]
        assert int(argv[argv.index("--ticks") + 1]) >= 1500


def test_rendered_kill_capture_precedes_the_stop(tmp_path, monkeypatch):
    launches = []
    _fake_stop_pair(tmp_path, monkeypatch, lobby=True, ticks=18000, render="both", launches=launches)
    assert len(launches) == 2
    assert all(0 < int(launch["env"]["MC2_VISUAL_CAPTURE_FRAME"]) < 600 for launch in launches)
