"""laptop_gate laptop-only mode and port-smoke profile; merge_gate keeps the whole ab.py compare output (RCA 12-14 fixes 1, 2, 4)."""
import json
import sys
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import laptop_gate  # noqa: E402
import merge_gate  # noqa: E402

import pytest  # noqa: E402


@pytest.fixture(autouse=True)
def _nightly_opted_in(monkeypatch):
    """These tests exercise the nightly path itself: opt in in-process only (no env, no flag file, so no child inherits it).
    The hard-off guard has its own tests in test_nightly_guard.py."""
    import nightly_guard
    monkeypatch.setattr(nightly_guard, "check", lambda who, ops=None: 0)


def _ssh_fails(monkeypatch, stderr="Connection timed out"):
    calls = []

    def fake(argv, **k):
        calls.append(argv)
        return SimpleNamespace(returncode=255, stdout="", stderr=stderr)
    monkeypatch.setattr(laptop_gate.subprocess, "run", fake)
    return calls


def test_probe_retries_and_keeps_ssh_stderr(monkeypatch):
    calls = _ssh_fails(monkeypatch)
    ok, detail = laptop_gate.laptop_probe(tries=3, sleep=lambda s: None)
    assert not ok and len(calls) == 3
    assert "rc=255" in detail and "Connection timed out" in detail


def test_probe_succeeds_on_a_later_try(monkeypatch):
    rcs = iter([255, 255, 0])
    monkeypatch.setattr(laptop_gate.subprocess, "run", lambda *a, **k: SimpleNamespace(returncode=next(rcs), stdout="", stderr="x"))
    assert laptop_gate.laptop_probe(tries=3, sleep=lambda s: None) == (True, "")


def test_laptop_only_nightly_is_refused_with_an_alarm(monkeypatch, tmp_path):
    """Owner 12-16 08:05: LAPTOP = MC1 PORT ONLY. The old farm mode (nightly --laptop-only) refuses: exit INFRA_RC, guard alarm
    laptop_mc2_refused, no ssh probe, no PC gate."""
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(tmp_path))
    boom = lambda *a, **k: (_ for _ in ()).throw(AssertionError("reached ssh or a gate"))  # noqa: E731
    for name in ("pc_nightly", "pc_main", "laptop_probe", "laptop_reachable"):
        monkeypatch.setattr(laptop_gate, name, boom)
    monkeypatch.setattr(laptop_gate.subprocess, "run", boom)
    for gate_args in (["--nightly"], ["--weekly"]):
        assert laptop_gate.nightly(SimpleNamespace(window="nightly-x", gate_args=gate_args, laptop_only=True)) == laptop_gate.INFRA_RC
    alarm = json.loads((tmp_path / "state" / "guard-alarms" / "laptop_mc2_refused.json").read_text(encoding="utf-8"))
    assert len(alarm["hits"]) == 2 and "MC1 PORT ONLY" in alarm["detail"]
    assert "GUARD LAPTOP_MC2_REFUSED" in (tmp_path / "W135-queue.txt").read_text(encoding="utf-8")


def test_default_nightly_runs_on_the_pc_even_when_the_laptop_answers(monkeypatch):
    monkeypatch.setattr(laptop_gate, "laptop_probe", lambda *a, **k: (True, "up"))
    monkeypatch.setattr(laptop_gate, "laptop_reachable", lambda *a, **k: True)
    monkeypatch.setattr(laptop_gate, "pc_main", lambda *a, **k: (_ for _ in ()).throw(AssertionError("laptop gate started")))
    monkeypatch.setattr(laptop_gate, "pc_nightly", lambda w, weekly, dry=False: "pc")
    assert laptop_gate.nightly(SimpleNamespace(window="nightly-x", gate_args=[])) == "pc"


def test_env_selects_laptop_only(monkeypatch):
    monkeypatch.setenv("MC2_LAPTOP_ONLY", "1")
    assert laptop_gate.laptop_only(SimpleNamespace())


def test_farm_feeder_never_starts_a_laptop_job():
    """Owner 12-16 08:05: LAPTOP = MC1 PORT ONLY. The farm feeder has no laptop job at all (12-17 12:44 one still ran)."""
    src = (ROOT / "tools/ops/farm_feeder.py").read_text(encoding="utf-8")
    assert "laptop_gate.py" not in src and '"nightly", "--laptop-only"' not in src


def test_port_smoke_verdict():
    assert laptop_gate.port_smoke_verdict([("build", True, "")])["verdict"] == "PASS"
    assert laptop_gate.port_smoke_verdict([("infra:gpu", False, "x")])["verdict"] == "INFRA"
    v = laptop_gate.port_smoke_verdict([("infra:gpu", False, "x"), ("validation", False, "y")])
    assert v["verdict"] == "FAIL" and v["failed"] == ["infra:gpu", "validation"]


def test_png_nonblank(tmp_path):
    from PIL import Image
    import random
    flat = tmp_path / "flat.png"
    Image.new("RGB", (400, 400), (0, 0, 0)).save(flat)
    assert not laptop_gate.png_nonblank(flat)[0]
    noisy = tmp_path / "noisy.png"
    rnd = random.Random(1)
    im = Image.new("RGB", (200, 200))
    im.putdata([(rnd.randrange(256), rnd.randrange(256), rnd.randrange(256)) for _ in range(200 * 200)])
    im.save(noisy)
    assert laptop_gate.png_nonblank(noisy)[0]
    assert not laptop_gate.png_nonblank(tmp_path / "missing.png")[0]


def test_compare_output_keeps_every_ab_row():
    """ab.py's 20-line table was cut to the last 8 lines: the first bookmark read 'no compare row' (RCA 12-14 fix 4)."""
    assert "ab.py" in merge_gate.FULL_OUTPUT_COMMANDS
    table = "\n".join(["bookmark | FLIP mean | FLIP p99 | MAD | %>24"] + [f"bm{i} | 0.01 | 0.02 | 0.001 | 0.0" for i in range(20)])
    assert merge_gate.mad_flags(table, expected=["bm0", "bm19"]) == []
    assert merge_gate.mad_flags("\n".join(table.splitlines()[-8:]), expected=["bm0"]) == ["bm0=no compare row"]


def test_run_child_passes_full_output_for_ab(monkeypatch):
    seen = {}
    monkeypatch.setattr(merge_gate, "run_logged", lambda cwd, command, env=None, full_output=False: seen.setdefault("full", full_output))
    merge_gate.run_child(["py", "tools/visual_verify/ab.py", "--compare-only", "a", "b"], ".", {})
    assert seen["full"] is True
    seen.clear()
    merge_gate.run_child(["py", "scripts/run_smoke.py"], ".", {})
    assert seen["full"] is False


def test_validation_regex_ignores_the_canary():
    rx = laptop_gate.VALIDATION_RX
    assert not rx.search('[VK_VALIDATION v1] severity=info id=canary_fired text="VUID-VkBufferCreateInfo-size-00912"')
    assert not rx.search('[VK_VALIDATION v1] severity=warning id=WARNING-Shader-OutputNotConsumed text="x"')
    assert rx.search('[VK_VALIDATION v1] severity=error id=VUID-vkResetCommandPool-commandPool-00040 text="x"')


def test_port_stage_files_and_extract(tmp_path):
    import tarfile
    root, dst = tmp_path / "src", tmp_path / "dst"
    src = root / "data" / "missions"
    dst.mkdir()
    (src / "warriors").mkdir(parents=True)
    (src / "warriors" / "mc1_attackbrain.abl").write_bytes(b"b")
    for n in ("mc1_0101.fit", "mc1_0101.pak", "mc1_0101.abl", "mc1_0102.fit", "mc1_1_1act.abi", "mc2_01.fit"):
        (src / n).write_bytes(b"x" + n.encode())
    stems, names = laptop_gate.port_stage_files(src, ["mc1_0101"])
    assert stems == ["mc1_0101"]
    assert names == ["data/missions/" + n for n in ("mc1_0101.abl", "mc1_0101.fit", "mc1_0101.pak", "mc1_1_1act.abi", "warriors/mc1_attackbrain.abl")]
    assert laptop_gate.port_stage_files(src, ["all"])[0] == ["mc1_0101", "mc1_0102"]
    try:
        laptop_gate.port_stage_files(src, ["mc1_9999"])
        raise AssertionError("missing stem must exit")
    except SystemExit:
        pass
    tar = tmp_path / "s.tar"
    with tarfile.open(tar, "w") as t:
        for n in names:
            t.add(root / n, arcname=n)
        t.add(src / "mc2_01.fit", arcname="data/missions/../evil.fit")
    out = dst / "data" / "missions"
    out.mkdir(parents=True)
    (out / "mc1_0101.fit").write_bytes(b"old")
    assert laptop_gate.port_stage_extract(tar, dst) == 5
    assert (out / "warriors" / "mc1_attackbrain.abl").is_file()
    assert (out / "mc1_0101.fit").read_bytes() == b"xmc1_0101.fit" and not (dst / "data" / "evil.fit").exists()
