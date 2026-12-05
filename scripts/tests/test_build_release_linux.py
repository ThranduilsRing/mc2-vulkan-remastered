"""The Linux tarball is cut from the Windows release zips plus a Linux install, with no Windows binaries in it."""
import io
import stat
import sys
import tarfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_release_linux as linux
import release_asset_guard as guard

ELF = b"\x7fELF" + b"\0" * 60


def make_zips(root: Path) -> Path:
    root.mkdir()
    with zipfile.ZipFile(root / "mc2-remastered-engine.zip", "w") as zf:
        for name, data in {"mc2.exe": b"MZ", "SDL3.dll": b"MZ", "run-editor.bat": b"@echo off", "INSTALL.txt": b"win",
                           "shaders/vulkan/a.spv": b"win-spv", "system.cfg": b"cfg", "tools/import_campaign.py": b"x"}.items():
            zf.writestr(name, data)
    with zipfile.ZipFile(root / "mc2-gamedata.zip", "w") as zf:
        zf.writestr("data/missions/mc2_01.fit", b"fit")
    return root


def make_install(root: Path) -> Path:
    (root / "shaders" / "vulkan").mkdir(parents=True)
    (root / "mc2").write_bytes(ELF)
    (root / "crashpad_handler").write_bytes(ELF)
    (root / "shaders" / "vulkan" / "a.spv").write_bytes(b"linux-spv")
    return root


def cut(tmp_path, *extra):
    argv = ["x", "--zip-dir", str(make_zips(tmp_path / "zips")), "--linux-install", str(make_install(tmp_path / "inst")),
            "--out", str(tmp_path / "out"), *extra]
    old, sys.argv = sys.argv, argv
    try:
        return linux.main()
    finally:
        sys.argv = old


def test_engine_tarball_has_linux_files_and_no_windows_ones(tmp_path):
    assert cut(tmp_path) == 0
    with tarfile.open(tmp_path / "out" / linux.ENGINE_TARBALL) as archive:
        members = {m.name: m for m in archive.getmembers()}
        assert archive.extractfile("shaders/vulkan/a.spv").read() == b"linux-spv"
        assert "run-mc2" in members and "INSTALL-LINUX.txt" in members and "system.cfg" in members
        notes = archive.extractfile("INSTALL-LINUX.txt").read().decode()
    assert not [n for n in members if n.lower().endswith((".exe", ".dll", ".bat")) or n == "INSTALL.txt"]
    assert members["mc2"].mode & stat.S_IXUSR and members["run-mc2"].mode & stat.S_IXUSR
    assert not members["system.cfg"].mode & stat.S_IXUSR
    assert "unzip -o mc2-gamedata.zip" in notes and "@DATA_STEP@" not in notes


def test_bundle_carries_the_shared_data(tmp_path):
    assert cut(tmp_path, "--bundle-data") == 0
    with tarfile.open(tmp_path / "out" / linux.BUNDLE_TARBALL) as archive:
        assert archive.extractfile("data/missions/mc2_01.fit").read() == b"fit"


def test_guard_scans_tarballs_and_rejects_stray_elf(tmp_path):
    tarball = tmp_path / "bad.tar.gz"
    with tarfile.open(tarball, "w:gz") as archive:
        for name, data in {"mc2": ELF, "helper": ELF, "data/x.txt": b"ok", "evil.exe": b"MZ"}.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            archive.addfile(info, io.BytesIO(data))
    assert sorted(guard.scan(tarball)) == ["evil.exe: unapproved executable", "helper: unapproved ELF executable"]


def test_any_zip_layout_works(tmp_path):
    zips = tmp_path / "zips"
    zips.mkdir()
    with zipfile.ZipFile(zips / "release-part1.zip", "w") as zf:
        zf.writestr("mc2.exe", b"MZ")
        zf.writestr("system.cfg", b"cfg")
        zf.writestr("data/a.txt", b"a")
    with zipfile.ZipFile(zips / "release-part2.zip", "w") as zf:
        zf.writestr("paks/stock.mc2pak", b"pak")
    make_install(tmp_path / "inst")
    argv = ["x", "--zip-dir", str(zips), "--linux-install", str(tmp_path / "inst"), "--out", str(tmp_path / "out")]
    old, sys.argv = sys.argv, argv
    try:
        assert linux.main() == 0
    finally:
        sys.argv = old
    with tarfile.open(tmp_path / "out" / linux.ENGINE_TARBALL) as archive:
        names = archive.getnames()
        notes = archive.extractfile("INSTALL-LINUX.txt").read().decode()
    assert "system.cfg" in names and "data/a.txt" not in names and "mc2.exe" not in names
    assert "unzip -o release-part1.zip" in notes and "unzip -o release-part2.zip" in notes
