"""PERF-52 ray census (queue 155): the GLSL counter slots (shaders/vulkan/include/rt_ray_census.glsl) and the host layout
(GameOS/gameos/rt_ray_census.h) must agree, the census must be compiled out by default, and the sun set's census binding must not
collide with the bake's bindings 14/15."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GLSL = ROOT / "shaders/vulkan/include/rt_ray_census.glsl"
HDR = ROOT / "GameOS/gameos/rt_ray_census.h"
SUN = ROOT / "shaders/vulkan/include/rt_sun_shadow.glsl"
DESC = ROOT / "GameOS/gameos/vk_rt_descriptors.h"


def glsl_slots():
    text = GLSL.read_text(encoding="utf-8")
    return {m.group(1): int(m.group(2)) for m in re.finditer(r"^#define RT_CENSUS_([A-Z_]+)\s+(\d+)\b", text, re.M)}


def header_slots():
    text = HDR.read_text(encoding="utf-8")
    body = text[text.index("// Slot indices"):text.index("inline constexpr uint32_t kSlots")]
    out = {}
    for m in re.finditer(r"k(\w+) = (\d+);\s*// RT_CENSUS_([A-Z_]+)", body):
        out[m.group(3)] = int(m.group(2))
    return out


def test_slot_numbers_match_header():
    g = glsl_slots()
    h = header_slots()
    assert len(h) == 24
    for name, value in h.items():
        assert g[name] == value, name
    assert g["SLOTS"] == 24 and g["PASSES"] == 3
    assert sorted(h.values()) == list(range(24))


def test_header_names_cover_every_slot():
    text = HDR.read_text(encoding="utf-8")
    names = re.search(r"kSlotNames = \{(.*?)\};", text, re.S).group(1)
    assert len(re.findall(r'"[a-z_0-9]+"', names)) == 24


def test_census_is_compiled_out_by_default():
    text = GLSL.read_text(encoding="utf-8")
    off = text[text.index("#else", text.index("#if defined(MC2_RT_RAY_CENSUS)")):]
    for macro in ("RT_CENSUS(slot)", "RT_CENSUS_N(slot, n)", "RT_CENSUS_IF(cond, slot)"):
        assert re.search(r"#define " + re.escape(macro) + r"\s*\n", off), macro
    assert "binding=16" in text
    assert '#include "rt_ray_census.glsl"' in SUN.read_text(encoding="utf-8")


def test_census_binding_is_conditional_and_bake_slots_kept():
    text = DESC.read_text(encoding="utf-8")
    assert re.search(r"#ifdef MC2_RT_RAY_CENSUS\s*\n\s*\{16, BindingKind::StorageBuffer, \"ray_census\"\}", text)
    assert "bindings[n] = {14," in text and "bindings[n + 1] = {15," in text


def test_census_calls_only_in_terrain_resolve_and_tree_passes():
    passes = {}
    for p in (ROOT / "shaders").rglob("*"):
        if p.suffix in (".frag", ".slang", ".glsl", ".comp", ".vert") and p.is_file():
            m = re.search(r"#define MC2_RT_RAY_CENSUS_PASS (\d+)", p.read_text(encoding="utf-8", errors="replace"))
            if m:
                passes[p.name] = int(m.group(1))
    assert passes == {"terrain_tier1_baked.frag.slang": 0, "screen_shadow_csm.frag.slang": 1, "color_prop_tier1.frag.slang": 2}
