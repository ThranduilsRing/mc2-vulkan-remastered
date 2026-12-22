"""The macOS tarball carries Mach-O images only as the engine binaries and bundled dylibs, and cuts from a bundled runtime."""
import io
import sys
import tarfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_release_macos as macos
import release_asset_guard as guard

MACHO = b"\xcf\xfa\xed\xfe" + b"\0" * 60


def write_tar(path: Path, files: dict[str, bytes]) -> Path:
    with tarfile.open(path, "w:gz") as archive:
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            archive.addfile(info, io.BytesIO(data))
    return path


def test_guard_accepts_engine_binaries_and_bundled_dylibs(tmp_path):
    tar = write_tar(tmp_path / "ok.tar.gz", {"mc2": MACHO, "crashpad_handler": MACHO, "lib/libSDL3.0.dylib": MACHO})
    assert guard.scan(tar) == []


def test_guard_rejects_a_stray_macho(tmp_path):
    tar = write_tar(tmp_path / "bad.tar.gz", {"tools/helper": MACHO, "lib/readme": MACHO})
    assert sorted(v.split(":")[0] for v in guard.scan(tar)) == ["lib/readme", "tools/helper"]


def make_runtime(root: Path) -> Path:
    (root / "lib").mkdir(parents=True)
    (root / "vulkan" / "icd.d").mkdir(parents=True)
    (root / "shaders" / "vulkan").mkdir(parents=True)
    (root / "mc2").write_bytes(MACHO)
    (root / "crashpad_handler").write_bytes(MACHO)
    (root / "lib" / "libvulkan.1.dylib").write_bytes(MACHO)
    (root / "vulkan" / "icd.d" / "libkosmickrisp_icd.json").write_text(macos.ICD_JSON)
    (root / "shaders" / "vulkan" / "a.spv").write_bytes(b"spv")
    return root


def test_package_cuts_a_guarded_tarball_without_foreign_binaries(tmp_path):
    zips = tmp_path / "zips"
    zips.mkdir()
    with zipfile.ZipFile(zips / "mc2-engine.zip", "w") as zf:
        for name, data in {"mc2.exe": b"MZ", "SDL3.dll": b"MZ", "system.cfg": b"cfg", "shaders/vulkan/win.spv": b"win"}.items():
            zf.writestr(name, data)
    argv = ["x", "package", "--runtime", str(make_runtime(tmp_path / "rt")), "--zip-dir", str(zips), "--out", str(tmp_path / "out")]
    old, sys.argv = sys.argv, argv
    try:
        assert macos.main() == 0
    finally:
        sys.argv = old
    with tarfile.open(tmp_path / "out" / macos.ENGINE_TARBALL) as archive:
        names = set(archive.getnames())
        modes = {m.name: m.mode for m in archive.getmembers()}
    assert {"mc2", "run-mc2", "INSTALL-MACOS.txt", "system.cfg", "lib/libvulkan.1.dylib", "shaders/vulkan/a.spv"} <= names
    assert not {"mc2.exe", "SDL3.dll", "shaders/vulkan/win.spv"} & names
    assert modes["mc2"] == modes["run-mc2"] == 0o755 and modes["system.cfg"] == 0o644


def test_engine_tarball_backslash_traversal_is_refused(tmp_path):
    import pytest
    tar = write_tar(tmp_path / "evil.tar.gz", {"run-mc2": b"#!/bin/sh\n", "..\outside.txt": b"x"})
    stage = tmp_path / "stage" / "inner"
    stage.mkdir(parents=True)
    with pytest.raises(SystemExit, match="unsafe archive path"):
        macos.copy_engine_tarball(tar, stage)
    assert not (tmp_path / "stage" / "outside.txt").exists()
    assert not list(stage.glob("*outside*"))
