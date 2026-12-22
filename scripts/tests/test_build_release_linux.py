"""The Linux tarball is cut from the Windows release zips plus a Linux install, with no Windows binaries in it."""
import hashlib
import io
import stat
import sys
import tarfile
import zipfile
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_release_linux as linux
import release_asset_guard as guard

def elf(cls=2, data=1, machine=0x3E):
    head = bytearray(b"\x7fELF" + bytes([cls, data, 1]) + b"\0" * 57)
    head[18:20] = machine.to_bytes(2, "little")
    return bytes(head)


ELF = elf()


def pak():
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w") as zf:
        zf.writestr("mc2pak.json", b"{\"format\":1,\"sources\":[]}")
        zf.writestr("data/x.txt", b"x")
    return buffer.getvalue()


SPV = {"a.spv": b"linux-spv", "b.spv": b"other-spv"}
MANIFEST = "".join(f"{hashlib.sha256(b'win-' + d).hexdigest()}  {n}\n" for n, d in SPV.items())


def make_zips(root: Path) -> Path:
    root.mkdir()
    with zipfile.ZipFile(root / "mc2-remastered-engine.zip", "w") as zf:
        for name, data in {"mc2.exe": b"MZ", "SDL3.dll": b"MZ", "run-editor.bat": b"@echo off", "INSTALL.txt": b"win",
                           "shaders/vulkan/a.spv": b"win-spv", "shaders/vulkan/SPV-MANIFEST.txt": MANIFEST.encode(), "system.cfg": b"cfg", "tools/import_campaign.py": b"x"}.items():
            zf.writestr(name, data)
    with zipfile.ZipFile(root / "mc2-gamedata.zip", "w") as zf:
        zf.writestr("data/missions/mc2_01.fit", b"fit")
        zf.writestr("paks/stock.mc2pak", pak())
    return root


def make_install(root: Path) -> Path:
    (root / "shaders" / "vulkan").mkdir(parents=True)
    (root / "mc2").write_bytes(ELF)
    (root / "crashpad_handler").write_bytes(ELF)
    for name, data in SPV.items():
        (root / "shaders" / "vulkan" / name).write_bytes(data)
    return root


def cut(tmp_path, *extra):
    return cut_with(tmp_path, make_install(tmp_path / "inst"), *extra)


def cut_with(tmp_path, install, *extra):
    argv = ["x", "--zip-dir", str(make_zips(tmp_path / "zips")), "--linux-install", str(install),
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


def test_bundle_without_data_zips_is_refused(tmp_path):
    zips = make_zips(tmp_path / "zips")
    (zips / "mc2-gamedata.zip").unlink()
    argv = ["x", "--zip-dir", str(zips), "--linux-install", str(make_install(tmp_path / "inst")),
            "--out", str(tmp_path / "out"), "--bundle-data"]
    old, sys.argv = sys.argv, argv
    try:
        with pytest.raises(SystemExit, match="no data zips"):
            linux.main()
    finally:
        sys.argv = old
    assert not (tmp_path / "out" / linux.BUNDLE_TARBALL).exists()


def test_bundle_guard_requires_the_stock_pak(tmp_path):
    zips = make_zips(tmp_path / "zips")
    with zipfile.ZipFile(zips / "mc2-gamedata.zip", "w") as zf:
        zf.writestr("data/missions/mc2_01.fit", b"fit")      # data, but no stock pak
    old, sys.argv = sys.argv, ["x", "--zip-dir", str(zips), "--linux-install", str(make_install(tmp_path / "inst")),
                               "--out", str(tmp_path / "out"), "--bundle-data"]
    try:
        assert linux.main() == 1
    finally:
        sys.argv = old


def test_every_shipped_script_and_launcher_has_lf_endings(tmp_path, monkeypatch):
    import shutil
    fake = tmp_path / "repo"                       # a Windows autocrlf checkout of the shipped text files
    (fake / "scripts").mkdir(parents=True)
    for name in ("CREDITS.txt", "EULA.txt", "license.txt", "LICENSES.md", "THIRD_PARTY_NOTICES.md", "THIRD_PARTY_NOTICES.txt"):
        src = linux.REPO / name if name == "license.txt" else linux.REPO / "release" / "notices" / name
        (fake / "release" / "notices" / name if name != "license.txt" else fake / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, fake / "release" / "notices" / name if name != "license.txt" else fake / name)
    shutil.copytree(linux.REPO / "release" / "licenses", fake / "release" / "licenses")
    shutil.copytree(linux.REPO / "res" / "icons", fake / "res" / "icons")
    for rel in ("scripts/run-mc2-linux.sh", "release/INSTALL-LINUX.txt", "scripts/linux/LLVM-libcxx.txt"):
        (fake / rel).parent.mkdir(parents=True, exist_ok=True)
        data = (linux.REPO / rel).read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        (fake / rel).write_bytes(data)
    monkeypatch.setattr(linux, "REPO", fake)
    editor = tmp_path / "editor"
    editor.write_bytes(ELF)
    assert cut(tmp_path, "--editor", str(editor)) == 0
    with tarfile.open(tmp_path / "out" / linux.ENGINE_TARBALL) as archive:
        for name in ("run-mc2", "run-editor", "INSTALL-LINUX.txt"):
            assert b"\r" not in archive.extractfile(name).read(), name
        assert archive.extractfile("run-editor").read().startswith(b"#!/bin/sh\n")


def test_lf_bytes_strips_crlf():
    assert linux.lf_bytes(b"#!/bin/sh\r\nexit 0\r\n") == b"#!/bin/sh\nexit 0\n"


def test_one_shader_does_not_satisfy_the_install(tmp_path):
    inst = make_install(tmp_path / "inst")
    (inst / "shaders" / "vulkan" / "b.spv").unlink()
    with pytest.raises(SystemExit, match="b.spv"):
        cut_with(tmp_path, inst)
    (inst / "shaders" / "vulkan" / "b.spv").write_bytes(b"")
    (tmp_path / "again").mkdir()
    with pytest.raises(SystemExit, match="empty"):
        cut_with(tmp_path / "again", inst)


def test_is_elf_requires_64_bit_little_endian_x86_64(tmp_path):
    for label, data, ok in (("good", elf(), True), ("elf32", elf(cls=1), False), ("big-endian", elf(data=2), False),
                            ("aarch64", elf(machine=0xB7), False), ("short", b"\x7fELF", False), ("pe", b"MZ" + b"\0" * 60, False)):
        path = tmp_path / label
        path.write_bytes(data)
        assert linux.is_elf(path) is ok, label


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
        zf.writestr("shaders/vulkan/SPV-MANIFEST.txt", MANIFEST)
        zf.writestr("system.cfg", b"cfg")
        zf.writestr("data/a.txt", b"a")
    with zipfile.ZipFile(zips / "release-part2.zip", "w") as zf:
        zf.writestr("paks/stock.mc2pak", pak())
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


def test_rejected_rerun_keeps_the_previous_valid_release(tmp_path):
    assert cut(tmp_path, "--bundle-data") == 0
    tarball = tmp_path / "out" / linux.BUNDLE_TARBALL
    manifest = tmp_path / "out" / (linux.BUNDLE_TARBALL + ".manifest.txt")
    before = (tarball.read_bytes(), manifest.read_bytes())
    with zipfile.ZipFile(tmp_path / "zips" / "mc2-gamedata.zip", "w") as zf:
        zf.writestr("data/missions/mc2_01.fit", b"fit")      # data, but no stock pak
    old, sys.argv = sys.argv, ["x", "--zip-dir", str(tmp_path / "zips"), "--linux-install", str(tmp_path / "inst"),
                               "--out", str(tmp_path / "out"), "--bundle-data"]
    try:
        assert linux.main() == 1
    finally:
        sys.argv = old
    assert (tarball.read_bytes(), manifest.read_bytes()) == before
    assert sorted(p.name for p in (tmp_path / "out").iterdir()) == sorted([tarball.name, manifest.name])
