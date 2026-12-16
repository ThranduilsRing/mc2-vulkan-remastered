"""Contract: a full-screen blended post pass leaves a pixel unwritten (discard) where its output would be the blend identity.

The multiply passes (cloud, shoreline, screen shadow) blend DST_COLOR/ZERO, so a factor of 1.0 is the identity; the valley fog pass blends
SRC_ALPHA/ONE_MINUS_SRC_ALPHA, so zero alpha is. Writing the identity still costs a full-resolution read-modify-write of the scene color,
which is what the discard removes at no change to a single pixel. The ShadowSoften term pipelines draw the screen shadow unblended into a
target cleared to 1.0: an unwritten fragment is the 1.0 the shader wrote. Only the exact identity is dropped (a range compare such as
`factor <= 1.0` would drop 0.9999 too). If a blend state, the term clear or a pass load op changes, the discard stops being the identity.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCREENFX = "GameOS/gameos/vulkan_post_screenfx_native.cpp"
FOG = "GameOS/gameos/vulkan_post_fog_native.cpp"
CMAKE = "GameOS/gameos/CMakeLists.txt"

# shader -> (each identity exit, discarded on its exact condition; the identity write that must not come back)
PASSES = {
    "shaders/vulkan/cloud_shadow.frag": (("if (depth <= 0.0001) discard;", "if (factor == 1.0) discard;"), "FragColor = vec4(1.0)"),
    "shaders/vulkan/shoreline.frag": (("if (!isWater) discard;", "if (landNeighbors == 0) discard;"), "FragColor = vec4(1.0)"),
    "shaders/vulkan/screen_shadow_csm.frag": (
        ("if (depth<=0.0001 || rc_pixelHandlesOwnShadow(normalData)) discard;", "if (shadow == 1.0) discard;"), "FragColor=vec4(1.0)"),
    "shaders/vulkan/valley_fog.frag": (
        ("if (rawDepth <= 0.0 || fog.layer.x <= 0.0) discard;", "if (min(eye.z, surface.z) > maxTop) discard;", "if (alpha < 1e-3) discard;"),
        "outFog = vec4(0.0)"),
}

LOAD = "att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;"
DEFAULTS = "VkRenderPass pass = VK_NULL_HANDLE, bool blend = true, bool dbl = false"
MULTIPLY = ("cba.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;", "cba.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;")
IDENTITY_ALPHA = ("cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;", "cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;")
BLEND_OFF = "if (!blend) cba.blendEnable = VK_FALSE;"
ALPHA = ("cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;", "cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;",
         "cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;", "cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;")
TERM = ("att.format = VK_FORMAT_R8_UNORM;", "att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;")
TERM_DRAW = ("VkClearValue lit{}; lit.color = {{1.0f, 1.0f, 1.0f, 1.0f}};", "rbi.renderPass = s->termPass.get();",
             "resolveDraw(useSun ? s->sunTermPipe.get() : s->shadowTermPipe.get());")
FROXEL = "cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;"

# (file, lines that must stand in this order: the state that makes an unwritten fragment the identity, then the pipeline drawn under it)
CHAINS = [
    (SCREENFX, (LOAD, 'spv_dir() + "cloud_shadow.frag.spv"', DEFAULTS, *MULTIPLY, *IDENTITY_ALPHA,
                's->cloudFrag.get(), s->cloudPlayout.get(), s->cloudPipe, "screenfx.cloudPipe")) return false;')),
    (SCREENFX, (LOAD, 'spv_dir() + "shoreline.frag.spv"', DEFAULTS, *MULTIPLY, *IDENTITY_ALPHA,
                's->shoreFrag.get(), s->shorePlayout.get(), s->shorePipe, "screenfx.shorePipe")) return false;')),
    (SCREENFX, (LOAD, 'spv_dir() + "screen_shadow_csm.frag.spv"', DEFAULTS, *MULTIPLY, *IDENTITY_ALPHA,
                's->shadowFrag.get(), s->shadowPlayout.get(), s->shadowPipe, "screenfx.shadowPipe")) return false;')),
    (SCREENFX, (LOAD, DEFAULTS, *MULTIPLY, *IDENTITY_ALPHA, 'spv_dir() + "screen_shadow_rt.frag.spv"',
                's->sunFrag.get(), s->shadowPlayout.get(), s->sunPipe, "screenfx.sunPipe")) return false;')),
    (SCREENFX, (*TERM, DEFAULTS, *MULTIPLY, BLEND_OFF, *IDENTITY_ALPHA, '"screenfx.shadowTermPipe", s->termPass.get(), false)', *TERM_DRAW)),
    (SCREENFX, (*TERM, DEFAULTS, *MULTIPLY, BLEND_OFF, *IDENTITY_ALPHA, '"screenfx.sunTermPipe", s->termPass.get(), false)', *TERM_DRAW)),
    (FOG, (LOAD, 'spv_dir() + "valley_fog.frag.spv"', *ALPHA,
           's->valleyFrag.get(), s->valleyPipe, "postfog.valleyPipe")) return false;', FROXEL)),
    (FOG, (LOAD, *ALPHA, 'spv_dir() + "valley_fog_rt.frag.spv"',
           's->valleySunFrag.get(), s->valleySunPipe, "postfog.valleySunPipe")) return false;', FROXEL)),
]

# the RT sun variants are baked from the same sources, so their bodies carry the same discards
RT_SOURCES = ("set(MC2_VK_SHADER_SRC_ALIAS_screen_shadow_rt_frag screen_shadow_csm)",
              "set(MC2_VK_SHADER_SRC_ALIAS_valley_fog_rt_frag valley_fog)")


def _tree():
    paths = list(PASSES) + [path for path, _ in CHAINS] + [CMAKE]
    return {path: (ROOT / path).read_text(encoding="utf-8") for path in paths}


def problems(texts):
    bad = []
    for shader, (exits, written) in PASSES.items():
        text = texts[shader]
        bad += [f"{shader}: the identity is written, not discarded: missing {line}" for line in exits if line not in text]
        if text.count("discard;") < len(exits):
            bad.append(f"{shader}: fewer than {len(exits)} discards")
        if written in text:
            bad.append(f"{shader}: still writes the identity: {written}")
    for path, lines in CHAINS:
        at = 0
        for line in lines:
            found = texts[path].find(line, at)
            if found < 0:
                bad.append(f"{path}: absent or out of order: {line}")
            else:
                at = found + len(line)
    bad += [f"{CMAKE}: the RT variant is no longer the same source: {line}" for line in RT_SOURCES if line not in texts[CMAKE]]
    return bad


def test_identity_pixels_are_left_unwritten():
    bad = problems(_tree())
    assert not bad, "\n".join(bad)


def test_a_range_compare_or_another_blend_state_is_rejected():
    good = _tree()
    for path, was, now in (
            ("shaders/vulkan/cloud_shadow.frag", "if (factor == 1.0) discard;", "if (factor <= 1.0) discard;"),
            (SCREENFX, MULTIPLY[0], "cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;"),
            (SCREENFX, LOAD, "att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;"),
            (SCREENFX, TERM_DRAW[0], "VkClearValue lit{}; lit.color = {{0.0f, 0.0f, 0.0f, 0.0f}};"),
            (FOG, ALPHA[1], "cba.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;")):
        assert was in good[path], (path, was)
        mutated = {**good, path: good[path].replace(was, now)}
        assert mutated[path] != good[path]
        assert problems(mutated), (path, now)
