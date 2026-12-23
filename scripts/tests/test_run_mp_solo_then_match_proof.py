"""990: offline contracts and fake-peer tests; never launch an engine or use the GPU."""
from contextlib import ExitStack
import importlib
import json
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
HARNESS = ROOT / "scripts/run_mp_solo_then_match_proof.py"


def test_solo_then_match_harness_is_present():
    # A useful RED on origin/main, not an ImportError at test collection time.
    assert HARNESS.is_file(), "missing same-process real-Escape solo-to-lobby proof harness"


@pytest.fixture
def proof():
    if not HARNESS.is_file():
        pytest.skip("harness absent on base; test_solo_then_match_harness_is_present is the RED")
    return importlib.import_module("run_mp_solo_then_match_proof")


def test_mission_load_clears_both_movie_flags_before_first_step():
    source = (ROOT / "code/mission_init_load.cpp").read_text(encoding="utf-8")
    camera = (ROOT / "mclib/camera.h").read_text(encoding="utf-8")
    assert "Camera::resetMovieModeForMissionLoad();" in source, "mission load still clears only inMovieMode"
    body = camera.split("static void resetMovieModeForMissionLoad", 1)[1].split("}", 1)[0]
    assert "inMovieMode = false;" in body
    assert "forceMovieEnd = false;" in body, "a skipped solo intro still leaks forceMovieEnd into step 1"
    assert source.index("Camera::resetMovieModeForMissionLoad();") > source.index("result = eye->init(missionFile);")
    assert "resetMovieModeForMissionLoad" not in (ROOT / "mclib/camera.cpp").read_text(encoding="utf-8")
    init = (ROOT / "code/mission_init.cpp").read_text(encoding="utf-8")
    assert "initWeatherCamera(f);" in init


def test_abort_reload_menu_stops_after_unload_and_clears_fixture():
    source = (ROOT / "code/missiongui_uicmd_fixture.cpp").read_text(encoding="utf-8")
    assert 'next != "menu"' in source, "abort_reload menu is rejected on base"
    assert 'mc2::gate::get<"MC2_TEST_SPAWN">()' in source.split('c.line.starts_with("abort_reload ")', 1)[1]
    phase = source.split('f.phase == 3 && !mission->isActive()', 1)[1].split("f.phase = 4;", 1)[0]
    assert 'if (f.targets[f.cycle] == "menu")' in phase
    branch = phase.split('if (f.targets[f.cycle] == "menu")', 1)[1]
    for row in ("f.targets.clear();", "f.cycle = 0;", "f.phase = 0;", "return;"):
        assert row in branch
    assert "logistics->getMissionBegin()->beginSplash();" in phase
    assert "[ABORT_RELOAD] cycle=%zu phase=menu next=%s" in branch  # existing frozen tag shape
    assert "elapsed >= f.waitSeconds && scenarioTime >= f.waitSeconds && !eye->inMovieMode" in source


def test_peer_launch_uses_same_gate_real_input_and_no_global_tick_budget(proof, tmp_path, monkeypatch):
    captured = []
    monkeypatch.setenv("MC2_BOOT_QUICKLOAD_AT", "1")
    monkeypatch.setenv("MC2_BOOT_LOAD_SAVE", "ambient.fit")
    monkeypatch.setenv("MC2_BOOT_PAUSED", "1")
    monkeypatch.setenv("MC2_PLAY_MISSION", "1")
    monkeypatch.setenv("MC2_PLAY_MISSION_SKIP_CINEMATICS", "1")
    def spawn(argv, **kw):
        captured.append((argv, kw["env"]))
        return SimpleNamespace(pid=100 + len(captured))
    monkeypatch.setattr(proof.base.nofocus, "spawn", spawn)
    with ExitStack() as stack:
        for slot in (0, 1):
            peer = tmp_path / str(slot)
            peer.mkdir()
            proc = proof.start_peer(tmp_path, peer, slot, 1200, stack)
            launch = json.loads((peer / "launch.json").read_text())
            assert launch["pid"] == proc.pid
            assert launch["argv"] == captured[-1][0]
            # The fresh client keeps the base warm-up before its first lobby click.
            assert (peer / "lobby.script").read_text() == ("wait 180\n" if slot else "") + "mark solo-match-attached\n"
    assert proof.base.nofocus.spawn is spawn
    for argv, env in captured:
        assert not {"--host", "--join", "--headless", "--ticks"}.intersection(argv)
        assert argv[argv.index("--mission") + 1] == "mc2_01"
        assert env["MC2_TEST_SPAWN"] == "1"
        assert env["MC2_CONFIG_STRICT"] == "1"
        assert env["MC2_SMOKE_FIXED_TIMESTEP"] == "1"
        assert env["MC2_INPUT_SCRIPT"].endswith("lobby.script")
        assert env["MC2_UI_COMMAND_FILE"].endswith("commands.txt")
        assert not {"MC2_BOOT_LOAD_SAVE", "MC2_BOOT_QUICKLOAD_AT", "MC2_BOOT_PAUSED",
                    "MC2_PLAY_MISSION", "MC2_PLAY_MISSION_SKIP_CINEMATICS"}.intersection(env)
    assert "MC2_BOOT_TO_SCREEN" not in captured[0][1]
    assert captured[1][1]["MC2_BOOT_TO_SCREEN"] == "mainmenu"


def test_launcher_restores_base_spawn_on_failure(proof, tmp_path, monkeypatch):
    def broken(*args, **kw):
        raise OSError("fake spawn failed")
    monkeypatch.setattr(proof.base.nofocus, "spawn", broken)
    with ExitStack() as stack, pytest.raises(OSError, match="fake spawn failed"):
        proof.start_peer(tmp_path, tmp_path, 0, 1200, stack)
    assert proof.base.nofocus.spawn is broken


def write_pair(tmp_path, rows=1, differing=(), bad_tick=1, desync=False):
    peers = [tmp_path / "host", tmp_path / "client"]
    for slot, peer in enumerate(peers):
        peer.mkdir(exist_ok=True)
        data = ["IDENTITY executable=abc content=def mission=mc2_01 seed=12345", "C 1 00"]
        for tick in range(1, rows + 1):
            values = ["a", "b", "c", "d", "e"]
            if slot and tick == bad_tick:
                for checksum in differing:
                    values[checksum - 1] = "f"
            data.append(f"H {tick} " + " ".join(values))
        if desync:
            other = ["a", "b", "c", "d", "e"]
            changed = list(other)
            for checksum in differing:
                changed[checksum - 1] = "f"
            local, remote = (changed, other) if slot else (other, changed)
            data += [f"[MP_DESYNC] tick={bad_tick} local={' '.join(local)} remote={' '.join(remote)} ",
                     f"STOP MP_DESYNC tick={bad_tick}"]
        (peer / "session.trace").write_text("\n".join(data) + "\n")
    return peers


def test_red_accepts_only_step_one_checksum_three(proof, tmp_path):
    peers = write_pair(tmp_path, differing=(3,), desync=True)
    result = proof.compare_match(peers, 3000, "red")
    assert result["first_divergent_tick"] == 1
    assert result["differing_checksums"] == [3]


@pytest.mark.parametrize("change", ["equal", "wrong-checksum", "extra-checksum", "later", "tail", "missing-report", "forged-report", "forced", "skip", "identity"])
def test_red_rejects_findings_that_refute_the_cause(proof, tmp_path, change):
    different = {"equal": (), "wrong-checksum": (1,), "extra-checksum": (1, 3)}.get(change, (3,))
    peers = write_pair(tmp_path, rows=2 if change in ("later", "tail") else 1,
                       differing=different, bad_tick=2 if change == "later" else 1, desync=True)
    path = peers[0] / "session.trace"
    text = path.read_text()
    if change == "missing-report":
        text = "\n".join(row for row in text.splitlines() if not row.startswith("[MP_DESYNC]")) + "\n"
    elif change == "forged-report":
        text = text.replace("remote=a b f d e", "remote=a b c d e")
    elif change == "forced":
        text += "FORCE_DESYNC tick=1\n"
    elif change == "skip":
        text += "SKIP 1\n"
    elif change == "identity":
        text = text.replace("mission=mc2_01", "mission=mc2_10")
    path.write_text(text)
    with pytest.raises(ValueError):
        proof.compare_match(peers, 3000, "red")


def test_green_counts_only_match_rows_and_compares_overshoot(proof, tmp_path):
    peers = write_pair(tmp_path, rows=3001)
    for peer in peers:
        (peer / "stdout.log").write_text("[SIMID] simframe=999999\n")
    assert proof.compare_match(peers, 3000, "green")["equal_ticks"] == 3001
    path = peers[1] / "session.trace"
    path.write_text(path.read_text().replace("H 3001 a", "H 3001 f"))
    with pytest.raises(ValueError, match="divergent"):
        proof.compare_match(peers, 3000, "green")
    write_pair(tmp_path, rows=2999)
    with pytest.raises(ValueError, match="incomplete"):
        proof.compare_match(peers, 3000, "green")


def test_live_tick_reader_ignores_partial_writes_and_solo_ticks(proof, tmp_path):
    (tmp_path / "stdout.log").write_text("[SIMID] simframe=9000\n")
    assert proof.hash_rows(tmp_path) == []
    (tmp_path / "session.trace").write_text("H 1 a b c d e\nH 2 a b c")
    assert proof.hash_rows(tmp_path) == ["H 1 a b c d e"]


class FakeGame:
    """Consume input/commands only; all process, clock, file and lease I/O is fake/private."""
    def __init__(self, proof, peer, pid):
        self.proof, self.peer, self.pid = proof, peer, pid
        self.returncode = None
        self.frame, self.offset = 2, 0
        self.movie, self.paused = 1, 0
        self.commands = []
        self.input_frame_offset = 1000  # input pumps and render frames are different clocks
        self.scenario, self.reloaded = 0.20, False
        self.second_intro_seconds = None  # None: a stale skip ends the reloaded intro at once

    def log(self, text):
        self.proof.append(self.peer / "stdout.log", text)

    def poll(self):
        if self.returncode is not None:
            return self.returncode
        script = self.proof.read(self.peer / "lobby.script")
        pending = script[self.offset:].splitlines()
        self.offset = len(script)
        for line in pending:
            self.frame += 1
            self.log(f"[INPUT_SCRIPT v1] frame={self.frame} cmd={line}")
            if line == "key Escape":
                self.log(f"[INPUT_SCRIPT v1] frame={self.frame + self.input_frame_offset} cmd=keydown Escape")
                self.movie = 0
            if not line.startswith("uicmd "):
                continue
            command = line[6:]
            self.commands.append(command)
            ack = f"[f={self.frame}] {command} -> ok"
            if command == "mission_status":
                ack += (f"\n  frame={self.frame} scenarioTime={self.scenario:.2f} simSpeed=1.00 fixedTimestep=1 status=0"
                        f" paused={self.paused} movers=3 frozen=0 frozenAt=0 missionFrame=2 movie={self.movie}")
                if self.reloaded:
                    self.scenario += 4.0
                    if self.scenario >= (self.second_intro_seconds or 0):
                        self.movie = 0
            elif command == "abort_reload mc2_01":
                self.log("[ABORT_RELOAD] cycle=1 phase=menu next=mc2_01")
                self.reloaded, self.scenario = True, 0.20
                self.movie = 1 if self.second_intro_seconds else 0
            elif command == "toggle_pause":
                self.paused = 1 - self.paused
            elif command == "press pause.SAVE":
                (self.peer / "saves/testgame.ims").write_bytes(b"fake save")
            elif command == "press pause.LOAD":
                assert (self.peer / "saves/testgame.ims").read_bytes()
                self.log("[SAVELOAD] op=load_slotMission file=private/testgame.ims mission=mc2_01")
            elif command == "abort_reload menu":
                self.log(self.proof.MENU)
            self.proof.append(self.peer / "commands.txt.ack", ack)
        return None

    def kill(self):
        self.returncode = -1

    def wait(self):
        assert self.returncode is not None
        return self.returncode


def fake_solo(proof, tmp_path, monkeypatch):
    (tmp_path / "saves").mkdir()
    clock = [0.0]
    monkeypatch.setattr(proof.time, "monotonic", lambda: clock[0])
    monkeypatch.setattr(proof.time, "sleep", lambda seconds: clock.__setitem__(0, clock[0] + seconds))
    proc = FakeGame(proof, tmp_path, 123)
    return proof.SoloDriver(tmp_path, proc, 10), proc


@pytest.mark.parametrize("loaded", [False, True, "planted"])
def test_same_process_real_escape_save_and_menu_sequence(proof, tmp_path, monkeypatch, loaded):
    driver, proc = fake_solo(proof, tmp_path, monkeypatch)
    driver.skip_intro()
    source = tmp_path / "old.ims"
    source.write_bytes(b"existing saved mission")
    if loaded:
        driver.load_save(source if loaded == "planted" else None)
    driver.return_to_menu()
    script = (tmp_path / "lobby.script").read_text()
    assert script.count("key Escape") == 1
    assert "skip_movie" not in script and "forceMovie" not in script
    assert [e["event"] for e in driver.events][:2] == ["intro_observed", "intro_skipped"]
    assert driver.events[-1]["event"] == "menu_returned"
    assert {e["pid"] for e in driver.events} == {123}
    assert proc.commands[-1] == "abort_reload menu"
    if loaded:
        assert proc.commands.index("press pause.LOAD") < proc.commands.index("abort_reload menu")
        assert any(e["event"] == "save_loaded" for e in driver.events)
        assert proc.paused == 0
        assert ("press pause.SAVE" in proc.commands) == (loaded != "planted")
        assert source.read_bytes() == b"existing saved mission"


def test_solo_refuses_naturally_finished_intro_and_dead_process(proof, tmp_path, monkeypatch):
    driver, proc = fake_solo(proof, tmp_path, monkeypatch)
    proc.movie = 0
    with pytest.raises(ValueError, match="timed out"):
        driver.skip_intro()
    assert "key Escape" not in (tmp_path / "lobby.script").read_text()
    proc.returncode = 9
    with pytest.raises(ValueError, match="exited"):
        driver.command("mission_status")


@pytest.mark.parametrize("receipt", ["missing", "wrong-mission"])
def test_loaded_save_requires_fresh_receipt_for_mc2_01(proof, tmp_path, monkeypatch, receipt):
    driver, proc = fake_solo(proof, tmp_path, monkeypatch)
    driver.skip_intro()
    proc.log("[SAVELOAD] op=load_slotMission file=old/testgame.ims mission=mc2_01")
    real_log = proc.log
    def log(text):
        if "[SAVELOAD]" in text:
            if receipt == "missing":
                return
            text = text.replace("mission=mc2_01", "mission=mc2_10")
        real_log(text)
    monkeypatch.setattr(proc, "log", log)
    with pytest.raises(ValueError, match="successful mc2_01 save load"):
        driver.load_save(None)
    assert not any(e["event"] == "save_loaded" for e in driver.events)


def test_escape_marker_without_real_key_is_not_a_skip(proof, tmp_path, monkeypatch):
    driver, proc = fake_solo(proof, tmp_path, monkeypatch)
    real_log = proc.log
    monkeypatch.setattr(proc, "log", lambda text: None if "cmd=keydown Escape" in text else real_log(text))
    with pytest.raises(ValueError, match="keydown was not executed"):
        driver.skip_intro()


def test_command_refusal_is_not_an_ack_success(proof, tmp_path, monkeypatch):
    driver, proc = fake_solo(proof, tmp_path, monkeypatch)
    def refused():
        proof.append(tmp_path / "commands.txt.ack", "[f=1] abort_reload menu -> blocked")
        return None
    monkeypatch.setattr(proc, "poll", refused)
    with pytest.raises(ValueError, match="command refused"):
        driver.command("abort_reload menu")


@pytest.mark.parametrize("extra", [["--ticks", "2999"], ["--timeout", "60"],
                                   ["--cell", "new", "--cell", "new"], ["--solo-save", "missing.ims"]])
def test_cli_rejects_false_pass_budgets_and_missing_saves(proof, tmp_path, extra):
    with pytest.raises(SystemExit):
        proof.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "proof"), *extra])


def test_both_required_cells_are_default(proof, tmp_path):
    args = proof.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "proof")])
    assert args.cell == ["new", "loaded-save"]
    assert args.client_install == args.install
    assert args.ticks == 3000


@pytest.mark.parametrize("expect,first", [("red", "FAIL"), ("green", "FAIL"), ("green", "PASS")])
def test_main_stops_after_failed_cell_and_keeps_evidence(proof, tmp_path, monkeypatch, capsys, expect, first):
    started = []
    evidence = dict(result=first, first_ten_steps={"host": ["H 1 a b c d e"]})
    def run(args, name):
        started.append(name)
        return evidence if name == "new" else dict(result="PASS")
    monkeypatch.setattr(proof, "run_cell", run)
    out = tmp_path / "proof"
    rc = proof.main(["--install", str(tmp_path), "--out", str(out), "--expect", expect])
    assert started == (["new"] if first == "FAIL" else ["new", "loaded-save"])
    result = json.loads((out / "result.json").read_text())
    assert result == json.loads(capsys.readouterr().out)
    assert result["result"] == first
    assert result["runs"]["new"] == evidence
    assert rc == (1 if first == "FAIL" else 0)


@pytest.mark.parametrize("expect", ["green", "red", "refuted", "solo-failure", "receipt-failure"])
def test_pair_lifecycle_keeps_host_and_retains_failure_traces(proof, tmp_path, monkeypatch, expect):
    args = proof.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "proof"),
                            "--expect", "red" if expect in ("red", "refuted") else "green"])
    clock, processes, leases, started, closed = [0.0], [], [], [], []
    monkeypatch.setattr(proof.time, "monotonic", lambda: clock[0])
    monkeypatch.setattr(proof.time, "sleep", lambda s: clock.__setitem__(0, clock[0] + 5))
    monkeypatch.setattr(proof.base.host_lease, "acquire", lambda *a, **kw: leases.append("gpu"))
    monkeypatch.setattr(proof.base.host_lease, "release", lambda: leases.remove("gpu"))
    monkeypatch.setattr(proof.base.deploy_lease, "acquire_lease", lambda *a, **kw: leases.append("install"))
    monkeypatch.setattr(proof.base.deploy_lease, "release_lease", lambda *a: leases.remove("install"))

    def start(install, peer, slot, timeout, logs):
        (peer / "saves").mkdir()
        proc = FakeGame(proof, peer, 400 + slot)
        if slot:
            hostlog = proof.logs_text(peer.parent / "host")
            assert proof.MENU in hostlog and "cmd=keydown Escape" in hostlog
        if expect == "solo-failure":
            proc.movie = 0
        started.append(slot)
        processes.append(proc)
        return proc
    monkeypatch.setattr(proof, "start_peer", start)

    class Lobby:
        def __init__(self, peers):
            self.peers, self.steps, self.actions = peers, [0, 0], []

        def pump(self):
            assert len(processes) == 2
            if self.steps == [4, 3]:
                return
            self.steps = [4, 3]
            self.actions = [dict(slot=0, control="Start")]
            write_pair(self.peers[0].parent, rows=1 if expect == "red" else 10 if expect == "refuted" else 3000,
                       differing=(3,) if expect == "red" else (), desync=expect == "red")
            if expect == "red":
                for proc in processes:
                    proc.log("[SHUTDOWN] audio end")
                    proc.returncode = 3
    monkeypatch.setattr(proof.base, "LobbyDriver", Lobby)

    def close(pid):
        closed.append(pid)
        proc = next(p for p in processes if p.pid == pid)
        proc.log("[SHUTDOWN] audio end")
        proc.returncode = 0
        return True
    monkeypatch.setattr(proof.playpath_checks, "close_window", close)
    if expect == "receipt-failure":
        write_text = Path.write_text
        def fail_receipt(path, *a, **kw):
            if path.name == "exit.json":
                raise OSError("cannot write exit receipt")
            return write_text(path, *a, **kw)
        monkeypatch.setattr(Path, "write_text", fail_receipt)
    result = proof.run_cell(args, "new")
    assert not leases
    assert started == ([0] if expect == "solo-failure" else [0, 1])
    assert all(proc.returncode is not None for proc in processes)
    assert result["result"] == ("PASS" if expect in ("red", "green") else "FAIL")
    assert json.loads((args.out / "new/result.json").read_text()) == result
    assert closed == ([400, 401] if expect in ("green", "receipt-failure") else [])
    if expect == "refuted":
        assert len(result["first_ten_steps"]["host"]) == 10
        assert "refuted" in result["error"]
    assert all(e["cleanup_kill"] == (expect in ("refuted", "solo-failure")) for e in result["peer_exits"])


@pytest.mark.parametrize("expect,seconds,result", [("green", 40, "PASS"), ("red", None, "PASS"),
                                                   ("green", None, "FAIL"), ("red", 40, "FAIL")])
def test_second_intro_cell_times_the_unkeyed_reload(proof, tmp_path, monkeypatch, expect, seconds, result):
    args = proof.arguments(["--install", str(tmp_path), "--out", str(tmp_path / "proof"),
                            "--expect", expect, "--cell", "second-intro"])
    args.out.mkdir()
    clock, leases, games = [0.0], [], []
    monkeypatch.setattr(proof.time, "monotonic", lambda: clock[0])
    monkeypatch.setattr(proof.time, "sleep", lambda s: clock.__setitem__(0, clock[0] + s))
    monkeypatch.setattr(proof.base.host_lease, "acquire", lambda *a, **kw: leases.append("gpu"))
    monkeypatch.setattr(proof.base.host_lease, "release", lambda: leases.remove("gpu"))
    monkeypatch.setattr(proof.base.deploy_lease, "acquire_lease", lambda *a, **kw: leases.append("install"))
    monkeypatch.setattr(proof.base.deploy_lease, "release_lease", lambda *a: leases.remove("install"))

    def start(install, peer, slot, timeout, logs):
        assert slot == 0 and not games  # one solo process, never a client
        (peer / "saves").mkdir()
        games.append(FakeGame(proof, peer, 700))
        games[0].second_intro_seconds = seconds
        return games[0]
    monkeypatch.setattr(proof, "start_peer", start)
    row = proof.run_intro_cell(args)
    assert row["result"] == result, row
    assert not leases and games[0].returncode is not None
    commands = games[0].commands
    assert commands.count("abort_reload mc2_01") == 1
    assert (args.out / "second-intro/host/lobby.script").read_text().count("key Escape") == 1
    assert row["first_movie"] == (1 if seconds else 0)
    assert (row["intro_scenario_seconds"] > 10) == bool(seconds)
