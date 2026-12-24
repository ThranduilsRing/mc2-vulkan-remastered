"""run_mp_lobby_stop_proof.py: what counts as "back at the menu", judged on hand-written logs; and the loopback runner's half of 227."""
from __future__ import annotations

import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_mp_lobby_stop_proof as stop  # noqa: E402
import run_mp_loopback_proof as lp  # noqa: E402


def row(reason="lost", flag=0, inventory="4/4", force="2/2", log="C:/my games/session.trace"):
    return f"noise\n[MP_STOP v1] at_menu reason={reason} ms=31 flag={flag} inventory={inventory} force={force} log={log}\n"


@pytest.mark.parametrize("want, rc, text, waited, state, says", [
    ("lost", 3, "", 20, "FAIL", "ended with code 3"),                       # main: the player's game closes without a word
    ("lost", 0, row(), 20, "FAIL", "ended with code 0"),
    ("lost", None, "", 5, "WAIT", ""),
    ("lost", None, "", 61, "FAIL", "no [MP_STOP v1] row"),
    ("lost", None, row(), 25, "PASS", "reason=lost"),
    ("left", None, row("lost"), 1, "FAIL", "says lost, not left"),
    ("self", None, row("self"), 1, "PASS", "reason=self"),
    ("lost", None, row(flag=1), 20, "FAIL", "justStartMission"),
    ("lost", None, row(inventory="4/7"), 20, "FAIL", "inventory 4 -> 7"),
    ("lost", None, row(force="2/0"), 20, "FAIL", "force group 2 -> 0"),
    ("lost", None, row() + row(), 20, "FAIL", "2 [MP_STOP v1] rows"),
    ("lost", None, "[MP_STOP v1] at_menu reason=lost\n", 20, "FAIL", "unreadable"),
])
def test_only_a_living_game_with_the_right_row_is_back_at_the_menu(want, rc, text, waited, state, says):
    got = stop.stop_verdict(want, rc, text, waited, exists=lambda path: path == "C:/my games/session.trace")
    assert got[0] == state and says in got[1]


def test_the_named_log_must_exist():
    assert stop.stop_verdict("desync", None, row("desync"), 1, exists=lambda path: False)[0] == "FAIL"


def test_every_stop_names_a_reason_the_game_can_print_and_has_a_limit():
    source = (Path(__file__).resolve().parents[2] / "code/net/runtime.cpp").read_text(encoding="utf-8")
    for pair in stop.EXPECT.values():
        for reason in filter(None, pair):
            assert f'return "{reason}";' in source and reason in stop.LIMIT_S


@pytest.mark.parametrize("held_gap, before_gap, want", [(0.1, 0.1, "PASS"), (3.0, 0.1, "FAIL"), (3.0, 2.8, "PASS"), (20.0, 0.1, "FAIL")])
def test_a_held_key_may_not_stop_the_other_player(held_gap, before_gap, want):
    def steps(begin, end, gap, first):
        return [(first + index, begin + index * gap) for index in range(int((end - begin) / gap) + 1)]
    samples = steps(0, 20, before_gap, 1) + steps(20 + held_gap, 40, held_gap, 1000)
    assert stop.gap_verdict(samples, 20, 40)["result"] == want


def test_a_headless_survivor_has_forty_seconds_and_needs_code_3():
    trace = "H 1 a b c d e\nSTOP MP peer disconnected\n"
    assert lp.peer_loss_error(3, trace, 29) == ""            # 20 s was less than the transport's own 15 to 30 s
    assert "exceeded 40" in lp.peer_loss_error(3, trace, 41)
    assert "cleanly" in lp.peer_loss_error(0, trace, 5)
    assert "cleanly" in lp.peer_loss_error(3, "STOP something else\n", 5)


def test_the_driver_sees_only_rows_after_the_stop(tmp_path):
    peers = [tmp_path / "host-2", tmp_path / "client"]
    for peer in peers:
        peer.mkdir()
        (peer / "lobby.script").write_text("")
    first = "[COOP_UI] Multiplayer 1 1\n[COOP_UI] Join 2 2\n[COOP_UI] Ready 3 3\n"
    (peers[0] / "stderr.log").write_text("")
    (peers[1] / "stderr.log").write_text(first + row())
    driver = lp.LobbyDriver(peers, dismiss=(1,))
    driver.pump()
    assert driver.actions == []                              # match 1's regions are stale
    (peers[1] / "stderr.log").write_text(first + row() + "[COOP_UI] StopOK 400 330\n[COOP_UI] Multiplayer 5 5\n[COOP_UI] Join 6 6\n")
    for _ in range(4):
        driver.pump()
    assert [action["control"] for action in driver.actions] == ["StopOK", "Multiplayer"]   # Join waits for the new host
    (peers[0] / "stderr.log").write_text("[COOP_UI] Multiplayer 1 1\n[COOP_UI] Host 2 2\n[COOP_UI] Listening 0 0\n")
    for _ in range(4):
        driver.pump()
    assert "click 6.0 6.0" in (peers[1] / "lobby.script").read_text() and not driver.menu_done()


@pytest.mark.parametrize("fault", [["--kill-peer", "host"], ["--force-desync", "600"]])
def test_the_loopback_runner_sends_a_stopped_lobby_match_here(tmp_path, capsys, fault):
    with pytest.raises(SystemExit):
        lp.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "o"), "--lobby", "--render", "both", *fault])
    assert "run_mp_lobby_stop_proof.py" in capsys.readouterr().err


@pytest.mark.parametrize("bad", [[], ["--hold", "options", "--rematch", "600"], ["--stop", "desync", "--hold", "options"], ["--stop", "desync", "--at-tick", "10"]])
def test_arguments_that_prove_nothing_are_refused(tmp_path, bad):
    with pytest.raises(SystemExit):
        stop.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "o"), *bad])


class _Proc:
    pid, returncode = 1, None

    def poll(self):
        return self.returncode

    def kill(self):
        self.returncode = 1

    def wait(self):
        return self.returncode


def _run(tmp_path, monkeypatch, survivor):
    """run() with two pretend games that are at step 700; `survivor(peer)` writes what the living one does after the kill."""
    games = {}
    monkeypatch.setattr(stop, "STAYS_ALIVE_S", 0.2)
    for name in ("host_lease", "deploy_lease"):
        for call in ("acquire", "release", "heartbeat", "acquire_lease", "release_lease", "lost_lease"):
            monkeypatch.setattr(getattr(stop, name), call, lambda *a, **k: None, raising=False)
    monkeypatch.setattr(lp.LobbyDriver, "menu_done", lambda self: True)

    def peer_start(install, directory, *a, **k):
        peer, proc = Path(directory), _Proc()
        (peer / "session.trace").write_text("H 700 a b c d e\n")
        (peer / "stderr.log").write_text("")
        games[peer.name] = proc
        if peer.name == "client":
            kill = proc.kill
            proc.kill = lambda: (kill(), survivor(peer.parent / "host", games["host"]))
        return proc
    monkeypatch.setattr(lp, "peer_start", peer_start)
    args = stop.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "o"), "--stop", "kill-client"])
    return stop.run(args, tmp_path / "o/run1")


def test_a_run_passes_on_the_fix_and_fails_on_main(tmp_path, monkeypatch):
    def fixed(peer, proc):
        (peer / "stderr.log").write_text(row(log=str(peer / "session.trace")))
    good = _run(tmp_path / "fix", monkeypatch, fixed)
    assert good["result"] == "PASS", good

    def main_closes(peer, proc):
        proc.returncode = 3
    bad = _run(tmp_path / "main", monkeypatch, main_closes)
    assert bad["result"] == "FAIL" and "code 3" in bad["error"]


def test_a_rematch_counts_the_steps_of_the_trace_of_its_own_match(tmp_path):
    used, fresh = tmp_path / "host", tmp_path / "client-2"
    for peer in (used, fresh):
        peer.mkdir()
    (used / "session.trace").write_text("H 900 a b c d e\n")        # match 1 of the used game
    (used / lp.trace_name(2)).write_text("H 40 a b c d e\n")        # its match 2
    (fresh / "session.trace").write_text("H 40 a b c d e\n")
    assert stop.steps_of(used) == 900
    assert stop.steps_of(used, lp.trace_name(2)) == 40 == stop.steps_of(fresh)
    (used / lp.trace_name(2)).write_text("H 600 a b c d e\n")
    assert stop.steps_of(used, lp.trace_name(2)) == 600
