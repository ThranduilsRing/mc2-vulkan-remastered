"""LIGHTING-04.3 moving cloud deck over the HDRI sky (slice 1): ships OFF, and the clouds in the sky are the clouds whose
shadows cross the ground (same coverage field, wind and clock). Static checks only; the look itself is an owner A/B."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GATES = ROOT / "Gates/gate_table.json"
FRAG = ROOT / "shaders/vulkan/atmosphere_luts.frag.slang"
CLOUD = ROOT / "shaders/vulkan/cloud_shadow.frag.slang"
CPU = ROOT / "GameOS/gameos/vulkan_post_fog_native.cpp"


def _code(path):
    return "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())


def test_deck_gate_defaults_off():
    rows = json.loads(GATES.read_text(encoding="utf-8"))["gates"]
    row = next(r for r in rows if r["name"] == "MC2_SKY_CLOUD_DECK")
    assert row["default"] == 0


def test_sky_pixels_unchanged_when_off():
    code = _code(FRAG)
    assert re.search(r"return\s+atmo\.skyDeck\s*>\s*0\.0\s*\?\s*skyCloudDeck\(TexCoord\)\s*:\s*float4\(0\.0\)", code)


def test_deck_shares_the_shadow_field_and_clock():
    frag, cloud = _code(FRAG), _code(CLOUD)
    assert "cloudCoverage(" in frag and "cloudCoverage(" in cloud
    # Same uv formula: world xy * scale + clock * wind (the shadow pass: groundXY * cloudScale + timeSec * cloudScroll).
    assert re.search(r"p\.xy\s*\*\s*atmo\.cloud\.z\s*\+\s*atmo\.ambient\.w\s*\*\s*atmo\.cloud\.xy", frag)
    assert re.search(r"groundXY\s*\*\s*u\.cloudScale\s*\+\s*u\.timeSec\s*\*\s*u\.cloudScroll", cloud)


def test_push_constants_fit_the_guaranteed_budget():
    m = re.search(r"static_assert\(sizeof\(AtmosphereParams\)\s*==\s*(\d+)\)", _code(CPU))
    assert m and int(m.group(1)) <= 128


def test_enabled_deck_produces_premultiplied_cloud_overlay():
    code = _code(FRAG)
    body = code.split("float4 skyCloudDeck(float2 uv)", 1)[1].split("[[vk::binding", 1)[0]
    # Reject a transparent pass-through even if the field and clock expressions remain.
    assert re.search(r"float alpha = cover \* smoothstep\(0\.002, 0\.06, ray\.z\)", body)
    assert "(1.0 - smoothstep(8000.0, 18000.0, t)) * atmo.fade" in body
    assert re.search(r"return float4\(light \* atmo\.skyDeck \* alpha, alpha\);\s*}", body)
    assert "float t = (cloudCenter - origin.z) / ray.z;" in body
    assert "float3 p = origin + ray * t;" in body
