"""tools/toy_scene/compare.py is a STRICT parity gate (PERF-17.1): a missing scope/pose/toggle fails, water is compared, a close pair passes."""
import copy
import importlib.util
import json
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("toy_compare", ROOT / "tools/toy_scene/compare.py")
cmp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cmp)

SCOPE_BASE = {"VKIsl.Terrain.Patches": 3.0, "VKIsl.Post.ShadowResolve": 0.8, "VKIsl.AA.SMAA1x": 0.5, "VKIsl.Water": 1.2}
# toggle deltas (ms) the game shows; the toy is built from these
GAME_DELTA = {"VKIsl.Terrain.Patches": -1.0, "VKIsl.Post.ShadowResolve": -0.4, "VKIsl.AA.SMAA1x": -0.3, "VKIsl.Water": -0.6, "total": -2.0}


def run(delta_scale=1.0, drop=()):
    """One measure.py-shaped run: base plus a toggle that subtracts GAME_DELTA * delta_scale from every scope; `drop` removes scopes."""
    def one(toggled):
        scopes = {k: {"median": v + (GAME_DELTA[k] * delta_scale if toggled else 0.0), "n": 7} for k, v in SCOPE_BASE.items() if k not in drop}
        total = 9.0 + (GAME_DELTA["total"] * delta_scale if toggled else 0.0)
        return {"scopes": scopes, "groups": {} if "total" in drop else {"total": {"median": total, "n": 7}}}
    return {"poses": {"inland_low": {"base": one(False), "hex_off": one(True)}}}


def verdicts(g, t, **kw):
    rows, bad = cmp.compare(g, t, **kw)
    return rows, bad


def test_water_scope_is_compared():
    assert "VKIsl.Water" in cmp.SCOPES
    rows, bad = verdicts(run(), run())
    assert bad == 0
    assert any(r["scope"] == "VKIsl.Water" for r in rows)


def test_matching_pair_passes():
    rows, bad = verdicts(run(), run())
    assert bad == 0
    assert {r["verdict"] for r in rows} == {"match"}
    assert {r["scope"] for r in rows} == set(cmp.SCOPES)


def test_within_tolerance_pair_passes():
    # toy deltas 10% larger than the game's: inside the default 15%
    rows, bad = verdicts(run(), run(delta_scale=1.10))
    assert bad == 0, rows


def test_outside_tolerance_pair_fails():
    rows, bad = verdicts(run(), run(delta_scale=1.5))
    assert bad > 0
    assert any(r["verdict"] == "MISMATCH" for r in rows)


@pytest.mark.parametrize("scope", ["VKIsl.Water", "VKIsl.Terrain.Patches", "total"])
def test_scope_missing_from_toy_fails(scope):
    rows, bad = verdicts(run(), run(drop=(scope,)))
    assert bad >= 1
    miss = [r for r in rows if r["verdict"].startswith("MISSING scope") and r["scope"] == scope]
    assert miss and "toy" in miss[0]["verdict"] and "game" not in miss[0]["verdict"]


@pytest.mark.parametrize("scope", ["VKIsl.Water", "VKIsl.Post.ShadowResolve", "total"])
def test_scope_missing_from_game_fails(scope):
    rows, bad = verdicts(run(drop=(scope,)), run())
    assert bad >= 1
    miss = [r for r in rows if r["verdict"].startswith("MISSING scope") and r["scope"] == scope]
    assert miss and "game" in miss[0]["verdict"] and "toy" not in miss[0]["verdict"]


def test_scope_missing_from_both_fails_unless_optional():
    g, t = run(drop=("VKIsl.Water",)), run(drop=("VKIsl.Water",))
    _, bad = verdicts(g, t)
    assert bad >= 1
    rows, bad = verdicts(g, t, optional=("VKIsl.Water",))
    assert bad == 0, rows


def test_optional_scope_absent_from_one_side_still_fails():
    _, bad = verdicts(run(drop=("VKIsl.Water",)), run(), optional=("VKIsl.Water",))
    assert bad >= 1


def test_missing_pose_or_toggle_in_toy_fails():
    t = run()
    del t["poses"]["inland_low"]["hex_off"]
    _, bad = verdicts(run(), t)
    assert bad >= 1
    t = run()
    t["poses"] = {}
    _, bad = verdicts(run(), t)
    assert bad >= 1


def test_nothing_compared_fails():
    g = {"poses": {"inland_low": {"base": run()["poses"]["inland_low"]["base"]}}}
    rows, bad = verdicts(g, copy.deepcopy(g))
    assert bad == 1 and "NOTHING COMPARED" in rows[-1]["verdict"]


def test_cli_exit_codes(tmp_path, capsys):
    gp, tp, bp = tmp_path / "g.json", tmp_path / "t.json", tmp_path / "b.json"
    gp.write_text(json.dumps(run()))
    tp.write_text(json.dumps(run()))
    bp.write_text(json.dumps(run(drop=("VKIsl.Water",))))
    import sys
    argv = sys.argv
    try:
        sys.argv = ["compare.py", str(gp), str(tp)]
        assert cmp.main() == 0
        sys.argv = ["compare.py", str(gp), str(bp)]
        assert cmp.main() == 1
    finally:
        sys.argv = argv
    assert "MISSING scope in toy" in capsys.readouterr().out


def ab(delta, significant=True, pair=("base", "rt_sun_off")):
    """One measure.py --ab pose record (flat summary, as written by measure.py)."""
    return {"A": pair[0], "B": pair[1], "terrain_A_ms": 3.0, "terrain_B_ms": 3.0 + delta, "delta_ms": delta, "noise_ms": 0.02, "significant": significant}


def test_ab_documents_compare_on_the_terrain_delta():
    rows, bad = cmp.compare_ab({"poses": {"p": ab(-1.0)}}, {"poses": {"p": ab(-1.1)}})
    assert bad == 0 and rows[0]["verdict"] == "match"
    rows, bad = cmp.compare_ab({"poses": {"p": ab(-1.0)}}, {"poses": {"p": ab(-0.26)}})
    assert bad == 1 and rows[0]["verdict"] == "MISMATCH"


@pytest.mark.parametrize("toy,why", [
    ({"poses": {}}, "MISSING pose"),
    ({"poses": {"p": {"A": "base", "B": "rt_sun_off"}}}, "MISSING delta_ms"),
    ({"poses": {"p": ab(-1.0, pair=("base", "hex_off"))}}, "MISMATCH pair"),
])
def test_ab_fails_closed(toy, why):
    rows, bad = cmp.compare_ab({"poses": {"p": ab(-1.0)}}, toy)
    assert bad == 1 and rows[0]["verdict"].startswith(why)


def test_ab_game_delta_inside_noise_cannot_certify():
    rows, bad = cmp.compare_ab({"poses": {"p": ab(-0.01, significant=False)}}, {"poses": {"p": ab(-0.01)}})
    assert bad == 1 and rows[0]["verdict"].startswith("NO GAME SIGNAL")
    assert cmp.compare_ab({"poses": {}}, {"poses": {}})[1] == 1
