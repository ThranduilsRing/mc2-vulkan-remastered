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


def test_laptop_only_never_falls_back_to_the_pc(monkeypatch, tmp_path):
    _ssh_fails(monkeypatch, "Permission denied (publickey)")
    monkeypatch.setattr(laptop_gate, "PROOFS", tmp_path / "laptop-gate")
    monkeypatch.setattr(laptop_gate.time, "sleep", lambda s: None)
    monkeypatch.setattr(laptop_gate, "pc_nightly", lambda *a, **k: (_ for _ in ()).throw(AssertionError("PC fallback started")))
    monkeypatch.setattr(laptop_gate, "pc_main", lambda *a, **k: (_ for _ in ()).throw(AssertionError("gate started")))
    monkeypatch.setattr(laptop_gate, "laptop_probe", lambda timeout_s=10, tries=1, **k: (False, "ssh rc=255: Permission denied (publickey)"))
    args = SimpleNamespace(window="nightly-x", gate_args=["--nightly"], laptop_only=True)
    assert laptop_gate.nightly(args) == laptop_gate.INFRA_RC
    v = json.loads((tmp_path / "merge-gate" / "nightly-x" / "gate-verdict.json").read_text())
    assert v["verdict"] == "INFRA" and "Permission denied" in v["reason"] and "not a gate FAIL" in v["reason"]


def test_default_nightly_still_falls_back(monkeypatch):
    monkeypatch.setattr(laptop_gate, "laptop_probe", lambda *a, **k: (False, "down"))
    monkeypatch.setattr(laptop_gate, "pc_nightly", lambda w, weekly, dry=False: "pc")
    assert laptop_gate.nightly(SimpleNamespace(window="nightly-x", gate_args=[])) == "pc"


def test_env_selects_laptop_only(monkeypatch):
    monkeypatch.setenv("MC2_LAPTOP_ONLY", "1")
    assert laptop_gate.laptop_only(SimpleNamespace())


def test_farm_feeder_starts_the_laptop_job_laptop_only():
    assert '"nightly", "--laptop-only"' in (ROOT / "tools/ops/farm_feeder.py").read_text(encoding="utf-8")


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
    src, dst = tmp_path / "src", tmp_path / "dst"
    src.mkdir(); dst.mkdir()
    (src / "warriors").mkdir()
    (src / "warriors" / "mc1_attackbrain.abl").write_bytes(b"b")
    for n in ("mc1_0101.fit", "mc1_0101.pak", "mc1_0101.abl", "mc1_0102.fit", "mc1_1_1act.abi", "mc2_01.fit"):
        (src / n).write_bytes(b"x" + n.encode())
    stems, names = laptop_gate.port_stage_files(src, ["mc1_0101"])
    assert stems == ["mc1_0101"]
    assert names == ["mc1_0101.abl", "mc1_0101.fit", "mc1_0101.pak", "mc1_1_1act.abi", "warriors/mc1_attackbrain.abl"]
    assert laptop_gate.port_stage_files(src, ["all"])[0] == ["mc1_0101", "mc1_0102"]
    try:
        laptop_gate.port_stage_files(src, ["mc1_9999"])
        raise AssertionError("missing stem must exit")
    except SystemExit:
        pass
    tar = tmp_path / "s.tar"
    with tarfile.open(tar, "w") as t:
        for n in names:
            t.add(src / n, arcname=n)
        t.add(src / "mc2_01.fit", arcname="sub/../evil.fit")
    (dst / "mc1_0101.fit").write_bytes(b"old")
    assert laptop_gate.port_stage_extract(tar, dst) == 5
    assert (dst / "warriors" / "mc1_attackbrain.abl").is_file()
    assert (dst / "mc1_0101.fit").read_bytes() == b"xmc1_0101.fit" and not (dst / "evil.fit").exists()
