"""Offline tests for the release oracle's pipeline-seed check (scripts/test_release_zip_install.py verify_pipeline_seed).

Hermetic: every case builds a tiny install in tmp_path with synthetic shaders and a seed in the vk_pipeline_warm.cpp v2 layout.
"""
import pathlib
import struct
import sys

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))
sys.path.insert(0, str(REPO / "scripts"))
import make_pipeline_seed as mps  # noqa: E402
import test_release_zip_install as release  # noqa: E402

SPV = {"a.vert.spv": b"\x03\x02\x23\x07aaaa", "b.frag.spv": b"\x03\x02\x23\x07bbbb"}


def seed_bytes(spv=SPV, magic=release.SEED_MAGIC, version=release.SEED_VERSION):
    records = b"".join(struct.pack("<QI", mps._fnv(code), len(code) // 4) + code for code in spv.values())
    return struct.pack("<IIQQII", magic, version, 1, 0, len(spv), 1) + records + b"\0" * 8


def install(tmp_path, seed=None):
    shaders = tmp_path / "shaders" / "vulkan"
    shaders.mkdir(parents=True)
    for name, code in SPV.items():
        (shaders / name).write_bytes(code)
    if seed is not None:
        (shaders / "pipeline_recipes.seed").write_bytes(seed)
    return tmp_path


def test_required_files_lists_the_seed():
    assert "shaders/vulkan/pipeline_recipes.seed" in release.REQUIRED_FILES


def test_fnv_matches_the_tool():
    assert release.fnv1a64(b"abcd1234") == mps._fnv(b"abcd1234")


def test_good_seed_passes(tmp_path):
    assert release.verify_pipeline_seed(install(tmp_path, seed_bytes())) == []


def test_missing_seed_fails(tmp_path):
    assert any("missing" in f for f in release.verify_pipeline_seed(install(tmp_path)))


@pytest.mark.parametrize("kwargs", [{"magic": 0x12345678}, {"version": 1}])
def test_wrong_magic_or_version_fails(tmp_path, kwargs):
    assert any("not a version" in f for f in release.verify_pipeline_seed(install(tmp_path, seed_bytes(**kwargs))))


@pytest.mark.parametrize("size", [0, 10, 23, 31])
def test_truncated_header_fails(tmp_path, size):
    assert any("truncated" in f for f in release.verify_pipeline_seed(install(tmp_path, seed_bytes()[:size])))


def test_truncated_shader_record_fails(tmp_path):
    assert any("truncated" in f for f in release.verify_pipeline_seed(install(tmp_path, seed_bytes()[:50])))


def test_mutated_shader_bytes_fail(tmp_path):
    data = bytearray(seed_bytes())
    data[32 + 12] ^= 0xFF   # first byte of the first embedded module
    assert any("do not hash" in f for f in release.verify_pipeline_seed(install(tmp_path, bytes(data))))


def test_seed_from_another_build_fails(tmp_path):
    other = {"a.vert.spv": b"\x03\x02\x23\x07zzzz"}
    assert any("matches no shipped" in f for f in release.verify_pipeline_seed(install(tmp_path, seed_bytes(other))))
