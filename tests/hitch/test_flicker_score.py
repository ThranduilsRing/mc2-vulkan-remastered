"""scripts/flicker_score.py: a static burst scores ~0 flicker, a toggling region scores high inside its mask only."""
import pathlib
import sys

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "scripts"))
import flicker_score as fs  # noqa: E402


def _stack(n=30):
    base = np.random.default_rng(1).uniform(60, 200, (64, 64)).astype(np.float32)
    return np.stack([base.copy() for _ in range(n)])


def test_static_scene_scores_zero():
    r = fs.score(_stack(), {})
    assert r["all"]["mean_std"] == 0.0 and r["all"]["flicker_pct"] == 0.0


def test_flicker_is_localised_to_its_mask():
    s = _stack()
    s[::2, 10:20, 10:20] -= 40.0
    m = np.zeros((64, 64), bool)
    m[10:20, 10:20] = True
    r = fs.score(s, {"decal": m, "quiet": ~m})
    assert r["decal"]["flicker_pct"] == 100.0
    assert r["quiet"]["flicker_pct"] == 0.0
