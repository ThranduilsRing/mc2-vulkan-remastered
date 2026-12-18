"""LIGHTING-25 contact shadows (slice 1): the look ships OFF and is never temporal.
Static checks: the gate defaults to 0, the shader applies the term only while contact.x > 0, the CPU zeroes the strength at
night and with the gate unset, and the march has no time/frame input (a fixed screen-space dither; mechs never temporal)."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GATES = ROOT / "Gates/gate_table.json"
SHADER = ROOT / "shaders/vulkan/cloud_shadow.frag.slang"
INCLUDE = ROOT / "shaders/vulkan/include/contact_shadow.slang"
CPU = ROOT / "GameOS/gameos/vulkan_post_screenfx_native.cpp"


def _code(path):
    return "\n".join(line.split("//", 1)[0] for line in path.read_text(encoding="utf-8").splitlines())


def _gate(name):
    rows = json.loads(GATES.read_text(encoding="utf-8"))
    rows = rows["gates"] if isinstance(rows, dict) else rows
    for row in rows:
        if row["name"] == name:
            return row
    raise AssertionError(f"{name} is not in the gate table")


def test_contact_gate_defaults_off():
    assert _gate("MC2_CONTACT_SHADOWS")["default"] == 0
    assert _gate("MC2_CONTACT_SHADOW_LEN")["default"] > 0


def test_shader_term_is_guarded_by_strength():
    code = _code(SHADER)
    guard = code.find("if (u.contact.x > 0.0) {")
    assert guard >= 0 and guard < code.find("contactShadowOcclusion(", guard)
    assert "factor *= 1.0 - u.contact.x" in code


def test_cpu_zeroes_strength_at_night_and_by_default():
    code = _code(CPU)
    m = re.search(r"const float contactStrength\s*=(.*?);", code, re.S)
    assert m, "contactStrength not found"
    expr = m.group(1)
    assert "lighting.night" in expr and "MC2_CONTACT_SHADOWS" in expr and "mc2NightLightFactor" in expr
    assert re.search(r"p\.contact\[0\]\s*=\s*contactStrength", code)


def test_march_is_not_temporal():
    code = _code(INCLUDE).lower()
    for token in ("time", "frame", "jitterindex", "history"):
        assert token not in code, f"contact march reads '{token}': the look must be stable frame to frame"


def test_march_accumulates_depth_occlusion():
    code = _code(INCLUDE)
    assert "sceneDepth <= ndc.z" in code
    assert "gap > 0.05 * stepLen && gap < thickness" in code
    assert "occlusion = max(occlusion," in code
    assert "return occlusion;" in code
