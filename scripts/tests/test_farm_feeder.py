"""farm_feeder: probe parsing, idle/busy/unreachable decisions, one job per host, caffeinate, rate limit, REFUSED, fault isolation.
Everything is a fake: no ssh, no process, no real ops dir, no job is ever started."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
import farm_feeder as ff  # noqa: E402
import watchdog as wd  # noqa: E402

NOW = 1_800_000_000.0
SHA = "a" * 40
SHA2 = "b" * 40
LAPTOP_IDLE = "UP\nEND\n"
LAPTOP_BUSY = "UP\nBUSY farm-job:x.running\nBUSY proc:mc2.exe\nEND\n"
MAC_IDLE = "UP\nCAFF=1\nFREE=40\nEND\n"


class FakeIO:
    def __init__(self, out=None, sha=SHA, gate=None, jobs=None):
        self.out = {"laptop": (0, LAPTOP_IDLE), "mac": (0, MAC_IDLE)}
        self.out.update(out or {})
        self.sha, self.gate, self.jobs = sha, gate, jobs or {}
        self.started, self.caff = [], 0

    def probe(self, host):
        return self.out[host]

    def origin_sha(self):
        return self.sha

    def pc_gate_running(self):
        return self.gate

    def job_state(self, name):
        return self.jobs.get(name)

    def mac_caffeinate(self):
        self.caff += 1
        return True

    def start(self, host, sha):
        self.started.append((host, sha))
        return True, f"{host}-job", f"cwfarm-{host}-{sha[:8]}"


def run(tmp_path, io, now=NOW, **kw):
    return ff.step(tmp_path, now, io, **kw)


def test_parse_probe():
    r = ff.parse_probe(LAPTOP_BUSY, "laptop")
    assert r["reach"] and r["busy"] == ["farm-job:x.running", "proc:mc2.exe"]
    assert not ff.parse_probe("UP\n", "laptop")["reach"]            # cut short = not trusted idle
    r = ff.parse_probe("UP\nCAFF=0\nFREE=3\nLASTRES aaaaaaaa PASS build=0\nEND\n", "mac")
    assert r["caff"] is False and r["busy"] == ["disk-low:3GB"] and r["lastres"].startswith("aaaaaaaa")


def test_idle_hosts_get_one_job_each(tmp_path):
    io = FakeIO()
    ok, txt = run(tmp_path, io)
    assert ok and io.started == [("laptop", SHA), ("mac", SHA)]
    assert len(txt.split("\n")) == 2
    st = ff.load(tmp_path / "state" / "farm.json")
    assert st["laptop"]["last_sha"] == SHA and st["mac"]["job"] == "cwfarm-mac-aaaaaaaa"
    s = (tmp_path / "state" / "farm-status.txt").read_text()
    assert "laptop busy" in s and "mac busy" in s and "aaaaaaa" in s


def test_busy_host_is_left_alone(tmp_path):
    io = FakeIO({"laptop": (0, LAPTOP_BUSY)})
    run(tmp_path, io)
    assert io.started == [("mac", SHA)]
    assert "laptop busy(farm-job:x.running,proc:mc2.exe)" in (tmp_path / "state" / "farm-status.txt").read_text()


def test_pc_side_laptop_gate_counts_as_busy(tmp_path):
    io = FakeIO(gate="laptop-gate-nightly")
    run(tmp_path, io)
    assert ("laptop", SHA) not in io.started


def test_unreachable_does_nothing(tmp_path):
    io = FakeIO({"laptop": (255, "ssh: connect timed out"), "mac": (None, "timed out after 40s")})
    ok, txt = run(tmp_path, io)
    assert ok is None and io.started == []
    assert "laptop unreachable" in (tmp_path / "state" / "farm-status.txt").read_text()


def test_same_sha_not_run_twice_new_sha_is(tmp_path):
    io = FakeIO()
    run(tmp_path, io)
    io.started.clear()
    run(tmp_path, io, now=NOW + 700)
    assert io.started == []
    io.sha = SHA2
    run(tmp_path, io, now=NOW + 1400)
    assert io.started == [("laptop", SHA2), ("mac", SHA2)]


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
    assert run(tmp_path, io) == (None, "") and io.started == []
    (tmp_path / "state" / "FARM-REFUSED").unlink()
    monkeypatch.setenv("MC2_CW_FARM", "0")
    assert run(tmp_path, io) == (None, "") and io.started == []


def test_caffeinate_reasserted_even_when_busy(tmp_path):
    io = FakeIO({"mac": (0, "UP\nCAFF=0\nFREE=40\nBUSY proc:ninja\nEND\n")})
    ok, txt = run(tmp_path, io)
    assert io.caff == 1 and "caffeinate" in txt and ("mac", SHA) not in io.started


def test_laptop_result_from_job_file(tmp_path):
    io = FakeIO()
    run(tmp_path, io)
    io.jobs["cwfarm-laptop-aaaaaaaa"] = {"state": "done", "rc": 0}
    run(tmp_path, io, now=NOW + 700)
    assert ff.load(tmp_path / "state" / "farm.json")["laptop"]["result"] == "PASS rc=0"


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
    assert ff.load(tmp_path / "state" / "farm.json")["laptop"]["attempts"][SHA] == ff.MAX_ATTEMPTS


def test_cannot_launch_writes_refused(tmp_path):
    io = FakeIO({"laptop": (0, LAPTOP_BUSY)})
    io.start = lambda h, s: (False, "mac-start could not launch: nope", None)
    ok, txt = run(tmp_path, io)
    assert (tmp_path / "state" / "FARM-REFUSED").exists() and "DISABLED" in txt


def test_host_fault_isolated(tmp_path):
    io = FakeIO()
    io.probe = lambda host: (_ for _ in ()).throw(RuntimeError("kaboom")) if host == "laptop" else (0, MAC_IDLE)
    ok, txt = run(tmp_path, io)
    assert ("mac", SHA) in io.started and "laptop pass failed" in txt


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
    (tmp_path / "state" / "farm-laptop.reserved").write_text("mc1-port (owner 12-14)", encoding="utf-8")
    io = FakeIO()
    ok, txt = run(tmp_path, io)
    assert io.started == [("mac", SHA)]
    s = (tmp_path / "state" / "farm-status.txt").read_text()
    assert "laptop reserved (mc1-port (owner 12-14))" in s and "mac busy" in s


def test_mac_start_flags_never_detached_console():
    """DETACHED_PROCESS makes Windows ignore CREATE_NO_WINDOW: py.exe's python child then opens a visible console (12-17)."""
    import importlib.util, pathlib
    p = pathlib.Path(__file__).resolve().parents[2] / "tools" / "ops" / "farm_feeder.py"
    spec = importlib.util.spec_from_file_location("farm_feeder_flags", p)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    assert m.NT_FLAGS & 0x08000000
    assert not m.NT_FLAGS & 0x00000008
