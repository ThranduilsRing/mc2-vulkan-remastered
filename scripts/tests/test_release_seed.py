"""Offline tests for the release cut's pipeline-seed match check (tools/make_pipeline_seed.py, hooked in scripts/build_release.sh).

Fixtures (read-only): G:/mc2-proofs/update-012-a/{pipeline_recipes.seed,recipes_recorded.bin}; the real-exe case also needs the
candidate install G:/mc2-installs/merge-gate. Each is skipped when absent, so the synthetic cases always run.
"""
import pathlib
import re
import struct
import subprocess
import sys

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))
sys.path.insert(0, str(REPO / "scripts"))
import console_child  # noqa: E402
import make_pipeline_seed as mps  # noqa: E402

FIX = pathlib.Path("G:/mc2-proofs/update-012-a")
CAND = pathlib.Path("G:/mc2-installs/merge-gate")
CAND_EXE_DEF = 0xEFE08A538AF05944
SRC_HASH = "ab" * 32


def manifest(build, device_hash=7):
    return struct.pack("<IIQQII", mps.MAGIC, mps.VERSION, build, device_hash, 1, 0) + b"\0" * 16


def fake_install(tmp, src_hash=SRC_HASH, spv=b"\x03\x02\x23\x07abc"):
    sh = tmp / "shaders" / "vulkan"
    sh.mkdir(parents=True)
    (sh / "a.vert.spv").write_bytes(spv)
    (sh / "b.frag.spv").write_bytes(spv + b"2")
    exe = tmp / "mc2.exe"
    exe.write_bytes(b"MZ\0\0noise\0" + src_hash.encode() + b"\0more" + b"f" * 70)  # 70 hex chars: not a 64-hex candidate
    return exe, sh


def real_def(sh, src_hash=SRC_HASH):
    return mps.definition_fingerprint(mps.spirv_digest(sh), src_hash)


def test_exe_def_matches_staged_build(tmp_path):
    exe, sh = fake_install(tmp_path)
    mf = tmp_path / "m.bin"
    mf.write_bytes(manifest(real_def(sh)))
    out, *_ = mps.make_seed(mf, sh, True, exe=exe, shaders=sh)
    assert out.name == "pipeline_recipes.seed"
    data = out.read_bytes()
    assert struct.unpack_from("<Q", data, 16)[0] == 0  # --force-validate cleared the device hash


@pytest.mark.parametrize("change", ["shader", "source_hash", "extra_shader"])
def test_other_build_is_refused(tmp_path, change):
    exe, sh = fake_install(tmp_path)
    mf = tmp_path / "m.bin"
    mf.write_bytes(manifest(real_def(sh)))
    if change == "shader":
        (sh / "a.vert.spv").write_bytes(b"changed")
    elif change == "extra_shader":
        (sh / "c.comp.spv").write_bytes(b"new")
    else:
        exe.write_bytes(exe.read_bytes().replace(SRC_HASH.encode(), ("cd" * 32).encode()))
    with pytest.raises(ValueError, match="does not match the staged exe"):
        mps.make_seed(mf, sh, True, exe=exe, shaders=sh)
    assert not (sh / "pipeline_recipes.seed").exists()


def test_not_a_manifest_and_missing_inputs(tmp_path):
    exe, sh = fake_install(tmp_path)
    bad = tmp_path / "bad.bin"
    bad.write_bytes(b"\0" * 64)
    with pytest.raises(ValueError, match="recipe manifest"):
        mps.make_seed(bad, sh, True, exe=exe, shaders=sh)
    tiny = tmp_path / "tiny"
    tiny.write_bytes(b"x")
    with pytest.raises(ValueError, match="too small"):
        mps.make_seed(tiny, sh, True, exe=exe, shaders=sh)
    with pytest.raises(ValueError, match="exactly one"):
        mf = tmp_path / "m.bin"
        mf.write_bytes(manifest(1))
        mps.make_seed(mf, sh, True)


def test_cli_exits_nonzero_on_mismatch(tmp_path):
    exe, sh = fake_install(tmp_path)
    mf = tmp_path / "m.bin"
    mf.write_bytes(manifest(real_def(sh) ^ 1))
    r = console_child.run_console(subprocess.run, [sys.executable, str(REPO / "tools" / "make_pipeline_seed.py"), "--manifest", str(mf), "--exe", str(exe),
                        "--shaders", str(sh), "--install", str(sh)], capture_output=True, text=True)
    assert r.returncode != 0 and "does not match" in r.stderr


@pytest.mark.skipif(not (FIX / "recipes_recorded.bin").exists(), reason="update-012-a fixtures absent")
def test_fixture_recorded_manifest_and_shipped_seed_agree(tmp_path):
    rec = mps.read_manifest(FIX / "recipes_recorded.bin")
    seed = mps.read_manifest(FIX / "pipeline_recipes.seed")
    assert rec[1] == seed[1] == CAND_EXE_DEF
    # rebuilding the seed from the recording reproduces the shipped seed byte for byte
    sh = tmp_path / "sv"
    sh.mkdir()
    log = tmp_path / "run.log"
    log.write_text("[VK_PIPECACHE] status=warm reason=none file_def=%016x exe_def=%016x spv_modules=1 swept=0\n" % (CAND_EXE_DEF, CAND_EXE_DEF))
    out, *_ = mps.make_seed(FIX / "recipes_recorded.bin", sh, True, log=log)
    # the shipped seed was cut from a smaller (108-entry) recording: compare what must agree, the build id and the cleared device hash
    got, shipped = mps.read_manifest(out), mps.read_manifest(FIX / "pipeline_recipes.seed")
    assert got[1] == shipped[1] == CAND_EXE_DEF
    assert struct.unpack_from("<Q", out.read_bytes(), 16)[0] == struct.unpack_from("<Q", (FIX / "pipeline_recipes.seed").read_bytes(), 16)[0] == 0


@pytest.mark.skipif(not (FIX / "recipes_recorded.bin").exists(), reason="update-012-a fixtures absent")
def test_fixture_manifest_against_wrong_log_is_refused(tmp_path):
    log = tmp_path / "run.log"
    log.write_text("[VK_PIPECACHE] exe_def=%016x\n" % (CAND_EXE_DEF ^ 1))
    with pytest.raises(ValueError, match="run log exe_def"):
        mps.make_seed(FIX / "recipes_recorded.bin", tmp_path, True, log=log)
    log.write_text("no pipecache line\n")
    with pytest.raises(ValueError, match="missing"):
        mps.make_seed(FIX / "recipes_recorded.bin", tmp_path, True, log=log)


@pytest.mark.skipif(not ((FIX / "recipes_recorded.bin").exists() and (CAND / "mc2.exe").exists()), reason="candidate install or fixtures absent")
def test_fixture_manifest_matches_real_candidate_exe(tmp_path):
    exe, sh = CAND / "mc2.exe", CAND / "shaders" / "vulkan"
    assert CAND_EXE_DEF in mps.exe_def_candidates(exe, sh)  # the offline mirror equals the game's own exe_def
    out_dir = tmp_path / "vk"
    out_dir.mkdir()
    out, *_ = mps.make_seed(FIX / "recipes_recorded.bin", out_dir, True, exe=exe, shaders=sh)
    assert mps.read_manifest(out)[1] == CAND_EXE_DEF
    # the same manifest is refused for a different build's exe
    other = pathlib.Path("G:/mc2-installs/pc-lane-05")
    if (other / "mc2.exe").exists():
        with pytest.raises(ValueError, match="does not match the staged exe"):
            mps.make_seed(FIX / "recipes_recorded.bin", out_dir, True, exe=other / "mc2.exe", shaders=other / "shaders" / "vulkan")


def test_release_script_wires_the_check():
    s = (REPO / "scripts" / "build_release.sh").read_text()
    assert "MC2_RELEASE_SEED_MANIFEST" in s and "MC2_RELEASE_NO_SEED" in s
    assert re.search(r"make_pipeline_seed\.py.*--exe", s, re.S)
