"""Source contract: a HUD texture mirror is only allocated from HUD texture objects that exist (hud-mirror-crash-1).

The mission-load prepare allocated from a null pool and layout after prewarmPipelines failed at an earlier step; the
driver dereferenced the null handles (access violation in vkAllocateDescriptorSets)."""
from pathlib import Path
import re

SOURCE = Path(__file__).resolve().parents[2] / "GameOS/gameos/engine_present_vk.cpp"


def body(source, signature):
    start = source.index("{", source.index(signature))
    depth, end = 1, start + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start + 1:end - 1]


def test_every_mirror_caller_creates_hud_texture_objects_first():
    source = SOURCE.read_text(encoding="utf-8")
    callers = ["bool EnginePresentVk::prepareHudTexture(", "uint32_t recordPendingHudColorProof("]
    sites = [m.start() for m in re.finditer(r"\bensureHudTextureMirror\((?!EnginePresentVk)", source)]
    assert len(sites) == len(callers), "a new ensureHudTextureMirror caller must create the HUD texture objects first"
    for signature in callers:
        text = body(source, signature)
        assert text.index("ensureHudTexObjects(") < text.index("ensureHudTextureMirror(")


def test_mirror_refuses_missing_pool_or_layout_before_allocating():
    mirror = body(SOURCE.read_text(encoding="utf-8"), "HudTextureMirror* ensureHudTextureMirror(")
    assert mirror.index("if (!s.hudTexPool || !s.hudTexDsl) return nullptr;") < mirror.index("MC2_VK_ALLOC_SETS(")
