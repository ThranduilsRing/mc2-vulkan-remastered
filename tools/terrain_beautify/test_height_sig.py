#!/usr/bin/env python3
"""TERRAIN-BEAUTY-SIG-1: the gameplay-height signature binds a bake to one grid."""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from height_sig import height_sig  # noqa: E402


def grid(side=100):
    r = np.random.RandomState(7)
    return (r.rand(side, side) * 800.0).astype(np.float32)


def test_match():
    g = grid()
    assert height_sig(g) == height_sig(g.copy())


def test_one_cell_edit_rejected():
    g = grid()
    e = g.copy()
    e[41, 17] += 1.0
    assert height_sig(g) != height_sig(e)


def test_size_mismatch_rejected():
    assert height_sig(grid(100)) != height_sig(grid(120))
    assert height_sig(grid(100)).split()[0] == "100"


def test_known_vector():
    # pins the byte layout the C++ side hashes: u32 side, then float32 LE rows
    assert height_sig(np.zeros((2, 2), dtype=np.float32)) == "2 " + format(
        __import__("height_sig").fnv1a64(b"\x02\x00\x00\x00" + b"\x00" * 16), "016x")

def test_cpp_fixture():
    elev = np.array([[0, 1.5, -2.25], [100, 3.75, 0.125], [7, 8, 9.5]])
    assert height_sig(elev) == "3 08878b3b0a6edae3"


def test_gi_hook_stages_gameplay_grid_and_loose_sidecar(tmp_path, monkeypatch):
    import subprocess
    import mission_sidecar
    import mission_terrain_analyzer

    heights = grid(4)
    pak = tmp_path / "mc2_01.pak"
    monkeypatch.setattr(mission_sidecar, "read_packets", lambda path: [path])
    monkeypatch.setattr(mission_sidecar, "locate_mapdata", lambda packets: (0, 4, b""))
    monkeypatch.setattr(mission_terrain_analyzer, "extract_layers", lambda *args: {"elev": heights})
    calls = []
    monkeypatch.setattr(subprocess, "run", lambda args, check: calls.append((args, check)))
    output = mission_sidecar.cook_terrain_gi(Path("terrain_cook"), pak, Path("atlas.rgba"), 8, 8,
                                             (-256, 256), 384, tmp_path)
    assert output == tmp_path / "data/missions/mc2_01.beauty/lighting.mc2gi"
    [(args, checked)] = calls
    assert checked and args[1:10] == ["atlas.rgba", "8", "8", "384", str(output),
                                      "--origin", "-256", "256", "--gi"]
    assert args[11] == "4"
    assert Path(args[10]).read_bytes() == heights.astype("<f4").tobytes()
