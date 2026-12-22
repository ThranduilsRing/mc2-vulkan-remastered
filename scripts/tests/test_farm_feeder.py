"""farm_feeder: probe parsing, idle/busy/unreachable decisions, one job per host, caffeinate, rate limit, REFUSED, fault isolation, the laptop
retirement (owner 12-16 08:05: LAPTOP = MC1 PORT ONLY) and the 12-17 off-switch leak (a tmp-ops pass started real laptop/Mac jobs).
Everything is a fake: no ssh, no process, no real ops dir, no job is ever started."""
import os
import sys
from pathlib import Path

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
sys.path.insert(0, os.path.join(ROOT, "tools", "claudewatch"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import farm_feeder as ff  # noqa: E402
import watchdog as wd  # noqa: E402

NOW = 1_800_000_000.0
SHA = "a" * 40
SHA2 = "b" * 40
MAC_IDLE = "UP\nCAFF=1\nFREE=40\nEND\n"


@pytest.fixture(autouse=True)
def _live_ops_is_tmp(monkeypatch, tmp_path):
    """The live-ops off switch (OPS_DEFAULT) points at a private dir: the real A:/Games/mc2-ops FARM-REFUSED never decides a fixture."""
    monkeypatch.setattr(ff, "OPS_DEFAULT", str(tmp_path / "live-ops"))
    monkeypatch.delenv("MC2_CW_FARM", raising=False)


class FakeIO:
    def __init__(self, out=None, sha=SHA):
        self.out = {"mac": (0, MAC_IDLE)}
        self.out.update(out or {})
        self.sha = sha
        self.started, self.caff, self.probed = [], 0, []

    def probe(self, host):
        self.probed.append(host)
        return self.out[host]

    def origin_sha(self):
        return self.sha

    def mac_caffeinate(self):
        self.caff += 1
        return True

    def start(self, host, sha):
        self.started.append((host, sha))
        return True, f"{host}-job", f"cwfarm-{host}-{sha[:8]}"


def run(tmp_path, io, now=NOW, **kw):
    return ff.step(tmp_path, now, io, **kw)


def real_io():
    io = ff.Real(console_child=None, py=["python"], pid_alive=lambda pid: False)
    io.key = "k"
    io._run = lambda *a, **k: pytest.fail("a refused farm action ran a command")
    return io


def test_parse_probe():
    r = ff.parse_probe("UP\nCAFF=0\nFREE=3\nBUSY proc:ninja\nEND\n", "mac")
    assert r["reach"] and r["caff"] is False and r["free"] == 3 and "proc:ninja" in r["busy"] and "disk-low:3GB" in r["busy"]
    assert not ff.parse_probe("UP\n", "mac")["reach"]            # cut short = not trusted idle


def test_idle_mac_gets_one_job_and_the_laptop_is_never_touched(tmp_path):
    io = FakeIO()
    ok, txt = run(tmp_path, io)
    assert ok and io.started == [("mac", SHA)] and io.probed == ["mac"]
    st = ff.load(tmp_path / "state" / "farm.json")
    assert st["mac"]["job"] == "cwfarm-mac-aaaaaaaa" and "laptop" not in st
    s = (tmp_path / "state" / "farm-status.txt").read_text()
    assert "mac busy" in s and "laptop retired" in s and "MC1 PORT ONLY" in s


def test_laptop_is_never_a_farm_host():
    """Owner 12-16 08:05: LAPTOP = MC1 PORT ONLY. The pass never lists it, and it has no farm address."""
    assert "laptop" not in ff.HOSTS and "laptop" in ff.FORBIDDEN_HOSTS
    with pytest.raises(ff.FarmRefused):
        ff.host_addr("laptop")


def test_real_start_of_the_laptop_is_refused_with_an_alarm(monkeypatch):
    """Outside a test (no PYTEST_CURRENT_TEST) a laptop start/probe raises FarmRefused and writes the farm_refused guard alarm."""
    monkeypatch.delenv("PYTEST_CURRENT_TEST", raising=False)
    io = real_io()
    for call in (lambda: io.start("laptop", SHA), lambda: io.probe("laptop")):
        with pytest.raises(ff.FarmRefused, match="MC1 PORT ONLY"):
            call()
    alarm = Path(ff.OPS_DEFAULT) / "state" / "guard-alarms" / "farm_refused.json"
    assert alarm.exists() and "laptop" in alarm.read_text(encoding="utf-8")
    assert "GUARD FARM_REFUSED" in (Path(ff.OPS_DEFAULT) / "W135-queue.txt").read_text(encoding="utf-8")
    assert "farm_refused" in wd.GUARD_ALARMS    # the watchdog turns it into an ALARM in NOW


def test_tests_never_reach_a_real_farm_host():
    """12-16/12-17: test_claudewatch tick tests ran the real farm pass in a tmp ops dir and started laptop nightlies / Mac transfers."""
    assert os.environ.get("PYTEST_CURRENT_TEST")
    io = real_io()
    for call in (lambda: io.probe("mac"), lambda: io.start("mac", SHA), lambda: io.mac_caffeinate(), lambda: ff.mac_start(SHA, io=io)):
        with pytest.raises(ff.FarmRefused, match="test never reaches"):
            call()


@pytest.mark.parametrize("switch", ["live-file", "env-off", "env-0"])
def test_live_off_switch_stops_real_actions_whatever_ops_dir_the_pass_got(tmp_path, monkeypatch, switch):
    """FARM-REFUSED in the LIVE ops dir (or MC2_CW_FARM=off) stops Real probe/start/mac-start even when the pass runs with another ops dir."""
    monkeypatch.delenv("PYTEST_CURRENT_TEST", raising=False)
    if switch == "live-file":
        (Path(ff.OPS_DEFAULT) / "state").mkdir(parents=True)
        (Path(ff.OPS_DEFAULT) / "state" / "FARM-REFUSED").write_text("x")
    else:
        monkeypatch.setenv("MC2_CW_FARM", "off" if switch == "env-off" else "0")
    io = real_io()
    for call in (lambda: io.probe("mac"), lambda: io.start("mac", SHA), lambda: ff.mac_start(SHA, io=io)):
        with pytest.raises(ff.FarmRefused, match="farm is off"):
            call()
    if switch == "live-file":   # the leak shape: a pass with its own ops dir (no FARM-REFUSED there) still starts nothing
        assert ff.step(tmp_path / "other-ops", NOW, io) == (None, "")
        assert not (tmp_path / "other-ops" / "state" / "farm.json").exists()


def test_service_act_farm_honours_the_switches(tmp_path, monkeypatch):
    """The service path (watchdog.act_farm -> farm_feeder.step with the live ops dir) returns early on FARM-REFUSED and on MC2_CW_FARM=off."""
    p = wd.Paths(tmp_path)
    p.state.mkdir(parents=True, exist_ok=True)
    (p.state / "FARM-REFUSED").write_text("x")
    io = FakeIO()
    monkeypatch.setattr(ff, "Real", lambda **k: io)
    assert wd.act_farm(p, NOW) == (None, "") and io.probed == []
    (p.state / "FARM-REFUSED").unlink()
    monkeypatch.setenv("MC2_CW_FARM", "off")
    assert wd.act_farm(p, NOW) == (None, "") and io.probed == []


def test_claudewatch_tick_never_runs_the_real_farm(tmp_path, monkeypatch):
    """The 12-17 leak itself: Watch(tmp).tick() wires the real act_farm. Under pytest the real io refuses, so nothing is probed or started."""
    import claudewatch as cw
    import proof_gc
    from test_watchdog import readings
    monkeypatch.setattr(wd, "run", lambda argv, timeout, cwd=None: (0, ""))
    monkeypatch.setattr(proof_gc, "_spawn_detached", lambda argv: type("P", (), {"pid": 1})())
    monkeypatch.setattr(wd, "act_dispatch", lambda p, now, rd: (None, ""))
    monkeypatch.setattr(wd, "act_usage", lambda p, now: ([], []))
    ran = []
    monkeypatch.setattr(ff.Real, "_run", lambda self, *a, **k: ran.append(a) or (0, ""))
    w = cw.Watch(str(tmp_path), notifier=lambda l: None)
    monkeypatch.setattr(w, "readings", lambda now: readings(now=now))
    w.tick(now=NOW)
    assert not [a for a in ran if a[0][0] in ("ssh", "scp")]   # git rev-parse of origin/main may run; no host is ever reached


def test_unreachable_does_nothing(tmp_path):
    io = FakeIO({"mac": (None, "timed out after 40s")})
    assert run(tmp_path, io) == (None, "") and io.started == []
    assert "mac unreachable" in (tmp_path / "state" / "farm-status.txt").read_text()


def test_same_sha_not_run_twice_new_sha_is(tmp_path):
    io = FakeIO()
    run(tmp_path, io)
    run(tmp_path, io, now=NOW + 700)
    assert io.started == [("mac", SHA)]
    io.sha = SHA2
    run(tmp_path, io, now=NOW + 1400)
    assert io.started == [("mac", SHA), ("mac", SHA2)]


def test_rate_limit_lease(tmp_path):
    io = FakeIO()
    run(tmp_path, io)
    io2 = FakeIO(sha=SHA2)
    assert run(tmp_path, io2, now=NOW + 300) == (None, "") and io2.started == []
    run(tmp_path, io2, now=NOW + 601)
    assert io2.started


def test_refused_and_env_off(tmp_path, monkeypatch):
    (tmp_path / "state").mkdir()
    (tmp_path / "state" / "FARM-REFUSED").write_text("x")
    io = FakeIO()
    assert run(tmp_path, io) == (None, "") and io.started == [] and io.probed == []
    (tmp_path / "state" / "FARM-REFUSED").unlink()
    for v in ("0", "off", "no", "false"):
        monkeypatch.setenv("MC2_CW_FARM", v)
        assert run(tmp_path, io) == (None, "") and io.started == [] and io.probed == []


def test_caffeinate_reasserted_even_when_busy(tmp_path):
    io = FakeIO({"mac": (0, "UP\nCAFF=0\nFREE=40\nBUSY proc:ninja\nEND\n")})
    ok, txt = run(tmp_path, io)
    assert io.caff == 1 and "caffeinate" in txt and io.started == []


def test_mac_result_from_lastres(tmp_path):
    io = FakeIO()
    run(tmp_path, io)
    io.out["mac"] = (0, "UP\nCAFF=1\nFREE=40\nLASTRES aaaaaaaa PASS build=0 direct=0 menu=0\nEND\n")
    run(tmp_path, io, now=NOW + 700)
    assert ff.load(tmp_path / "state" / "farm.json")["mac"]["result"].startswith("PASS")


def test_failed_start_bounded_attempts(tmp_path):
    io = FakeIO()
    io.start = lambda h, s: (False, "boom", None)
    for i in range(5):
        run(tmp_path, io, now=NOW + 700 * i)
    assert ff.load(tmp_path / "state" / "farm.json")["mac"]["attempts"][SHA] == ff.MAX_ATTEMPTS


def test_cannot_launch_writes_refused(tmp_path):
    io = FakeIO()
    io.start = lambda h, s: (False, "mac-start could not launch: nope", None)
    ok, txt = run(tmp_path, io)
    assert (tmp_path / "state" / "FARM-REFUSED").exists() and "DISABLED" in txt


def test_host_fault_isolated(tmp_path):
    io = FakeIO()
    io.probe = lambda host: (_ for _ in ()).throw(RuntimeError("kaboom"))
    ok, txt = run(tmp_path, io)
    assert io.started == [] and "mac pass failed" in txt


def test_dry_starts_nothing(tmp_path):
    io = FakeIO()
    ok, txt = run(tmp_path, io, dry=True)
    assert io.started == [] and "DRY" in txt and not (tmp_path / "state" / "farm.json").exists()


def test_act_farm_wrapper_never_raises(tmp_path):
    p = wd.Paths(tmp_path)

    def bad(ops, now):
        raise OSError("disk gone")
    ok, txt = wd.act_farm(p, NOW, step=bad)
    assert ok is False and "farm feeder failed" in txt
    assert wd.act_farm(p, NOW, step=lambda ops, now: (None, "")) == (None, "")


def test_reserved_host_is_skipped(tmp_path):
    (tmp_path / "state").mkdir(parents=True, exist_ok=True)
    (tmp_path / "state" / "farm-mac.reserved").write_text("perf lane (owner 12-14)", encoding="utf-8")
    io = FakeIO()
    assert run(tmp_path, io) == (None, "") and io.started == [] and io.probed == []
    assert "mac reserved (perf lane (owner 12-14))" in (tmp_path / "state" / "farm-status.txt").read_text()


def test_mac_start_clears_stale_bundle_locks_and_uses_a_per_run_name(tmp_path, monkeypatch):
    """12-17: 188 mac-start runs failed on a stale <bundle>.lock left by a killed run; a single-flight mac-start clears earlier bundles/locks."""
    monkeypatch.setenv("MC2_LANE_SCRATCH", str(tmp_path / "farm"))
    (tmp_path / "farm").mkdir()
    (tmp_path / "farm" / "farm-mac-aaaaaaaa.bundle.lock").write_bytes(b"x")
    (tmp_path / "farm" / "farm-mac-bbbbbbbb.bundle").write_bytes(b"x")
    monkeypatch.setattr(ff, "real_guard", lambda host, what: None)
    seen = []
    io = type("IO", (), {"key": "k", "_run": lambda self, argv, timeout, **k: seen.append(argv) or (1, "stop here")})()
    assert ff.mac_start(SHA, io=io) == 1
    assert not list((tmp_path / "farm").glob("farm-mac-*"))
    out = seen[0][seen[0].index("create") + 1]
    assert out.endswith(f"-{os.getpid()}.bundle") and "aaaaaaaa" in out


def test_mac_start_flags_never_detached_console():
    """DETACHED_PROCESS makes Windows ignore CREATE_NO_WINDOW: py.exe's python child then opens a visible console (12-17)."""
    import importlib.util, pathlib
    p = pathlib.Path(__file__).resolve().parents[2] / "tools" / "ops" / "farm_feeder.py"
    spec = importlib.util.spec_from_file_location("farm_feeder_flags", p)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    assert m.NT_FLAGS & 0x08000000
    assert not m.NT_FLAGS & 0x00000008


def test_a_failed_mac_start_child_is_retried_even_when_it_beat_the_parent_save(monkeypatch):
    """Astra #129: the mac-start child cleared last_sha in farm.json before the parent saved last_sha=sha; the parent's save won and
    every later pass skipped the sha although no remote job ever started."""
    ops = Path(ff.OPS_DEFAULT)
    monkeypatch.setattr(ff, "mac_start", lambda sha, io=None: 1)
    io = FakeIO()

    def start_child_fails_first(host, sha):
        io.started.append((host, sha))
        assert ff.main(["mac-start", sha]) == 1   # the detached child finishes before the parent's save
        return True, f"{host}-job", f"cwfarm-{host}-{sha[:8]}"
    io.start = start_child_fails_first
    ff.step(ops, NOW, io)
    ff.step(ops, NOW + 700, io)
    assert io.started == [("mac", SHA), ("mac", SHA)]


def test_off_switch_set_during_the_transfer_stops_the_remote_launch(tmp_path, monkeypatch):
    """Astra #130: FARM-REFUSED created during bundle creation or the 30 min scp still let mac-start launch the remote job."""
    monkeypatch.setenv("MC2_LANE_SCRATCH", str(tmp_path / "farm"))

    def guard(host, what):
        if ff.off_reason():
            raise ff.FarmRefused(f"farm {what} {host} refused: farm is off")
    monkeypatch.setattr(ff, "real_guard", guard)
    remote = []

    def fake_run(self, argv, timeout, input=None, **k):
        if "bundle" in argv:
            (Path(ff.OPS_DEFAULT) / "state").mkdir(parents=True, exist_ok=True)
            (Path(ff.OPS_DEFAULT) / "state" / "FARM-REFUSED").write_text("owner off")   # switched off mid-transfer
            return 0, ""
        remote.append(input or argv)
        return 0, "OK STARTED"
    io = type("IO", (), {"key": "k", "_run": fake_run, "ssh_argv": lambda self, h: ["ssh", h]})()
    with pytest.raises(ff.FarmRefused):
        ff.mac_start(SHA, io=io)
    assert remote == []
