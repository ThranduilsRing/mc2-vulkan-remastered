"""Nightly package-chassis scan data (laptop nightly 2026-12-11: 4532/4533, annihilator.glb missing): the nightly points
FXTEST_INSTALL_DATA at a data root that carries the .glb files, the laptop seeder ships them, and the C++ test SKIPS (never FAILs)
on a root without any."""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import build_contract_harnesses as bch  # noqa: E402
import laptop_gate  # noqa: E402


def _tgl(root, glbs=(), packages=()):
    tgl = Path(root) / "tgl"
    tgl.mkdir(parents=True, exist_ok=True)
    for g in glbs:
        (tgl / g).write_bytes(b"glTF" + b"0" * 8)
    for pkg, glb in packages:
        (tgl / pkg).write_text(json.dumps({"sourceGlb": glb}), encoding="utf-8")
    return tgl


def test_install_data_with_glbs_prefers_a_root_that_has_glbs(tmp_path):
    seed = tmp_path / "mc2-installs/_lean-seed/data"
    _tgl(seed, glbs=["a.glb"])
    assert bch.install_data_with_glbs({"MC2_GATE_EROOT": str(tmp_path)}) == str(seed)


def test_install_data_with_glbs_skips_a_glb_less_root_and_honours_an_explicit_override(tmp_path):
    _tgl(tmp_path / "mc2-installs/_lean-seed/data", packages=[("a.package.json", "a.glb")])   # packages, no glb
    got = bch.install_data_with_glbs({"MC2_GATE_EROOT": str(tmp_path)})
    assert got is None or Path(got) != tmp_path / "mc2-installs/_lean-seed/data"
    assert bch.install_data_with_glbs({"FXTEST_INSTALL_DATA": "X:/anything"}) is None


def test_seeder_ships_only_the_glbs_the_packages_name(tmp_path):
    tgl = _tgl(tmp_path, glbs=["annihilator.glb", "unused.glb"], packages=[("annihilator.package.json", "annihilator.glb"),
                                                                       ("ghost.package.json", "missing.glb")])
    mine = laptop_gate.needed_glbs(tgl)
    assert list(mine) == ["annihilator.glb"]
    assert laptop_gate.glb_delta(mine, {}) == ["annihilator.glb"]
    assert laptop_gate.glb_delta(mine, dict(mine)) == []
    assert laptop_gate.glb_delta(mine, {"annihilator.glb": 1}) == ["annihilator.glb"]


def test_laptop_gate_env_points_the_scan_at_the_seeded_install():
    assert laptop_gate.gate_env()["FXTEST_INSTALL_DATA"] == laptop_gate.INSTALL + "/data"


def test_cpp_scan_skips_not_fails_without_glbs():
    text = (ROOT / "tests/unit/test_package_chassis.cpp").read_text(encoding="utf-8")
    assert "SKIPPED: " in text and "has no .glb files" in text
