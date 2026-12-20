"""Astra HIGH 12-19: the triplanar derivative footprint must carry the same per-plane signs as the UV projection (a negated v
without a negated dv mirrors the anisotropic footprint on oblique cliffs), and the baked terrain shader must not read an
uninitialised TerrainCacheSample."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CLIFF = ROOT / "shaders/vulkan/terrain/terrain_cliff_material.slang"
BAKED = ROOT / "shaders/vulkan/terrain_tier1_baked.frag.slang"


def _code(path):
    return "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())


def _fn(code, name):
    i = code.index("void " + name + "(")
    return code[i:code.index("\n}\n", i)]


def _norm(s):
    return re.sub(r"\s+", "", s)


def test_crapply_derivatives_follow_uv_signs():
    body = _norm(_fn(_code(CLIFF), "crApply"))
    assert "(i==0?float2(wp.y,-wp.z):i==1?float2(wp.x,-wp.z):float2(wp.x,-wp.y))/CR_TS" in body
    for d in ("wpDx", "wpDy"):
        assert (f"(i==0?float2({d}.y,-{d}.z):i==1?float2({d}.x,-{d}.z):float2({d}.x,-{d}.y))/CR_TS") in body, d


def test_crnavigable_derivatives_follow_uv_signs():
    body = _norm(_fn(_code(CLIFF), "crNavigable"))
    for d in ("dx", "dy"):
        assert f"(i==0?float2({d}.y,-{d}.z):i==1?float2({d}.x,-{d}.z):{d}.xy)/CN_TS" in body, d


def test_cache_tint_guarded_and_tc_initialised():
    code = _code(BAKED)
    assert re.search(r"TerrainCacheSample\s+tc\s*=\s*\(TerrainCacheSample\)\s*0\s*;|TerrainCacheSample\s+tc\s*=\s*\{\s*\}\s*;", code)
    m = re.search(r"if \(([^)]*)\) lit \*= tc\.weight", code)
    assert m and "cached" in m.group(1) and "kTerrainCache == 3" in m.group(1)
