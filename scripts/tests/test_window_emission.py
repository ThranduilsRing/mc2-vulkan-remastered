"""Compiled prop shading preserves HDR window light and padded atlas repeats."""
from pathlib import Path
import re
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
import console_child
import shader_common


@pytest.mark.parametrize('quality', [0, 1, 2])
@pytest.mark.parametrize('tree', [False, True])
def test_tree_vertex_quality_removes_only_unused_sh(tmp_path, quality, tree):
    src = ROOT / 'shaders/vulkan/color_prop_tier1.vert.slang'
    variant, spv, optimized = (tmp_path / n for n in ('tree.vert.slang', 'tree.spv', 'tree-opt.spv'))
    variant.write_text(re.sub(r'bool tree = [^;]+;', 'bool tree = ' + str(tree).lower() + ';', src.read_text(encoding='utf-8')), encoding='utf-8')
    subprocess.run([shader_common.find_tool('slangc'), str(variant), '-I', str(ROOT / 'shaders/vulkan'),
                    '-target', 'spirv', '-profile', 'spirv_1_5', '-matrix-layout-column-major',
                    '-stage', 'vertex', '-entry', 'main', '-warnings-disable', '50011', '-o', str(spv)],
                   check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    subprocess.run([shader_common.find_tool('spirv-opt'), str(spv),
                    '--set-spec-const-default-value=0:' + str(quality), '--freeze-spec-const',
                    '--fold-spec-const-op-composite', '--ssa-rewrite', '--ccp', '--eliminate-dead-branches',
                    '--eliminate-dead-functions', '-o', str(optimized)],
                   check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    dis = subprocess.check_output([shader_common.find_tool('spirv-dis'), str(optimized)], text=True, **console_child.child_kwargs(redirected=True))
    # Slang inlines evalShL2. Its coefficient array must only survive on non-trees.
    assert bool(re.search(r'OpAccessChain %\w+ %shCoeffs\b', dis)) is not tree


@pytest.mark.parametrize('regressed', [False, True])
def test_compiled_prop_atlas_wraps_before_scaling(tmp_path, regressed):
    # A fence repeats U three times inside a small atlas subregion. Scaling first
    # makes repeats 2/3 sample transparent padding and appear to lose segments.
    production = ROOT / 'shaders/vulkan/color_prop_tier1.frag.slang'
    src = tmp_path / 'prop.frag.slang'
    shader = production.read_text(encoding='utf-8')
    if regressed:
        shader = shader.replace('frac(vUv) * vUvScale', 'frac(vUv * vUvScale)')
    src.write_text(shader, encoding='utf-8')
    spv = tmp_path / 'prop.spv'
    subprocess.run([shader_common.find_tool('slangc'), str(src), '-I', str(ROOT / 'shaders/vulkan'),
                    '-target', 'spirv', '-profile', 'spirv_1_5', '-matrix-layout-column-major',
                    '-stage', 'fragment', '-entry', 'main', '-warnings-disable', '50011', '-o', str(spv)],
                   check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    text = subprocess.check_output([shader_common.find_tool('spirv-dis'), str(spv)],
                                  text=True, **console_child.child_kwargs(redirected=True))
    main = re.search(r'%main = OpFunction .*?OpFunctionEnd', text, re.S)[0]
    wraps = re.findall(r'(%\w+) = OpExtInst %v2float %\w+ Fract (%\w+)', main)
    # Ignore unrelated inlined shadow and light-pool Fract operations.
    wraps = [(w, x) for w, x in wraps if re.search(
        re.escape(x) + r' = (?:OpLoad %v2float %vUv\b|OpFMul %v2float )', main)]
    assert len(wraps) == 2  # alpha-ON and alpha-OFF texture arrays
    for wrapped, source in wraps:
        from_unscaled_uv = re.search(re.escape(source) + r' = OpLoad %v2float %vUv\b', main)
        assert bool(from_unscaled_uv) is not regressed
        if not regressed:
            scale = re.search(r'(%\w+) = OpLoad %v2float %vUvScale\b', main[main.index(wrapped + ' ='):])[1]
            assert re.search(r'OpFMul %v2float ' + re.escape(wrapped) + ' ' + re.escape(scale), main)
    # Mip derivatives must use the unwrapped coordinates on both sampling paths.
    assert 'OpImageSampleExplicitLod' in main and ' Grad ' in main


def test_compiled_window_emission_decodes_adds_hdr_then_encodes(tmp_path):
    src = ROOT / 'shaders/vulkan/color_prop_tier1.frag.slang'
    spv = tmp_path / 'prop.spv'
    subprocess.run([shader_common.find_tool('slangc'), str(src), '-I', str(ROOT / 'shaders/vulkan'),
                    '-target', 'spirv', '-profile', 'spirv_1_5', '-matrix-layout-column-major',
                    '-stage', 'fragment', '-entry', 'main', '-warnings-disable', '50011', '-o', str(spv)],
                   check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    text = subprocess.check_output([shader_common.find_tool('spirv-dis'), str(spv)],
                                  text=True, **console_child.child_kwargs(redirected=True))
    # Both transfer functions inline. Follow the decoded select through the
    # HDR addition and the encoder's lower clamp, power and output select.
    add, decoded = re.search(r'(%\w+) = OpFAdd %v3float (%\w+) %emission\b', text).groups()
    assert re.search(decoded + r' = OpSelect %v3float ', text)
    linear = re.search(r'(%\w+) = OpExtInst %v3float %\w+ FMax ' + add + r'\b', text)[1]
    power = re.search(r'(%\w+) = OpExtInst %v3float %\w+ Pow ' + linear + r'\b', text)[1]
    encoded = text[text.index(power + ' ='):].split('OpStore %rgb ', 1)
    assert len(encoded) == 2 and ' FMin ' not in encoded[0]
    assert encoded[1].split()[0] + ' = OpSelect %v3float' in encoded[0]


@pytest.mark.parametrize("quality", [0, 1, 2])
def test_window_emission_survives_each_quality_specialization(tmp_path, quality):
    src = ROOT / 'shaders/vulkan/color_prop_tier1.frag.slang'
    spv, specialized = tmp_path / 'prop.spv', tmp_path / 'specialized.spv'
    subprocess.run([shader_common.find_tool('slangc'), str(src), '-I', str(ROOT / 'shaders/vulkan'),
                    '-target', 'spirv', '-profile', 'spirv_1_5', '-matrix-layout-column-major',
                    '-stage', 'fragment', '-entry', 'main', '-warnings-disable', '50011', '-o', str(spv)],
                   check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    subprocess.run([shader_common.find_tool('spirv-opt'), str(spv),
                    '--set-spec-const-default-value=0:' + str(quality), '--freeze-spec-const',
                    '--fold-spec-const-op-composite', '--eliminate-dead-branches',
                    '--eliminate-dead-functions', '-o', str(specialized)],
                   check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    text = subprocess.check_output([shader_common.find_tool('spirv-dis'), str(specialized)],
                                  text=True, **console_child.child_kwargs(redirected=True))
    main = re.search(r'%main = OpFunction .*?OpFunctionEnd', text, re.S)[0]
    assert re.search(r'OpFAdd %v3float %\w+ %emission\b', main)
