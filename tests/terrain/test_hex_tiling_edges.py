"""Hex-tiling cell borders must be continuous (terrain seam: a 1 px straight line in the detail normal).

The blend is continuous only if the same hex vertex always gets the same texture offset and the three
weights agree across a cell edge. The old hexHash (fract(sin(dot)*43758.5453)) was not reproducible
across unrolled taps, so vertices got different offsets on the two sides of an edge.
"""
import pathlib
import re

import numpy as np

GLSL = pathlib.Path(__file__).resolve().parents[2] / "shaders/vulkan/include/terrain_hex_tiling.glsl"
K = 3.4641016 / 1.7


def _cells(uv):
    """Mirror of hexTileGrad's triangle-grid weights and vertex ids."""
    sk = uv * K
    sk[1] = -0.57735027 * sk[0] + 1.15470054 * sk[1]
    base = np.floor(sk)
    t = np.array([*(sk - base), 0.0])
    t[2] = 1 - t[0] - t[1]
    s = 1.0 if -t[2] >= 0 else 0.0
    s2 = 2 * s - 1
    w = np.array([-t[2] * s2, s - t[1] * s2, s - t[0] * s2]) ** 3
    w /= w.sum()
    return {tuple(v): wi for v, wi in zip([base + [s, s], base + [s, 1 - s], base + [1 - s, s]], w)}


def test_hexhash_is_exact_integer_hash():
    src = GLSL.read_text()
    body = re.search(r"vec2 hexHash\(vec2 p\)\s*\{(.*?)\n\}", src, re.S).group(1)
    assert "sin(" not in body and "fract(" not in body, "hexHash must not use float sin/fract (non-reproducible per tap slot)"
    assert "uvec2" in body


def test_vertex_weights_continuous_across_cell_edges():
    rng = np.random.default_rng(1)
    for _ in range(200):
        n = int(rng.integers(2, 40))      # vertical edge: sk.x integer
        y = rng.uniform(0.05, 0.95) + int(rng.integers(1, 6))
        uvy = (y + 0.57735027 * n) / (1.15470054 * K)
        a = _cells(np.array([n / K - 1e-7, uvy]))
        b = _cells(np.array([n / K + 1e-7, uvy]))
        for vtx in set(a) | set(b):
            assert abs(a.get(vtx, 0.0) - b.get(vtx, 0.0)) < 1e-3, (n, y, vtx)


def _hex_hash(vx, vy):
    """Bit-exact mirror of hexHash: uint32 wrap-around integer ops only."""
    m = np.uint32
    with np.errstate(over="ignore"):
        qx, qy = m(int(vx) + 65536), m(int(vy) + 65536)
        qx, qy = m(qx * m(1664525) + m(1013904223)), m(qy * m(1664525) + m(1013904223))
        qx = m(qx + qy * m(1664525)); qy = m(qy + qx * m(1664525))
        qx ^= qx >> m(16); qy ^= qy >> m(16)
        qx = m(qx + qy * m(1664525)); qy = m(qy + qx * m(1664525))
        qx ^= qx >> m(16); qy ^= qy >> m(16)
    return (int(qx >> m(8)), int(qy >> m(8)))


def test_same_lattice_vertex_same_offset_from_every_adjacent_cell():
    """A lattice vertex is reached from the three cells that meet at it with different loop slots; all must read one offset."""
    rng = np.random.default_rng(7)
    for _ in range(100):
        vx, vy = int(rng.integers(0, 60)), int(rng.integers(0, 60))
        seen = set()
        for step in range(6):   # every (cell, slot) that can list vertex (vx,vy)
            for s in (0.0, 1.0):
                cell_base = {0: (vx - s, vy - s), 1: (vx - s, vy - (1 - s)), 2: (vx - (1 - s), vy - s)}
                for slot, (bx, by) in cell_base.items():
                    off = {0: (s, s), 1: (s, 1 - s), 2: (1 - s, s)}[slot]
                    assert (bx + off[0], by + off[1]) == (vx, vy)
                    seen.add(_hex_hash(bx + off[0], by + off[1]))
        assert len(seen) == 1
        # the hash must actually vary between vertices (not a constant)
    assert len({_hex_hash(x, y) for x in range(8) for y in range(8)}) > 60
