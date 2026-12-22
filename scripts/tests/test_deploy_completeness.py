"""check_install_complete: missing runtime DLLs are copied from the build dir, missing assets/data/shaders are reported."""
from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from scripts import deploy_payload as dp  # noqa: E402


def test_windows_game_target_uses_gui_subsystem():
    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    assert re.search(r"(?m)^add_executable\(mc2\s+WIN32\s", cmake)

EXE = "mc2.exe"


def test_native_dependencies_and_data_are_required(tmp_path, monkeypatch):
    from types import SimpleNamespace
    (tmp_path / "mc2").write_bytes(b"\x7fELF")
    monkeypatch.setattr(dp.subprocess, "run", lambda *a, **k: SimpleNamespace(
        returncode=0, stdout="libmissing.so => not found\nlibc.so => /lib/libc.so\n", stderr=""))
    assert dp.check_install_complete(str(tmp_path), "mc2", str(tmp_path)) == [
        "assets/", "data/", "libmissing.so", "shaders/"]
    monkeypatch.setattr(dp.subprocess, "run", lambda *a, **k: SimpleNamespace(
        returncode=1, stdout="", stderr="invalid ELF"))
    assert dp.check_install_complete(str(tmp_path), "mc2", str(tmp_path)) == [
        "cannot read ELF dependencies: invalid ELF"]


@pytest.mark.skipif(sys.platform != "win32", reason="Windows case-insensitive runtime DLL filenames")
def test_completeness(tmp_path, monkeypatch):
    monkeypatch.setattr(dp, "_pe_imports", lambda path: set())  # the fake MZ exe is not a PE
    build, target = tmp_path / "build", tmp_path / "target"
    build.mkdir()
    target.mkdir()
    (target / EXE).write_bytes(b"MZ")
    for d in dp.RUNTIME_DLLS:
        (build / d.lower()).write_bytes(b"x")
    # check-only: nothing copied, everything missing is listed
    gaps = dp.check_install_complete(str(target), EXE, str(build), fix=False)
    assert {d.lower() for d in dp.RUNTIME_DLLS} <= set(gaps) and {"assets/", "data/", "shaders/"} <= set(gaps)
    assert not (target / dp.RUNTIME_DLLS[0]).exists()
    # fix: DLLs copied from the build dir, only the folders remain
    assert dp.check_install_complete(str(target), EXE, str(build)) == ["assets/", "data/", "shaders/"]
    assert (target / dp.RUNTIME_DLLS[0]).is_file()
    for d in dp.REQUIRED_DIRS:
        (target / d).mkdir()
        (target / d / "f").write_bytes(b"x")
    assert dp.check_install_complete(str(target), EXE, str(build), fix=False) == []


def _synthetic_pe(pe32plus, imports, delay, delay_va_based=False):
    """A minimal PE: headers in the first 0x200 bytes, one section (.rdata, rva 0x1000 -> file 0x200) holding the import
    and delay-import descriptor arrays and the DLL name strings."""
    import struct
    base = 0x140000000 if pe32plus else 0x400000
    sec_rva, sec_raw, sec_size = 0x1000, 0x200, 0x400
    body = bytearray(sec_size)
    names_at = 0x200
    name_rvas = {}
    for dll in list(imports) + list(delay):
        name_rvas[dll] = sec_rva + names_at
        body[names_at:names_at + len(dll)] = dll.encode()
        names_at += len(dll) + 1
    o = 0
    for dll in imports:  # IMAGE_IMPORT_DESCRIPTOR: OFT, TimeDateStamp, ForwarderChain, Name, FirstThunk
        struct.pack_into("<5I", body, o, 0x1300, 0, 0, name_rvas[dll], 0x1300)
        o += 20
    o += 20  # terminator
    delay_at = o
    for dll in delay:  # ImgDelayDescr: Attributes, DllName, ...
        name = name_rvas[dll] + (base if delay_va_based else 0)
        struct.pack_into("<8I", body, o, 0 if delay_va_based else 1, name & 0xFFFFFFFF, 0, 0x1300, 0x1300, 0, 0, 0)
        o += 32
    opt_size = 240 if pe32plus else 224
    hdr = bytearray(0x200)
    hdr[0:2] = b"MZ"
    struct.pack_into("<I", hdr, 0x3C, 0x40)
    hdr[0x40:0x44] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", hdr, 0x44, 0x8664 if pe32plus else 0x14C, 1, 0, 0, 0, opt_size, 0x22)
    opt = 0x58
    struct.pack_into("<H", hdr, opt, 0x20B if pe32plus else 0x10B)
    if pe32plus:
        struct.pack_into("<Q", hdr, opt + 24, base)
    else:
        struct.pack_into("<I", hdr, opt + 28, base)
    struct.pack_into("<I", hdr, opt + 60, 0x200)  # SizeOfHeaders
    ndirs_at, dirs_at = (opt + 108, opt + 112) if pe32plus else (opt + 92, opt + 96)
    struct.pack_into("<I", hdr, ndirs_at, 16)
    if imports:
        struct.pack_into("<II", hdr, dirs_at + 8, sec_rva, 20 * (len(imports) + 1))
    if delay:
        struct.pack_into("<II", hdr, dirs_at + 8 * 13, sec_rva + delay_at, 32 * (len(delay) + 1))
    sh = opt + opt_size
    hdr[sh:sh + 8] = b".rdata\0\0"
    struct.pack_into("<IIII", hdr, sh + 8, sec_size, sec_rva, sec_size, sec_raw)
    return bytes(hdr) + bytes(body)


@pytest.mark.parametrize("pe32plus", [True, False])
def test_pe_imports_read_import_and_delay_tables_without_pefile(tmp_path, monkeypatch, pe32plus):
    """The completeness check must not need pefile: the ClaudeWatch service runs as LocalSystem, whose Python user site is not
    Joe's, so a user-site pefile was invisible there and main 70ebdaeac2's verify ended NO_VERDICT."""
    import builtins
    real = builtins.__import__

    def no_pefile(name, *a, **k):
        if name == "pefile":
            raise ImportError(name)
        return real(name, *a, **k)

    monkeypatch.setattr(builtins, "__import__", no_pefile)
    exe = tmp_path / EXE
    exe.write_bytes(_synthetic_pe(pe32plus, ["SDL3.dll", "KERNEL32.dll"], ["amd_fidelityfx_vk.dll"]))
    assert dp._pe_imports(str(exe)) == {"sdl3.dll", "kernel32.dll", "amd_fidelityfx_vk.dll"}
    if not pe32plus:  # VA-based (attrs bit 0 clear) delay descriptors are a 32-bit VC6 form: the field holds a 32-bit VA
        exe.write_bytes(_synthetic_pe(pe32plus, ["a.dll"], ["old_vc6.dll"], delay_va_based=True))
        assert dp._pe_imports(str(exe)) == {"a.dll", "old_vc6.dll"}
    exe.write_bytes(_synthetic_pe(pe32plus, [], []))
    assert dp._pe_imports(str(exe)) == set()


def test_pe_imports_of_the_running_python_name_its_runtime_dll():
    if sys.platform != "win32":
        pytest.skip("needs a Windows PE")
    names = dp._pe_imports(sys.executable)
    assert any(n.startswith("python3") and n.endswith(".dll") for n in names) or "kernel32.dll" in names


def test_unreadable_exe_is_loud_not_empty(tmp_path):
    exe = tmp_path / EXE
    exe.write_bytes(b"MZ")
    with pytest.raises(RuntimeError, match="cannot read PE imports"):
        dp._pe_imports(str(exe))
    gaps = dp.check_install_complete(str(tmp_path), EXE, str(tmp_path), fix=False)  # a fake MZ file is not a readable PE
    assert len(gaps) == 1 and "cannot read PE imports" in gaps[0]


def test_transitive_imports_are_walked(tmp_path, monkeypatch):
    build, target = tmp_path / "build", tmp_path / "target"
    build.mkdir()
    target.mkdir()
    (target / EXE).write_bytes(b"MZ")
    (build / "a_dep.dll").write_bytes(b"x")
    graph = {EXE: {"a_dep.dll"}, "a_dep.dll": {"b_dep.dll"}}
    monkeypatch.setattr(dp, "RUNTIME_DLLS", ())
    monkeypatch.setattr(dp, "_pe_imports", lambda path: graph.get(Path(path).name, set()))
    gaps = dp.check_install_complete(str(target), EXE, str(build), fix=True)
    assert "b_dep.dll" in gaps and "a_dep.dll" not in gaps


def test_no_exe_anywhere_is_a_gap(tmp_path):
    (tmp_path / "t").mkdir()
    (tmp_path / "b").mkdir()
    gaps = dp.check_install_complete(str(tmp_path / "t"), EXE, str(tmp_path / "b"), fix=False)
    assert any(EXE in g for g in gaps)


@pytest.mark.parametrize("single", [True, False])
def test_viewer_payload_provenance_runtime_and_shaders(tmp_path, monkeypatch, single):
    import os
    build = tmp_path / "build64-ninja"
    build.mkdir()
    if single:
        (build / "build.ninja").touch()
    output = build if single else build / "RelWithDebInfo"
    output.mkdir(exist_ok=True)
    viewer = build / "out/tools/asset_viewer"
    directory = viewer if single else viewer / "RelWithDebInfo"
    directory.mkdir(parents=True)
    exe = directory / "mc2_asset_viewer.exe"
    exe.write_bytes(b"MZ MC2FP1|" + b"a" * 40 + b"|0|test|2026-10-26T00:00:00|test|FP1END")
    shaders = directory / "shaders_vk"
    shaders.mkdir()
    for name in ("mesh_lit.vert", "mesh_lit.frag", "pbr_sphere.vert", "pbr_sphere.frag"):
        (shaders / (name + ".spv")).write_bytes(b"spv")
    (output / "sdl2.dll").write_bytes(b"sdl")
    graph = {exe.name: {"sdl2.dll"}, "sdl2.dll": {"transitive.dll"}}
    monkeypatch.setattr(dp, "_pe_imports", lambda path: graph.get(Path(path).name, set()))
    with pytest.raises(SystemExit):
        dp.viewer_payload(str(output), None, "b" * 40)
    with pytest.raises(SystemExit):
        dp.viewer_payload(str(output), None, "a" * 40)  # missing transitive DLL
    (output / "transitive.dll").write_bytes(b"dep")
    items = dp.viewer_payload(str(output), None, "a" * 40)
    assert {rel for _, rel, _ in items} >= {exe.name, "sdl2.dll", "transitive.dll", "shaders_vk/mesh_lit.vert.spv"}
    # 12-22 laptop: the viewer's folder held another build of SDL3.dll; shipped as "sdl3.dll" it replaced the game's SDL3.dll.
    (directory / "sdl2.dll").write_bytes(b"another build of sdl")
    items = dp.viewer_payload(str(output), None, "a" * 40)
    assert [Path(src) for src, rel, _ in items if rel == "sdl2.dll"] == [output / "sdl2.dll"]
    obj = viewer / "CMakeFiles/mc2_tglloader.dir/stale.obj"
    obj.parent.mkdir(parents=True)
    obj.write_bytes(b"obj")
    os.utime(obj, (exe.stat().st_mtime + 10,) * 2)
    with pytest.raises(SystemExit):
        dp.viewer_payload(str(output), None, "a" * 40)


def test_dirty_viewer_refused_only_under_require_clean(tmp_path, monkeypatch):
    directory = tmp_path / "build64-ninja/out/tools/asset_viewer"
    directory.mkdir(parents=True)
    (tmp_path / "build64-ninja/build.ninja").touch()
    (directory / "mc2_asset_viewer.exe").write_bytes(b"MZ")
    (directory / "shaders_vk").mkdir()
    for name in ("mesh_lit.vert", "mesh_lit.frag", "pbr_sphere.vert", "pbr_sphere.frag"):
        (directory / "shaders_vk" / (name + ".spv")).write_bytes(b"spv")
    monkeypatch.setattr(dp, "require_head_exe", lambda *a, **k: {"dirty": True})
    monkeypatch.setattr(dp, "_pe_imports", lambda path: set())
    output = str(tmp_path / "build64-ninja")
    with pytest.raises(SystemExit):
        dp.viewer_payload(output, None, "a" * 40)                      # v0.4 / gate
    items = dp.viewer_payload(output, None, "a" * 40, require_clean=False)   # lane diag deploy
    assert "mc2_asset_viewer.exe" in {rel for _, rel, _ in items}


def test_completeness_checks_installed_viewer(tmp_path, monkeypatch):
    (tmp_path / EXE).write_bytes(b"MZ")
    (tmp_path / "mc2_asset_viewer.exe").write_bytes(b"MZ")
    monkeypatch.setattr(dp, "RUNTIME_DLLS", ())
    monkeypatch.setattr(dp, "_pe_imports", lambda path: {"viewer_only.dll"}
                        if Path(path).name == "mc2_asset_viewer.exe" else set())
    assert "viewer_only.dll" in dp.check_install_complete(str(tmp_path), EXE, str(tmp_path), fix=False)
