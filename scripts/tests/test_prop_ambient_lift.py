"""OWNERFB-1218-LIGHT r2: the prop ambient lift applies on every material tier path.

Low/Potato and the alpha-ON/legacy branches light with vArgb (lifted by the macro); the authored-material path (Medium/High)
discards vArgb and lights from the seed, so propAuthoredColor must lift its own light.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
FRAG = (ROOT / "shaders/vulkan/color_prop_tier1.frag.slang").read_text()
COMPAT = (ROOT / "shaders/vulkan/include/prop_lighting_compat_vk.slang").read_text()


def test_legacy_path_lifts_through_varg():
    assert re.search(r"#define vArgb propAmbientLift\(", FRAG)


def test_authored_path_lifts_its_light():
    body = COMPAT[COMPAT.index("float3 propAuthoredColor("):]
    floor = body.index("lit = max(lit,")
    lift = body.index("propAmbientLift(", floor)
    assert lift > floor
    # lifted before the albedo multiply, so albedo scales the lifted light
    assert lift < body.index("float3 color = s.baseColor * lit")


def test_lift_defined_before_the_compat_include():
    assert FRAG.index("float3 propAmbientLift(") < FRAG.index('#include "include/prop_lighting_compat_vk.slang"')


def test_window_emission_path_unlifted():
    body = COMPAT[COMPAT.index("float3 propAuthoredColor("):]
    assert body.index("return propEncodeColor(s.emission)") < body.index("propAmbientLift(")
