"""vfx_particle.frag fogEffect + foldBlend: in premultiplied mode 5 (ONE, ONE_MINUS_SRC_ALPHA) a zero-coverage texel must not
receive fog colour (it would be ADDED to the background). The CPU reference mirrors the shader; the source guard pins the shader to it."""
import re
from pathlib import Path

SHADER = Path(__file__).resolve().parents[2] / "shaders/vulkan/vfx_particle.frag.slang"


def _clamp01(x):
    return min(max(x, 0.0), 1.0)


def fog_effect(c, fog, blend):
    r, g, b, a = c
    fr, fg, fb, fa = fog
    if blend == 5:
        w = fa * a
        return ((r * (1 - fa) + fr * w), (g * (1 - fa) + fg * w), (b * (1 - fa) + fb * w), a)
    tgt = (0.0, 0.0, 0.0) if blend in (1, 2) else (fr, fg, fb)
    return (r + (tgt[0] - r) * fa, g + (tgt[1] - g) * fa, b + (tgt[2] - b) * fa, a)


def fold_blend(c, blend):
    if blend in (3, 4):
        return c
    a = _clamp01(c[3])
    k = a if blend in (0, 1) else 1.0
    return (c[0] * k, c[1] * k, c[2] * k, a if blend in (0, 5) else 0.0)


def composite_premult(src, dst):
    return tuple(src[i] + dst[i] * (1 - src[3]) for i in range(3))


def test_mode5_zero_coverage_leaves_background():
    fog = (0.6, 0.7, 0.8, 0.5)
    dst = (0.2, 0.3, 0.4)
    out = fold_blend(fog_effect((0.0, 0.0, 0.0, 0.0), fog, 5), 5)
    assert composite_premult(out, dst) == dst


def test_mode5_full_coverage_matches_straight_fog():
    fog = (0.6, 0.7, 0.8, 0.5)
    out = fog_effect((0.2, 0.2, 0.2, 1.0), fog, 5)
    assert abs(out[0] - (0.2 * 0.5 + 0.6 * 0.5)) < 1e-9


def test_other_modes_unchanged_lerp():
    fog = (0.6, 0.7, 0.8, 0.5)
    c = (0.2, 0.4, 0.6, 0.7)
    for m in (0, 3, 4):
        assert fog_effect(c, fog, m)[0] == 0.2 + (0.6 - 0.2) * 0.5
    for m in (1, 2):
        assert fog_effect(c, fog, m)[0] == 0.2 * 0.5


def test_shader_fog_effect_handles_mode5():
    text = SHADER.read_text(encoding="utf-8")
    body = re.search(r"float4 fogEffect\(.*?\n\}", text, re.S).group(0)
    assert "v_blend == 5u" in body, "fogEffect must special-case premultiplied mode 5"
    assert "fog.a * c.a" in body and "(1.0 - fog.a)" in body, "mode 5 fog must be weighted by the texel's own coverage"
