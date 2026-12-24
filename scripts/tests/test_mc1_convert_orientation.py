"""Fable 2.1 reference anchors and the actual emitted texture."""
import io
from types import SimpleNamespace

import numpy as np
import pytest
from PIL import Image

from tools.mc1_convert.emit import tacmap_packet, tacmap_position


@pytest.mark.parametrize("cell,reference", [
    ((148, 190), (0.61, 0.44)),
    ((194, 241), (0.61, 0.69)),
    ((109, 232), (0.88, 0.45)),
    ((147, 135), (0.43, 0.28)),
])
def test_reference_marker(cell, reference):
    pos = tacmap_position(*cell, 360)
    assert max(abs(a - b) for a, b in zip(pos, reference)) <= 0.04
    raw = tacmap_packet(120, [False] * 14400,
                        [SimpleNamespace(cell=cell, anchored=True)])
    pixels = np.asarray(Image.open(io.BytesIO(raw)).convert("RGB"))
    ys, xs = np.where(np.all(pixels == (165, 165, 160), axis=2))
    assert len(xs) == 9
    assert abs((xs.mean() + 0.5) / 128 - pos[0]) <= 1 / 128
    assert abs((ys.mean() + 0.5) / 128 - pos[1]) <= 1 / 128


def test_inverse_sampling_and_void_markers():
    water = [r < 60 for r in range(120) for c in range(120)]
    raw = tacmap_packet(120, water, [SimpleNamespace(cell=(0, 0), anchored=True)])
    pixels = np.asarray(Image.open(io.BytesIO(raw)).convert("RGB"))
    assert tuple(pixels[20, 100]) == (45, 80, 130)
    assert tuple(pixels[100, 20]) == (85, 105, 58)
    assert not np.any(np.all(pixels == (165, 165, 160), axis=2))
    # The playable source diamond maps onto the entire output square.
    assert not np.any(np.all(pixels == 0, axis=2))
