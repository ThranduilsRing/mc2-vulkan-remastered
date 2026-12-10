"""sim_determinism.data_fingerprint counts a deploy-cooked render-only tree sidecar at its stock cook size (W138h)."""
from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import sim_determinism as sim  # noqa: E402

STOCK = b"s" * 22
UPSCALED = b"u" * 140


def _install(tmp_path, ktx2=None):
    inst = tmp_path / "inst"
    (inst / "data" / "tgl" / "128").mkdir(parents=True)
    (inst / "data" / "tgl" / "128" / "a_palm.tga").write_bytes(b"stock")
    if ktx2 is not None:
        (inst / "data" / "tgl" / "128" / "a_palm.ktx2").write_bytes(ktx2)
    return inst


def _pins(tmp_path, monkeypatch, **row):
    pins = tmp_path / "tree-upscale.json"
    pins.write_text(json.dumps({"a_palm": dict({"ktx2_sha256": hashlib.sha256(UPSCALED).hexdigest()}, **row)}))
    monkeypatch.setattr(sim, "TREE_UPSCALE_PINS", str(pins))


def _digest(inst):
    return sim.data_fingerprint(str(inst), {"overlay": {}, "stock_digest": ""})["stock_digest"]


def test_packed_render_only_art_is_outside_the_stock_digest(tmp_path):
    # tga/ktx2/png/glb under data/tgl live in the packs on a deployed install: loose or packed, the digest agrees.
    loose = _install(tmp_path / "a", STOCK)
    (loose / "data" / "tgl" / "128" / "a_oak.png").write_bytes(b"png")
    (loose / "data" / "tgl" / "a_oak.glb").write_bytes(b"glb")
    packed = tmp_path / "b" / "inst"
    (packed / "data" / "tgl" / "128").mkdir(parents=True)
    assert _digest(loose) == _digest(packed)
    # Everything else loose still moves it.
    (loose / "data" / "tgl" / "a_oak.ini").write_bytes(b"ini")
    assert _digest(loose) != _digest(packed)


def test_case_variant_path_still_matches_the_pin(tmp_path, monkeypatch):
    _pins(tmp_path, monkeypatch, bytes=len(UPSCALED), stock_bytes=len(STOCK))

    def variant(name, payload):
        inst = _install(tmp_path / name)
        (inst / "data" / "tgl" / "128" / "A_Palm.ktx2").write_bytes(payload)
        return _digest(inst)

    assert variant("a", UPSCALED) == variant("b", STOCK)


def test_missing_pin_file_exempts_nothing_silently(tmp_path, capsys):
    assert sim.render_only_sidecar_sizes(str(tmp_path / "absent.json")) == {}
    assert capsys.readouterr().err == ""


def test_malformed_pin_file_warns(tmp_path, capsys):
    bad = tmp_path / "bad.json"
    bad.write_text("{nope")
    assert sim.render_only_sidecar_sizes(str(bad)) == {}
    assert "WARNING" in capsys.readouterr().err


def test_repo_pins_cover_the_shipped_sidecars():
    sizes = sim.render_only_sidecar_sizes()
    assert "data/tgl/128/a_palm.ktx2" in sizes
    assert all(up and sha and stock for up, sha, stock in sizes.values()), "every shipped pin names its upscaled and stock cook sizes"


def test_sim_code_identity_ignores_renderer_but_tracks_gate_axis_and_assimp(tmp_path):
    import shutil
    import subprocess

    cmake = shutil.which("cmake") or str(Path("C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"))
    root = tmp_path / "src"
    inputs = {
        # sim_render.cpp sits inside the legacy simulation segment and terrain_render.cpp matches the mclib allowlist
        # (terrain*); both are renderer sources the identity must exclude. terrain_update.cpp is the included control.
        "CMakeLists.txt": '\"code/artlry.cpp\"\n\"code/sim_render.cpp\"\n\"code/weather.cpp\"',
        "mclib/CMakeLists.txt": "terrain_render.cpp\nterrain_update.cpp\n",
        "scripts/sim_include_scope.json": '{"translation_units": []}',
        "scripts/build_inputs.txt": "code\n",
        "cmake/pipeline_definition_sources.txt": "# no pipeline sources in this fixture\n",
        "code/artlry.cpp": '#include "sim.h"\n',
        "code/sim.h": 'MC2_MECH_SKEL_HEIGHT',
        "code/weather.cpp": "simulation",
        "code/sim_render.cpp": "renderer",
        "mclib/terrain_render.cpp": "renderer",
        "mclib/terrain_update.cpp": "terrain simulation",
        "mclib/vk_scene_renderer.cpp": "renderer",
        "Gates/gate_rows_2.inc": 'P("MC2_MECH_SKEL_HEIGHT", Float, 50.0, "code"),',
        "RenderCore/axis_convert.h": "axis",
        "3rdparty/assimp/CMakeLists.txt": "version 6.0",
    }
    for name, value in inputs.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(value)
    out = tmp_path / "generated" / "fingerprint.h"

    def identity():
        from scripts import console_child
        # background-launch: allow CMake script-only fingerprint fixture; no game or console window.
        subprocess.run([cmake, f"-DOUT={out}", f"-DSRC_DIR={root}", "-P",
                        str(ROOT / "cmake/GenerateBuildFingerprint.cmake")], check=True, capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
        return (out.parent / "sim_code_identity.h").read_text()

    first = identity()
    # The fixture must be able to see a listed sim source before "unchanged" means anything for the renderer ones.
    for name in ("code/sim_render.cpp", "mclib/terrain_render.cpp", "mclib/vk_scene_renderer.cpp"):
        (root / name).write_text("new rendering")
        assert identity() == first, name
    for name in ("code/sim_render.cpp", "mclib/terrain_render.cpp", "mclib/vk_scene_renderer.cpp"):
        (root / name).write_text(inputs[name])
    for name in ("Gates/gate_rows_2.inc", "RenderCore/axis_convert.h", "3rdparty/assimp/CMakeLists.txt", "code/sim.h", "mclib/terrain_update.cpp"):
        path = root / name
        path.write_text(inputs[name].replace("50.0", "51.0") if name.startswith("Gates/") else inputs[name] + " changed")
        assert identity() != first, name
        path.write_text(inputs[name])


def test_sim_code_identity_fails_when_the_simulation_range_markers_are_gone(tmp_path):
    import shutil
    import subprocess
    from scripts import console_child

    cmake = shutil.which("cmake") or str(Path("C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"))
    root = tmp_path / "src"
    (root / "scripts").mkdir(parents=True)
    (root / "mclib").mkdir()
    (root / "CMakeLists.txt").write_text('"code/artlry.cpp"\n')  # weather.cpp renamed away
    (root / "mclib/CMakeLists.txt").write_text("")
    (root / "scripts/sim_include_scope.json").write_text('{"translation_units": []}')
    # background-launch: allow CMake script-only fingerprint fixture; no game or console window.
    result = subprocess.run([cmake, f"-DOUT={tmp_path / 'out' / 'fingerprint.h'}", f"-DSRC_DIR={root}", "-P",
                             str(ROOT / "cmake/GenerateBuildFingerprint.cmake")], capture_output=True, text=True,
                            **console_child.child_kwargs(redirected=True))
    assert result.returncode != 0
    assert "range markers" in result.stderr
    assert not (tmp_path / "out" / "sim_code_identity.h").exists()
