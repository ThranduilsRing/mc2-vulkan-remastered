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


SOURCE_HASH = "ab" * 32   # the 64-hex pipeline-source hash the exe embeds (MC2_PIPELINE_SRC_HASH)


def build_id(spv=SPV, source_hash=SOURCE_HASH):
    """exe_def of an install shipping `spv` with an exe that embeds `source_hash` (tools/make_pipeline_seed.py)."""
    digest = mps.FNV_OFFSET
    for name in sorted(spv):
        digest = ((digest ^ mps._fnv(name.encode())) * mps.FNV_PRIME) & mps.MASK
        digest = ((digest ^ mps._fnv(spv[name])) * mps.FNV_PRIME) & mps.MASK
    return mps.definition_fingerprint(digest, source_hash)


def seed_bytes(spv=SPV, magic=release.SEED_MAGIC, version=release.SEED_VERSION, build=None):
    records = b"".join(struct.pack("<QI", mps._fnv(code), len(code) // 4) + code for code in spv.values())
    build = build_id() if build is None else build
    return struct.pack("<IIQQII", magic, version, build, 0, len(spv), 1) + records + b"\0" * 8


def install(tmp_path, seed=None, exe_hash=SOURCE_HASH):
    shaders = tmp_path / "shaders" / "vulkan"
    shaders.mkdir(parents=True)
    for name, code in SPV.items():
        (shaders / name).write_bytes(code)
    if seed is not None:
        (shaders / "pipeline_recipes.seed").write_bytes(seed)
    if exe_hash is not None:
        (tmp_path / "mc2.exe").write_bytes(b"MZ\0\0" + exe_hash.encode() + b"\0tail")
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


def test_seed_build_id_matches_the_installed_exe(tmp_path):
    # exe_def_candidates is the oracle the cut (make_pipeline_seed --exe) and the release check share
    assert build_id() in mps.exe_def_candidates(install(tmp_path, seed_bytes()) / "mc2.exe", tmp_path / "shaders" / "vulkan")


def test_seed_recorded_by_another_exe_fails(tmp_path):
    failures = release.verify_pipeline_seed(install(tmp_path, seed_bytes(), exe_hash="cd" * 32))
    assert any("is not an exe_def" in f for f in failures)


def test_seed_with_a_foreign_build_id_fails(tmp_path):
    failures = release.verify_pipeline_seed(install(tmp_path, seed_bytes(build=0x1234)))
    assert any("build id 0000000000001234" in f for f in failures)


def test_seed_without_an_exe_fails(tmp_path):
    assert any("no mc2 executable" in f for f in release.verify_pipeline_seed(install(tmp_path, seed_bytes(), exe_hash=None)))


START = "[VK_BG_PIPE v1] when=start enabled=1 manifest_jobs={jobs} user={user} seed={seed} older_build={older} dropped=0 workers=4"


@pytest.mark.parametrize("line,problem", [
    (START.format(jobs=812, user=0, seed=812, older=0), None),
    (START.format(jobs=12, user=0, seed=0, older=0), "loaded 0 recipes"),
    (START.format(jobs=812, user=0, seed=812, older=812), "older build"),
    (START.format(jobs=812, user=0, seed=812, older=0).replace("enabled=1", "enabled=0"), "disabled"),
    ("[MENU_READY v1]", "no [VK_BG_PIPE v1] when=start line"),
])
def test_seed_runtime_verdict(line, problem):
    got = release.seed_runtime_problem("[BUILD_FINGERPRINT v1]\n" + line + "\n")
    assert (got is None) if problem is None else (problem in got)
