"""run_mp_loopback_proof.py: Linux-only options are refused, and --render needs a capture per selected peer."""
from __future__ import annotations

import json
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_mp_loopback_proof as lp  # noqa: E402


@pytest.mark.parametrize("extra", [["--complete-mission", "--ticks", "64"], ["--orders-plan", "p.json"], ["--mission-fit", "m.fit"],
                                   ["--win-after-sec", "5"]])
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
    args = SimpleNamespace(role="host", render=render, install=tmp_path, ticks=64, force_desync=0, combat=False, wall_clock=False, roster=0, host_orders=None, client_orders=None, lease_wait=120, port=23460, timeout=5, address="127.0.0.1")
    assert lp.run_role(args, tmp_path / "out")["result"] == "PASS" and did == want


@pytest.mark.parametrize("wall_clock, want", [(True, "PASS"), (False, "FAIL")])
def test_a_normal_clock_role_passes_on_the_peer_leaving_after_its_steps(tmp_path, monkeypatch, wall_clock, want):
    """12-22 two machines: the host ends second with rc 3 (peer disconnected); only the normal clock accepts that."""
    seen = {}

    def peer_start(install, directory, *a, **k):
        seen["wall_clock"] = a[8]
        rows = [f"H {n} a b c d {n:x}" for n in range(1, 901)] + ["STOP MP peer disconnected"]
        (Path(directory) / "session.trace").write_text("\n".join(rows) + "\n", encoding="utf-8")
        (Path(directory) / "stderr.log").write_text("[SHUTDOWN] audio end")
        return SimpleNamespace(wait=lambda timeout=None: 3, poll=lambda: 3, returncode=3, pid=1)
    monkeypatch.setattr(lp, "peer_start", peer_start)
    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a: None)
    args = SimpleNamespace(role="host", render="none", install=tmp_path, ticks=900, force_desync=0, combat=False, wall_clock=wall_clock, roster=0, host_orders=None, client_orders=None, lease_wait=120, port=23460, timeout=5, address="127.0.0.1")
    assert lp.run_role(args, tmp_path / "out")["result"] == want and seen["wall_clock"] is wall_clock


@pytest.mark.parametrize("role", ["host", "join"])
def test_a_single_role_may_run_at_the_normal_clock(tmp_path, role):
    """The two-machine proof's second run: each machine runs one role at the normal clock."""
    args = lp.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "o"), "--role", role, "--wall-clock",
                         "--ticks", "9000", "--endpoint", "192.168.68.81:23460"])
    assert args.wall_clock and args.role == role


def test_a_single_role_still_refuses_pair_faults(tmp_path):
    with pytest.raises(SystemExit):
        lp.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "o"), "--role", "join", "--loss", "5",
                      "--endpoint", "192.168.68.81:23460"])


def _traces(out, host_steps, client_steps):
    for side, steps in (("host", host_steps), ("client", client_steps)):
        peer = out / "session" / side
        peer.mkdir(parents=True)
        rows = ["C 1 move 1 2"] + [f"H {n} a b c d {n:x}" for n in range(1, steps + 1)]
        (peer / "session.trace").write_text("\n".join(rows + (["STOP MP peer disconnected"] if side == "client" else [])) + "\n", encoding="utf-8")
        (peer / "stderr.log").write_text("[SHUTDOWN] audio end\n", encoding="utf-8")   # --compare-only needs each peer's whole folder


@pytest.mark.parametrize("clock, steps, want", [(["--wall-clock"], (939, 940), 0), ([], (939, 940), 1), (["--wall-clock"], (899, 940), 1)])
def test_compare_only_at_the_normal_clock_takes_the_common_steps(tmp_path, monkeypatch, clock, steps, want):
    """12-22 normal-clock two-machine run: both peers ran past --ticks (9239/9240) and compare-only called it incomplete."""
    _traces(tmp_path, *steps)
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(tmp_path),
                                      "--compare-only", "--ticks", "900", *clock])
    assert lp.main() == want


def test_compare_only_at_the_normal_clock_needs_the_ticks_for_combat_too(tmp_path, monkeypatch):
    """12-22 tip review: --combat dropped the step minimum, and 64 equal steps passed for a 9000-step request."""
    _traces(tmp_path, 64, 64)
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(tmp_path),
                                      "--compare-only", "--ticks", "9000", "--wall-clock", "--combat"])
    assert lp.main() == 1 and "required tick count" in json.loads((tmp_path / "result.json").read_text())["runs"][0]["error"]



@pytest.mark.parametrize("tail, steps, want", [(["STOP MP peer disconnected"], 940, True), (["STOP MP peer stalled"], 900, True),
                                               (["STOP MP peer disconnected"], 899, False), (["STOP MP handshake timeout"], 940, False),
                                               ([], 940, False)])
def test_a_normal_clock_role_may_end_on_its_peer_leaving_after_the_ticks(tmp_path, tail, steps, want):
    """12-22: the client that ended second at the normal clock (H 9240, STOP MP peer disconnected, rc 3) was reported FAIL."""
    trace = tmp_path / "session.trace"
    trace.write_text("\n".join([f"H {n} a b c d {n:x}" for n in range(1, steps + 1)] + tail) + "\n", encoding="utf-8")
    assert lp.normal_clock_end(trace, 900) is want


def test_the_normal_clock_duration_leaves_room_for_the_rendezvous(tmp_path, monkeypatch):
    """12-22: --duration counts from mission_ready; a 23.5 s laptop rendezvous left the client 299 s and 8995 of 9000 steps."""
    from contextlib import ExitStack
    seen = []
    monkeypatch.setattr(lp.nofocus, "spawn", lambda argv, **k: seen.append(argv))
    with ExitStack() as logs:
        lp.peer_start(str(tmp_path), str(tmp_path), 1, 23460, 9000, 1200, False, logs, wall_clock=True)
    duration = int(seen[0][seen[0].index("--duration") + 1])
    assert duration - 9000 // 30 >= 10 + 23.5 + 20


@pytest.mark.parametrize("extra,message", [(["--host-orders", "h.txt"], "go together"), (["--client-orders", "c.txt"], "go together"),
                                           (["--host-orders", "h.txt", "--client-orders", "c.txt", "--combat"], "--combat"),
                                           (["--host-orders", "h.txt", "--client-orders", "c.txt", "--force-desync", "50"], "--force-desync"),
                                           (["--host-orders", "h.txt", "--client-orders", "c.txt", "--roster", "4"], "--roster")])
def test_order_files_are_both_or_none_and_not_with_combat(tmp_path, monkeypatch, capsys, extra, message):
    out = tmp_path / "proof"
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(out), *extra])
    monkeypatch.setattr(lp, "run_pair", lambda *a, **k: pytest.fail("a run was started"))
    assert lp.main() == 2
    assert not out.exists()
    assert message in capsys.readouterr().err


def test_both_order_files_reach_the_two_peers_and_not_the_fixture(tmp_path, monkeypatch):
    host, client = tmp_path / "h.txt", tmp_path / "c.txt"
    host.write_text("30 0 move 1.000 2.000\n", encoding="utf-8")
    client.write_text("30 1 move 3.000 4.000\n", encoding="utf-8")
    args = lp.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "proof"), "--ticks", "64",
                         "--host-orders", str(host), "--client-orders", str(client)])

    def refuse_to_start(*a, **k):
        raise RuntimeError("no game here")

    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp, "peer_start", refuse_to_start)
    out = tmp_path / "session"
    lp.run_pair(args, out)
    assert (out / "host" / "orders.txt").read_text(encoding="utf-8") == "30 0 move 1.000 2.000\n"
    assert (out / "client" / "orders.txt").read_text(encoding="utf-8") == "30 1 move 3.000 4.000\n"


def test_without_order_files_the_fixture_is_used():
    args = SimpleNamespace(host_orders=None, client_orders=None, ticks=64, force_desync=0, combat=False, roster=0)
    assert lp.peer_orders_text(args, 1).splitlines() == lp.fixture_orders(1, 64, 0, False, 0)


def test_lease_wait_defaults_to_two_minutes_and_can_be_raised(tmp_path):
    base = ["--install", str(tmp_path), "--out", str(tmp_path / "o")]
    assert lp.arguments(base).lease_wait == 120
    assert lp.arguments([*base, "--lease-wait", "3000"]).lease_wait == 3000


class _Clock:
    now = 1000.0

    def __call__(self):
        return self.now


def _watch(monkeypatch, ticks=5400, timeout=2400, lost=""):
    clock, beats = _Clock(), []
    monkeypatch.setattr(lp.host_lease, "heartbeat", lambda: beats.append(clock.now) or 1)
    monkeypatch.setattr(lp.host_lease, "lost_lease", lambda: lost)
    return lp.CardWatch(ticks, timeout, True, clock), clock, beats


def test_a_pair_that_plays_beats_and_prints_well_inside_the_180_seconds(monkeypatch, capsys):
    """12-23 07:18 a merge took the card of a pair without a heartbeat."""
    watch, clock, beats = _watch(monkeypatch)
    for n in range(300):                        # 60 s of loading: only the logs grow
        clock.now += 0.2
        watch.look(0, n // 50)
    for step in range(0, 5400, 5):
        clock.now += 0.2
        watch.look(step, 6)
    gaps = [b - a for a, b in zip([1000.0, *beats], beats)]
    assert len(beats) >= 8 and max(gaps) < 45 and capsys.readouterr().out.count("[mp-proof] step") == len(beats)


def test_two_frozen_games_get_no_heartbeat_and_give_the_card_back_before_the_watchdog(monkeypatch):
    """A beat of the runner alone would have kept the card for them."""
    watch, clock, beats = _watch(monkeypatch)
    watch.look(700, 5000)
    with pytest.raises(ValueError, match="stand still.*will end the same way"):
        while True:
            clock.now += 0.5
            watch.look(700, 5000)
    assert not beats and clock.now - 1000 < 180


@pytest.mark.parametrize("step, limit", [(0, lp.START_LIMIT_S), (700, lp.STEP_LIMIT_S)])
def test_a_chattering_log_does_not_replace_a_step(monkeypatch, step, limit):
    watch, clock, _ = _watch(monkeypatch)
    watch.look(step, 0)
    with pytest.raises(ValueError, match="stand still"):
        for n in range(1, 10000):
            clock.now += 1
            watch.look(step, n)
    assert limit < clock.now - 1000 <= limit + 2


def test_a_game_left_alone_ends_with_the_reason_of_the_other_one(tmp_path, monkeypatch):
    """The real case of 12-23: the client refused the host's program and left, the host would have waited 600 s."""
    client = tmp_path / "client"
    client.mkdir()
    (client / "session.trace").write_text("IDENTITY x\nSTOP simulation code version mismatch; install a compatible simulation build\n", encoding="utf-8")
    watch, clock, _ = _watch(monkeypatch)
    with pytest.raises(ValueError, match="client ended at step 0 .STOP simulation code version mismatch"):
        for n in range(1000):
            clock.now += 1
            watch.look(0, n, ended=[client])
    assert clock.now - 1000 <= lp.ALONE_LIMIT_S + 2


def test_a_pair_has_an_upper_bound_whatever_its_timeout_says(monkeypatch):
    watch, clock, _ = _watch(monkeypatch, ticks=900, timeout=1e9)
    with pytest.raises(ValueError, match="longest this run may take"):
        for step in range(1, 100000):
            clock.now += 10
            watch.look(step, step)
    assert clock.now - 1000 <= lp.card_limit(900) + 10


def test_a_pair_whose_card_was_taken_away_ends_at_once_and_is_no_verdict(monkeypatch):
    watch, clock, beats = _watch(monkeypatch, lost="a merge took it")
    clock.now += 31
    with pytest.raises(ValueError, match="VOID: the card was taken away"):
        watch.look(5, 5)
    assert not beats


def _pair(tmp_path, monkeypatch, *extra):
    host, client = tmp_path / "h", tmp_path / "c"
    host.mkdir(), client.mkdir()
    with lp.socket.socket(lp.socket.AF_INET, lp.socket.SOCK_DGRAM) as free:      # the relay binds port + 1; other workers run this test too
        free.bind(("127.0.0.1", 0))
        port = free.getsockname()[1] - 1
    args = lp.arguments(["--install", str(host), "--client-install", str(client), "--out", str(tmp_path / "proof"), "--ticks", "64", "--timeout", "3",
                         "--port", str(port), "--render", "both", *extra])
    did = []

    class Game:
        pid, returncode = 1, None

        def poll(self):
            return self.returncode

        def kill(self):
            did.append("killed")
            self.returncode = 1

        def wait(self, timeout=None):
            return self.returncode

    def peer_start(install, directory, *a, **k):
        did.append("game")
        (Path(directory) / "session.trace").write_text("LISTENING\n", encoding="utf-8")
        return Game()

    def acquire(*a, **k):
        did.append("card")
        lp.time.sleep(4)
    monkeypatch.setattr(lp, "peer_start", peer_start)
    monkeypatch.setattr(lp, "START_LIMIT_S", 0.3)
    monkeypatch.setattr(lp.host_lease, "acquire", acquire)
    monkeypatch.setattr(lp.host_lease, "release", lambda: None)
    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a, **k: None)
    return args, host, client, did


def test_run_pair_ends_a_pair_that_never_steps_and_the_wait_for_the_card_does_not_count(tmp_path, monkeypatch):
    args, _, _, did = _pair(tmp_path, monkeypatch)
    result = lp.run_pair(args, tmp_path / "session")
    assert result["result"] == "FAIL" and "stand still" in result["error"] and result["wall_seconds"] < 3.9
    assert did == ["card", "game", "game", "killed", "killed"]


@pytest.mark.parametrize("extra, want", [([], []), (["--allow-other-program"], ["card", "game", "game", "killed", "killed"])])
def test_two_different_programs_never_reach_the_card(tmp_path, monkeypatch, extra, want):
    args, host, client, did = _pair(tmp_path, monkeypatch, *extra)
    (host / "mc2.exe").write_bytes(b"new")
    (client / "mc2.exe").write_bytes(b"old")
    result = lp.run_pair(args, tmp_path / "session")
    assert result["result"] == "FAIL" and did == want and ("different programs" in result["error"]) is (not want)
    (client / "mc2.exe").write_bytes(b"new")
    assert lp.other_program([host, client]) == ""


def _hook_peers(tmp_path, case, mode="attack"):
    """Two peer folders as a 1:<mode>:2400 hook run leaves them; case breaks one part of the receipt."""
    peers = [tmp_path / "host", tmp_path / "client"]
    end = {"wall-clock": 2410, "win-after-sec": 1800}.get(case, 3600)
    for slot, peer in enumerate(peers):
        peer.mkdir()
        lines = []
        if case == "spec-differs" and slot == 0:
            (peer / "watch_hook.spec").write_text("1:attack:2400:999999")
        if case == "config-conflict" and slot == 1:
            lines.append(f'[CONFIG v1] name={lp.HOOK_GATE} kind=string value="1:attack:2401:131747" src=env raw="1:attack:2401:131747"')
        if end >= 2400:
            step, pick = (2460 if case == "later-tick" else 2400), (999999 if case == "pick-differs" else 131747)
            lines.append(f"[MP_WATCH_HOOK v1] slot=1 local={slot} mode={mode} tick={step} unnumbered=0 pick={pick} next_wid=298")
            target = 4242 if case == "target-differs" else pick
            if slot == 1 and case != "all-refused":
                lines.append(f"[MP_WATCH_HOOK v1] point part={target} wid=297 next_wid=298" if mode == "point" else
                             f"[MP_WATCH_HOOK v1] attack part=513 target_part={target} twid=33")
                lines.append(f"[MP_WATCH_HOOK v1] acted slot=1 mode={mode} orders={0 if mode == 'point' else 2}")
            if slot == 1 and case in ("all-refused", "queue-refused"):
                lines.append("[ORDER_INGRESS v1] player_rejected part=513 reason=2")
        if end >= 2460:
            lines.append(f"[MP_WATCH_HOOK v1] local={slot} tick=2460 next_wid={299 if case == 'wid-differs' and slot else 298}")
        (peer / "stderr.log").write_text("\n".join(lines) + "\n")
        trace = "".join(f"H {t} a b c d e\n" for t in range(1, end + 1))
        if case == "refused":
            trace += "R 2403 101 2 Permission(2)\n"
        (peer / "session.trace").write_text("C 1 00\nR 4 100 0 Permission(2)\n" + trace)
    return peers


@pytest.mark.parametrize("case", ["green", "green-point", "wall-clock", "win-after-sec", "refused", "queue-refused", "all-refused", "wid-differs",
                                  "spec-differs", "config-conflict", "later-tick", "pick-differs", "target-differs"])
def test_watch_hook_needs_its_receipt(tmp_path, case):
    """242: a hook run passes only when the hook acted, both games reached its echo with one number, and no order was refused.
    The fixture's own tick-4 reject (before the hook step) does not count. The receipt is proof only of the one spec every peer record
    names: a peer's other target or tick, a step past the spec's, or an order to anything but the spec's part fails."""
    mode = "point" if case == "green-point" else "attack"
    errors, receipt = lp.hook_receipt_errors(_hook_peers(tmp_path, case, mode), f"1:{mode}:2400:131747")
    assert bool(errors) == (case not in ("green", "green-point")), errors
    want = {"wall-clock": "ended before the watch hook echo", "win-after-sec": "never acted", "refused": "was refused",
            "queue-refused": "was refused", "all-refused": "never acted", "wid-differs": "differs",
            "spec-differs": "watch_hook.spec names", "config-conflict": "CONFIG line names", "later-tick": "step does not match",
            "pick-differs": "step does not match", "target-differs": "not its pick"}
    assert case not in want or want[case] in " ".join(errors)
    if not errors:
        assert receipt["echo"] == [298, 298] and receipt["acted"]


@pytest.mark.parametrize("spec", ["2:attack:2400", "1:fly:2400", "x"])
def test_watch_hook_spec_that_cannot_act_fails(tmp_path, spec):
    assert lp.hook_receipt_errors(_hook_peers(tmp_path, "green"), spec)[0]


def test_watch_hook_turns_on_its_print_tag(tmp_path, monkeypatch):
    env = {}
    lp.hook_tags(env, tmp_path / "off")
    assert "MC2_DIAG_TAGS" not in env and not (tmp_path / "off").exists()
    env = {lp.HOOK_GATE: "1:point", "MC2_DIAG_TAGS": "COOP_UI"}
    lp.hook_tags(env, tmp_path / "on")
    assert env["MC2_DIAG_TAGS"] == "COOP_UI,MP_WATCH_HOOK" and (tmp_path / "on" / "watch_hook.spec").read_text() == "1:point"
    spawned = {}
    monkeypatch.setenv(lp.HOOK_GATE, "1:point")
    monkeypatch.setattr(lp.nofocus, "spawn", lambda argv, env, **k: spawned.update(env))
    with lp.ExitStack() as logs:
        lp.peer_start(str(tmp_path), str(tmp_path), 0, 23460, 3600, 5, False, logs, lobby=True)
    assert spawned["MC2_DIAG_TAGS"] == "COOP_UI,MP_WATCH_HOOK"


@pytest.mark.parametrize("case", ["green", "all-refused"])
def test_compare_only_judges_the_recorded_hook_receipt(tmp_path, monkeypatch, case):
    """242: --compare-only over a hook run reads the spec the peers recorded, even with no hook in its own environment."""
    monkeypatch.delenv(lp.HOOK_GATE, raising=False)
    out = tmp_path / "proof"
    (out / "session").mkdir(parents=True)
    for peer in _hook_peers(out / "session", case):
        (peer / "watch_hook.spec").write_text("1:attack:2400:131747")
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(out), "--compare-only", "--ticks", "3600"])
    assert lp.main() == (0 if case == "green" else 1)
    assert case == "green" or "never acted" in (out / "result.json").read_text()


@pytest.mark.parametrize("left", ["trace-only", "config-line"])
def test_compare_only_cannot_lose_the_hook(tmp_path, monkeypatch, left):
    """242: copied traces alone fail --compare-only; without watch_hook.spec the game's [CONFIG v1] line still names the hook."""
    monkeypatch.delenv(lp.HOOK_GATE, raising=False)
    out = tmp_path / "proof"
    (out / "session").mkdir(parents=True)
    for peer in _hook_peers(out / "session", "all-refused"):
        if left == "trace-only":
            (peer / "stderr.log").unlink()
        else:
            with (peer / "stderr.log").open("a") as log:
                log.write(f'[CONFIG v1] name={lp.HOOK_GATE} kind=string value="1:attack:2400:131747" src=env raw="1:attack:2400:131747"\n')
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(out), "--compare-only", "--ticks", "3600"])
    assert lp.main() == 1
    assert ("no stderr.log" if left == "trace-only" else "never acted") in (out / "result.json").read_text()


def test_a_hook_role_run_is_pending(tmp_path, monkeypatch):
    """242: one role of a two-PC hook run cannot read the other game's receipt: it reports PENDING, never PASS."""
    monkeypatch.setenv(lp.HOOK_GATE, "1:attack:2400")

    def peer_start(install, directory, *a, **k):
        (Path(directory) / "stderr.log").write_text("[SHUTDOWN] audio end")
        return SimpleNamespace(wait=lambda timeout=None: 0, poll=lambda: 0, returncode=0, pid=1)
    monkeypatch.setattr(lp, "peer_start", peer_start)
    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a: None)
    args = SimpleNamespace(role="join", render="none", install=tmp_path, ticks=3600, force_desync=0, combat=True, wall_clock=False, roster=0,
                           host_orders=None, client_orders=None, port=23460, timeout=5, address="127.0.0.1")
    assert lp.run_role(args, tmp_path / "out")["result"] == "PENDING"


# 219: match ends.
def _args(tmp_path, *extra):
    return lp.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "proof"), *extra])


@pytest.mark.parametrize("fault", [["--latency", "50"], ["--latency", "50", "--jitter", "10"], ["--loss", "5"], ["--stall-ms", "100"]])
def test_a_lobby_pair_refuses_relay_faults_it_cannot_see(tmp_path, fault):
    """Lobby games connect directly to port 23460; the relay sees nothing, so these runs passed without any fault."""
    with pytest.raises(SystemExit):
        _args(tmp_path, "--lobby", "--render", "both", *fault)


def _hashes(n):
    return [f"H {t} a b c d {t:x}" for t in range(1, n + 1)]


def _write(peer: Path, rows, name="session.trace"):
    peer.mkdir(exist_ok=True)
    (peer / name).write_text("\n".join(rows) + "\n", encoding="utf-8")


@pytest.mark.parametrize("client_rows, want", [
    (["C 5 00", *_hashes(102), "T 102 Lost"], 1),   # passed before 219: two extra steps allowed, T rows never read
    (["C 5 00", *_hashes(100), "T 100 Won"], 0),
])
def test_a_pair_that_ends_on_different_steps_or_outcomes_fails(tmp_path, monkeypatch, client_rows, want):
    out = tmp_path / "proof"
    host, client = out / "session" / "host", out / "session" / "client"
    host.mkdir(parents=True)
    _write(host, ["C 5 00", *_hashes(100), "T 100 Won"])
    _write(client, client_rows)
    for peer in (host, client):
        (peer / "stderr.log").write_text("[SHUTDOWN] audio end\n")
    monkeypatch.setattr(sys, "argv", ["run_mp_loopback_proof.py", "--install", str(tmp_path), "--out", str(out), "--compare-only",
                                      "--ticks", "100"])
    assert lp.main() == want
    assert ("strict" in (out / "result.json").read_text()) is bool(want)


def test_a_slower_game_cut_off_at_the_end_fails(tmp_path):
    host, client = tmp_path / "host", tmp_path / "client"
    _write(host, ["C 5 00", *_hashes(100), "T 100 Won"])
    _write(client, ["C 5 00", *_hashes(100), "STOP MP peer disconnected"])
    assert any("terminal rows" in error for error in lp.strict_terminal_errors((host, client)))


def test_end_rows_reach_both_games_and_the_delay_starts_at_its_own_step(tmp_path):
    args = _args(tmp_path, "--end-outcome", "loss", "--end-step", "300", "--delay-ms", "250", "--ticks", "1000")
    assert args.delay_from == 200   # the last 100 steps
    host, client = (lp.peer_orders_text(args, slot).splitlines() for slot in (0, 1))
    assert "300 0 end loss" in host and "300 0 end loss" in client
    assert not any(" delay " in row for row in host) and "200 0 delay 250" in client
    for rows in (host, client):
        steps = [int(row.split()[0]) for row in rows]
        assert steps == sorted(steps)   # the game refuses rows out of order


@pytest.mark.parametrize("extra", [
    ["--end-outcome", "win", "--delay-ms", "251", "--ticks", "1000"],          # the shim's limit (runtime.cpp)
    ["--delay-ms", "100"],                                                    # a delay belongs to a match end
    ["--end-outcome", "win", "--matches", "2", "--ticks", "1000"],            # repeated matches need the lobby
    ["--end-outcome", "win", "--end-step", "300", "--ticks", "300"],          # --ticks counts every match's steps
    ["--end-outcome", "win", "--delay-from", "300", "--end-step", "300", "--ticks", "1000"],
])
def test_bad_match_end_options_are_refused(tmp_path, extra):
    with pytest.raises(SystemExit):
        _args(tmp_path, *extra)


class _Game:
    """A fake game: it takes every picture its lobby.script asks for, and lives until it is killed (rc None)."""
    pid = 1

    def __init__(self, root: Path, rc=None, did=None):
        self.root, self.returncode, self.did = root, rc, did

    def poll(self):
        script = self.root / "lobby.script"
        for line in script.read_text(encoding="utf-8").splitlines() if script.exists() else ():
            if line.startswith("shot "):
                Path(line.split(" ", 1)[1]).touch()
        return self.returncode

    def kill(self):
        self.did.append(f"killed {self.root.name}")
        self.returncode = 1

    def wait(self, timeout=None):
        return self.returncode


def _end_trace(slot, *, step=100, outcome="Won", request=True, delay=0, cut=False):
    rows = ["LISTENING", "C 5 00"]
    if slot and delay:
        rows.append(f"DELAY after={max(0, step - 100)} ms={delay}")
    rows += _hashes(step)
    if request:
        rows.append(f"END_REQUEST after={step} outcome={outcome}")
    if cut:
        return rows + ["STOP MP peer disconnected"]
    return rows + _hashes(step + 1)[step:] + [f"T {step + 1} {outcome}"]


def _end_pair(tmp_path, monkeypatch, *extra, lobby=False):
    host, client = tmp_path / "h", tmp_path / "c"
    host.mkdir(), client.mkdir()
    with lp.socket.socket(lp.socket.AF_INET, lp.socket.SOCK_DGRAM) as free:
        free.bind(("127.0.0.1", 0))
        port = free.getsockname()[1] - 1
    options = ["--install", str(host), "--client-install", str(client), "--out", str(tmp_path / "proof"), "--ticks", "1000",
               "--timeout", "20", "--end-outcome", "win", "--end-step", "100", *extra]
    args = lp.arguments(options + (["--lobby", "--render", "both"] if lobby else ["--port", str(port)]))
    args.port = port   # a lobby pair must name 23460; the fake games need no port, the relay one that is free
    monkeypatch.setattr(lp.host_lease, "acquire", lambda *a, **k: None)
    monkeypatch.setattr(lp.host_lease, "release", lambda: None)
    monkeypatch.setattr(lp.host_lease, "heartbeat", lambda *a, **k: None)
    monkeypatch.setattr(lp.host_lease, "lost_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "acquire_lease", lambda *a, **k: None)
    monkeypatch.setattr(lp.deploy_lease, "release_lease", lambda *a, **k: None)
    return args


def test_a_headless_match_end_passes_with_both_games_closing_on_the_same_end(tmp_path, monkeypatch):
    args = _end_pair(tmp_path, monkeypatch, "--delay-ms", "250")

    def peer_start(install, directory, slot, *a, **k):
        _write(Path(directory), _end_trace(slot, delay=250))
        (Path(directory) / "stderr.log").write_text("[SHUTDOWN] audio end\n")
        return _Game(Path(directory), rc=0, did=[])
    monkeypatch.setattr(lp, "peer_start", peer_start)
    result = lp.run_pair(args, tmp_path / "session")
    assert result["result"] == "PASS", result
    assert result["endings"] == [dict(match=1, tick=101, outcome="Won")] and result["peer_exit_codes"] == [0, 0]


@pytest.mark.parametrize("case, want", [
    ("cut", "terminal rows"),                    # the slower game stopped with peer disconnected (sweep2 mc2_04/06)
    ("natural", "scripted end did not run"),     # a natural end with the same outcome proves nothing
    ("no-delay", "delay from step 0 did not run"),
])
def test_a_headless_match_end_fails_when_the_end_is_not_the_agreed_one(tmp_path, monkeypatch, case, want):
    args = _end_pair(tmp_path, monkeypatch, "--delay-ms", "250")

    def peer_start(install, directory, slot, *a, **k):
        rows = _end_trace(slot, delay=0 if case == "no-delay" else 250, request=case != "natural", cut=case == "cut" and slot == 1)
        _write(Path(directory), rows)
        (Path(directory) / "stderr.log").write_text("[SHUTDOWN] audio end\n")
        return _Game(Path(directory), rc=3 if case == "cut" and slot else 0, did=[])
    monkeypatch.setattr(lp, "peer_start", peer_start)
    result = lp.run_pair(args, tmp_path / "session")
    assert result["result"] == "FAIL" and want in result["error"], result


CAMPAIGN = "cbills=75000 rp=0 force=4 inventory=1:100, tables=7:9, last=mc2_00"


def _lobby_log(slot, *, cbills_after="75000", step=101, ready=1):
    rows = ["[COOP_UI] Multiplayer 100 100", f"[COOP_UI] {'Host' if slot == 0 else 'Join'} 200 200", "[COOP_UI] Ready 300 300"]
    rows += ["[COOP_UI] Start 400 400", "[COOP_UI] Listening 0 0"] if slot == 0 else []
    rows += [f"[MP_CAMPAIGN] stage=lobby ready={ready} {CAMPAIGN}", f"[MP_RESULT] tick={step} outcome=Won", "[COOP_UI] Continue 400 350",
             f"[MP_MENU] tick={step}", f"[MP_CAMPAIGN] stage=menu ready=1 {CAMPAIGN.replace('75000', cbills_after)}"]
    return rows


@pytest.mark.parametrize("case, want", [
    ("live", "PASS"),
    ("exit-0", "before both games were back at the menu"),   # the game closed itself at the result (the bug of 219)
    ("money", "changed the loaded campaign"),
    ("tables-late", "tables were not complete when the lobby opened"),   # the host's files would have built them
    ("saved", "changed the save folder"),
])
def test_a_lobby_match_end_needs_two_living_games_at_the_menu(tmp_path, monkeypatch, case, want):
    args = _end_pair(tmp_path, monkeypatch, lobby=True)
    did = []

    def peer_start(install, directory, slot, *a, **k):
        root = Path(directory)
        _write(root, _end_trace(slot))
        _write(root, _lobby_log(slot, cbills_after="80000" if case == "money" and slot else "75000", ready=0 if case == "tables-late" and slot else 1), "stderr.log")
        (root / "lobby.script").write_text("wait 180\n", encoding="utf-8")
        if case == "saved" and slot == 0:
            (root / "saves").mkdir()
            (root / "saves" / "autosave.fit").write_text("campaign")   # written during the match (before: empty)
        return _Game(root, rc=0 if case == "exit-0" and slot else None, did=did)
    monkeypatch.setattr(lp, "peer_start", peer_start)
    result = lp.run_pair(args, tmp_path / "session")
    if want == "PASS":
        assert result["result"] == "PASS", result
        assert result["alive_at_menu"] and result["last_screens"] == ["main_menu", "main_menu"]
        assert sorted(did) == ["killed client", "killed host"]   # the runner closes the two living games
        flow = json.loads((tmp_path / "session" / "menu-flow.json").read_text())
        assert [row["control"] for row in flow if row["slot"] == 0][-1] == "Continue"
    else:
        assert result["result"] == "FAIL" and want in result["error"], result


def test_rows_of_the_first_match_never_click_in_the_second(tmp_path):
    peers = [tmp_path / "host", tmp_path / "client"]
    for slot, peer in enumerate(peers):
        _write(peer, _lobby_log(slot), "stderr.log")
        (peer / "lobby.script").write_text("wait 180\n", encoding="utf-8")
    driver = lp.LobbyDriver(peers, matches=2, match_end=True)
    games = [_Game(peer) for peer in peers]
    for _ in range(40):
        driver.pump()
        for game in games:
            game.poll()
    assert driver.round == 2 and driver.completed == [1, 1] and driver.steps == [0, 0]
    clicks = [peer.joinpath("lobby.script").read_text().count("click") for peer in peers]
    for _ in range(5):
        driver.pump()
    assert [peer.joinpath("lobby.script").read_text().count("click") for peer in peers] == clicks
    with (peers[0] / "stderr.log").open("a", encoding="utf-8") as log:
        log.write("[COOP_UI] Multiplayer 100 100\n")
    driver.pump()
    assert peers[0].joinpath("lobby.script").read_text().count("click") == clicks[0] + 1
