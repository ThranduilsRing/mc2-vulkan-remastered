"""tools/mc2texcook/bake_terrain_detail.py: the baked ground detail is deterministic and periodic (seamless when tiled)."""
import os
import sys

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "mc2texcook"))
pytest.importorskip("cv2")
import bake_terrain_detail as bake  # noqa: E402


def _source(side=256, seed=3):
    rng = np.random.default_rng(seed)
    src = rng.integers(0, 256, (side, side, 4), dtype=np.uint8)
    src[..., 2] = 255
    return src


def test_bake_is_deterministic():
    cfg = bake.MATERIALS["grass"]
    a = bake.make_L("grass", cfg, _source(), 64, 1234)
    b = bake.make_L("grass", cfg, _source(), 64, 1234)
    assert np.array_equal(a, b)
    assert not np.array_equal(a, bake.make_L("grass", cfg, _source(), 64, 99))


@pytest.mark.parametrize("name", ["grass", "dirt", "rock", "forest"])
def test_bake_wraps_without_a_seam(name):
    cfg = bake.MATERIALS[name]
    comp = bake.make_L(name, cfg, _source(), 128, 7)
    # Neighbouring texels across the wrap differ no more than neighbours inside the texture.
    inner = np.abs(np.diff(comp[..., 0:2], axis=1)).mean()
    wrap = np.abs(comp[:, 0, 0:2] - comp[:, -1, 0:2]).mean()
    assert wrap < 3.0 * inner
    inner_y = np.abs(np.diff(comp[..., 0:2], axis=0)).mean()
    wrap_y = np.abs(comp[0, :, 0:2] - comp[-1, :, 0:2]).mean()
    assert wrap_y < 3.0 * inner_y


def test_encode_roundtrip_within_range():
    comp = np.zeros((4, 4, 4), np.float32)
    comp[..., 0] = 1.0
    comp[..., 1] = -0.5
    comp[..., 2] = 0.25
    comp[..., 3] = 0.75
    enc = bake.encode_rgba8(comp)
    assert abs((enc[0, 0, 0] / 255.0 - 0.5) * 2 * bake.RANGE - 1.0) < 0.02
    assert abs((0.5 - enc[0, 0, 1] / 255.0) * 2 * bake.RANGE + 0.5) < 0.02
