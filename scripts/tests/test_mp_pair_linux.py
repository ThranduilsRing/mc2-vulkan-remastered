"""Offline Linux-pair contract and lifecycle proofs; no game executable needed."""
import argparse
import json
import os
import socket
import struct
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_mp_pair_linux as pair

POPEN_CLASS = subprocess.Popen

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
p.add_argument('--mission')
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
(root / 'stdout.log').write_text(os.environ.get('PAIR_FAKE_STDOUT', 'fake stdout'))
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
head = os.environ.get('PAIR_FAKE_HEAD', 'IDENTITY executable=abc content=def|NETWORK rtt_ms=0|C 1 00|')
(root / 'session.trace').write_text(head.replace('{mission}', str(a.mission)).replace('|', '\\n') + ''.join(f'H {t} a b c d {t:x}\\n' for t in range(1, a.ticks + 1 - int(os.environ.get('PAIR_FAKE_SHORT') == root.name))))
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
c TeamID = 0
c CommanderID = 0
f PositionX = 10.0
f PositionY = 20.0
[Part2]
c TeamID = 1
c CommanderID = 1
f PositionX = 100.0
f PositionY = 200.0
[Part3]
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


CLEAN_BUILD = "[BUILD_FINGERPRINT v1] sha=abc123 dirty=0 branch=b\n"
MISSION_HEAD = "IDENTITY executable=abc content=def mission={mission} seed=1|NETWORK rtt_ms=0|"


def own_rows(*skip, host_unit="usable=1", sources=(100, 101)):
    """The trace rows of a good --mission run without order files, as one head text; `skip` names rows to leave out."""
    rows = {"unit0": "UNIT 1 0 part=5 kind=mech owner=0 %s pos=1.0,2.0" % host_unit, "unit1": "UNIT 1 1 part=6 kind=vehicle owner=1 usable=1 pos=3.0,4.0",
            "sel0": "SELECTED slot=0 units=0", "sel1": "SELECTED slot=1 units=1",
            "rej0": "OWNERSHIP slot=0 mover=1 rejected", "rej1": "OWNERSHIP slot=1 mover=0 rejected"}
    rows.update({f"c{n}": f"C {n - 99} " + "00" * 8 + f"{n:02x}000000" for n in sources})
    return MISSION_HEAD + "|".join(v for k, v in rows.items() if k not in skip) + "|"


@pytest.mark.parametrize("case,head,stdout,files,verdict", [
    ("own orders on each side", own_rows(), CLEAN_BUILD, False, "PASS"),
    ("no unit rows at all", MISSION_HEAD + "C 1 00|", CLEAN_BUILD, False, "no usable unit owned by slot 0 (no UNIT rows)"),
    ("files, none applied", MISSION_HEAD, CLEAN_BUILD, True, "no scripted orders were applied"),
    ("files, all refused", MISSION_HEAD + "C 1 00|R 4 100 1 Permission(2)|", CLEAN_BUILD, True, "refused order"),
    ("files, applied", MISSION_HEAD + "C 1 00|", CLEAN_BUILD, True, "PASS"),
    ("other mission", MISSION_HEAD.replace("{mission}", "mc2_01"), CLEAN_BUILD, False, "trace names mission ['mc2_01']"),
    ("dirty build", MISSION_HEAD, CLEAN_BUILD.replace("dirty=0", "dirty=1"), False, "dirty build"),
    ("no build line", MISSION_HEAD, "fake stdout", False, "no [BUILD_FINGERPRINT v1] line"),
])
def test_mission_run_through_run_pair(tmp_path, monkeypatch, fake_peer, case, head, stdout, files, verdict):
    monkeypatch.setenv("PAIR_FAKE_HEAD", head)
    monkeypatch.setenv("PAIR_FAKE_STDOUT", stdout)
    orders = {}
    if files:
        for slot, name in enumerate(("host", "client")):
            orders[name] = tmp_path / f"{name}.txt"
            orders[name].write_bytes(b"5 %d move 1 2\n0 0 delay 1\n" % slot)
    args = options(tmp_path, mission="mc2_05", host_orders=orders.get("host"), client_orders=orders.get("client"))
    result = pair.run_pair(args)
    assert result["orders"] == ("file" if files else "own") and result["mission"] == "mc2_05"
    assert all((args.out / "session" / n / "options.cfg").read_text().startswith("FITini") for n in ("host", "client"))
    assert result["result"] == "PASS" if verdict == "PASS" else any(verdict in e for e in result["errors"])
    for name in ("host", "client"):
        sent = (args.out / "session" / name / "orders.txt").read_bytes()
        assert sent.decode().splitlines() == (orders[name].read_bytes() if files else pair.own_orders(name == "client", 64).encode()).decode().splitlines()


@pytest.mark.parametrize("case,rows,fault", [
    ("good", own_rows(), None),
    ("no usable unit on the host", own_rows(host_unit="usable=0"), "no usable unit owned by slot 0"),
    ("no order from the second player", own_rows(sources=(100,)), "no order from source 101"),
    ("no order from the host", own_rows(sources=(101,)), "no order from source 100"),
    ("own order refused", own_rows() + "R 4 101 1 Permission(2)|", "an own order was refused"),
    ("no refused foreign order", own_rows("rej1"), "no refused foreign order"),
    ("no foreign unit", own_rows("rej1") + "REJECTOTHER slot=1 no such unit|", "no foreign unit to refuse"),
    ("second player selects the host's unit", own_rows("sel1") + "SELECTED slot=1 units=0|", "selected units [0]"),
    ("second player selects nothing", own_rows("sel1") + "SELECTED slot=1 units=none|", "selected units []"),
])
def test_own_order_verdict_needs_each_side(tmp_path, case, rows, fault):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        peer.mkdir()
        (peer / "session.trace").write_text(rows.replace("|", "\n"), encoding="utf-8")
    errors = pair.own_order_errors(peers, 64)
    assert (not errors) if fault is None else any(fault in e for e in errors)


@pytest.mark.parametrize("case,later,ticks,fault", [
    ("a unit that came 170 away", "UNIT 600 0 part=5 kind=mech owner=0 usable=1 pos=100.0,100.0|UNIT 600 1 part=6 kind=vehicle owner=1 usable=1 pos=3.0,174.0", 600, None),
    ("stuck copy", "UNIT 600 0 part=5 kind=mech owner=0 usable=1 pos=100.0,100.0|UNIT 600 1 part=6 kind=vehicle owner=1 usable=1 pos=3.0,5.0", 600, "no unit moved"),
    ("no later row", "", 600, "moved: unknown"),
    ("too short to move", "", 64, None),
])
def test_own_order_verdict_judges_the_farthest_distance(tmp_path, case, later, ticks, fault):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer in peers:
        peer.mkdir()
        (peer / "session.trace").write_text((own_rows() + later).replace("|", "\n"), encoding="utf-8")
    errors = pair.own_order_errors(peers, ticks)
    assert (not errors) if fault is None else any(fault in e for e in errors)
    (peers[1] / "session.trace").write_text(own_rows().replace("pos=3.0,4.0", "pos=3.0,9.0").replace("|", "\n"), encoding="utf-8")
    assert "unit rows differ between the sides" in pair.own_order_errors(peers, ticks)


def test_run_without_mission_keeps_the_mc2_01_fixture(tmp_path, fake_peer):
    result = pair.run_pair(options(tmp_path))
    assert result["result"] == "PASS" and result["orders"] == "fixture" and result["mission"] == "mc2_01"


def peer_dirs(tmp_path, host_trace, client_trace, client_stdout=""):
    peers = [tmp_path / "host", tmp_path / "client"]
    for peer, body in zip(peers, (host_trace, client_trace)):
        peer.mkdir()
        if body is not None:
            (peer / "session.trace").write_text(body, encoding="utf-8")
    (peers[1] / "stdout.log").write_text(client_stdout, encoding="utf-8")
    return peers


STEPS = "IDENTITY mission=mc2_05|NETWORK rtt_ms=0|" + "".join(f"H {t} a b c d {t:x}|" for t in range(1, 101))


@pytest.mark.parametrize("case,host,client,stdout,runner,codes,expected", [
    ("client load error", STEPS + "STOP MP peer disconnected|", STEPS, "STOP MP content load errors\n", None, [3, 3],
     "client: STOP MP content load errors"),
    ("client crash", STEPS, STEPS, "", "RuntimeError: client exited 3221225477", [1, 3221225477],
     "runner: RuntimeError: client exited 3221225477"),
    ("mission ends early", STEPS + "T 100 Lost|", STEPS + "T 100 Lost|", "", "RuntimeError: host exited before tick target", [0, 0],
     "host: mission ended at step 100: T 100 Lost"),
    ("no trace", STEPS, None, "", None, [0, 1], "client: no session.trace"),
    ("differing step", STEPS, STEPS.replace("H 50 a", "H 50 z"), "STOP MP desync\n", None, [3, 3], "first differing step 50 H[2]"),
])
def test_first_failure_names_the_cause(tmp_path, case, host, client, stdout, runner, codes, expected):
    peers = peer_dirs(tmp_path, host.replace("|", "\n"), client and client.replace("|", "\n"), stdout)
    result = pair.evaluate(peers, 1800, codes, require_commands=False)
    result.update(runner_error=runner, requested_ticks=1800)
    if runner:
        result["result"] = "FAIL"
    result["first_failure"] = pair.first_failure(result, peers)
    assert result["first_failure"].startswith(expected)
    row = pair.sweep_row("mc2_05", result, seconds=12)
    assert row["result"] == "FAIL" and row["first_error"].startswith(expected)


PHASES = "[MISSION] t= 24.29s  phase=terrain_ready\n[TIME] t=1.0 phase=bogus\n"


@pytest.mark.parametrize("case,error,diff,stdout,cleanup,last_wall,expected", [
    ("loading cut, both still running", "LoadLimit: loading exceeded 600 s", None, PHASES, [True, True], [None, None], "last phase host terrain_ready"),
    ("loading cut, a game had exited", "LoadLimit: loading exceeded 600 s", None, PHASES, [True, False], [None, None], None),
    ("loading cut, a STOP line", "LoadLimit: loading exceeded 600 s", None, PHASES + "STOP MP content load errors\n", [True, True], [None, None], None),
    ("both loaded, never connected", "LoadLimit: loading exceeded 600 s", None, "[MISSION] t= 9.0s  phase=mission_ready\n", [True, True], [None, None], None),
    ("play cut, still stepping", "PlayLimit: play exceeded 180 s after loading", None, "", [True, True], [779.9, 779.9], "play limit reached at 513 equal steps"),
    ("play cut, no step for 120 s", "PlayLimit: play exceeded 180 s after loading", None, "", [True, True], [600.0, 600.0], None),
    ("play cut, a differing step", "PlayLimit: play exceeded 180 s after loading", 400, "", [True, True], [779.9, 779.9], None),
    ("play cut, a STOP line", "PlayLimit: play exceeded 180 s after loading", None, "STOP MP content load errors\n", [True, True], [779.9, 779.9], None),
    ("shutdown cut", "TimeoutError: transport shutdown exceeded 20 seconds", None, "", [True, True], [779.9, 779.9], None),
])
def test_runner_cutoff_is_not_run_only_while_the_pair_progressed(tmp_path, case, error, diff, stdout, cleanup, last_wall, expected):
    peers = peer_dirs(tmp_path, "", "", stdout)
    (peers[0] / "stdout.log").write_text(stdout if "MISSION" in stdout else "", encoding="utf-8")
    result = dict(result="FAIL", runner_error=error, first_divergent_tick=diff, first_divergent_field="H[2]" if diff else None,
                  equal_ticks=513, ticks_reached=[513, 513], peer_exit_codes=[1, 1], last_tick_wall=last_wall, cleanup_kill=cleanup,
                  rendezvous_seconds=161.0 if last_wall[0] else None, requested_ticks=1800, first_failing_line="x", build=[["abc", False]] * 2)
    result["first_failure"] = pair.first_failure(result, peers)
    cut = pair.runner_cutoff(result, peers, 780)
    assert (cut is None) if expected is None else expected in cut
    if expected and "play" in expected:   # a wrong mission, refused order or wrong build is not hidden behind the limit
        assert pair.runner_cutoff(dict(result, run_errors=["wrong mission"]), peers, 780) is None
    assert pair.sweep_row("mc2_10", dict(result, result="NOT RUN", not_run="x"))["result"] == "NOT RUN"


@pytest.mark.parametrize("codes,stop,cleanup,loser_steps,end", [
    ([0, 3], "STOP MP peer disconnected", [False, False], 1800, True), ([3, 0], "STOP MP peer disconnected", [False, False], 1799, True),
    ([3221225477, 3], "STOP MP peer disconnected", [False, False], 1800, False), ([1, 3], "STOP MP peer disconnected", [False, False], 1800, False),
    ([3, 3], "STOP MP peer disconnected", [False, False], 1800, False), ([0, 3], "", [False, False], 1800, False),
    ([0, 3], "STOP MP peer stalled", [False, False], 1800, False), ([0, 3], "STOP MP peer disconnected", [False, True], 1800, False),
    ([0, 3], "STOP MP peer disconnected", [False, False], 1700, False),
])
def test_end_race_is_its_own_label_and_never_hides_a_crash(tmp_path, codes, stop, cleanup, loser_steps, end):
    peers, ticks = [], []
    for slot, name in enumerate(("host", "client")):
        peers.append(tmp_path / name)
        ticks.append(loser_steps if codes[slot] == 3 else 1800)
        trace(peers[-1], ticks[-1])
        if codes[slot] == 3 and stop:
            with (peers[-1] / "session.trace").open("a") as out:
                out.write(stop + "\n")
    args = options(tmp_path, ticks=1800, orders="none")
    result = pair.evaluate_run(args, peers, codes, ticks, dict(events=[], cleanup_kill=cleanup, exit_wall_seconds=[1, 1]))
    assert result["result"] == ("END RACE" if end else "FAIL")
    assert result["columns"]["clean_end"] == ("end race (219)" if end else f"no: exit codes {codes}")


def play_peer(tmp_path, name, rows):
    peer = tmp_path / name
    peer.mkdir()
    (peer / "session.trace").write_text("\n".join(rows) + "\n", encoding="utf-8")
    return peer


def play_rows(fire=(1, 1), dmg=(1, 1), far=(400, 400), alive=(1, 1)):
    rows = ["UNIT 1 0 part=5 kind=mech owner=0 usable=1 pos=0.0,0.0", "UNIT 1 1 part=6 kind=mech owner=1 usable=1 pos=0.0,0.0"]
    rows += [f"UNIT 600 {i} part={5 + i} kind=mech owner={i} usable={alive[i]} pos={far[i]}.0,0.0" for i in (0, 1)]
    rows += [f"B 100 {i} fire 5 9 0.0" for i in (0, 1) for _ in range(fire[i])] + [f"B 101 {i} damage 5 9 3.5" for i in (0, 1) for _ in range(dmg[i])]
    return rows


@pytest.mark.parametrize("case,kw,extra,label", [
    ("both fought and walked", {}, "", "PLAYED"),
    ("299 is not enough", dict(far=(299, 400)), "", "IN STEP ONLY"), ("300 is", dict(far=(300, 400)), "", "PLAYED"),
    ("one side never fired", dict(fire=(1, 0)), "", "IN STEP ONLY"), ("no damage", dict(dmg=(1, 0)), "", "IN STEP ONLY"),
    ("a unit died after walking 300", dict(alive=(0, 1)), "", "PLAYED"), ("a unit died short", dict(far=(100, 400), alive=(0, 1)), "", "IN STEP ONLY"),
    ("combat rows differ", {}, "B 102 0 fire 5 9 0.0", None),
])
def test_play_label_needs_both_sides_to_fire_and_walk(tmp_path, case, kw, extra, label):
    rows = play_rows(**kw)
    peers = [play_peer(tmp_path, "host", rows + ([extra] if extra else [])), play_peer(tmp_path, "client", rows)]
    report = pair.play_report(peers, 600)
    assert bool(report["errors"]) == (label is None)
    if label:
        assert pair.play_label(report)["label"] == label
    assert pair.play_label(pair.play_report([play_peer(tmp_path, "h2", []), play_peer(tmp_path, "c2", [])], 600))["causes"][0].endswith("no unit rows")


def simid(pid, team, x, y):
    bits = lambda v: struct.pack(">f", v).hex()
    return f"[SIMID bits] simframe=1 id={pid} team={team} px={bits(x)} py={bits(y)} pz=00000000 rot=00000000 hp=3f800000"


def test_play_orders_and_cameras_follow_the_rows_of_the_game():
    units = "\n".join(["UNIT 1 0 part=5 kind=mech owner=0 usable=1 pos=100.0,100.0", "UNIT 1 1 part=6 kind=vehicle owner=1 usable=1 pos=200.0,100.0"])
    sim = "\n".join([simid(700, 1, 300, 100), simid(701, 1, 1500, 100), simid(702, 1, 1700, 100), simid(703, 1, 1900, 100), simid(704, 2, 1300, 100),
                      simid(5, 0, 100, 100)])
    plan = pair.play_plan(units, sim, 3600)
    host, client = (o.splitlines() for o in plan["orders"])
    assert plan["first_targets"] == [701, 702] and not {"hunt 700", "hunt 704"} & {l.split(" ", 2)[2] for l in host + client}
    assert host[0] == "40 0 move 1500.0 100.0" and client[0] == "40 1 move 1700.0 100.0"
    assert sum(" hunt " in l for l in host) >= 3 and len({l.split()[3] for l in host if " hunt " in l}) >= 3
    assert all(int(a.split()[0]) <= int(b.split()[0]) for o in (host, client) for a, b in zip(o, o[1:]))
    assert plan["cameras"] == ["100,100,0,60,1200@30", "1700,100,90,50,1200@30"]
    assert pair.play_plan(units, sim.replace("team=", "team=2"), 3600) is None and pair.play_plan("", sim, 3600) is None


def test_limits_apply_only_to_mission_sweep_and_play(tmp_path, monkeypatch):
    assert [pair.uses_limits(argparse.Namespace(mission=m, complete_mission=c)) for m, c in
            [(None, False), ("mc2_01", False), ("mc2_01", True)]] == [False, True, False]
    assert pair.peer_orders(argparse.Namespace(orders="none", mission="mc2_01", ticks=64), 1) == ""   # the --play probe sends nothing
    seen = []
    monkeypatch.setattr(pair, "run_play", lambda a: seen.append((a.ticks, a.load_seconds, a.play_seconds)) or dict(result="NOT RUN"))
    assert pair.main(["--install", str(tmp_path), "--out", str(tmp_path / "o"), "--mission", "mc2_01", "--play", "--ticks", "100"]) == 4
    assert seen == [(3600, 600, 180)]


@pytest.mark.parametrize("mission", [None, "mc2_05"])
def test_mission_peers_get_no_mod_and_no_launcher_json(tmp_path, monkeypatch, mission):
    for key, value in dict(MC2_ACTIVE_MOD="x", MC2_MOD_DEPS="y", MC2_LAUNCHER_ENV_JSON="1", MC2_SOAK_AUTOWIN="1").items():
        monkeypatch.setenv(key, value)
    for slot in (0, 1):
        argv, env = pair.peer_command(options(tmp_path, mission=mission), tmp_path / str(slot), slot)
        assert argv[1:3] == ["--mission", mission or "mc2_01"]
        if mission:
            assert not {"MC2_ACTIVE_MOD", "MC2_MOD_DEPS", "MC2_SOAK_AUTOWIN"} & set(env) and env["MC2_LAUNCHER_ENV_JSON"] == "0"
        else:   # as on main: no key is set to anything the shell did not give
            assert all(env[key] == os.environ[key] for key in ("MC2_ACTIVE_MOD", "MC2_MOD_DEPS", "MC2_LAUNCHER_ENV_JSON") if key in env)


def ok_result(args):
    return dict(result="PASS", equal_ticks=1800, ticks_reached=[1800, 1800], first_divergent_tick=None, first_divergent_field=None,
                peer_exit_codes=[0, 0], first_failing_line=None, orders="own", build=[["abc123", False]] * 2)


def sweep_args(tmp_path, **changes):
    return options(tmp_path, sweep=True, **changes)


def test_sweep_runs_24_without_orders_and_goes_on(tmp_path, monkeypatch):
    monkeypatch.setattr(pair, "machine_busy", lambda *a, **k: False)
    monkeypatch.setattr(pair, "ports_free", lambda port: True)
    seen = []

    def run(args):
        seen.append((args.mission, args.ticks, args.timeout, args.host_orders, args.win_after_sec))
        if args.mission == "mc2_02":
            raise FileExistsError("out folder")
        result = ok_result(args)
        if args.mission == "mc2_04":
            result["equal_ticks"] = 64
        return result

    monkeypatch.setattr(pair, "run_pair", run)
    rows = pair.run_sweep(sweep_args(tmp_path, win_after_sec=1))
    assert [r["mission"] for r in rows] == [f"mc2_{n:02d}" for n in range(1, 25)] and len(seen) == 24
    assert seen[0] == ("mc2_01", 1800, 25, None, 0)
    assert rows[1]["result"] == "NOT RUN" and "runner error, no verdict" in rows[1]["first_error"]
    assert rows[3]["result"] == "FAIL" and "64 equal steps" in rows[3]["first_error"] and rows[2]["result"] == "PASS"
    assert "| mc2_01 | PASS | own | abc123 |" in (tmp_path / "proof" / "sweep.md").read_text()
    monkeypatch.setattr(pair, "ports_free", lambda port: False)
    again = pair.run_sweep(sweep_args(tmp_path, out=tmp_path / "again"))
    assert {r["result"] for r in again} == {"NOT RUN"} and "taken" in again[0]["first_error"]
    monkeypatch.setattr(pair, "ports_free", lambda port: True)
    monkeypatch.setattr(pair, "machine_busy", lambda *a, **k: True)
    assert "too busy" in pair.run_sweep(sweep_args(tmp_path, out=tmp_path / "busy"))[0]["first_error"]


def test_sweep_keeps_rows_on_stop_and_ends_on_ctrl_c(tmp_path, monkeypatch):
    monkeypatch.setattr(pair, "machine_busy", lambda *a, **k: False)
    monkeypatch.setattr(pair, "ports_free", lambda port: True)

    def stopped(args):
        if args.mission == "mc2_03":
            raise SystemExit("lane stopped")
        return ok_result(args)

    monkeypatch.setattr(pair, "run_pair", stopped)
    with pytest.raises(SystemExit):
        pair.run_sweep(sweep_args(tmp_path))
    assert len(json.loads((tmp_path / "proof" / "sweep.json").read_text())) == 2
    assert (tmp_path / "proof" / "sweep.md").read_text().count("| PASS |") == 2

    def interrupted(args):
        return dict(ok_result(args), result="FAIL", runner_error="KeyboardInterrupt: ") if args.mission == "mc2_02" else ok_result(args)

    monkeypatch.setattr(pair, "run_pair", interrupted)
    rows = pair.run_sweep(sweep_args(tmp_path, out=tmp_path / "ctrl"))
    assert len(rows) == 2 and rows[1]["result"] == "NOT RUN" and "interrupted" in rows[1]["first_error"]


@pytest.mark.parametrize("used", ["sweep.json", "mc2_07"])
def test_sweep_refuses_a_used_out_before_any_launch(tmp_path, monkeypatch, used):
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("a game was started"))
    out = tmp_path / "out"
    out.mkdir()
    if used == "sweep.json":
        (out / used).write_text("old")
    else:
        (out / used).mkdir()
    with pytest.raises(SystemExit) as exc:
        pair.main(["--install", str(tmp_path), "--out", str(out), "--sweep"])
    assert exc.value.code == 2
    assert used != "sweep.json" or (out / used).read_text() == "old"


@pytest.mark.parametrize("extra", [
    ["--sweep", "--host-orders", "a", "--client-orders", "b"], ["--mission", "mc2_05", "--host-orders", "a"],
    ["--mission", "mc2_05", "--combat"], ["--mission", "mc2_05", "--orders-plan", "p.json"],
    ["--mission", "mc2_05", "--mission-fit", "m.fit"], ["--sweep", "--mission-fit", "m.fit"],
    ["--lobby", "--render", "both", "--mission", "mc2_02"], ["--lobby", "--render", "both", "--sweep"], ["--mission", "mc2_25"],
    ["--sweep", "--mission", "mc2_02"], ["--sweep", "--play-seconds", "0"], ["--play"], ["--play", "--mission", "mc2_05", "--combat"], ["--play", "--sweep"], ["--sweep", "--loss", "5"], ["--sweep", "--latency", "5"],
    ["--sweep", "--win-after-sec", "1"],
])
def test_refused_option_sets_exit_2(tmp_path, monkeypatch, extra):
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("a game was started"))
    with pytest.raises(SystemExit) as exc:
        pair.main(["--install", str(tmp_path), "--out", str(tmp_path / "o"), *extra])
    assert exc.value.code == 2


@pytest.mark.parametrize("extra", [["--lobby", "--render", "both", "--mission", "mc2_01"], ["--lobby", "--render", "both"],
                                   ["--complete-mission", "--orders-plan", "{plan}", "--mission-fit", "{fit}"],
                                   ["--complete-mission", "--mission", "mc2_05", "--host-orders", "{fit}", "--client-orders", "{fit}"],
                                   ["--mission", "mc2_05", "--host-orders", "{fit}", "--client-orders", "{fit}"]])
def test_accepted_option_sets(tmp_path, monkeypatch, extra):
    plan, fit = write_plan(tmp_path, [])
    monkeypatch.setattr(pair, "run_pair", lambda args: dict(result="PASS"))
    argv = ["--install", str(tmp_path), "--out", str(tmp_path / "o"), *(a.format(plan=plan, fit=fit) for a in extra)]
    assert pair.main(argv) == 0


@pytest.mark.parametrize("plan_for,extra", [("mc2_01", ["--mission", "mc2_14"]), ("mc2_14", [])])
def test_complete_mission_refuses_a_plan_for_another_mission(tmp_path, monkeypatch, plan_for, extra):
    plan, _ = write_plan(tmp_path, [])
    plan.write_text(plan.read_text().replace("mc2_01", plan_for))
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("a game was started"))
    with pytest.raises(SystemExit) as exc:
        pair.main(["--install", ".", "--out", "o", "--complete-mission", "--orders-plan", str(plan), *extra])
    assert exc.value.code == 2


def test_compare_only_reads_mission_and_orders_from_the_verdict(tmp_path, monkeypatch):
    out = tmp_path / "o"
    for name in ("host", "client"):
        peer = out / "session" / name
        peer.mkdir(parents=True)
        body = MISSION_HEAD.replace("{mission}", "mc2_05").replace("|", "\n") + "".join(f"H {t} a b c d {t:x}\n" for t in range(1, 65))
        (peer / "session.trace").write_text(body)
        (peer / "stdout.log").write_text(CLEAN_BUILD)
    verdict = dict(peer_exit_codes=[0, 0], ticks_reached=[64, 64], cleanup_kill=[False, False], exit_wall_seconds=[1, 1],
                   events=[], faults=dict(dropped=0), errors=[], mission="mc2_05", orders="none")
    (out / "verdict.json").write_text(json.dumps(verdict))
    monkeypatch.setattr(pair, "run_pair", lambda args: pytest.fail("compare-only launched peers"))
    argv = ["--install", str(tmp_path), "--out", str(out), "--compare-only", "--ticks", "64"]
    assert pair.main(argv) == 0
    verdict["orders"] = "file"
    (out / "verdict.json").write_text(json.dumps(verdict))
    assert pair.main(argv) == 1
    del verdict["orders"]   # a --mission verdict from before r7 says nothing about its orders
    (out / "verdict.json").write_text(json.dumps(verdict))
    with pytest.raises(SystemExit) as exc:
        pair.main(argv)
    assert exc.value.code == 2
    verdict.update(orders="none", peer_exit_codes=[0, 3])   # an end race stays an end race when the folder is judged again (exit 4)
    (out / "verdict.json").write_text(json.dumps(verdict))
    with (out / "session" / "client" / "session.trace").open("a") as trace_file:
        trace_file.write("STOP MP peer disconnected\n")
    assert pair.main(argv) == 4


def test_runner_cutoff_stays_fail_for_a_dirty_build_or_a_finished_run(tmp_path):
    peers = peer_dirs(tmp_path, "", "")
    (peers[0] / "stdout.log").write_text(PHASES)
    load = dict(runner_error="LoadLimit: loading exceeded 600 s", cleanup_kill=[True, True], build=[["abc", False]] * 2)
    assert "last phase" in pair.runner_cutoff(load, peers, 0)
    assert pair.runner_cutoff(dict(load, build=[["abc", True]] * 2), peers, 0) is None
    play = dict(runner_error="PlayLimit: x", first_failure="runner: PlayLimit: x", last_tick_wall=[99.0, 99.0], ticks_reached=[1800, 1800], requested_ticks=1800)
    assert pair.runner_cutoff(play, peers, 100) is None   # every step done: a hang at exit is a FAIL
    assert pair.runner_cutoff(dict(play, ticks_reached=[900, 900]), peers, 100)


@pytest.mark.parametrize("case", ["green", "not-acted", "win-after-sec"])
def test_watch_hook_run_needs_the_receipt(tmp_path, monkeypatch, case):
    """242: with MC2_MP_WATCH_HOOK set the Linux verdict demands the hook's receipt (run_mp_loopback_proof.hook_receipt_errors):
    a hook that never acted, or a --win-after-sec mission that ends before the hook's echo step, fails."""
    monkeypatch.setenv(pair.HOOK_GATE, "1:attack:2")
    args = options(tmp_path, ticks=100, win_after_sec=2)
    peers = [tmp_path / "host", tmp_path / "client"]
    for slot, peer in enumerate(peers):
        trace(peer)
        (peer / "stdout.log").write_text("[SOAK] autowin: objectives forced\n")
        lines = [f"[MP_WATCH_HOOK v1] slot=1 local={slot} mode=attack tick=2 unnumbered=0 pick=131747 next_wid=298"]
        if slot and case != "not-acted":
            lines.append("[MP_WATCH_HOOK v1] attack part=513 target_part=131747 twid=33")
            lines.append("[MP_WATCH_HOOK v1] acted slot=1 mode=attack orders=2")
        if case != "win-after-sec":
            lines.append(f"[MP_WATCH_HOOK v1] local={slot} tick=62 next_wid=298")
        (peer / "stderr.log").write_text("\n".join(lines) + "\n")
    assert "MP_WATCH_HOOK" in pair.peer_command(args, peers[0], 0)[1]["MC2_DIAG_TAGS"]
    receipt = dict(events=[], cleanup_kill=[False, False], exit_wall_seconds=[1, 1], faults=dict(dropped=0))
    verdict = pair.evaluate_run(args, peers, [0, 0], [64, 64], receipt)
    assert verdict["result"] == ("PASS" if case == "green" else "FAIL"), verdict["errors"]
    want = {"not-acted": "never acted", "win-after-sec": "ended before the watch hook echo"}
    assert case not in want or want[case] in verdict["first_failing_line"]
