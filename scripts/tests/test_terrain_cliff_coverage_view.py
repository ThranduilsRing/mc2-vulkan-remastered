"""TERRAIN-26 slice 1: terrain debug view 30 (MC2_SHADOW_DEBUG_MODE=30) colours cliff coverage on the triangles the terrain pass
draws, so the coverage check binds to the rendered surface by construction (owner 12-10 21:27; reviews/cliffs-scans-astra-1212.md
rank 3/8). Static checks: the view uses the same weights as the cliff material, it is compiled out at mode 0 (spec constant), it does
not open the CSM inset, and the owner-viewed cliff poses (plus the TERRAIN-25 water-shadow cameras) are on main."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADERS = [ROOT / "shaders/vulkan/terrain_tier1_baked.frag.slang", ROOT / "shaders/vulkan/terrain_tier1.frag.slang"]
CLIFF = ROOT / "shaders/vulkan/terrain/terrain_cliff_material.slang"
POST = ROOT / "GameOS/gameos/gos_postprocess.cpp"
BOOKMARKS = ROOT / "tests/visual/bookmarks"


def _code(path):
    return "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())


def _mode30(code):
    i = code.find("else if (kCsmDebugMode == 30)")
    assert i >= 0
    return code[i:code.find("return; }", i)]


def test_view_in_both_terrain_shaders_and_compiled_out_at_zero():
    for path in SHADERS:
        code = _code(path)
        assert re.search(r"\[\[vk::constant_id\(0\)\]\]\s*const int kCsmDebugMode = 0;", code), path.name
        body = _mode30(code)
        assert "crTerrainCliff(v_worldPos.xy)" in body and "cliffRockWeight(abs(baseNormal.z))" in body, path.name
        # it sits in the existing debug chain, before the lamp/lighting resolve
        assert code.find("else if (kCsmDebugMode == 30)") < code.find("float normalSize = float(tex"), path.name


def test_view_weights_match_the_cliff_material():
    cliff = _code(CLIFF)
    # cliff detail lands on cliffRockWeight(|nz|) x blocked (crApply and mv_cliffMaterial); navigable rock on the unblocked share
    assert re.search(r"float cb = cliffRockWeight\(abs\(macroN\.z\)\) \* blocked;", cliff)
    assert re.search(r"float cb = cliffRockWeight\(abs\(macroN\.z\)\);\s*\n\s*if \(cb \* blocked <= 0\.01\) return;", cliff)
    for path in SHADERS:
        body = _mode30(_code(path))
        assert "covBlocked * covSteep" in body and "(1.0 - covBlocked) * covSteep" in body


def test_mode_30_does_not_open_the_csm_inset():
    code = _code(POST)
    m = re.search(r"else if \((sdEnv\[0\] == '[^']+'(?: \|\| sdEnv\[0\] == '[^']+')*)\)", code)
    assert m, "CSM inset parse moved; recheck the mode number"
    assert "'3'" not in m.group(1)


def test_cliff_coverage_bookmarks():
    for mission in ("mc2_04", "mc2_08"):
        doc = json.loads((BOOKMARKS / f"{mission}_cliff_coverage.json").read_text(encoding="utf-8"))
        assert doc["mission"] == mission and len(doc["_note"]) > 40
        poses = doc["bookmarks"]
        projs = {b["proj"] for b in poses if b["name"].startswith("cliff_")}
        assert {12.0, 25.0, 60.0, 90.0} <= projs, (mission, projs)
        assert any(b["name"] == "cliff_pullback" for b in poses)
        assert sum(1 for b in poses if "water_shadow" in b["covers"]) == 2
        assert all(b.get("covers") for b in poses)
