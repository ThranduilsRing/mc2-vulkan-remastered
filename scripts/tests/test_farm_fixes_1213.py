"""2026-12-13 farm fixes: laptop nightly install isolation (LINK_GUARD) and the Mac job's prefs seed fallback."""
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import console_child  # noqa: E402
import laptop_gate  # noqa: E402


def test_isolate_install_detaches_hardlinked_mutated_files_and_leaves_the_peer(tmp_path):
    inst, peer = tmp_path / "merge-gate", tmp_path / "_gate-reuse" / "deployed"
    (peer / "mods/m1").mkdir(parents=True)
    (inst / "mods/m1").mkdir(parents=True)
    (peer / "mods/m1/mod.json").write_bytes(b"{}")
    os.link(peer / "mods/m1/mod.json", inst / "mods/m1/mod.json")
    (inst / "mods/m1/own.json").write_bytes(b"x")
    assert (inst / "mods/m1/mod.json").stat().st_nlink == 2
    assert laptop_gate.isolate_install(inst, ROOT) == 1
    assert (inst / "mods/m1/mod.json").stat().st_nlink == 1
    assert (peer / "mods/m1/mod.json").stat().st_nlink == 1
    assert (inst / "mods/m1/mod.json").read_bytes() == b"{}"
    assert not list(inst.rglob("*.isolate-tmp"))
    assert laptop_gate.isolate_install(inst, ROOT) == 0   # idempotent


def test_isolate_install_detaches_small_payload_files_outside_the_class_roots(tmp_path, monkeypatch):
    # the second 12-13 rerun: data/tgl/128/cook.json (deploy payload, "data" class) was still shared
    inst, peer = tmp_path / "merge-gate", tmp_path / "peer"
    for d in (inst / "data/tgl/128", peer):
        d.mkdir(parents=True)
    (peer / "cook.json").write_bytes(b"{}")
    (peer / "big.bin").write_bytes(b"x" * 64)
    os.link(peer / "cook.json", inst / "data/tgl/128/cook.json")
    os.link(peer / "big.bin", inst / "data/tgl/128/big.bin")
    monkeypatch.setattr(laptop_gate, "ISOLATE_MAX_BYTES", 16)
    assert laptop_gate.isolate_install(inst, ROOT) == 1
    assert (inst / "data/tgl/128/cook.json").stat().st_nlink == 1
    assert (inst / "data/tgl/128/big.bin").stat().st_nlink == 2   # over the cap: the read-only bulk stays shared


def test_isolate_install_missing_dir_is_a_noop(tmp_path):
    assert laptop_gate.isolate_install(tmp_path / "nope", ROOT) == 0


def test_nightly_isolates_before_the_gate():
    src = (ROOT / "tools/laptop_gate.py").read_text(encoding="utf-8")
    assert re.search(r"if scheduled\(window\):\s*\n\s*isolate_install\(", src)


def _find_bash():
    for c in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files\Git\usr\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if Path(c).is_file():
            return c
    w = shutil.which("bash")
    return w if w and "system32" not in w.lower() else None


BASH = _find_bash()


def _seed_block():
    text = (ROOT / "tools/farm/mac_farm_job.sh").read_text(encoding="utf-8")
    m = re.search(r"# SEED-PREFS-BEGIN.*?\n(.*?)# SEED-PREFS-END", text, re.S)
    assert m, "seed block markers missing"
    return m.group(1)


@pytest.mark.skipif(BASH is None, reason="needs a POSIX bash (Git bash)")
def test_mac_job_falls_back_to_stock_install_when_seed_dir_missing(tmp_path):
    g, r, res = tmp_path / "stock", tmp_path / "run", tmp_path / "res"
    for d in (g, r, res):
        d.mkdir()
    for f in "hiprefs.cfg minprefs.cfg orgprefs.cfg prefs.cfg system.cfg".split():
        (g / f).write_text(f)
    script = f'G="{g.as_posix()}"; R="{r.as_posix()}"; RES="{res.as_posix()}"; SEED="{(tmp_path / "gone").as_posix()}"\n' + _seed_block()
    out = subprocess.run([BASH, "-c", script], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))  # background-launch: allow runs a bash snippet, never the game
    assert out.returncode == 0, out.stderr
    assert "seed dir" in out.stdout and "missing" in out.stdout and "stock install" in out.stdout
    assert sorted(p.name for p in r.iterdir()) == sorted(p.name for p in g.iterdir())


@pytest.mark.skipif(BASH is None, reason="needs a POSIX bash (Git bash)")
def test_mac_job_prefers_the_seed_dir_when_present(tmp_path):
    g, s, r, res = (tmp_path / n for n in ("stock", "seed", "run", "res"))
    for d in (g, s, r, res):
        d.mkdir()
    (g / "system.cfg").write_text("stock")
    (s / "system.cfg").write_text("seed")
    script = f'G="{g.as_posix()}"; R="{r.as_posix()}"; RES="{res.as_posix()}"; SEED="{s.as_posix()}"\n' + _seed_block()
    out = subprocess.run([BASH, "-c", script], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))  # background-launch: allow runs a bash snippet, never the game
    assert (r / "system.cfg").read_text() == "seed"
    assert "missing" not in out.stdout
