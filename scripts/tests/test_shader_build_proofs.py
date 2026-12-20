"""Astra HIGH #147-#151 and #68: shader build / reflection / reload proof gaps (in-memory fixtures)."""
import importlib.util
import os
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
for sub in ("scripts", "tools/shader_offline_build", "tools/shader_reflect"):
    sys.path.insert(0, str(ROOT / sub))

import build_variants  # noqa: E402
import slang_compile  # noqa: E402
import reflect  # noqa: E402
import vk_shader_reload  # noqa: E402


def _emit(spv_dir, check, spirv_bytes):
    fails, built, index = [], [], []
    build_variants._emit_record(
        SimpleNamespace(check=check), fails, built, index, {}, spv_dir, "base", "frag", "default", [], "vid",
        "base.frag.default.spv", "src", build_variants.sha256(spirv_bytes),
        {"ubos": [], "ssbos": [], "samplers": [], "images": [], "types": {}, "inputs": [], "outputs": []},
        lambda b, s, d: f"{b}|{s}|", {})
    return fails


def test_147_check_reads_packaged_spirv(tmp_path):
    good = b"\x03\x02\x23\x07 good spirv"
    assert _emit(tmp_path, False, good) == []
    art = tmp_path / "base.frag.default.spv"
    art.write_bytes(good)
    assert _emit(tmp_path, True, good) == []
    art.write_bytes(good + b"corrupt")
    assert any("packaged SPIR-V" in f for f in _emit(tmp_path, True, good))
    art.unlink()
    assert any("packaged SPIR-V" in f for f in _emit(tmp_path, True, good))


def test_148_bridged_duplicate_descriptor_slot(tmp_path):
    src = tmp_path / "x.frag.slang"
    src.write_text("// slang-allow-glsl\nvoid main() {}\n", encoding="utf-8")
    raw = {"textures": [{"name": "a", "set": 0, "binding": 1}, {"name": "b", "set": 0, "binding": 1}]}
    errors = slang_compile.validate_reflection(raw, src, allow_glsl=True)
    assert any("duplicate descriptor" in e for e in errors), errors


def test_149_bake_never_deletes_its_source(tmp_path):
    src = tmp_path / "x.frag.slang"
    src.write_text("void main() {}\n", encoding="utf-8")
    ok, diag = slang_compile.bake(src, src)
    assert not ok and src.read_text(encoding="utf-8") == "void main() {}\n", diag
    inc = tmp_path / "inc.slang"
    inc.write_text("// helper\n", encoding="utf-8")
    src.write_text('#include "inc.slang"\nvoid main() {}\n', encoding="utf-8")
    ok, diag = slang_compile.bake(src, inc)
    assert not ok and inc.is_file(), diag


def _norm(raw):
    return reflect.serialize_contract(reflect.normalize(raw, "s.frag", "frag", "default", []))


def test_150_descriptor_set_and_texture_binding_change_the_contract():
    tex = {"textures": [{"type": "sampler2D", "name": "sceneTex", "set": 0, "binding": 0}]}
    moved = {"textures": [{"type": "sampler2D", "name": "sceneTex", "set": 0, "binding": 3}]}
    assert _norm(tex) != _norm(moved)
    assert "sceneTex" in _norm(tex)
    ubo = {"ubos": [{"type": "_1", "name": "U", "set": 0, "binding": 1, "block_size": 16}],
           "types": {"_1": {"name": "U", "members": [{"name": "m", "type": "vec4", "offset": 0}]}}}
    ubo2 = {**ubo, "ubos": [dict(ubo["ubos"][0], set=2)]}
    assert _norm(ubo) != _norm(ubo2)
    assert _norm({"images": [{"type": "image2D", "name": "i", "set": 0, "binding": 1}]}) != _norm({})


def test_151_matrix_orientation_array_dims_and_block_size_change_the_contract():
    def raw(**member):
        m = {"name": "mvp", "type": "mat4", "offset": 0, "matrix_stride": 16}
        m.update(member)
        return {"ubos": [{"type": "_1", "name": "U", "set": 0, "binding": 0, "block_size": 64}],
                "types": {"_1": {"name": "U", "members": [m]}}}
    assert _norm(raw()) != _norm(raw(row_major=True))
    assert _norm(raw(array=[2])) != _norm(raw(array=[3]))
    bigger = raw()
    bigger["ubos"][0]["block_size"] = 128
    assert _norm(raw()) != _norm(bigger)


def test_68_concurrent_reloads_publish_the_bytes_they_validated(tmp_path, monkeypatch):
    install = tmp_path / "install"
    live = install / "shaders/vulkan/x.frag.spv"
    live.parent.mkdir(parents=True)
    live.write_bytes(b"live")
    src = tmp_path / "x.frag"
    src.write_text("void main() {}", encoding="utf-8")
    monkeypatch.setattr(vk_shader_reload.reflect, "_find_tools", lambda: ("glslang", "cross"))
    compiles = []

    def fake_run(cmd, **kw):
        data = f"candidate-{len(compiles)}".encode()
        compiles.append(data)
        Path(cmd[cmd.index("-o") + 1]).write_bytes(data)
        return SimpleNamespace(returncode=0, stdout="", stderr="")
    monkeypatch.setattr(subprocess, "run", fake_run)
    nested = []

    def fake_reflect(path, cross):
        if not nested:   # invocation B runs completely while A is between compile and publish
            nested.append(True)
            monkeypatch.setattr(sys, "argv", ["x", "--install", str(install), "--shader", "x.frag", "--source", str(src)])
            assert vk_shader_reload.main() == 0
        return True, "", {}
    monkeypatch.setattr(vk_shader_reload.reflect, "reflect_spv", fake_reflect)
    monkeypatch.setattr(sys, "argv", ["x", "--install", str(install), "--shader", "x.frag", "--source", str(src)])
    assert vk_shader_reload.main() == 0
    lines = (install / "shader_reload.request").read_text(encoding="utf-8").split("\n")
    published = install / lines[2]
    assert vk_shader_reload.fnv(published.read_bytes()) == lines[4]
    assert published.read_bytes() == compiles[0]   # A's own bytes, not B's
