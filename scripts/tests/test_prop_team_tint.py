"""The production prop shader uses the same paint slots as stock vehicles/mechs."""
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child
import shader_common


@pytest.fixture(scope="module")
def tint_spirv(tmp_path_factory):
    src = ROOT / "shaders/vulkan/color_prop_tier1.frag.slang"
    spv = tmp_path_factory.mktemp("team-tint") / "prop.spv"
    subprocess.run([shader_common.find_tool('slangc'), str(src), '-I', str(ROOT / 'shaders/vulkan'),
                    '-target', 'spirv', '-profile', 'spirv_1_5', '-matrix-layout-column-major',
                    '-stage', 'fragment', '-entry', 'main', '-warnings-disable', '50011', '-o', str(spv)],
                   check=True, capture_output=True,
                   **console_child.child_kwargs(redirected=True))
    text = subprocess.check_output([shader_common.find_tool("spirv-dis"), str(spv)],
                                   text=True, **console_child.child_kwargs(redirected=True))
    # Slang inlines propTeamTint. Bound the search to its one call site.
    start = text.index("= OpLoad %v3uint %vTeam")
    return text[text.rindex("\n", 0, start):text.index("%nightLift =", start)]


@pytest.mark.parametrize("channel,slot", [(0, 2), (1, 0), (2, 1)])
def test_compiled_team_mask_channel_selects_stock_paint_slot(tint_spirv, channel, slot):
    # R uses psBlue, G uses psRed, B uses psGreen. Trace the sampled component
    # and unpacked team word into the same multiply after inlining.
    body = tint_spirv
    team = re.search(r"(%\w+) = OpLoad %v3uint %vTeam", body)[1]
    word = re.search(r"(%\w+) = OpCompositeExtract %uint " + team + f" {slot}\n", body)[1]
    sample = re.search(r"(%\w+) = OpImageSampleImplicitLod ", body)[1]
    weight = re.search(r"(%\w+) = OpCompositeExtract %float " + sample + f" {channel}\n", body)[1]
    shift = re.search(r"(%\w+) = OpShiftRightLogical %uint " + word + " %int_16", body)[1]
    red = re.search(r"(%\w+) = OpBitwiseAnd %uint " + shift + " %uint_255", body)[1]
    value = re.search(r"(%\w+) = OpConvertUToF %float " + red + r"\b", body)[1]
    packed = re.search(r"(%\w+) = OpCompositeConstruct %v3float " + value + r"\b", body)[1]
    paint = re.search(r"(%\w+) = OpFMul %v3float " + packed + r"\b", body)[1]
    assert re.search(r"OpVectorTimesScalar %v3float " + paint + " " + weight + r"\b", body)


def test_compiled_unmasked_palette_indexes_the_stock_team_slots(tint_spirv):
    body = tint_spirv
    team = re.search(r"(%\w+) = OpLoad %v3uint %vTeam", body)[1]
    local = re.search(r"OpStore (%\w+) " + team + r"\b", body)[1]
    pointer, channel = re.search(r"(%\w+) = OpAccessChain %\w+ " + local + r" (%\w+)", body).groups()
    selector = re.search(channel + r" = OpLoad %int (%\w+)", body)[1]
    for i in range(3):
        assert f"OpStore {selector} %int_{i}" in body
    packed = re.search(r"(%\w+) = OpLoad %uint " + pointer + r"\b", body)[1]
    assert f"OpShiftRightLogical %uint {packed} %int_16" in body
