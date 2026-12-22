"""Offline refusal-proof regressions. No process launch, game, lease or GPU access."""
import importlib.util
import json
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture
def proof():
    path = ROOT / "scripts/run_mp_refused_join_proof.py"
    # A missing implementation is an assertion failure, never an import/collection failure on base.
    if not path.is_file():
        class MissingProof:
            def __getattr__(self, name):
                raise AssertionError("origin/main has no refused-join evaluator; its pair proof requires Ready/Start")
        return MissingProof()
    spec = importlib.util.spec_from_file_location("refused_join_proof", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def row(event, ms, message=""):
    return f"[COOP_UI] {event} ms={ms}" + (f" {message}" if message else "") + "\n"


def recorded(proof, *, kind="protocol", host_value=12, guest_value=11):
    if kind == "protocol":
        host_reason = ("A player with another game version tried to join. The game versions differ: "
                       f"this PC {host_value}, other PC {guest_value}.")
        guest_reason = proof.version_sentence(guest_value, host_value)
    else:
        host_reason = "A player tried to join. " + proof.option_sentence(host_value, guest_value)
        guest_reason = proof.option_sentence(guest_value, host_value)
    return [row("connection opened", 100, "role=host") + row("host notice", 2100, "handshake refused: " + host_reason)
            + row("player accepted", 9000),
            "[COOP_UI] Join 140 200\n" + row("connection opened", 2000, "role=guest")
            + row("guest reason", 2200, "handshake refused: " + guest_reason),
            row("connection opened", 8000, "role=guest") + row("player accepted", 9001)]


@pytest.mark.parametrize("kind,host,guest", [("protocol", 12, 11), ("protocol", 11, 12),
                                            ("option", True, False), ("option", False, True)])
def test_both_reasons_and_matching_rejoin(proof, kind, host, guest):
    result = proof.assess_refusal(*recorded(proof, kind=kind, host_value=host, guest_value=guest),
                                 kind=kind, host_value=host, guest_value=guest)
    assert result["listener_reused"]
    assert result["refusal_ms"] == {"host": 100, "guest": 200}
    assert "Ready" not in result["guest_reason"]


@pytest.mark.parametrize("slot,event", [(0, "host notice"), (1, "guest reason"),
                                        (0, "connection opened"), (1, "connection opened"),
                                        (0, "player accepted"), (2, "player accepted")])
def test_silence_cannot_pass(proof, slot, event):
    logs = recorded(proof)
    logs[slot] = "\n".join(line for line in logs[slot].splitlines() if f"] {event} " not in line)
    with pytest.raises(ValueError):
        proof.assess_refusal(*logs, kind="protocol", host_value=12, guest_value=11)


@pytest.mark.parametrize("slot,time", [(0, 7001), (1, 7001), (0, 1999), (1, 1999)])
def test_deadline_is_from_connection_open_not_join_click(proof, slot, time):
    logs = recorded(proof)
    logs[slot] = logs[slot].replace("ms=2100" if slot == 0 else "ms=2200", f"ms={time}")
    with pytest.raises(ValueError, match="five seconds"):
        proof.assess_refusal(*logs, kind="protocol", host_value=12, guest_value=11)


def test_exact_five_second_boundary_and_cold_loading(proof):
    logs = recorded(proof)
    logs[0] = logs[0].replace("ms=2100", "ms=7000")
    logs[1] = "cold loading for 80 seconds\n" + logs[1].replace("ms=2200", "ms=7000")
    assert proof.assess_refusal(*logs, kind="protocol", host_value=12, guest_value=11)["refusal_ms"] == dict(host=5000, guest=5000)


@pytest.mark.parametrize("edit", ["restarted", "wrong-number", "accepted-bad-guest", "rejoined-too-early"])
def test_invalid_evidence_is_rejected(proof, edit):
    logs = recorded(proof)
    if edit == "restarted":
        logs[0] += row("connection opened", 7500, "role=host")
    elif edit == "wrong-number":
        logs[1] = logs[1].replace("this PC 11", "this PC 1")
    elif edit == "accepted-bad-guest":
        logs[1] += row("player accepted", 2300)
    else:
        logs[2] = logs[2].replace("ms=8000", "ms=2000")
    with pytest.raises(ValueError):
        proof.assess_refusal(*logs, kind="protocol", host_value=12, guest_value=11)


def test_normal_failure_has_no_version_text(proof):
    host = row("player accepted", 100)
    guest = row("player accepted", 101) + row("guest reason", 200, "MP peer disconnected")
    assert proof.assess_ordinary(host, guest)["version_messages"] == 0
    for reason in ("The game versions differ: this PC 12, other PC 1.", "", "handshake refused: MP peer disconnected"):
        with pytest.raises(ValueError):
            proof.assess_ordinary(host, row("player accepted", 101) + row("guest reason", 200, reason))
    with pytest.raises(ValueError):
        proof.assess_ordinary("", guest)


@pytest.mark.parametrize("value", [False, True])
def test_option_override_requires_a_real_single_row(proof, value):
    source = "[Render]\nb CpuPhongRetire = TRUE\nb Grass = TRUE\n"
    edited = proof.with_option(source, value)
    assert f"b CpuPhongRetire = {'TRUE' if value else 'FALSE'}" in edited
    assert "b Grass = TRUE" in edited
    for bad in ("[Render]\n", source + "b CpuPhongRetire = FALSE\n"):
        with pytest.raises(ValueError, match="exactly one"):
            proof.with_option(bad, value)


def write_recording(proof, root):
    for name, text in zip(("host", "guest", "matching"), recorded(proof)):
        peer = root / name
        peer.mkdir()
        (peer / "stderr.log").write_text(text, encoding="utf-8")
        (peer / "session.trace").write_text("" if name == "guest" else "".join(
            f"H {tick} aa bb cc dd ee\n" for tick in range(1, 901)), encoding="utf-8")


def test_full_recording_needs_900_equal_steps_and_no_refused_simulation(proof, tmp_path):
    write_recording(proof, tmp_path)
    assert proof.evaluate(tmp_path, kind="protocol", host_value=12, guest_value=11)["equal_ticks"] == 900
    guest = tmp_path / "guest/session.trace"
    guest.write_text("H 1 aa bb cc dd ee\n", encoding="utf-8")
    with pytest.raises(ValueError, match="refused guest"):
        proof.evaluate(tmp_path, kind="protocol", host_value=12, guest_value=11)
    guest.write_text("", encoding="utf-8")
    matching = tmp_path / "matching/session.trace"
    matching.write_text(matching.read_text().replace("H 450 aa", "H 450 ff"), encoding="utf-8")
    with pytest.raises(ValueError, match="divergent"):
        proof.evaluate(tmp_path, kind="protocol", host_value=12, guest_value=11)
    matching.write_text("H 1 aa bb cc dd ee\n", encoding="utf-8")
    with pytest.raises(ValueError, match="incomplete"):
        proof.evaluate(tmp_path, kind="protocol", host_value=12, guest_value=11)


def test_joining_driver_never_clicks_ready(proof, tmp_path):
    peers = [tmp_path / "host", tmp_path / "guest"]
    for peer in peers:
        peer.mkdir()
        (peer / "stderr.log").write_text("[COOP_UI] Ready 200 250\n[COOP_UI] Start 210 260\n", encoding="utf-8")
        (peer / "lobby.script").write_text("", encoding="utf-8")
    driver = proof.JoiningDriver(peers)
    driver.steps = [2, 2]
    for _ in range(3):
        driver.pump()
    assert driver.steps == [2, 2]
    assert driver.actions == []
    assert all(not (peer / "lobby.script").read_text() for peer in peers)


def test_test_protocol_gate_is_registered_and_default_inert():
    table = json.loads((ROOT / "Gates/gate_table.json").read_text(encoding="utf-8"))
    row = next((row for row in table["gates"] if row["name"] == "MC2_MP_TEST_PROTOCOL"), None)
    assert row is not None, "no registered per-session protocol test override on origin/main"
    assert row["kind"] == "String" and row["default"] == ""
    assert row["smokePassthrough"] and row["verified"]


def test_join_waits_for_actual_listener_after_host_cold_reads(proof, tmp_path):
    peers = [tmp_path / "host", tmp_path / "guest"]
    for peer in peers:
        peer.mkdir()
        (peer / "lobby.script").write_text("", encoding="utf-8")
    (peers[0] / "stderr.log").write_text("[COOP_UI] Listening 0 0\n", encoding="utf-8")
    (peers[1] / "stderr.log").write_text("[COOP_UI] Join 140 200\n", encoding="utf-8")
    driver = proof.JoiningDriver(peers)
    driver.steps = [2, 1]
    driver.pump()
    assert driver.steps == [2, 1]
    assert not (peers[1] / "lobby.script").read_text()
    (peers[0] / "stderr.log").write_text(row("connection opened", 100, "role=host"), encoding="utf-8")
    driver.pump()
    assert driver.steps == [2, 2]
    assert "click 140.0 200.0" in (peers[1] / "lobby.script").read_text()


@pytest.mark.parametrize("startup_failure", [False, True])
def test_runner_reuses_host_restores_override_and_cleans_before_lease_release(proof, tmp_path, monkeypatch, startup_failure):
    from types import SimpleNamespace

    calls, lifecycle, processes = [], [], []
    logs = recorded(proof)
    monkeypatch.setenv("MC2_MP_TEST_PROTOCOL", "99")
    monkeypatch.setattr(proof.base.deploy_lease, "acquire_lease", lambda *a, **k: lifecycle.append("acquire"))
    monkeypatch.setattr(proof.base.deploy_lease, "release_lease", lambda *a, **k: lifecycle.append("release"))

    class Process:
        def __init__(self, name):
            self.name, self.returncode, self.pid = name, None, len(processes) + 1

        def poll(self):
            return self.returncode

        def kill(self):
            lifecycle.append("kill " + self.name)
            self.returncode = -1

        def wait(self):
            assert self.returncode is not None
            lifecycle.append("wait " + self.name)
            return self.returncode

    def start(install, directory, slot, *a, **k):
        peer = Path(directory)
        calls.append((peer.name, slot, proof.os.environ["MC2_MP_TEST_PROTOCOL"]))
        if startup_failure and slot == 1:
            raise OSError("fixture launcher failed")
        proc = Process(peer.name)
        processes.append(proc)
        if peer.name == "host":
            (peer / "stderr.log").write_text(row("connection opened", 100, "role=host"), encoding="utf-8")
        elif peer.name == "guest":
            (peer.parent / "host/stderr.log").write_text(logs[0].split(row("player accepted", 9000))[0], encoding="utf-8")
            (peer / "stderr.log").write_text(logs[1], encoding="utf-8")
            proc.returncode = 3
        else:
            (peer.parent / "host/stderr.log").write_text(logs[0] + "[SHUTDOWN] audio end\n", encoding="utf-8")
            (peer / "stderr.log").write_text(logs[2] + "[SHUTDOWN] audio end\n", encoding="utf-8")
            trace = "".join(f"H {tick} aa bb cc dd ee\n" for tick in range(1, 901))
            (peer.parent / "host/session.trace").write_text(trace, encoding="utf-8")
            (peer / "session.trace").write_text(trace, encoding="utf-8")
            proc.returncode = processes[0].returncode = 0
        return proc

    monkeypatch.setattr(proof.base, "peer_start", start)
    args = SimpleNamespace(mode="cli", install=tmp_path, client_install=tmp_path, timeout=20,
                           port=23460, ticks=900, kind="protocol", ordinary=False, normal_version=12)
    result = proof.run_cell(args, tmp_path / "proof", 12, 11)
    assert proof.os.environ["MC2_MP_TEST_PROTOCOL"] == "99"
    assert result["result"] == ("FAIL" if startup_failure else "PASS")
    assert calls == ([("host", 0, "12"), ("guest", 1, "11")] if startup_failure else
                     [("host", 0, "12"), ("guest", 1, "11"), ("matching", 1, "12")])
    assert lifecycle[-1] == "release"
    if startup_failure:
        assert lifecycle.index("kill host") < lifecycle.index("release")
    else:
        assert result["equal_ticks"] == 900
        assert result["listener_reused"]
