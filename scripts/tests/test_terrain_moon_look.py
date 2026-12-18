"""TERRAIN-04.3 slice 1: the moon (authored-only terrain) look A/B behind MC2_TERRAIN_MOON_LOOK (default 0 = the shipped look).
bit 1 = no biome cliff rock on the moon's steep faces (owner 11-25 / 11-28: "mission 13 ... must NOT get the cliff texture"),
bit 2 = a finer octave of the authored detail normal (owner 12-10: moon terrain "kinda low-res").
Static checks: ships OFF, the OFF path is today's code, and the gate can only reach authored-only missions (mc2_13 today)."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GATES = ROOT / "Gates/gate_table.json"
RUN = ROOT / "GameOS/gameos/vulkan_terrain_island_run.cpp"
DETAIL = ROOT / "shaders/vulkan/terrain/terrain_detail_normal.slang"
BAKED = ROOT / "shaders/vulkan/terrain_tier1_baked.frag.slang"
MISSIONS = ROOT / "data/missions"


def _code(path):
    return "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())


def test_gate_defaults_off():
    rows = json.loads(GATES.read_text(encoding="utf-8"))["gates"]
    row = next(r for r in rows if r["name"] == "MC2_TERRAIN_MOON_LOOK")
    assert row["default"] == 0 and row["kind"] == "Int" and row["range"]["hi"] == 3


def test_gate_reaches_authored_only_terrain_only():
    code = _code(RUN)
    assert re.search(r'moonLook\s*=\s*g_terrainAuthoredMaterialsOnly\s*\?\s*mc2::gate::get<"MC2_TERRAIN_MOON_LOOK">\(\)\s*:\s*0', code)
    authored = [p.name for p in MISSIONS.glob("*.biome.fit") if re.search(r"AuthoredOnly\s*=\s*true", p.read_text(errors="ignore"))]
    assert authored == ["mc2_13.biome.fit"], authored   # a second authored-only mission must be named in the brief's proof


def test_bit1_only_drops_the_biome_cliff_rock():
    code = _code(RUN)
    line = next(l for l in code.splitlines() if "u.concreteDetail |= 8" in l)
    assert "(moonLook & 1) == 0" in line and "g_terrainAuthoredMaterialsOnly" in line
    # bit 8 is the only route to crApply on authored-only terrain
    assert re.search(r"else if \(\(TS_concreteDetail & 8\) != 0\)\s*\n?\s*crApply", _code(BAKED))


def test_bit2_fine_octave_and_off_path_unchanged():
    code = _code(RUN)
    assert re.search(r"\(moonLook & 2\) != 0 \? 3\.0f : 2\.0f", code)
    d = _code(DETAIL)
    fn = d[d.find("float3 mv_authoredDetailNormal"):]
    fn = fn[:fn.find("\n}") + 2]
    assert "if (uT.reserved220 > 2.5)" in fn
    # A gate branch that merely returns the old normal must fail this test.
    assert "const float fineK = 4.0;" in fn
    assert "mv_detailFade(mv_detailTexelGM * scale * fineK)" in fn
    assert "if (fadeF > 0.0)" in fn
    assert "fine = 0.6 * fadeF * mv_detailDecode(hexTileGrad(" in fn
    assert "uv * fineK + float2(0.37, 0.61)" in fn
    assert "uvDx * (scale * fineK), uvDy * (scale * fineK)" in fn
    assert "return 0.7 * uT.normalFlatStrength * (fade * n + fine);" in fn
    # reserved220 <= 2 (every shipped mission) returns today's expression
    assert fn.rstrip().endswith("return 0.7 * uT.normalFlatStrength * fade * n;\n}")


def test_shaders_gate_authored_normal_on_reserved220_above_one():
    # 3.0 must keep every existing reserved220 reader on the authored-detail path
    for path in (BAKED, ROOT / "shaders/vulkan/terrain_tier1.frag.slang"):
        c = _code(path)
        assert "uT.reserved220 > 1.0" in c
        assert "reserved220 == 2" not in c
