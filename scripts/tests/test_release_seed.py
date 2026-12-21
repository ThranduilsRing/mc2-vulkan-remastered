"""Offline tests for the release cut's pipeline-seed match check (tools/make_pipeline_seed.py, hooked in scripts/build_release.sh).

Hermetic: every case builds a fake install (tiny SPIR-V set plus a stub exe holding a 64-hex pipeline-source hash) and a manifest for it in
tmp_path and computes the expected exe_def itself. One OPTIONAL integration case uses E:/mc2-live/proofs/update-012-a/recipes_recorded.bin and
D:/mc2-installs/merge-gate, and skips when either is absent or the install is not the recorded build.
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

FIX = pathlib.Path("E:/mc2-live/proofs/update-012-a")
CAND = pathlib.Path("D:/mc2-installs/merge-gate")
SRC_HASH = "ab" * 32


def manifest(build, device_hash=7):
    return struct.pack("<IIQQII", mps.MAGIC, mps.VERSION, build, device_hash, 1, 1) + b"\1" * 16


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


def test_manifest_without_recipes_is_refused(tmp_path):
    exe, sh = fake_install(tmp_path)
    build = real_def(sh)
    empty = tmp_path / "empty.bin"
    empty.write_bytes(struct.pack("<IIQQII", mps.MAGIC, mps.VERSION, build, 7, 0, 0))  # header only: a truncated recording
    with pytest.raises(ValueError, match="no recipes"):
        mps.make_seed(empty, sh, True, exe=exe, shaders=sh)
    zero = tmp_path / "zero.bin"
    zero.write_bytes(struct.pack("<IIQQII", mps.MAGIC, mps.VERSION, build, 7, 0, 0) + b"\0" * 16)
    with pytest.raises(ValueError, match="no recipes"):
        mps.make_seed(zero, sh, True, exe=exe, shaders=sh)


def test_log_path_matches_and_refuses(tmp_path):
    exe, sh = fake_install(tmp_path)
    build = real_def(sh)
    mf = tmp_path / "m.bin"
    mf.write_bytes(manifest(build))
    log = tmp_path / "run.log"
    log.write_text("[VK_PIPECACHE] status=warm reason=none file_def=%016x exe_def=%016x spv_modules=1 swept=0\n" % (build, build))
    out, *_ = mps.make_seed(mf, sh, True, log=log)
    assert mps.read_manifest(out)[1] == build
    assert struct.unpack_from("<Q", out.read_bytes(), 16)[0] == 0
    log.write_text("[VK_PIPECACHE] exe_def=%016x\n" % (build ^ 1))
    with pytest.raises(ValueError, match="run log exe_def"):
        mps.make_seed(mf, tmp_path, True, log=log)
    log.write_text("no pipecache line\n")
    with pytest.raises(ValueError, match="missing"):
        mps.make_seed(mf, tmp_path, True, log=log)


@pytest.mark.skipif(not ((FIX / "recipes_recorded.bin").exists() and (CAND / "mc2.exe").exists() and (CAND / "shaders" / "vulkan").is_dir()),
                    reason="candidate install or recorded fixture absent")
def test_optional_real_install_matches_recorded_manifest(tmp_path):
    """Integration check against whatever install is on this machine; skipped unless that install is the build the fixture was recorded on."""
    exe, sh = CAND / "mc2.exe", CAND / "shaders" / "vulkan"
    build = mps.read_manifest(FIX / "recipes_recorded.bin")[1]
    if build not in mps.exe_def_candidates(exe, sh):
        pytest.skip("installed build is not the one the fixture was recorded on")
    out_dir = tmp_path / "vk"
    out_dir.mkdir()
    out, *_ = mps.make_seed(FIX / "recipes_recorded.bin", out_dir, True, exe=exe, shaders=sh)
    assert mps.read_manifest(out)[1] == build


def test_release_script_wires_the_check():
    s = (REPO / "scripts" / "build_release.sh").read_text()
    assert "MC2_RELEASE_SEED_MANIFEST" in s and "MC2_RELEASE_NO_SEED" in s
    assert re.search(r"make_pipeline_seed\.py.*--exe", s, re.S)
    # With no manifest given the cut records its own, then the same check refuses it unless it belongs to the staged exe.
    assert 'SEED_MANIFEST="AUTO"' in s and s.index("record_pipeline_seed.py") < s.rindex("make_pipeline_seed.py")


def test_manifest_defines_the_shader_set(tmp_path):
    """A release install's SPV-MANIFEST.txt, not the folder, is the shipped set: leftover files of an older version do not change the id."""
    import hashlib
    exe, sh = fake_install(tmp_path)
    listing = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in sorted(sh.glob("*.spv")))
    (sh / "SPV-MANIFEST.txt").write_text(listing, encoding="utf-8")
    clean = real_def(sh)
    (sh / "old_stage.vert.spv").write_bytes(b"left over from 0.1.2")   # extracted over an older install: never deleted
    assert real_def(sh) == clean
    mf = tmp_path / "m.bin"
    mf.write_bytes(manifest(clean))
    out, *_ = mps.make_seed(mf, sh, True, exe=exe, shaders=sh)
    assert out.name == "pipeline_recipes.seed"
    (sh / "SPV-MANIFEST.txt").unlink()   # a dev install has no manifest: every .spv counts
    assert real_def(sh) != clean
