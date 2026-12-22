"""Offline Linux-pair contract and lifecycle proofs; no game executable needed."""
import argparse
import json
import os
import re
import socket
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_mp_pair_linux as pair

POPEN_CLASS = subprocess.Popen


@pytest.fixture(autouse=True)
def synthetic_stock_manifest(request, monkeypatch):
    """The synthetic .fit counts as the stock file of every mission, except in tests marked real_manifest."""
    if request.node.get_closest_marker("real_manifest") is None:
        import hashlib
        monkeypatch.setattr(pair, "stock_fit_md5", lambda mission: hashlib.md5(SYNTH_FIT.replace("\n", os.linesep).encode("utf-8")).hexdigest())


def options(tmp_path, **changes):
    # Reserve an OS-selected adjacent pair while checking both endpoints. Never
    # borrow the fixed game relay ports, including during concurrent pytest runs.
    while True:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as host, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as relay:
            host.bind(("127.0.0.1", 0))
            port = host.getsockname()[1]
            if port >= 65535 or port in (23459, 23460, 23461):
                continue
            try:
                relay.bind(("127.0.0.1", port + 1))
            except OSError:
                continue
            break
    values = dict(install=tmp_path, out=tmp_path / "proof", ticks=64, port=port, timeout=25, combat=False,
                  loss=0, latency=0, jitter=0, stall_ms=0, stall_tick=30, kill_peer=None, kill_tick=30,
                  lobby=False, render="none")
    values.update(changes)
    return argparse.Namespace(**values)


def trace(peer, ticks=64):
    peer.mkdir(parents=True, exist_ok=True)
    (peer / "session.trace").write_text("IDENTITY executable=abc content=def\nNETWORK rtt_ms=0\nC 1 00\n" +
                                      "".join(f"H {t} a b c d {t:x}\n" for t in range(1, ticks + 1)), encoding="utf-8")


@pytest.mark.parametrize("slot", [0, 1], ids=["host", "join"])
@pytest.mark.parametrize("combat", [False, True], ids=["movement", "combat"])
def test_argv_environment_and_fixture_per_role(tmp_path, monkeypatch, slot, combat):
    monkeypatch.setenv("MC2_COMMAND_REPLAY_PLAY", "ambient")
    monkeypatch.setenv("MC2_COMMAND_REPLAY_RECORD", "ambient")
    args = options(tmp_path, combat=combat)
    peer = tmp_path / str(slot)
    argv, env = pair.peer_command(args, peer, slot)
    assert argv == [str(pair.peer_exe(tmp_path)), "--mission", "mc2_01", "--profile", "tier1",
                    "--duration", "25", "--ticks", "64", "--host" if slot == 0 else "--join",
                    f"127.0.0.1:{args.port + slot}", "--mp-user-dir", str(peer), "--headless"]
    assert all(env[key] == value for key, value in dict(MC2_SMOKE_FIXED_TIMESTEP="1",
               MC2_SIM_IDENTITY_TRACE="1", MC2_FORCE_ALL_VISIBLE="0", MC2_DETERMINISTIC_RNG="1", MC2_RNG_SEED="12345").items())
    assert env["MC2_DIAGNOSTIC_TRACE_FILE"] == str(peer / "diagnostic.jsonl")
    assert env["MC2_SAVE_DIR"] == str(peer / "saves")
    assert env["MC2_CAMERA_PARK"] == ("3000,1900,0,60,1700@30" if combat else
                "2450,-2100,0,60,1200@30" if slot == 0 else "2450,-2100,90,50,1200@30")
    assert not any(key in env for key in ("MC2_COMMAND_REPLAY_PLAY", "MC2_COMMAND_REPLAY_RECORD"))


@pytest.mark.parametrize("slot", [0, 1])
def test_lobby_argv_environment(tmp_path, slot):
    argv, env = pair.peer_command(options(tmp_path, lobby=True, render="both"), tmp_path, slot)
    assert not any(flag in argv for flag in ("--host", "--join", "--headless"))
    assert argv[-2:] == ["--mp-user-dir", str(tmp_path)]
    assert {key: env[key] for key in ("MC2_BOOT_TO_SCREEN", "MC2_MENU_CANARY_SKIP_INTRO",
            "MC2_DIAG_TAGS", "MC2_WIDTH", "MC2_HEIGHT", "MC2_INPUT_SCRIPT")} == dict(
            MC2_BOOT_TO_SCREEN="mainmenu", MC2_MENU_CANARY_SKIP_INTRO="1", MC2_DIAG_TAGS="COOP_UI",
            MC2_WIDTH="640", MC2_HEIGHT="360", MC2_INPUT_SCRIPT=str(tmp_path / "lobby.script"))
    assert (tmp_path / "lobby.script").read_text() == "wait 180\n"


@pytest.mark.parametrize("case", ["equal", "divergent", "desync", "refusal", "content-refusal", "missing-network", "short", "commands", "exit", "truncated-command", "truncated-combat", "gapped-tick", "unequal-row"])
def test_verdict_synthetic_traces(tmp_path, case):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        trace(peer)
    path = peers[1] / "session.trace"
    content = path.read_text()
    codes = [0, 0]
    if case == "divergent":
        content = content.replace("H 17 a b", "H 17 z b")
    elif case == "desync":
        (peers[0] / "stderr.log").write_text("[MP_DESYNC] tick=17 local=1 remote=2\n")
    elif case == "refusal":
        (peers[0] / "stderr.log").write_text("executable SHA-256 mismatch local=abc remote=xyz\n")
    elif case == "content-refusal":
        (peers[0] / "stderr.log").write_text("content SHA-256 mismatch local=def remote=xyz\n")
    elif case == "missing-network":
        content = content.replace("NETWORK rtt_ms=0\n", "")
    elif case == "short":
        content = content.replace("H 64 a b c d 40\n", "")
    elif case == "commands":
        content = content.replace("C 1 00", "C 1 ff")
    elif case == "exit":
        codes[1] = 1
    elif case == "truncated-command":
        content = content.replace("C 1 00", "C")
    elif case == "truncated-combat":
        content += "B 3 0\n"
    elif case == "gapped-tick":
        content = content.replace("H 17 a b c d 11\n", "")
    elif case == "unequal-row":
        content = content.replace("H 17 a b c d 11", "H 17 a b c d")
    path.write_text(content)
    verdict = pair.evaluate(peers, 64, codes, **({"combat": True} if case == "truncated-combat" else {}))
    assert verdict["result"] == ("PASS" if case == "equal" else "FAIL")
    if case == "divergent":
        assert verdict["first_divergent_tick"] == 17
        assert verdict["first_divergent_field"] == "H[2]"
        assert verdict["equal_ticks"] == 16


@pytest.mark.parametrize("case", ["clean", "missing-terminal", "terminal-not-last", "outcome-mismatch",
                                  "extra-h-after-terminal", "unequal-lengths", "two-terminals"])
def test_strict_terminal_rows(tmp_path, case):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        trace(peer)
        with (peer / "session.trace").open("a", encoding="utf-8") as f:
            f.write("T 64 win\n")
    path = peers[1] / "session.trace"
    content = path.read_text()
    if case == "missing-terminal":
        content = content.replace("T 64 win\n", "")
    elif case == "terminal-not-last":
        content = content.replace("T 64 win", "T 63 win")
    elif case == "outcome-mismatch":
        content = content.replace("T 64 win", "T 64 loss")
    elif case == "extra-h-after-terminal":
        content += "H 65 a b c d 41\n"
    elif case == "unequal-lengths":
        content = content.replace("H 64 a b c d 40\n", "").replace("T 64 win", "T 63 win")
    elif case == "two-terminals":
        content += "T 64 win\n"
    path.write_text(content)
    assert pair.evaluate(peers, 64, [0, 0], strict=True)["result"] == ("PASS" if case == "clean" else "FAIL")
    assert pair.evaluate(peers, 64, [0, 0])["result"] == ("FAIL" if case in ("unequal-lengths",) else "PASS")


@pytest.mark.parametrize("case", ["gapped-tick", "unequal-row"])
def test_evaluate_irregular_hash_rows(tmp_path, monkeypatch, case):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        trace(peer)
    original = pair.read_trace

    def irregular(path):
        rows, orders = original(path)
        if path.parent == peers[1]:
            if case == "gapped-tick":
                del rows[17]
            else:
                rows[17] = rows[17][:-1]
        return rows, orders

    monkeypatch.setattr(pair, "read_trace", irregular)
    verdict = pair.evaluate(peers, 64, [0, 0])
    assert verdict["result"] == "FAIL"
    assert verdict["first_divergent_tick"] == 17
    if case == "unequal-row":
        assert verdict["divergent_values"] == ["11", "<missing>"]


@pytest.fixture
def fake_peer(tmp_path, monkeypatch):
    monkeypatch.setattr(pair.sys, "platform", "linux")

    class FixtureRelay(socket.socket):
        def bind(self, address):
            # Lifecycle peers never send packets. Let the OS reserve the port
            # at bind time so another worker cannot take a probed free port.
            host, port = address
            return super().bind((host, port if os.environ.get("PAIR_FAKE_RELAY") else 0))

    monkeypatch.setattr(pair, "socket", SimpleNamespace(
        socket=FixtureRelay, AF_INET=socket.AF_INET, SOCK_DGRAM=socket.SOCK_DGRAM,
    ))
    stub = tmp_path / "fake_peer.py"
    stub.write_text('''import argparse, os, pathlib, time
p = argparse.ArgumentParser()
p.add_argument('--mp-user-dir')
p.add_argument('--ticks', type=int)
a, unknown = p.parse_known_args()
root = pathlib.Path(a.mp_user_dir)
print('launcher stdout', flush=True)
import sys
print('launcher stderr', file=sys.stderr, flush=True)
if os.environ.get('PAIR_FAKE_RELAY'):
    import socket
    host = '--host' in unknown
    address = unknown[unknown.index('--host' if host else '--join') + 1]
    endpoint = ('127.0.0.1', int(address.rsplit(':', 1)[1]))
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as relay:
        relay.settimeout(2)
        if host:
            relay.bind(endpoint)
            packet, client = relay.recvfrom(100)
            relay.sendto(packet, client)
        else:
            time.sleep(0.1)
            relay.sendto(b'fault proof', endpoint)
            assert relay.recvfrom(100)[0] == b'fault proof'
assert (root / 'orders.txt').is_file()
assert os.environ['MC2_SAVE_DIR'] == str(root / 'saves')
assert os.environ['MC2_DIAGNOSTIC_TRACE_FILE'] == str(root / 'diagnostic.jsonl')
(root / 'stdout.log').write_text('fake stdout')
(root / 'stderr.log').write_text('fake stderr')
if os.environ.get('MC2_INPUT_SCRIPT') and not os.environ.get('PAIR_FAKE_INCOMPLETE'):
    names = ['Multiplayer', 'Host' if root.name == 'host' else 'Join', 'Ready']
    if root.name == 'host':
        names.append('Start')
    for step, name in enumerate(names):
        with (root / 'stderr.log').open('a') as log:
            log.write('\\n[COOP_UI] ' + name + ' 100 100\\n')
            if name == 'Host':
                log.write('[COOP_UI] Listening 127.0.0.1:23460\\n')
        while pathlib.Path(os.environ['MC2_INPUT_SCRIPT']).read_text().count('click ') <= step:
            time.sleep(0.01)
(root / 'diagnostic.jsonl').write_text('{}\\n')
(root / 'session.trace').write_text('IDENTITY executable=abc content=def\\nNETWORK rtt_ms=0\\nC 1 00\\n' + ''.join(f'H {t} a b c d {t:x}\\n' for t in range(1, a.ticks + 1 - int(os.environ.get('PAIR_FAKE_SHORT') == root.name))))
if os.environ.get('PAIR_FAKE_DIE') == root.name:
    raise SystemExit(2)
if os.environ.get('PAIR_FAKE_HANG') in ('1', root.name):
    time.sleep(60)
''', encoding="utf-8")
    real_spawn = subprocess.Popen
    children = []

    def spawn(argv, **kwargs):
        proc = real_spawn([sys.executable, str(stub), *argv[1:]], **kwargs)
        children.append(proc)
        return proc

    monkeypatch.setattr(pair.subprocess, "Popen", spawn)
    return children


@pytest.mark.parametrize("combat", [False, True], ids=["movement", "combat"])
def test_fake_pair_fixture_creation_and_directory_isolation(tmp_path, fake_peer, combat):
    args = options(tmp_path, combat=combat)
    verdict = pair.run_pair(args)
    # The stub has no battle events.
    assert verdict["result"] == ("FAIL" if combat else "PASS")
    assert verdict["peer_exit_codes"] == [0, 0]
    for slot, name in enumerate(("host", "client")):
        root = args.out / "session" / name
        assert (root / "orders.txt").read_text().splitlines() == pair.fixture_orders(slot, 64, 0, combat)
        assert all((root / filename).exists() for filename in
                   ("stdout.log", "stderr.log", "diagnostic.jsonl", "session.trace", "launcher.log", "saves"))
    assert len(fake_peer) == 2 and all(proc.poll() == 0 for proc in fake_peer)
    assert json.loads((args.out / "verdict.json").read_text())["ticks_reached"] == [64, 64]


@pytest.mark.parametrize("failure", ["timeout", "peer-dies", "short-peer", "client-dies", "short-client", "interrupt", "second-spawn"])
@pytest.mark.parametrize("lobby", [False, True])
def test_owned_children_reaped_on_every_exit(tmp_path, monkeypatch, fake_peer, failure, lobby):
    monkeypatch.setenv("PAIR_FAKE_HANG", "1")
    args = options(tmp_path, timeout=0.4, lobby=lobby, render="both" if lobby else "none")
    if failure in ("peer-dies", "short-peer"):
        monkeypatch.setenv("PAIR_FAKE_HANG", "client")
        monkeypatch.setenv("PAIR_FAKE_DIE" if failure == "peer-dies" else "PAIR_FAKE_SHORT", "host")
    elif failure in ("client-dies", "short-client"):
        args.timeout = 25
        monkeypatch.setenv("PAIR_FAKE_HANG", "host")
        monkeypatch.setenv("PAIR_FAKE_DIE" if failure == "client-dies" else "PAIR_FAKE_SHORT", "client")
    elif failure in ("interrupt", "second-spawn"):
        spawn = pair.subprocess.Popen

        def failing_spawn(argv, **kwargs):
            if fake_peer:
                if failure == "interrupt":
                    raise KeyboardInterrupt()
                raise OSError("synthetic second spawn failure")
            return spawn(argv, **kwargs)

        monkeypatch.setattr(pair.subprocess, "Popen", failing_spawn)
    verdict = pair.run_pair(args)
    assert verdict["result"] == "FAIL"
    assert set(verdict["peer_stdio"]) == {"host", "client"}
    if failure in ("client-dies", "short-client"):
        assert verdict["wall_seconds"] < args.timeout
        stdio = verdict["peer_stdio"]["client"]
        assert stdio["stdout"] == "fake stdoutlauncher stdout\n"
        assert stdio["stderr"].startswith("fake stderr")
        assert stdio["stderr"].endswith("launcher stderr\n")
        assert ("[COOP_UI] Ready" in stdio["stderr"]) == lobby
    assert fake_peer and all(proc.poll() is not None for proc in fake_peer)
    assert (args.out / "verdict.json").exists()
    if failure == "timeout":
        assert len(fake_peer) == 2
        assert all(proc.returncode != 0 for proc in fake_peer)
    if failure in ("peer-dies", "short-peer"):
        assert fake_peer[1].returncode != 0


@pytest.mark.parametrize("incomplete", [False, True])
def test_fake_lobby_flow_receipt(tmp_path, monkeypatch, fake_peer, incomplete):
    if incomplete:
        monkeypatch.setenv("PAIR_FAKE_INCOMPLETE", "1")
    args = options(tmp_path, lobby=True, render="both")
    result = pair.run_pair(args)
    flow = json.loads((args.out / "menu-flow.json").read_text())
    assert result["result"] == ("FAIL" if incomplete else "PASS")
    assert (flow["steps"] == [4, 3]) is not incomplete
    if not incomplete:
        for slot, names in ((0, ["Multiplayer", "Host", "Ready", "Start"]),
                            (1, ["Multiplayer", "Join", "Ready"])):
            assert [a["control"] for a in flow["actions"] if a["slot"] == slot] == names
    assert len(fake_peer) == 2 and all(p.poll() is not None for p in fake_peer)


@pytest.mark.parametrize("platform", ["win32", "darwin"])
def test_platform_guard_before_output_creation(tmp_path, monkeypatch, platform):
    # Windows runs headless peers only; the rendered lobby pair and other hosts are refused before any output exists.
    monkeypatch.setattr(pair.sys, "platform", platform)
    args = options(tmp_path)
    args.lobby = True
    with pytest.raises(RuntimeError, match="Linux only"):
        pair.run_pair(args)
    assert not (tmp_path / "proof").exists()


def test_peer_exe_per_platform(tmp_path, monkeypatch):
    monkeypatch.setattr(pair.sys, "platform", "win32")
    assert pair.peer_exe(tmp_path) == tmp_path / "mc2.exe"
    monkeypatch.setattr(pair.sys, "platform", "linux")
    assert pair.peer_exe(tmp_path) == tmp_path / "mc2"


def test_windows_stale_scan_and_peak_use_psutil(monkeypatch):
    psutil = pytest.importorskip("psutil")
    monkeypatch.setattr(pair.sys, "platform", "win32")

    class Proc:
        def __init__(self, pid, name):
            self.pid, self.info = pid, {"name": name}

    monkeypatch.setattr(psutil, "process_iter", lambda attrs: [Proc(7, "MC2.exe"), Proc(8, "python.exe"), Proc(9, None)])
    assert pair.stale_mc2_processes() == [7]

    class Info:
        peak_wset = 4096 * 1024

    class Live:
        def __init__(self, pid):
            if pid == 1:
                raise psutil.NoSuchProcess(pid)

        def memory_info(self):
            return Info()

    monkeypatch.setattr(psutil, "Process", Live)
    assert pair.peak_rss(2) == 4096
    assert pair.peak_rss(1) == 0


def test_module_description():
    assert pair.__doc__ == "Lockstep pair runner: Linux headless or rendered lobby peers (slot.sh N --game), or Windows headless peers on the PC."


def test_stop_reaps_all_owned_processes_after_second_interrupt():
    class Owned:
        returncode = None
        waited = False
        def poll(self):
            return self.returncode
        def terminate(self):
            pass
        def kill(self):
            self.returncode = -9
        def wait(self, timeout=None):
            if timeout is not None:
                raise KeyboardInterrupt()
            self.waited = True
    children = [Owned(), Owned()]
    with pytest.raises(KeyboardInterrupt):
        pair.stop(children)
    assert all(p.returncode == -9 and p.waited for p in children)


@pytest.mark.parametrize("fault", ["--loss=100", "--loss=-1", "--latency=-1", "--latency=inf",
    "--loss=nan", "--jitter=1", "--stall-ms=-1", "--stall-ms=1 --stall-tick=0",
    "--stall-ms=1 --stall-tick=64", "--kill-peer=client --kill-tick=0",
    "--kill-peer=host --kill-tick=64", "--port=65535"])
def test_shared_fault_bounds(tmp_path, fault):
    with pytest.raises(SystemExit):
        pair.main(["--install", str(tmp_path), "--out", str(tmp_path / "out"), "--ticks", "64", *fault.split()])


def test_shared_validation_and_fault_forwarding(tmp_path, monkeypatch):
    import run_mp_loopback_proof as windows
    assert pair.arguments is windows.arguments and pair.ClientShim is windows.ClientShim
    captured = []
    monkeypatch.setattr(pair, "run_pair", lambda args: captured.append(args) or {"result": "PASS"})
    assert pair.main(["--install", str(tmp_path), "--out", str(tmp_path / "out"), "--ticks", "3000",
        "--loss", "2", "--latency", "60", "--jitter", "20", "--stall-ms", "2000",
        "--stall-tick", "1500", "--kill-peer", "host", "--kill-tick", "1500"]) == 0
    args = captured[0]
    assert (args.loss, args.latency, args.jitter, args.stall_ms, args.stall_tick,
            args.kill_peer, args.kill_tick) == (2, 60, 20, 2000, 1500, "host", 1500)


@pytest.mark.skipif(os.name == "nt", reason="Linux UDP relay integration runs on the box")
def test_client_relay_forwards_both_directions(tmp_path, monkeypatch, fake_peer):
    monkeypatch.setenv("PAIR_FAKE_RELAY", "1")
    verdict = pair.run_pair(options(tmp_path, latency=10, jitter=2))
    assert verdict["result"] == "PASS", verdict
    assert verdict["faults"]["forwarded"] == 2
    assert 8 <= verdict["faults"]["delay_min_ms"] <= verdict["faults"]["delay_max_ms"] <= 12


@pytest.mark.skipif(os.name == "nt", reason="Linux UDP relay integration runs on the box")
def test_concurrent_fake_pairs_do_not_collide(tmp_path, monkeypatch, fake_peer):
    monkeypatch.setenv("PAIR_FAKE_RELAY", "1")
    runs = []
    for name in ("first", "second"):
        root = tmp_path / name
        root.mkdir()
        runs.append(options(root, latency=10))
    assert {runs[0].port, runs[0].port + 1}.isdisjoint({runs[1].port, runs[1].port + 1})
    with ThreadPoolExecutor(max_workers=2) as workers:
        verdicts = list(workers.map(pair.run_pair, runs))
    assert all(v["result"] == "PASS" and v["faults"]["forwarded"] == 2 for v in verdicts), verdicts
    assert len(fake_peer) == 4 and all(p.poll() == 0 for p in fake_peer)


@pytest.mark.parametrize("victim", ["host", "client"])
def test_kill_waits_for_survivor_independent_shutdown(tmp_path, monkeypatch, fake_peer, victim):
    monkeypatch.setenv("PAIR_FAKE_HANG", "1")
    real_poll = POPEN_CLASS.poll
    detected = []
    injected = []
    real_kill = POPEN_CLASS.kill

    def kill(proc):
        injected.append(proc.pid)
        return real_kill(proc)

    def poll(proc):
        rc = real_poll(proc)
        if len(fake_peer) == 2 and injected and proc.pid != injected[0] and rc is None:
            detected.append(proc.pid)
            # Simulate an engine observing the peer loss after several relay cycles.
            if len(detected) == 5:
                real_kill(proc)
                proc.wait()
                proc.returncode = 3
                peer = tmp_path / "proof" / "session" / ("client" if victim == "host" else "host")
                with (peer / "session.trace").open("a") as log:
                    log.write("STOP MP peer disconnected\n")
                rc = 3
        return rc

    monkeypatch.setattr(POPEN_CLASS, "kill", kill)
    monkeypatch.setattr(POPEN_CLASS, "poll", poll)
    verdict = pair.run_pair(options(tmp_path, kill_peer=victim))
    assert verdict["result"] == "PASS", verdict
    assert len(injected) == 1 and len(detected) >= 5
    assert verdict["cleanup_kill"] == [False, False]
    assert verdict["events"][0]["event"] == "kill"
    assert verdict["peer_loss_shutdown_seconds"] < 20


@pytest.mark.parametrize("loss,latency,passed", [(0, 0, False), (2, 60, True), (10, 0, True), (0, 60, True)])
def test_combat_policy_and_identical_rows(tmp_path, loss, latency, passed):
    peers = [tmp_path / name for name in ("host", "client")]
    for peer in peers:
        trace(peer)
        with (peer / "session.trace").open("a") as log:
            log.write("B 3 0 fire 1 4 0\nB 4 1 damage 2 4 7\nB 65 0 damage 1 4 9\n")
    verdict = pair.evaluate(peers, 64, [0, 0], combat=True, loss=loss, latency=latency)
    assert (verdict["result"] == "PASS") == passed
    assert verdict["combat_evidence"]["both_groups"] is False
    assert verdict["combat_evidence"]["per_peer"][0]["0:damage"] == 0
    with (peers[1] / "session.trace").open("a") as log:
        log.write("B 5 1 fire 2 4 0\n")
    assert "ValueError: combat rows differ" in pair.evaluate(
        peers, 64, [0, 0], combat=True, loss=loss, latency=latency)["errors"]


@pytest.mark.parametrize("row", ["F1-rerun", "F3"])
@pytest.mark.parametrize("runner_error", [None, "runner failed"])
def test_compare_only_archived_configurations(tmp_path, monkeypatch, row, runner_error):
    f1 = row == "F1-rerun"
    ticks = 18000 if f1 else 3000
    args = options(tmp_path, ticks=ticks)
    peers = [args.out / "session" / name for name in ("host", "client")]
    for peer in peers:
        trace(peer, ticks)
        with (peer / "session.trace").open("a") as log:
            log.write("B 3 0 fire 1 4 0\nB 4 1 fire 2 4 0\nB 5 1 damage 2 4 7\n")
            if not f1:
                log.write("B 6 0 damage 1 4 7\n")
    original = dict(peer_exit_codes=[0, 0], ticks_reached=[ticks, ticks], requested_ticks=ticks,
                    combat=True, cleanup_kill=[False, False], exit_wall_seconds=[None, 65],
                    events=[] if f1 else [dict(event="stall", ticks=[1500, 1500], wall=53, ms=2000),
                                         dict(event="resume", ticks=[1501, 1500], wall=55)],
                    faults=dict(dropped=2900 if f1 else 0), errors=[
                        "ValueError: combat requires firing and damage from both owned groups: counts"] if f1 else [])
    path = args.out / "verdict.json"
    original.update(result="FAIL", classification="stale", peer_stdio={"host": "stale"}, runner_error=runner_error)
    before = json.dumps(original)
    path.write_text(before)
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("compare-only launched peers"))
    argv = ["--install", str(tmp_path), "--out", str(args.out), "--compare-only", "--combat", "--ticks", str(ticks)]
    argv += ["--loss", "2", "--latency", "60", "--jitter", "20"] if f1 else ["--stall-ms", "2000", "--stall-tick", "1500"]
    assert pair.main(argv) == (1 if runner_error else 0)
    result = json.loads((args.out / "verdict.reeval.json").read_text())
    assert "peer_stdio" not in result and "runner_error" not in result and result["classification"] == "connected"
    assert not runner_error or runner_error in result["errors"]
    assert result["combat_evidence"]["both_groups"] == (not f1)
    assert path.read_text() == before
    original["errors"].append("unrelated failure")
    path.write_text(json.dumps(original))
    assert pair.main(argv) == 1
    assert "unrelated failure" in json.loads((args.out / "verdict.reeval.json").read_text())["errors"]
    if not f1:
        original["errors"] = []
        original["events"].pop()
        path.write_text(json.dumps(original))
        assert pair.main(argv) == 1


def test_transport_stop_waits_and_records_last_advance(tmp_path, monkeypatch, fake_peer):
    monkeypatch.setenv("PAIR_FAKE_HANG", "1")
    real_poll, real_kill = POPEN_CLASS.poll, POPEN_CLASS.kill
    turns = [0, 0]

    def poll(proc):
        rc = real_poll(proc)
        if len(fake_peer) == 2 and rc is None:
            slot = fake_peer.index(proc)
            peer = tmp_path / "proof" / "session" / ("host" if slot == 0 else "client")
            if (peer / "session.trace").exists():
                turns[slot] += 1
                if turns[slot] == (3 if slot == 0 else 30):
                    with (peer / "session.trace").open("a") as log:
                        log.write("STOP MP peer disconnected\n")
                    real_kill(proc)
                    proc.wait()
                    proc.returncode = rc = 3
        return rc

    monkeypatch.setattr(POPEN_CLASS, "poll", poll)
    verdict = pair.run_pair(options(tmp_path))
    assert verdict["peer_exit_codes"] == [3, 3]
    assert verdict["cleanup_kill"] == [False, False]
    assert verdict["classification"] == "transport stop"
    assert all(last is not None and end >= last for last, end in
               zip(verdict["last_tick_wall"], verdict["exit_wall_seconds"]))
    assert turns[1] >= 30


def test_owned_termination_is_not_a_crash(tmp_path):
    peers = [tmp_path / name for name in ("host", "client")]
    for peer in peers:
        trace(peer)
    verdict = pair.evaluate(peers, 64, [-15, -15], cleanup=[True, True])
    assert verdict["classification"] != "crash"


@pytest.mark.parametrize("codes,cleanup,kill,recorded,desync,classification", [
    ([-11, 3], [False, False], None, False, False, "crash"),
    ([-9, 3], [False, False], "host", True, False, "transport stop"),
    ([-9, -11], [False, False], "host", True, False, "crash"),
    ([-15, -11], [True, False], None, False, False, "crash"),
    ([-9, 3], [False, False], "host", False, False, "crash"),
    ([-11, 3], [False, False], "host", True, False, "crash"),
    ([-9, -11], [False, False], "host", True, True, "desync"),
])
def test_crash_precedence_with_disconnect(tmp_path, codes, cleanup, kill, recorded, desync, classification):
    peers = [tmp_path / name for name in ("host", "client")]
    for peer in peers:
        trace(peer)
        with (peer / "session.trace").open("a") as log:
            log.write("STOP MP peer disconnected\n" + ("[MP_DESYNC] test\n" if desync else ""))
    receipt = dict(events=[dict(event="kill", peer="host", wall=1)] if recorded else [],
                   cleanup_kill=cleanup, exit_wall_seconds=[2, 3], faults=dict(dropped=0))
    verdict = pair.evaluate_run(options(tmp_path, kill_peer=kill), peers, codes, [64, 64], receipt)
    assert verdict["classification"] == classification
    assert verdict["result"] == ("PASS" if classification == "transport stop" else "FAIL")


def test_complete_mission_flags_and_caps():
    base = ["--install", ".", "--out", "o"]
    off = pair.arguments(base)
    assert (off.complete_mission, off.ticks, off.timeout, off.seed) == (False, 18000, 1200, 12345)
    on = pair.arguments([*base, "--complete-mission"])
    assert (on.ticks, on.timeout) == (pair.COMPLETE_TICK_CAP, pair.COMPLETE_TIMEOUT)
    capped = pair.arguments([*base, "--complete-mission", "--ticks", "900", "--timeout", "60"])
    assert (capped.ticks, capped.timeout) == (900, 60)


def test_complete_mission_refuses_fault_modes():
    for extra in (["--kill-peer", "host"], ["--stall-ms", "50"], ["--combat"], ["--win-after-sec", "5"]):
        with pytest.raises(SystemExit):
            pair.main(["--install", ".", "--out", "o", "--complete-mission", *extra])


def test_peer_orders_fixture_and_override(tmp_path):
    assert pair.peer_orders(options(tmp_path), 0).splitlines() == pair.fixture_orders(0, 64, 0, False)
    assert pair.peer_orders(options(tmp_path, complete_mission=True), 1) == ""
    custom = tmp_path / "mine.txt"
    custom.write_text("5 1 move\n")
    args = options(tmp_path, complete_mission=True, host_orders=custom)
    assert pair.peer_orders(args, 0) == "5 1 move\n" and pair.peer_orders(args, 1) == ""


def test_complete_mission_run_uses_strict_and_order_files(tmp_path, monkeypatch, fake_peer):
    seen = {}
    real = pair.evaluate
    monkeypatch.setattr(pair, "evaluate", lambda *a, **k: seen.update(k) or real(*a, **k))
    monkeypatch.setattr(pair, "stale_mc2_processes", lambda: [])
    custom = tmp_path / "host.txt"
    custom.write_text("7 1 move\n")
    args = options(tmp_path, complete_mission=True, host_orders=custom, seed=12345)
    verdict = pair.run_pair(args)
    assert seen["strict"] is True
    assert (args.out / "session" / "host" / "orders.txt").read_text() == "7 1 move\n"
    assert (args.out / "session" / "client" / "orders.txt").read_text() == ""
    # The fake peers never write a terminal row and reach the tick cap: a strict failure, not a pass.
    assert verdict["result"] == "FAIL" and "mission end was not reached before the tick cap" in verdict["errors"]


def test_flag_off_does_not_use_strict(tmp_path, monkeypatch, fake_peer):
    seen = {}
    real = pair.evaluate
    monkeypatch.setattr(pair, "evaluate", lambda *a, **k: seen.update(k) or real(*a, **k))
    assert pair.run_pair(options(tmp_path))["result"] == "PASS"
    assert seen["strict"] is False


def test_caps_are_failure_limits_only(tmp_path):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        trace(peer)
        with (peer / "session.trace").open("a", encoding="utf-8") as f:
            f.write("T 64 win\n")
    receipt = dict(events=[], cleanup_kill=[False, False], exit_wall_seconds=[1, 1], faults=dict(dropped=0))
    below = pair.evaluate_run(options(tmp_path, complete_mission=True, ticks=1000), peers, [0, 0], [64, 64], receipt)
    assert below["result"] == "PASS" and below["mission_end_tick"] == 64
    at_cap = pair.evaluate_run(options(tmp_path, complete_mission=True, ticks=64), peers, [0, 0], [64, 64], receipt)
    assert at_cap["result"] == "FAIL"


def test_seed_mismatch_refused(tmp_path, monkeypatch, fake_peer):
    pair.require_same_seed([{"MC2_RNG_SEED": "1"}, {"MC2_RNG_SEED": "1"}])
    with pytest.raises(RuntimeError):
        pair.require_same_seed([{"MC2_RNG_SEED": "1"}, {"MC2_RNG_SEED": "2"}])
    real = pair.peer_command
    monkeypatch.setattr(pair, "stale_mc2_processes", lambda: [])
    monkeypatch.setattr(pair, "peer_command", lambda a, r, s: (lambda c: (c[0], {**c[1], "MC2_RNG_SEED": str(s)}))(real(a, r, s)))
    verdict = pair.run_pair(options(tmp_path, complete_mission=True))
    assert verdict["runner_error"].startswith("RuntimeError: peers must share one MC2_RNG_SEED")
    assert fake_peer == []


def test_preflight_refuses_busy_port_and_stale_process(tmp_path, monkeypatch):
    args = options(tmp_path, complete_mission=True)
    monkeypatch.setattr(pair, "stale_mc2_processes", lambda: [])
    pair.preflight_complete(args)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as busy:
        busy.bind(("127.0.0.1", args.port + 1))
        with pytest.raises(RuntimeError, match="not free"):
            pair.preflight_complete(args)
    monkeypatch.setattr(pair, "stale_mc2_processes", lambda: [4242])
    with pytest.raises(RuntimeError, match="stale mc2"):
        pair.preflight_complete(args)


def test_stale_mc2_scan(tmp_path):
    for pid, name in ((11, "mc2"), (12, "python3")):
        (tmp_path / str(pid)).mkdir()
        (tmp_path / str(pid) / "comm").write_text(name + "\n")
    (tmp_path / "self").mkdir()
    assert pair.stale_mc2_processes(tmp_path) == [11]


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "mc2data"))
import stock_missions
_STOCK = stock_missions.stock_missions_dir_or_none(["mc2_01"])
MC2_01_FIT = _STOCK / "mc2_01.fit" if _STOCK else Path("missing-stock-mc2_01.fit")
SYNTH_FIT = """[Parts]
ul NumParts = 3
[Part1]
ul ObjectNumber = 45
l Exists = 1
c TeamID = 0
c CommanderID = 0
f PositionX = 10.0
f PositionY = 20.0
[Part2]
ul ObjectNumber = 45
l Exists = 1
c TeamID = 1
c CommanderID = 1
f PositionX = 100.0
f PositionY = 200.0
[Part3]
ul ObjectNumber = 45
l Exists = 1
c TeamID = 1
c CommanderID = 1
f PositionX = 300.0
f PositionY = 400.0
[Commander0Group:0]
l[12] Mates = 1,0,0,0,0,0,0,0,0,0,0,0,
[Commander1Group:0]
l[12] Mates = 2,0,0,0,0,0,0,0,0,0,0,0,
[Commander1Group:1]
l[12] Mates = 0,3,0,0,0,0,0,0,0,0,0,0,
[Team0Objectives]
ul NumObjectives = 3
[Team0Objective0]
ul NumConditions = 1
[Team0Objective0Condition0]
st ConditionSpeciesString = "MoveAnyUnitToArea"
f TargetCenterX = 5.5
f TargetCenterY = -6.5
f TargetRadius = 256.0
[Team0Objective1]
ul NumConditions = 1
[Team0Objective1Condition0]
st ConditionSpeciesString = "DestroySpecificStructure"
f PositionX = 3221.333008
f PositionY = -277.333496
ul CellX = 156
ul CellY = 225
[Team0Objective2]
ul NumConditions = 2
[Team0Objective2Condition0]
st ConditionSpeciesString = "DestroySpecificEnemyUnit"
f PositionX = 300.0
f PositionY = 400.0
[Team0Objective2Condition1]
st ConditionSpeciesString = "DestroySpecificEnemyUnit"
f PositionX = 100.0
f PositionY = 200.0
"""
HANGAR = 4096 + 156 * 720 + 225


def write_plan(tmp_path, steps, roster=3):
    plan = tmp_path / "plan.json"
    plan.write_text(json.dumps(dict(mission="mc2_01", roster=roster, steps=steps)), encoding="utf-8")
    fit = tmp_path / "m.fit"
    fit.write_text(SYNTH_FIT, encoding="utf-8")
    return plan, fit


def test_part_id_formulas():
    # 704 is the first stock bandit (Commander 1, group 0, mate 0): the id the combat fixture attacks.
    assert pair.mover_part_id(1, 0, 0) == 704 and pair.mover_part_id(1, 2, 1) == 512 + 192 + 24 + 1
    assert pair.terrain_part_id(156, 225) == HANGAR
    assert pair.terrain_part_id(2, 3, stride=1024) == 4096 + 2 * 1024 + 3


def test_moverowner_matches_lockstep_split():
    assert [pair.moverowner(i, 3) for i in range(3)] == [0, 1, 1]
    assert [pair.moverowner(i, 8) for i in range(8)] == [0] * 4 + [1] * 4


def test_resolve_plan_resolves_objectives_not_coordinates(tmp_path):
    plan, fit = write_plan(tmp_path, [
        {"tick": 30, "verb": "move", "movers": [0, 1], "area": 0},
        {"tick": 90, "verb": "attack", "movers": [0, 2], "structure": 1},
        {"tick": 200, "spacing": 100, "verb": "attack", "movers": [1, 2], "enemies": 2}])
    host, client = pair.resolve_plan(plan, fit)
    # Enemy part 3 is Commander 1 group 1 mate 1; part 2 is group 0 mate 0.
    assert host.splitlines() == ["30 0 move 5.500 -6.500", f"90 0 attack {HANGAR}"]
    assert client.splitlines() == ["30 1 move 5.500 -6.500", f"90 2 attack {HANGAR}",
                                   f"200 1 attack {pair.mover_part_id(1, 1, 1)}", f"200 2 attack {pair.mover_part_id(1, 0, 0)}"]


def test_resolve_plan_waves_and_errors(tmp_path):
    plan, fit = write_plan(tmp_path, [{"tick": 10, "spacing": 50, "verb": "attack", "movers": [1], "enemies": 2}])
    assert pair.resolve_plan(plan, fit)[1].splitlines() == [f"10 1 attack {pair.mover_part_id(1, 1, 1)}",
                                                            f"60 1 attack {pair.mover_part_id(1, 0, 0)}"]
    for step in ({"tick": 1, "verb": "attack", "movers": [0], "structure": 0},   # no structure cell
                 {"tick": 1, "verb": "attack", "movers": [0], "enemies": 1}):    # no enemy conditions
        plan, fit = write_plan(tmp_path, [step])
        with pytest.raises((ValueError, KeyError)):
            pair.resolve_plan(plan, fit)


def test_resolve_plan_reads_install_missions_dir(tmp_path):
    plan, fit = write_plan(tmp_path, [{"tick": 30, "verb": "move", "movers": [0], "area": 0}])
    install = tmp_path / "install"
    (install / "data" / "missions").mkdir(parents=True)
    (install / "data" / "missions" / "mc2_01.fit").write_text(SYNTH_FIT, encoding="utf-8")
    assert pair.resolve_plan(plan, install)[0] == "30 0 move 5.500 -6.500\n"
    with pytest.raises(FileNotFoundError):
        pair.resolve_plan(plan, tmp_path / "nowhere")


def test_peer_orders_uses_plan_unless_file_given(tmp_path):
    plan, fit = write_plan(tmp_path, [{"tick": 30, "verb": "move", "movers": [0], "area": 0}])
    args = options(tmp_path, complete_mission=True, orders_plan=plan, mission_fit=fit)
    assert pair.peer_orders(args, 0) == "30 0 move 5.500 -6.500\n" and pair.peer_orders(args, 1) == ""
    custom = tmp_path / "mine.txt"
    custom.write_text("5 1 move\n")
    args = options(tmp_path, complete_mission=True, orders_plan=plan, mission_fit=fit, host_orders=custom)
    assert pair.peer_orders(args, 0) == "5 1 move\n"


@pytest.mark.skipif(not MC2_01_FIT.is_file(), reason="no verified stock mc2_01.fit on this machine")
def test_shipped_plan_resolves_against_stock_mc2_01():
    model = pair.mission_model(MC2_01_FIT.read_text(encoding="utf-8", errors="replace"))
    # Hangar (objective 1): the editor's CellX is the terrain row; the cell matches the world position (halfMap 6400, 3/128 cells per wu).
    hangar = model["objectives"][1][0]
    assert (hangar["row"], hangar["col"]) == (int((6400 - hangar["y"]) * 3 / 128), int((hangar["x"] + 6400) * 3 / 128))
    # Every bandit-patrol condition names exactly one enemy part, and the first stock bandit is part id 704.
    ids = [pair.part_id_at(model, c["x"], c["y"]) for c in model["objectives"][2]]
    assert len(set(ids)) == 8 and 704 in [pair.part_id_at(model, 2880.000244, 2112.0)]
    host, client = pair.resolve_plan(Path(pair.__file__).parent / "mp_orders" / "mc2_01_complete.json", MC2_01_FIT)
    assert host.startswith("30 0 move 3136.000 -789.333")


@pytest.mark.parametrize("value", ["0", "1", "30"])
def test_complete_mission_strips_ambient_autowin(tmp_path, monkeypatch, value):
    for key in ("MC2_SOAK_AUTOWIN", "MC2_SOAK_WIN_AFTER_SEC", "MC2_SOAK_AUTOWIN_COUNTDOWN"):
        monkeypatch.setenv(key, value)
    _, env = pair.peer_command(options(tmp_path, complete_mission=True), tmp_path, 0)
    assert not [k for k in env if k.startswith("MC2_SOAK_AUTOWIN") or k == "MC2_SOAK_WIN_AFTER_SEC"]


def test_autowin_telemetry_fails_complete_mission(tmp_path):
    peers = []
    for name, line in (("host", "[SOAK] autowin: objectives forced"), ("client", "ok")):
        d = tmp_path / name
        d.mkdir()
        (d / "stdout.log").write_text(line + "\n", encoding="utf-8")
        peers.append(d)
    errors = pair.autowin_errors(peers)
    assert len(errors) == 1 and errors[0].startswith("host:")


def test_mission_flag_reaches_both_peers_and_defaults_to_mc2_01(tmp_path):
    own, rest = pair.mission_options(["--install", ".", "--out", "o", "--mission", "mc2_14"])
    assert own.mission == "mc2_14" and rest == ["--install", ".", "--out", "o"]
    for slot in (0, 1):
        argv, _ = pair.peer_command(options(tmp_path, mission="mc2_14"), tmp_path / str(slot), slot)
        assert argv[1:3] == ["--mission", "mc2_14"]
        argv, _ = pair.peer_command(options(tmp_path), tmp_path / str(slot), slot)
        assert argv[1:3] == ["--mission", "mc2_01"]
    assert pair.mission_options(["--install", "."])[0].mission is None
    for bad in ("mc2_25", "mc2_00", "mis0101", "../mc2_01"):
        with pytest.raises(SystemExit):
            pair.mission_options(["--mission", bad])


def test_mission_row_counts_only_when_both_traces_name_it(tmp_path):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer, mission in zip(peers, ("mc2_14", "mc2_01")):
        trace(peer)
        path = peer / "session.trace"
        path.write_text(path.read_text().replace("IDENTITY executable=abc", f"IDENTITY executable=abc mission={mission} seed=1"))
    assert pair.mission_identity_errors(peers, "mc2_14") == ["client: trace names mission ['mc2_01'], asked mc2_14"]
    assert pair.mission_identity_errors(peers[:1], "mc2_14") == []


def test_mission_fixture_orders_come_from_roster_and_refuse_other_side(tmp_path):
    roster = [(100.0, 200.0), (110.0, 210.0), (120.0, 220.0), (130.0, 230.0)]
    host = pair.mission_fixture_orders(0, 700, roster)
    client = pair.mission_fixture_orders(1, 700, roster)
    assert host[0] == "0 2 reject" and client[:2] == ["0 0 delay 1", "0 0 reject"]
    moved = lambda rows: sorted({int(r.split()[1]) for r in rows if " move " in r})
    assert moved(host) == [0, 1] and moved(client) == [2, 3]
    assert "300 0 move 180.000 280.000" in host
    # a one-unit mission: the second player owns nothing, the host has nobody to refuse
    solo = pair.mission_fixture_orders(1, 700, [(1.0, 2.0)])
    assert solo == ["0 0 delay 1", "0 0 reject"] and pair.mission_fixture_orders(0, 700, [(1.0, 2.0)])[0] != "0 0 reject"


def test_peer_orders_for_a_mission_reads_that_missions_units(tmp_path):
    fit = tmp_path / "m.fit"
    fit.write_text(SYNTH_FIT, encoding="utf-8")
    text_ = pair.peer_orders(options(tmp_path, mission="mc2_14", mission_fit=fit), 1)
    assert text_ == "0 0 delay 1\n0 0 reject\n"
    assert pair.unit_split("mc2_14", fit) == (1, 0)


def test_complete_mission_refuses_a_plan_for_another_mission(tmp_path):
    plan, _ = write_plan(tmp_path, [])
    with pytest.raises(SystemExit, match="plan is for mc2_01, not mc2_14"):
        pair.main(["--install", ".", "--out", "o", "--complete-mission", "--orders-plan", str(plan), "--mission", "mc2_14"])
    with pytest.raises(SystemExit, match="not mc2_14"):
        pair.main(["--install", ".", "--out", "o", "--complete-mission", "--mission", "mc2_14"])


def test_sweep_rows_continue_after_failure_and_mark_not_run(tmp_path, monkeypatch):
    fit = tmp_path / "m.fit"
    fit.write_text(SYNTH_FIT, encoding="utf-8")
    monkeypatch.setattr(pair, "machine_busy", lambda *a, **k: False)
    seen = []

    def fake_run(args):
        seen.append((args.mission, args.ticks, args.timeout))
        if args.mission == "mc2_02":
            raise RuntimeError("boom")
        return dict(result="PASS", equal_ticks=1800, ticks_reached=[1800, 1800], first_divergent_tick=None,
                    first_divergent_field=None, peer_exit_codes=[0, 0], first_failing_line=None, classification="connected")

    monkeypatch.setattr(pair, "run_pair", fake_run)
    rows = pair.run_sweep(options(tmp_path, mission=None, sweep=True, sweep_seconds=180, mission_fit=fit))
    assert [r["mission"] for r in rows] == [f"mc2_{n:02d}" for n in range(1, 25)]
    assert seen[0] == ("mc2_01", 1800, 180) and len(seen) == 24
    assert rows[1]["result"] == "FAIL" and "boom" in rows[1]["first_error"] and rows[2]["result"] == "PASS"
    monkeypatch.setattr(pair, "ports_free", lambda port: False)
    again = pair.run_sweep(options(tmp_path, out=tmp_path / "again", sweep=True, sweep_seconds=180, mission_fit=fit))
    assert {r["result"] for r in again} == {"NOT RUN"}


def test_sweep_row_with_fewer_than_1800_equal_steps_is_not_a_pass(tmp_path, monkeypatch):
    fit = tmp_path / "m.fit"
    fit.write_text(SYNTH_FIT, encoding="utf-8")
    monkeypatch.setattr(pair, "machine_busy", lambda *a, **k: False)
    wins = []

    def short_run(args):
        wins.append(args.win_after_sec)
        return dict(result="PASS", equal_ticks=64, ticks_reached=[64, 64], first_divergent_tick=None,
                    first_divergent_field=None, peer_exit_codes=[0, 0], first_failing_line=None, classification="connected")

    monkeypatch.setattr(pair, "run_pair", short_run)
    rows = pair.run_sweep(options(tmp_path, sweep=True, sweep_seconds=180, mission_fit=fit, win_after_sec=1))
    assert {r["result"] for r in rows} == {"FAIL"} and "64 equal steps" in rows[0]["first_error"] and set(wins) == {0}
    with pytest.raises(SystemExit, match="win-after-sec"):
        pair.main(["--install", ".", "--out", "o", "--sweep", "--win-after-sec", "1"])


def test_complete_mission_plan_is_checked_against_the_default_mission(tmp_path):
    plan, _ = write_plan(tmp_path, [])
    data = json.loads(plan.read_text(encoding="utf-8"))
    data["mission"] = "mc2_14"
    plan.write_text(json.dumps(data), encoding="utf-8")
    with pytest.raises(SystemExit, match="plan is for mc2_14, not mc2_01"):
        pair.main(["--install", ".", "--out", "o", "--complete-mission", "--orders-plan", str(plan)])


def test_roster_follows_part_number_order_not_mate_order():
    fit = SYNTH_FIT.replace("[Part2]\nul ObjectNumber = 45\nl Exists = 1\nc TeamID = 1\nc CommanderID = 1",
                            "[Part2]\nul ObjectNumber = 45\nl Exists = 1\nc TeamID = 0\nc CommanderID = 0")
    fit = fit.replace("f PositionX = 100.0\n" "f PositionY = 200.0", "f PositionX = 1000.0\n" "f PositionY = 1000.0")
    fit = fit.replace("Mates = 1,0,0", "Mates = 2,1,0")
    roster = pair.mission_roster(pair.mission_model(fit))
    assert roster == [(10.0, 20.0), (1000.0, 1000.0)]
    host = pair.mission_fixture_orders(0, 700, roster)
    client = pair.mission_fixture_orders(1, 700, roster)
    assert "0 0 move 50.000 60.000" in host and "0 1 move 1040.000 1040.000" in client


def altered(fit):
    """SYNTH_FIT with Part2 made a player part (Team 0, Commander 0, in the group)."""
    fit = fit.replace("[Part2]\nul ObjectNumber = 45\nl Exists = 1\nc TeamID = 1\nc CommanderID = 1",
                      "[Part2]\nul ObjectNumber = 45\nl Exists = 1\nc TeamID = 0\nc CommanderID = 0")
    return fit.replace("Mates = 1,0,0", "Mates = 1,2,0")


def stock_tree_or_skip():
    stock = stock_missions.stock_missions_dir_or_none([f"mc2_{n:02d}" for n in range(1, 25)])
    if stock is None:
        pytest.skip("verified stock mission tree absent")
    return stock


def test_one_changed_byte_is_refused_in_a_single_run_before_any_game(tmp_path, monkeypatch, capsys):
    fit = tmp_path / "m.fit"
    fit.write_text(SYNTH_FIT.replace("PositionX = 10.0", "PositionX = 11.0"), encoding="utf-8")
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("a game was started"))
    assert pair.main(["--install", ".", "--out", str(tmp_path / "o"), "--mission", "mc2_05", "--mission-fit", str(fit)]) == 2
    assert "RosterNotProvable: mc2_05: not the stock mission file" in capsys.readouterr().err


def test_one_changed_byte_is_a_not_run_row_in_a_sweep(tmp_path, monkeypatch):
    fit = tmp_path / "m.fit"
    fit.write_text(SYNTH_FIT + " ", encoding="utf-8")
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("a game was started"))
    rows = pair.run_sweep(options(tmp_path, sweep=True, sweep_seconds=180, mission_fit=fit))
    assert {r["result"] for r in rows} == {"NOT RUN"} and "RosterNotProvable: mc2_01: not the stock mission file" in rows[0]["first_error"]


def test_alternate_part_example_is_refused_by_the_fingerprint(tmp_path, monkeypatch):
    fit = tmp_path / "m.fit"
    fit.write_text(altered(SYNTH_FIT).replace("[Part2]\n", "[Part2]\nl NumAlternatives = 1\n", 1), encoding="utf-8")
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("a game was started"))
    assert pair.main(["--install", ".", "--out", str(tmp_path / "o"), "--mission", "mc2_05", "--mission-fit", str(fit)]) == 2


@pytest.mark.real_manifest
def test_install_with_an_altered_loose_fit_is_refused_although_the_stock_tree_is_fine(tmp_path):
    stock = stock_tree_or_skip()
    (tmp_path / "data" / "missions").mkdir(parents=True)
    (tmp_path / "data" / "missions" / "mc2_01.fit").write_bytes((stock / "mc2_01.fit").read_bytes() + b"\n")
    with pytest.raises(pair.RosterNotProvable, match="not the stock mission file"):
        pair.mission_fit_text("mc2_01", stock / "mc2_01.fit", tmp_path, stock_only=True)
    with pytest.raises(pair.RosterNotProvable):
        pair.peer_orders(options(tmp_path, mission="mc2_01", mission_fit=stock / "mc2_01.fit"), 0)


@pytest.mark.real_manifest
def test_all_24_stock_missions_are_accepted(tmp_path):
    stock = stock_tree_or_skip()
    for n in range(1, 25):
        name = f"mc2_{n:02d}"
        text = pair.mission_fit_text(name, stock / f"{name}.fit", tmp_path, stock_only=True)
        assert pair.mission_roster(pair.mission_model(text))
        assert pair.unit_split(name, stock / f"{name}.fit", tmp_path)


@pytest.mark.parametrize("argv,refused", [(["--lobby", "--mission", "mc2_02"], True), (["--lobby", "--sweep"], True),
                                          (["--lobby", "--mission", "mc2_01"], False), (["--lobby"], False)])
def test_lobby_only_with_mc2_01(tmp_path, monkeypatch, argv, refused):
    monkeypatch.setattr(pair, "run_pair", lambda args: dict(result="PASS"))
    monkeypatch.setattr(pair, "peer_orders", lambda args, slot: "")
    call = lambda: pair.main(["--install", str(tmp_path), "--out", str(tmp_path / "o"), "--render", "both", *argv])
    if refused:
        with pytest.raises(SystemExit, match="--lobby always starts mc2_01"):
            call()
    else:
        assert call() == 0


def test_game_error_is_the_first_stop_line_and_shows_in_the_table(tmp_path):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        peer.mkdir()
    (peers[0] / "session.trace").write_text("TICK 1\n", encoding="utf-8")
    (peers[1] / "session.trace").write_text("TICK 1\nSTOP MP peer disconnected\n", encoding="utf-8")
    assert pair.game_error(peers) == "client: STOP MP peer disconnected"
    assert pair.game_error(peers[:1]) is None
    result = dict(result="FAIL", equal_ticks=1800, ticks_reached=[1800, 1800], first_divergent_tick=None, first_divergent_field=None,
                  peer_exit_codes=[0, 3], first_failing_line="peer exit codes [0, 3]", game_error="client: STOP MP peer disconnected")
    table = pair.sweep_table([pair.sweep_row("mc2_03", None, result, (2, 2))])
    assert "client: STOP MP peer disconnected; peer exit codes [0, 3]" in table
